/* VCkit runner: a small libretro host for the 3DS that runs one game CIA.
 *
 * It links one libretro core (today: Gambatte) straight into the program and
 * does only what VCkit needs: picture on either screen (swipe to move it, with
 * a slide), sound locked to the 3DS screen's refresh, buttons, and saves in
 * RetroArch's format (so tablet sync keeps working). The VCkit menu (menu/)
 * is left out until the core runs smoothly: a tap just pauses (0.1.2).
 * Test builds write a debug log to sdmc:/3ds/vckit/debug.txt (0.1.3).
 * Saves and the log are written by a background thread (0.1.4).
 * How and why: docs/how-it-works.md, section 8. */
#include <3ds.h>
#include <citro2d.h>
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <math.h>
#include "libretro.h"

#ifndef VCKIT_VERSION
#define VCKIT_VERSION "dev"
#endif
#define RUNNER_VERSION VCKIT_VERSION /* from build.sh VERSION (0.2.4) */

static void dlog(const char *fmt, ...); /* the debug log, below */
#define USE_CORE1_SOUND 0
#ifndef CORE_OPT
#define CORE_OPT "O2"
#endif

/* Room for the core and, later, the menu's drawing code */
u32 __stacksize__ = 256 * 1024;

/* ---------- Paths ---------- */
/* Saves: where RetroArch's Gambatte keeps them on the 3DS, so saves made by
 * the earlier RetroArch test builds carry over. */
#define SAVE_DIR   "sdmc:/retroarch/cores/savefiles/Gambatte"
#define SYSTEM_DIR "sdmc:/retroarch/cores/system"
static char game_path[300], game_name[200], save_path[400], rtc_path[400];
static char game_dir[200];   /* sdmc:/3ds/vckit/<TitleID>/: menu.cfg, states */

/* ---------- Screens ---------- */
#define TOP_W 400
#define BOT_W 320
#define SCR_H 240
static C3D_RenderTarget *top_target, *bot_target;
static C2D_TextBuf text_buf;

/* The game's picture: the core's frame, copied to a linear buffer, then moved
 * by the GPU into a tiled 256x256 texture (the format the GPU draws from). */
static C3D_Tex game_tex;
static u16 *game_linear;
static Tex3DS_SubTexture game_sub;
static unsigned game_w = 160, game_h = 144;
#define TEX_FLAGS (GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(1) | GX_TRANSFER_RAW_COPY(0) | \
      GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGB565) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB565) | \
      GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO))

/* ---------- Super Game Boy (0.2.6) ---------- */
/* The core (runner/core-patches/sgb.patch) colours the picture itself and
 * keeps the border the game sent. The border is drawn here on the GPU,
 * behind the game: a 256x224 picture with the Game Boy's 160x144 at (48,40),
 * as on a TV. It only goes to the GPU when it changes (a new border, its fade,
 * or colour 0, which shows through it). Borders are their own option, on by
 * default (Roxy); X while paused switches them, kept per game (border.txt).
 * The picture switches to the border layout once the game has sent one, so
 * SGB games without their own border keep the full-size picture. */
extern bool gambatte_sgb_active(void);
extern unsigned gambatte_sgb_border_serial(void);
extern bool gambatte_sgb_border(uint16_t *buf, unsigned pitch);
#define SGB_W 256
#define SGB_H 224
#define SGB_GB_X 48
#define SGB_GB_Y 40
static bool sgb_game;            /* the game runs as a Super Game Boy game */
static bool border_opt = true;   /* the setting */
static bool border_ready;        /* the game has sent a border */
static unsigned border_serial = ~0u;
static C3D_Tex border_tex;
static u16 *border_linear;
static Tex3DS_SubTexture border_sub = { SGB_W, SGB_H, 0.0f, 1.0f, SGB_W / 256.0f, 1.0f - SGB_H / 256.0f };
static u64 border_ticks_sec;     /* time spent on the border this second */

/* ---------- Colours (0.2.8): SGB / GBC / GB, one setting ---------- */
/* A while paused cycles it; kept per game (colours.txt). Roxy: switching
 * should be seamless. How:
 *  - Game Boy games made for the SGB always run with the SGB going (a game
 *    only looks for an SGB when it starts), and the core can paint each
 *    frame with the SGB colours, the GBC palette or GB greys
 *    (gambatte_sgb_show + the palette option): instant, no restart.
 *  - Game Boy games without SGB: GBC palette <-> GB greys, instant (the
 *    core's palette option, applied on its next frame).
 *  - GBC games: their own colours <-> GB greys made here from their picture
 *    (a fake: a real Game Boy can't run them), instant.
 *  - GBC games that also support the SGB, to or from SGB: a Game Boy Color
 *    and a Game Boy are different consoles, so only that step restarts the
 *    game (saved first). */
enum { COL_SGB, COL_GBC, COL_GB, COL_COUNT };
static const char *col_keys[COL_COUNT]  = { "sgb", "gbc", "gb" };
static const char *col_names[COL_COUNT] = { "Super Game Boy", "Game Boy Color", "Game Boy (grey)" };
static int colours = -1;     /* -1: not chosen yet (SGB for SGB games, else GBC) */
static bool hdr_sgb, hdr_gbc, hdr_gbc_only;
static bool grey_fake;       /* GBC games shown in grey */
static u16 *grey_lut;        /* RGB565 -> grey RGB565, made on first use */
extern void gambatte_sgb_show(int sgb_colours);

static bool border_shown(void) { return sgb_game && colours == COL_SGB && border_opt && border_ready; }

static C2D_TextBuf mode_buf;
static C2D_Text txt_mode, txt_running, txt_header;
static u64 mode_shown_at;   /* "Running as ..." on the top screen for 3 s */
static bool reload_failed;   /* then nothing is saved on quit (the save memory is gone) */

/* Once a frame, after the core ran */
static void border_update(void)
{
   unsigned s;
   u64 t0;
   if (!sgb_game || colours != COL_SGB || !border_opt || !border_linear)
      return;
   s = gambatte_sgb_border_serial();
   if (s == border_serial)
      return;
   border_serial = s;
   t0 = svcGetSystemTick();
   if (gambatte_sgb_border(border_linear, 256) && !border_ready)
   {
      border_ready = true;
      dlog("SGB: the game sent its border");
   }
   GSPGPU_FlushDataCache(border_linear, 256 * 256 * 2);
   C3D_SyncDisplayTransfer((u32*)border_linear, GX_BUFFER_DIM(256, 256),
         (u32*)border_tex.data, GX_BUFFER_DIM(256, 256), TEX_FLAGS);
   border_ticks_sec += svcGetSystemTick() - t0;
}

/* Which screen holds the game, and the slide between them.
 * slide: 0 = fully on top, 1 = fully on the bottom. */
static int   game_on_bottom;
static float slide, slide_from, slide_to;
static u64   slide_start;
#define SLIDE_MS 300.0f

/* ---------- Sound ---------- */
/* One frame of the core's sound goes into one DSP buffer. The 3DS screen
 * refreshes at ~59.83 Hz and a Game Boy at ~59.73 Hz: we run one game frame
 * per screen refresh (no stutter), so the game runs 0.17% fast, and the sound
 * is played that much faster to match (not audible). A small correction keeps
 * the queue near its target, so it never runs dry or builds up delay. */
#define AUDIO_BUFS     12
#define AUDIO_MAX      4096   /* stereo frames per buffer */
#define AUDIO_TARGET   4      /* buffers queued, ~67 ms */
#define SCREEN_HZ      59.8261f
static ndspWaveBuf wave[AUDIO_BUFS];
static s16 *wave_data[AUDIO_BUFS];
static s16  staging[AUDIO_MAX * 2];
static size_t staged;
static bool  audio_ok;
static float audio_base_rate, core_fps = 59.7275f;
static float volume = 1.0f;
static int audio_dry_count, audio_queue_now; /* for the measurements */

/* ---------- Sound recorder (test builds, 0.1.10) ---------- */
/* Pops were still heard after 0.1.9. To tell whether they are in the
 * emulator's sound or added on the way out (the DSP, buffer changes), the
 * last 20 seconds of exactly what the emulator produced are kept in memory
 * and saved as sdmc:/3ds/vckit/sound-last20s.wav on quit. Also counted per
 * second: sudden jumps between neighbouring samples (a click looks like
 * that), and the queue's lowest point. */
#define REC_SECONDS 20
static s16   *rec_buf;          /* stereo frames, a ring */
static size_t rec_frames, rec_pos;
static bool   rec_wrapped;
static int    audio_jumps, audio_queue_min = 99, audio_clipped;
static s16    last_l, last_r;

/* Where the emulator's time goes (0.1.12): our profile-sound.patch times the
 * sound synthesis (Gambatte's four channels, ~2 MHz) and the resampler,
 * to see what moving sound work to the second CPU core could save. */
extern unsigned long long (*gambatte_prof_clock)(void);
extern unsigned long long gambatte_prof_synth_ticks, gambatte_prof_resample_ticks;
extern unsigned long long gambatte_prof_sgb_ticks; /* sgb.patch: colouring the frame */
extern int gambatte_prof_doublespeed;
static unsigned long long prof_clock(void) { return svcGetSystemTick(); }
static int prof_ds_frames;

#ifdef CORE_PGO_RECORD
/* 0.2.4 record build (build.sh CORE_PGO=record): the core is compiled with
 * -fprofile-generate -fprofile-info-section=gcov_info, so it counts how often
 * every branch and loop runs. There are no normal profile files on the 3DS,
 * so on exit we use GCC's way for devices like this (GCC manual, "Profiling
 * and Test Coverage in Freestanding Environments"): the linker gathers one
 * pointer per source file in section gcov_info, __gcov_info_to_gcda() turns
 * each into a .gcda stream, and they all go into one file,
 * sdmc:/3ds/vckit/pgo-profile.bin. On PC, gcov-tool merge-stream unpacks it
 * into the .gcda files the CORE_PGO=use build reads. */
#include <gcov.h>
extern const struct gcov_info *const __start_gcov_info[];
extern const struct gcov_info *const __stop_gcov_info[];
static void pgo_dump_fn(const void *d, unsigned n, void *arg) { fwrite(d, 1, n, (FILE*)arg); }
static void pgo_name_fn(const char *f, void *arg) { __gcov_filename_to_gcfn(f, pgo_dump_fn, arg); }
static void *pgo_alloc_fn(unsigned n, void *arg) { (void)arg; return malloc(n); }
static void pgo_write(void)
{
   const struct gcov_info *const *info = __start_gcov_info;
   const struct gcov_info *const *end  = __stop_gcov_info;
   int files = 0;
   long bytes;
   FILE *f = fopen("sdmc:/3ds/vckit/pgo-profile.bin", "wb");
   if (!f)
   {
      dlog("pgo: could not create %s", "sdmc:/3ds/vckit/pgo-profile.bin");
      return;
   }
   __asm__("" : "+r"(info)); /* the compiler must not assume start == end */
   for (; info != end; info++, files++)
      __gcov_info_to_gcda(*info, pgo_name_fn, pgo_dump_fn, pgo_alloc_fn, f);
   bytes = ftell(f);
   fclose(f);
   dlog("pgo: profile of %d source files saved: %s (%ld bytes)", files, "sdmc:/3ds/vckit/pgo-profile.bin", bytes);
}
#endif
/* 0.2.1: split of the emulator's time (Kirby: ~16 ms of ~19 ms a frame on
 * the o3ds is the emulator itself). Gambatte (core-patches/time-emulator.patch)
 * times GB::runFor (everything it emulates) and LCD::update (the picture
 * chip: every call into the PPU goes through it) and counts LCD::update
 * calls, because each timed call costs two clock reads (prof_clock_cost). */
extern unsigned long long gambatte_prof_emu_ticks;
extern unsigned long gambatte_prof_lcd_calls;
/* 0.2.2: the picture-chip clock (two clock reads per LCD::update call, ~2700
 * calls a frame in Kirby) cost ~4 ms a frame, so it is gone; instead the core
 * counts who calls LCD::update (return addresses, see time-emulator.patch) */
extern void *gambatte_prof_lcd_ra[64];
extern unsigned long gambatte_prof_lcd_ra_n[64];
static int prof_ra_seconds;
static unsigned long diag_frames_10s;
static unsigned long long prof_run_ticks;
static double prof_clock_cost; /* ticks per prof_clock() call */

/* ---------- Sound resampling on the second CPU core (0.1.13) ---------- */
/* 0.1.12's log (Kirby Tilt 'n' Tumble, double speed in every frame): the
 * resampler was ~2.8 ms of a 17.9 ms frame. Our sound-profile-async.patch
 * lets the core hand each frame's raw samples to us; this thread resamples
 * them on core 1 while core 0 emulates the next frame. Core 1 is the
 * system's; an app only gets the share it asks for with
 * APT_SetAppCpuTimeLimit. 45% is what Snes9x 3DS asks for on the old 3DS
 * for its sound thread there. */
extern void (*gambatte_async_start)(void (*fn)(void));
extern void (*gambatte_async_wait)(void);
static Thread      snd_thread;
static LightEvent  snd_go, snd_done;
static void      (*volatile snd_fn)(void);
static volatile bool snd_busy, snd_quit;
static u64 snd_wait_ticks;  /* how long the game thread waited for it */

static void snd_main(void *arg)
{
   (void)arg;
   for (;;)
   {
      LightEvent_Wait(&snd_go);
      if (snd_quit)
         break;
      if (snd_fn)
         snd_fn();
      snd_busy = false;
      LightEvent_Signal(&snd_done);
   }
}

static void snd_async_start(void (*fn)(void))
{
   snd_fn   = fn;
   snd_busy = true;
   LightEvent_Clear(&snd_done);
   LightEvent_Signal(&snd_go);
}

static void snd_async_wait(void)
{
   u64 t0 = svcGetSystemTick();
   while (snd_busy)
      LightEvent_Wait(&snd_done);
   snd_wait_ticks += svcGetSystemTick() - t0;
}

static void snd_thread_start(void)
{
   s32 prio = 0x30;
   u32 limit = 0;
   svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
   APT_SetAppCpuTimeLimit(45);
   APT_GetAppCpuTimeLimit(&limit);
   LightEvent_Init(&snd_go, RESET_ONESHOT);
   LightEvent_Init(&snd_done, RESET_ONESHOT);
   snd_thread = threadCreate(snd_main, NULL, 32 * 1024, prio > 0x18 ? prio - 1 : prio, 1, false);
   if (snd_thread)
   {
      gambatte_async_start = snd_async_start;
      gambatte_async_wait  = snd_async_wait;
   }
   dlog("sound resampler on CPU core 1: %s (our share of core 1: %lu%%)",
         snd_thread ? "on" : "FAILED to start, resampling on core 0", (unsigned long)limit);
}

static void snd_thread_stop(void)
{
   if (!snd_thread)
      return;
   snd_async_wait();
   gambatte_async_start = NULL;
   gambatte_async_wait  = NULL;
   snd_quit = true;
   LightEvent_Signal(&snd_go);
   threadJoin(snd_thread, U64_MAX);
   threadFree(snd_thread);
   snd_thread = NULL;
}

/* DC blocker for the sinc (blipper) path (0.1.12). Gambatte's own high-pass
 * exists only in the cc resampler (turned on in 0.1.11); without one, the
 * Game Boy's DC offset makes a pop whenever a channel switches on or off.
 * Same filter as SameBoy's "accurate" high-pass (apu.c): the charge left
 * after each sample is 0.999958 ^ (CPU clock / sample rate). */
static float hp_rate, hp_l, hp_r;
static void hp_setup(float sample_rate)
{
   hp_rate = powf(0.999958f, 4194304.0f / sample_rate);
}
static u32    rec_rate = 65536;  /* the emulator's sound rate, for the WAV header */
static u64 upload_ticks; /* time spent handing the picture to the GPU, this frame */
static u64 upload_ticks_sec; /* the same, summed over the current second (0.2.1 split) */

/* ---------- Input and state ---------- */
/* Tilt cartridges (MBC7): see the Tilt section */
static bool tilt_game;
static int  tilt_level_x, tilt_level_y, tilt_level_frames = -1;
static int  tilt_raw_x, tilt_raw_y;
static u32 pad_mask;
static bool quit_requested;
static int  fps_frames;
static bool show_fps = true;   /* test builds: always on */

/* ---------- Core options ---------- */
/* What the core is told when it asks for a setting. NULL: its own default. */
static const char *opt_colorization = "GBC";
static const char *opt_mix_frames   = "disabled";
static const char *opt_colorfix     = "GBC only";
static const char *opt_resampler    = "sinc"; /* Roxy: sounds better; 0.1.11 log: same speed as cc */
static bool options_changed;

static const char *core_option(const char *key)
{
   if (!strcmp(key, "gambatte_gb_colorization"))     return opt_colorization;
   if (!strcmp(key, "gambatte_mix_frames"))          return opt_mix_frames;
   if (!strcmp(key, "gambatte_gbc_color_correction")) return opt_colorfix;
   /* "cc" is the core's own 3DS default (~65.5 kHz out); "sinc" (blipper,
    * ~32.8 kHz out) can be picked while paused with Y, to compare (0.1.10) */
   if (!strcmp(key, "gambatte_audio_resampler"))     return opt_resampler;
   if (!strcmp(key, "gambatte_gb_hwmode"))           return "Auto";
   if (!strcmp(key, "gambatte_gb_bootloader"))       return "disabled";
   /* VCkit's own (sgb.patch); A while paused switches it (0.2.7) */
   /* auto: Game Boy SGB games always run with the SGB; all: GBC games too */
   if (!strcmp(key, "gambatte_sgb"))                 return colours == COL_SGB ? "all" : "auto";
   return NULL;
}

/* ---------- Small helpers ---------- */
static void mkdirs(const char *path)
{
   char tmp[400];
   char *p;
   snprintf(tmp, sizeof(tmp), "%s", path);
   for (p = tmp + 6; *p; p++)
      if (*p == '/')
      {
         *p = 0;
         mkdir(tmp, 0777);
         *p = '/';
      }
   mkdir(tmp, 0777);
}

static bool write_file(const char *path, const void *data, size_t len)
{
   /* Written to a temporary name first, then renamed: a power cut never
    * leaves a half-written save. */
   char tmp[420];
   FILE *f;
   snprintf(tmp, sizeof(tmp), "%s.tmp", path);
   if (!(f = fopen(tmp, "wb")))
      return false;
   if (fwrite(data, 1, len, f) != len)
   {
      fclose(f);
      remove(tmp);
      return false;
   }
   fclose(f);
   remove(path);
   return rename(tmp, path) == 0;
}

static size_t read_file(const char *path, void *data, size_t len)
{
   FILE *f = fopen(path, "rb");
   size_t n;
   if (!f)
      return 0;
   n = fread(data, 1, len, f);
   fclose(f);
   return n;
}

static void *read_whole(const char *path, size_t *len)
{
   FILE *f = fopen(path, "rb");
   void *buf;
   long n;
   if (!f)
      return NULL;
   fseek(f, 0, SEEK_END);
   n = ftell(f);
   fseek(f, 0, SEEK_SET);
   buf = malloc(n > 0 ? n : 1);
   if (buf && fread(buf, 1, n, f) != (size_t)n)
   {
      free(buf);
      buf = NULL;
   }
   fclose(f);
   *len = n;
   return buf;
}

/* ---------- Debug log (test builds) ---------- */
/* Everything worth knowing goes to sdmc:/3ds/vckit/debug.txt, so a test can
 * be read afterwards instead of guessed at. Lines collect in memory and go to
 * the SD card every 5 seconds (and on quit): writing to the SD card can take
 * a few ms, so it is done rarely, timed, and any stutter right after a write
 * is marked as such. The previous run's log is kept as debug-old.txt. */
#define LOG_DIR  "sdmc:/3ds/vckit"
#define LOG_PATH LOG_DIR "/debug.txt"
#define LOG_OLD  LOG_DIR "/debug-old.txt"
static FILE  *log_f;
static char   log_buf[32768];
static size_t log_len;
static int    log_dropped;   /* lines lost because the memory buffer was full */
static u64    log_t0;        /* start of the run, for the time stamps */

static void dlog(const char *fmt, ...)
{
   va_list ap;
   int n;
   size_t room = sizeof(log_buf) - log_len;
   char stamp[16];
   if (!log_f)
      return;
   snprintf(stamp, sizeof(stamp), "%7.2f ", (osGetTime() - log_t0) / 1000.0);
   if (room < 200)
   {
      log_dropped++;
      return;
   }
   memcpy(log_buf + log_len, stamp, strlen(stamp));
   log_len += strlen(stamp);
   room    -= strlen(stamp);
   va_start(ap, fmt);
   n = vsnprintf(log_buf + log_len, room - 1, fmt, ap);
   va_end(ap);
   if (n < 0)
      n = 0;
   if ((size_t)n > room - 2)
      n = (int)room - 2;
   log_len += n;
   if (log_len && log_buf[log_len - 1] != '\n')
      log_buf[log_len++] = '\n';
}

/* Writes what has collected straight away (start, errors, quit) */
static void log_flush(void)
{
   if (!log_f || !log_len)
      return;
   if (log_dropped)
   {
      char tmp[64];
      int n = snprintf(tmp, sizeof(tmp), "        (%d lines lost: too many at once)\n", log_dropped);
      fwrite(log_buf, 1, log_len, log_f);
      fwrite(tmp, 1, n, log_f);
      log_dropped = 0;
   }
   else
      fwrite(log_buf, 1, log_len, log_f);
   fflush(log_f);
   log_len = 0;
}

/* ---------- Background writer ---------- */
/* 0.1.3's log showed each save write stalling the game for ~130 ms and each
 * log write for 10-50 ms: the SD card is slow, and the game waited for it.
 * Now the game only copies the data (well under 1 ms) and a second thread
 * writes it. That thread has a lower priority than the game, so it only gets
 * the CPU while the game waits for the screen; the slow part (the SD card
 * itself) happens in the system's file service, not on our CPU time. */
static Thread     io_thread;
static LightEvent io_wake;
static volatile bool io_quit;
static volatile bool io_save_busy, io_log_busy;
static u8   *io_save_copy, *io_rtc_copy;
static size_t io_save_len, io_rtc_len;
static char  io_log_copy[sizeof(log_buf)];
static size_t io_log_len;
/* Results, reported in the log by the game thread (the log isn't shared) */
static volatile float io_save_ms, io_log_ms;
static volatile int   io_save_done, io_save_ok, io_log_done;
/* Small settings files (screen.txt, filter.txt). 0.1.4's log: writing
 * screen.txt on the game thread made every swipe stall 35-45 ms. */
static char io_small_path[300], io_small_data[64];
static volatile bool io_small_busy;

static void io_main(void *arg)
{
   (void)arg;
   for (;;)
   {
      LightEvent_Wait(&io_wake);
      if (io_save_busy)
      {
         u64 t0 = svcGetSystemTick();
         bool ok;
         mkdirs(SAVE_DIR);
         ok = write_file(save_path, io_save_copy, io_save_len);
         if (io_rtc_len)
            write_file(rtc_path, io_rtc_copy, io_rtc_len);
         io_save_ms = (svcGetSystemTick() - t0) / (SYSCLOCK_ARM11 / 1000.0f);
         io_save_ok = ok;
         io_save_done++;
         io_save_busy = false;
      }
      if (io_small_busy)
      {
         FILE *f = fopen(io_small_path, "w");
         if (f)
         {
            fputs(io_small_data, f);
            fclose(f);
         }
         io_small_busy = false;
      }
      if (io_log_busy)
      {
         u64 t0 = svcGetSystemTick();
         if (log_f)
         {
            fwrite(io_log_copy, 1, io_log_len, log_f);
            fflush(log_f);
         }
         io_log_ms = (svcGetSystemTick() - t0) / (SYSCLOCK_ARM11 / 1000.0f);
         io_log_done++;
         io_log_busy = false;
      }
      if (io_quit)
         break;
   }
}

static void io_start(void)
{
   s32 prio = 0x30;
   svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
   LightEvent_Init(&io_wake, RESET_ONESHOT);
   /* Same CPU core as the game (core 0), one step lower priority */
   io_thread = threadCreate(io_main, NULL, 16 * 1024, prio + 1 < 0x3F ? prio + 1 : 0x3F, 0, false);
}

/* Waits for anything still being written, then stops the thread */
static void io_stop(void)
{
   if (!io_thread)
      return;
   io_quit = true;
   LightEvent_Signal(&io_wake);
   threadJoin(io_thread, U64_MAX);
   threadFree(io_thread);
   io_thread = NULL;
}

/* A small settings file, written in the background when the writer runs */
static void write_small_file(const char *path, const char *text)
{
   FILE *f;
   if (io_thread)
   {
      int tries = 0;
      while (io_small_busy && tries++ < 50)
         svcSleepThread(1000000); /* 1 ms: only if two changes come at once */
      if (!io_small_busy)
      {
         snprintf(io_small_path, sizeof(io_small_path), "%s", path);
         snprintf(io_small_data, sizeof(io_small_data), "%s", text);
         io_small_busy = true;
         LightEvent_Signal(&io_wake);
         return;
      }
   }
   if ((f = fopen(path, "w")))
   {
      fputs(text, f);
      fclose(f);
   }
}

/* Hands the collected log lines to the writer (every 5 seconds) */
static void log_flush_async(void)
{
   if (!io_thread)
   {
      log_flush();
      return;
   }
   if (!log_f || !log_len || io_log_busy)
      return; /* still writing the last batch: these lines wait 5 more seconds */
   memcpy(io_log_copy, log_buf, log_len);
   io_log_len = log_len;
   log_len = 0;
   io_log_busy = true;
   LightEvent_Signal(&io_wake);
}

static void log_open(void)
{
   mkdirs(LOG_DIR);
   remove(LOG_OLD);
   rename(LOG_PATH, LOG_OLD);
   log_f  = fopen(LOG_PATH, "w");
   log_t0 = osGetTime();
}

static void log_close(void)
{
   log_flush();
   if (log_f)
      fclose(log_f);
   log_f = NULL;
}

/* ---------- Finding the game ---------- */
/* The ROM packed in romfs:/vckit/ (test builds carry none: the first game in
 * sdmc:/vckit-test/), as the RetroArch builds did. */
static bool find_game(void)
{
   const char *folders[2] = { "romfs:/vckit", "sdmc:/vckit-test" };
   int i;
   for (i = 0; i < 2; i++)
   {
      DIR *dir = opendir(folders[i]);
      struct dirent *ent;
      if (!dir)
         continue;
      while ((ent = readdir(dir)))
      {
         const char *dot = strrchr(ent->d_name, '.');
         if (ent->d_name[0] == '.' || !dot)
            continue;
         if (strcasecmp(dot, ".gb") && strcasecmp(dot, ".gbc") && strcasecmp(dot, ".sgb"))
            continue;
         snprintf(game_path, sizeof(game_path), "%s/%s", folders[i], ent->d_name);
         snprintf(game_name, sizeof(game_name), "%.*s", (int)(dot - ent->d_name), ent->d_name);
         closedir(dir);
         return true;
      }
      closedir(dir);
   }
   return false;
}

/* ---------- libretro callbacks ---------- */
/* The emulator's own messages go to the debug log too */
static void core_log(enum retro_log_level level, const char *fmt, ...)
{
   static const char *names[4] = { "debug", "info", "WARN", "ERROR" };
   char msg[200];
   size_t n;
   va_list ap;
   va_start(ap, fmt);
   vsnprintf(msg, sizeof(msg), fmt, ap);
   va_end(ap);
   n = strlen(msg);
   while (n && (msg[n - 1] == '\n' || msg[n - 1] == '\r'))
      msg[--n] = 0;
   dlog("core %s: %s", names[level < 4 ? level : 3], msg);
}

static bool environment(unsigned cmd, void *data)
{
   switch (cmd)
   {
      case RETRO_ENVIRONMENT_GET_VARIABLE:
         {
            struct retro_variable *v = (struct retro_variable*)data;
            v->value = core_option(v->key);
            return v->value != NULL;
         }
      case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
         *(bool*)data   = options_changed;
         options_changed = false;
         return true;
      case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
         return *(enum retro_pixel_format*)data == RETRO_PIXEL_FORMAT_RGB565;
      case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
         *(const char**)data = SYSTEM_DIR;
         return true;
      case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
         *(const char**)data = SAVE_DIR;
         return true;
      case RETRO_ENVIRONMENT_GET_CAN_DUPE:
         *(bool*)data = true;
         return true;
      case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS:
         return true;
      case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
         ((struct retro_log_callback*)data)->log = core_log;
         return true;
      case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
         {
            const struct retro_system_av_info *av = (const struct retro_system_av_info*)data;
            core_fps = (float)av->timing.fps;
            /* The sound rate changes when the resampler is switched */
            if (av->timing.sample_rate > 0)
            {
               rec_rate        = (u32)(av->timing.sample_rate + 0.5);
               hp_setup((float)av->timing.sample_rate);
               audio_base_rate = (float)av->timing.sample_rate * (SCREEN_HZ / core_fps);
               if (audio_ok)
                  ndspChnSetRate(0, audio_base_rate);
               dlog("sound rate from the emulator: %u Hz (played at %.1f Hz)", rec_rate, audio_base_rate);
            }
         }
         return true;
      /* The core falls back to the old way of listing its options */
      case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
         return false;
      case RETRO_ENVIRONMENT_SET_VARIABLES:
      case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
      case RETRO_ENVIRONMENT_SET_MEMORY_MAPS:
      case RETRO_ENVIRONMENT_SET_SERIALIZATION_QUIRKS:
      case RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS:
         return true;
      default:
         return false;
   }
}

static void video_refresh(const void *data, unsigned w, unsigned h, size_t pitch)
{
   unsigned y;
   if (!data)
      return; /* same picture as last frame */
   if (w > 256) w = 256;
   if (h > 256) h = 256;
   if (grey_fake && grey_lut)
      for (y = 0; y < h; y++)
      {
         const u16 *src = (const u16*)((const u8*)data + y * pitch);
         u16 *dst = game_linear + y * 256;
         unsigned x;
         for (x = 0; x < w; x++)
            dst[x] = grey_lut[src[x]];
      }
   else
      for (y = 0; y < h; y++)
         memcpy(game_linear + y * 256, (const u8*)data + y * pitch, w * 2);
   game_w = w;
   game_h = h;
   {
      u64 t0 = svcGetSystemTick();
      GSPGPU_FlushDataCache(game_linear, 256 * 256 * 2);
      C3D_SyncDisplayTransfer((u32*)game_linear, GX_BUFFER_DIM(256, 256),
            (u32*)game_tex.data, GX_BUFFER_DIM(256, 256), TEX_FLAGS);
      upload_ticks += svcGetSystemTick() - t0;
      upload_ticks_sec += svcGetSystemTick() - t0;
   }
   game_sub.width  = w;
   game_sub.height = h;
   game_sub.left   = 0.0f;
   game_sub.top    = 1.0f;
   game_sub.right  = w / 256.0f;
   game_sub.bottom = 1.0f - h / 256.0f;
}

static size_t audio_batch(const int16_t *data, size_t frames)
{
   size_t room = AUDIO_MAX - staged;
   if (frames > room)
      frames = room;
   memcpy(staging + staged * 2, data, frames * 4);
   staged += frames;
   return frames;
}

static void audio_sample(int16_t l, int16_t r)
{
   int16_t s[2] = { l, r };
   audio_batch(s, 1);
}

static void input_poll(void) { }

static int16_t input_state(unsigned port, unsigned device, unsigned index, unsigned id)
{
   (void)index;
   if (port || device != RETRO_DEVICE_JOYPAD)
      return 0;
   if (id == RETRO_DEVICE_ID_JOYPAD_MASK)
      return (int16_t)pad_mask;
   return (pad_mask >> id) & 1;
}

/* ---------- Sound ---------- */
static void audio_init(void)
{
   int i;
   struct retro_system_av_info av;
   float mix[12] = { 1.0f, 1.0f };
   retro_get_system_av_info(&av);
   core_fps        = (float)av.timing.fps;
   audio_base_rate = (float)av.timing.sample_rate * (SCREEN_HZ / core_fps);
   rec_rate        = (u32)(av.timing.sample_rate + 0.5);
   hp_setup((float)av.timing.sample_rate);
   /* ndsp needs the DSP firmware (sdmc:/3ds/dspfirm.cdc, made by DSP1) */
   if (R_FAILED(ndspInit()))
   {
      dlog("sound: ndspInit failed (no sdmc:/3ds/dspfirm.cdc? run DSP1 once)");
      return;
   }
   audio_ok = true;
   rec_frames = (size_t)(audio_base_rate * REC_SECONDS);
   rec_buf = (s16*)malloc(rec_frames * 4);
   ndspSetOutputMode(NDSP_OUTPUT_STEREO);
   ndspChnReset(0);
   ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
   ndspChnSetRate(0, audio_base_rate);
   ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
   ndspChnSetMix(0, mix);
   for (i = 0; i < AUDIO_BUFS; i++)
   {
      wave_data[i] = (s16*)linearAlloc(AUDIO_MAX * 4);
      memset(&wave[i], 0, sizeof(wave[i]));
      wave[i].data_vaddr = wave_data[i];
      wave[i].status     = NDSP_WBUF_DONE;
   }
}

/* Once a frame, after the core ran: hand this frame's sound to the DSP */
static void audio_push(void)
{
   int i, queued = 0;
   ndspWaveBuf *free_buf = NULL;
   if (!audio_ok || !staged)
   {
      staged = 0;
      return;
   }
   for (i = 0; i < AUDIO_BUFS; i++)
   {
      if (wave[i].status == NDSP_WBUF_DONE || wave[i].status == NDSP_WBUF_FREE)
      {
         if (!free_buf)
            free_buf = &wave[i];
      }
      else
         queued++;
   }
   /* Ran dry (a slow moment, or the start): put one frame of silence ahead,
    * so the queue refills instead of crackling */
   if (queued == 0 && free_buf)
   {
      audio_dry_count++;
      {
         /* Hold the last sample rather than jump to 0: a jump is a click */
         size_t k;
         for (k = 0; k < staged; k++)
         {
            free_buf->data_pcm16[k * 2]     = last_l;
            free_buf->data_pcm16[k * 2 + 1] = last_r;
         }
      }
      free_buf->nsamples = staged;
      DSP_FlushDataCache(free_buf->data_pcm16, staged * 4);
      ndspChnWaveBufAdd(0, free_buf);
      free_buf = NULL;
      for (i = 0; i < AUDIO_BUFS && !free_buf; i++)
         if (wave[i].status == NDSP_WBUF_DONE || wave[i].status == NDSP_WBUF_FREE)
            free_buf = &wave[i];
      queued = 1;
   }
   if (free_buf)
   {
      if (strcmp(opt_resampler, "cc"))
      {
         size_t k;
         for (k = 0; k < staged; k++)
         {
            float l = staging[k * 2], r = staging[k * 2 + 1];
            /* x2: Roxy found sinc quieter; her recordings peak at ~12800
             * with sinc and ~26000 with cc in Kirby Tilt 'n' Tumble */
            float ol = (l - hp_l) * 2.0f, or_ = (r - hp_r) * 2.0f;
            hp_l = l - (l - hp_l) * hp_rate;
            hp_r = r - (r - hp_r) * hp_rate;
            staging[k * 2]     = ol > 32767 ? 32767 : ol < -32768 ? -32768 : (s16)ol;
            staging[k * 2 + 1] = or_ > 32767 ? 32767 : or_ < -32768 ? -32768 : (s16)or_;
         }
      }
      {
         /* Recorder and click counter: the emulator's own output (after the DC blocker) */
         size_t k;
         for (k = 0; k < staged; k++)
         {
            s16 l = staging[k * 2], r = staging[k * 2 + 1];
            if (abs(l - last_l) > 12000 || abs(r - last_r) > 12000)
               audio_jumps++;
            if (l == 32767 || l == -32768 || r == 32767 || r == -32768)
               audio_clipped++;
            last_l = l;
            last_r = r;
         }
         if (rec_buf)
            for (k = 0; k < staged; k++)
            {
               rec_buf[rec_pos * 2]     = staging[k * 2];
               rec_buf[rec_pos * 2 + 1] = staging[k * 2 + 1];
               if (++rec_pos == rec_frames)
               {
                  rec_pos = 0;
                  rec_wrapped = true;
               }
            }
      }
      if (volume != 1.0f)
      {
         size_t k;
         for (k = 0; k < staged * 2; k++)
         {
            int v = (int)(staging[k] * volume);
            staging[k] = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
         }
      }
      memcpy(free_buf->data_pcm16, staging, staged * 4);
      free_buf->nsamples = staged;
      DSP_FlushDataCache(free_buf->data_pcm16, staged * 4);
      ndspChnWaveBufAdd(0, free_buf);
      queued++;
   }
   /* Gentle pull towards the target: at most 0.5% faster or slower */
   {
      float adj = 1.0f + 0.005f * (float)(queued - AUDIO_TARGET) / AUDIO_TARGET;
      if (adj > 1.005f) adj = 1.005f;
      if (adj < 0.995f) adj = 0.995f;
      ndspChnSetRate(0, audio_base_rate * adj);
   }
   audio_queue_now = queued;
   if (queued < audio_queue_min)
      audio_queue_min = queued;
   staged = 0;
}

/* ---------- Saves (RetroArch's format: <rom>.srm and <rom>.rtc) ---------- */
static u32 save_hash;
static size_t io_save_len_max;
static u8 io_rtc_buf[64];

static u32 hash_bytes(const u8 *p, size_t n)
{
   u32 h = 2166136261u;
   while (n--)
      h = (h ^ *p++) * 16777619u;
   return h;
}

static void saves_load(void)
{
   void *ram = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
   size_t n  = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
   void *rtc = retro_get_memory_data(RETRO_MEMORY_RTC);
   size_t rn = retro_get_memory_size(RETRO_MEMORY_RTC);
   if (ram && n)
   {
      read_file(save_path, ram, n);
      save_hash = hash_bytes(ram, n);
   }
   if (rtc && rn)
      read_file(rtc_path, rtc, rn);
}

/* force: on quit. Otherwise only if the save memory changed. */
static void saves_write(bool force)
{
   u8 *ram   = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
   size_t n  = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
   void *rtc = retro_get_memory_data(RETRO_MEMORY_RTC);
   size_t rn = retro_get_memory_size(RETRO_MEMORY_RTC);
   u32 h;
   if (!ram || !n)
      return;
   h = hash_bytes(ram, n);
   if (!force && h == save_hash)
      return;
   if (!force && io_thread && io_save_copy && n <= io_save_len_max && rn <= sizeof(io_rtc_buf))
   {
      /* In the background: copy now, the writer thread does the slow part */
      if (io_save_busy)
         return; /* the last one is still being written: try again next time */
      memcpy(io_save_copy, ram, n);
      io_save_len = n;
      io_rtc_len  = (rtc && rn) ? rn : 0;
      if (io_rtc_len)
         memcpy(io_rtc_copy, rtc, rn);
      save_hash    = h;
      io_save_busy = true;
      LightEvent_Signal(&io_wake);
      return;
   }
   {
      /* On quit (the writer has been stopped): straight away */
      u64 t0 = svcGetSystemTick();
      bool ok;
      mkdirs(SAVE_DIR);
      ok = write_file(save_path, ram, n);
      if (ok)
         save_hash = h;
      if (rtc && rn)
         write_file(rtc_path, rtc, rn);
      dlog("save written (%u bytes): %s, took %.1f ms", (unsigned)n, ok ? "ok" : "FAILED",
            (svcGetSystemTick() - t0) / (SYSCLOCK_ARM11 / 1000.0f));
   }
}

/* ---------- Moving the game between screens ---------- */
static void move_game(int to_bottom)
{
   char p[300];
   if (to_bottom == game_on_bottom)
      return;
   game_on_bottom = to_bottom;
   slide_from     = slide;
   slide_to       = to_bottom ? 1.0f : 0.0f;
   slide_start    = osGetTime();
   /* Kept with the game's other settings, so the menu shows it too */
   snprintf(p, sizeof(p), "%s/screen.txt", game_dir);
   write_small_file(p, to_bottom ? "bottom\n" : "top\n");
}

static void slide_update(void)
{
   float t = (osGetTime() - slide_start) / SLIDE_MS;
   if (t >= 1.0f)
      slide = slide_to;
   else
   {
      t     = t * t * (3.0f - 2.0f * t); /* ease in and out */
      slide = slide_from + (slide_to - slide_from) * t;
   }
}

/* ---------- Measuring (test builds) ---------- */
/* Shown on the top screen once a second, to find what costs time:
 *   core  = the emulator's own work for one frame (avg / worst, ms)
 *   gpu   = of that, waiting for the GPU to take the picture (avg / worst)
 *   draw  = everything else in the loop before waiting for the screen
 *   miss  = frames that took longer than one screen refresh (a stutter each)
 *   dry   = times the sound queue ran empty (a crackle each)
 *   queue = sound buffers waiting (target 4) */
#define TICKS_PER_MS (SYSCLOCK_ARM11 / 1000.0f)
static struct { float core_sum, core_max, up_sum, up_max, draw_sum, draw_max; int frames, missed, dry, queue; } diag;
static char diag_line[160];
static u64 diag_t0, loop_prev;

/* The previous frame, for explaining a stutter when the next one starts late.
 * wait = time inside draw_frame: building the picture plus waiting for the
 * screen's refresh. With core + other well under 16.7 ms, a late frame there
 * points at the GPU or the screen sync, not the emulator. */
enum { EV_LOG = 1, EV_SAVE = 2, EV_TOUCH = 4, EV_SLIDE = 8, EV_LATE = 16 };
static struct { float core, gpu, other, wait; int events; } last_frame;
static float wait_sum, wait_max;
static int stutters_logged_this_second;
static int frame_events; /* EV_* that happened in the frame being run */
static int late_count;   /* frames that missed their screen refresh this second */

static void diag_frame(u64 t_start, u64 t_core, u64 t_end)
{
   float core = (t_core - t_start) / TICKS_PER_MS;
   float draw = (t_end - t_core) / TICKS_PER_MS;
   float up   = upload_ticks / TICKS_PER_MS;
   upload_ticks = 0;
   diag.up_sum += up;
   if (up > diag.up_max) diag.up_max = up;
   diag.core_sum += core;
   diag.draw_sum += draw;
   if (core > diag.core_max) diag.core_max = core;
   if (draw > diag.draw_max) diag.draw_max = draw;
   /* Loop start to loop start longer than 1.5 refreshes: a refresh was missed */
   if (loop_prev && (t_start - loop_prev) / TICKS_PER_MS > 1.5f * 1000.0f / SCREEN_HZ)
   {
      diag.missed++;
      if (stutters_logged_this_second++ < 20)
         dlog("stutter: frame took %.1f ms (core %.1f, gpu %.1f, other %.1f, wait %.1f)%s%s%s%s",
               (t_start - loop_prev) / TICKS_PER_MS, last_frame.core, last_frame.gpu,
               last_frame.other, last_frame.wait,
               last_frame.events & EV_LOG   ? "  after log write" : "",
               last_frame.events & EV_SAVE  ? "  after save write" : "",
               last_frame.events & EV_TOUCH ? "  touch" : "",
               last_frame.events & EV_SLIDE ? "  sliding" : "");
   }
   else if ((last_frame.events & EV_LATE) && stutters_logged_this_second++ < 20)
      dlog("late: frame shown one refresh late (core %.1f, gpu %.1f, other %.1f)%s%s",
            last_frame.core, last_frame.gpu, last_frame.other,
            last_frame.events & EV_LOG  ? "  log handed over" : "",
            last_frame.events & EV_SAVE ? "  save handed over" : "");
   loop_prev = t_start;
   last_frame.core  = core;
   last_frame.gpu   = up;
   last_frame.other = draw;
   diag.frames++;
   diag_frames_10s++;
   if (osGetTime() - diag_t0 >= 1000)
   {
      snprintf(diag_line, sizeof(diag_line),
            "%d FPS  core %.1f/%.1f ms (gpu %.1f/%.1f)  other %.1f/%.1f\nlate %d  missed %d  sound dry %d  queue %d%s",
            diag.frames, diag.core_sum / diag.frames, diag.core_max,
            diag.up_sum / diag.frames, diag.up_max,
            diag.draw_sum / diag.frames, diag.draw_max, late_count, diag.missed,
            audio_dry_count, audio_queue_now, audio_ok ? "" : "  NO SOUND: run DSP1 once");
      dlog("second: %d frames, core %.1f/%.1f ms, gpu %.1f/%.1f, other %.1f/%.1f, wait %.1f/%.1f, late %d, missed %d, sound dry %d, queue %d",
            diag.frames, diag.core_sum / diag.frames, diag.core_max,
            diag.up_sum / diag.frames, diag.up_max,
            diag.draw_sum / diag.frames, diag.draw_max,
            wait_sum / diag.frames, wait_max, late_count, diag.missed,
            audio_dry_count, audio_queue_now);
      dlog("emulator sound work per frame: synthesis %.2f ms, resampler (%s, %s) %.2f ms, waited for core 1 %.2f ms; double speed in %d of %d frames",
            gambatte_prof_synth_ticks / TICKS_PER_MS / diag.frames, opt_resampler,
            snd_thread ? "core 1" : "core 0",
            gambatte_prof_resample_ticks / TICKS_PER_MS / diag.frames,
            snd_wait_ticks / TICKS_PER_MS / diag.frames, prof_ds_frames, diag.frames);
      {
         double f = diag.frames, ms = TICKS_PER_MS;
         double emu = gambatte_prof_emu_ticks / ms / f;
         double syn = gambatte_prof_synth_ticks / ms / f, rs = gambatte_prof_resample_ticks / ms / f;
         double run = prof_run_ticks / ms / f, up = upload_ticks_sec / ms / f;
         double calls = gambatte_prof_lcd_calls / f;
         dlog("emulator split per frame: whole frame %.2f ms = emulator %.2f [CPU+memory+picture chip %.2f (picture chip called %.0f times), synthesis %.2f] + resampler %.2f + picture hand-off %.2f + rest %.2f",
               run, emu, emu - syn, calls, syn, rs, up, run - emu - rs - up);
         if (sgb_game)
            dlog("Super Game Boy per frame: colouring %.2f ms (part of \"rest\"), border to the GPU %.2f ms",
                  gambatte_prof_sgb_ticks / ms / f, border_ticks_sec / ms / f);
      }
      if (++prof_ra_seconds >= 10)
      {
         /* the 8 busiest callers of LCD::update over these 10 seconds */
         int k, j;
         char line[400];
         int len = snprintf(line, sizeof(line), "picture chip callers (address: calls per frame):");
         unsigned long total_frames = diag_frames_10s ? diag_frames_10s : 1;
         for (k = 0; k < 8; k++)
         {
            int best = -1;
            for (j = 0; j < 64; j++)
               if (gambatte_prof_lcd_ra[j] && gambatte_prof_lcd_ra_n[j] &&
                     (best < 0 || gambatte_prof_lcd_ra_n[j] > gambatte_prof_lcd_ra_n[best]))
                  best = j;
            if (best < 0)
               break;
            len += snprintf(line + len, sizeof(line) - len, " %08lx: %lu", (unsigned long)gambatte_prof_lcd_ra[best],
                  gambatte_prof_lcd_ra_n[best] / total_frames);
            gambatte_prof_lcd_ra_n[best] = 0; /* taken; cleared below */
            if (len >= (int)sizeof(line))
               break;
         }
         dlog("%s", line);
         memset(gambatte_prof_lcd_ra, 0, sizeof(gambatte_prof_lcd_ra));
         memset(gambatte_prof_lcd_ra_n, 0, sizeof(gambatte_prof_lcd_ra_n));
         prof_ra_seconds = 0;
         diag_frames_10s = 0;
      }
      gambatte_prof_emu_ticks = 0;
      gambatte_prof_lcd_calls = 0;
      prof_run_ticks = 0;
      upload_ticks_sec = 0;
      gambatte_prof_sgb_ticks = 0;
      border_ticks_sec = 0;
      gambatte_prof_synth_ticks = gambatte_prof_resample_ticks = 0;
      snd_wait_ticks = 0;
      prof_ds_frames = 0;
      if (audio_jumps || audio_clipped || audio_queue_min < 2)
         dlog("sound: %d sudden jumps, %d clipped samples, queue low point %d",
               audio_jumps, audio_clipped, audio_queue_min);
      audio_jumps = audio_clipped = 0;
      audio_queue_min = 99;
      wait_sum = wait_max = 0;
      late_count = 0;
      if (tilt_game)
         dlog("tilt: raw x %d, y %d (level %d, %d)", tilt_raw_x, tilt_raw_y, tilt_level_x, tilt_level_y);
      stutters_logged_this_second = 0;
      memset(&diag, 0, sizeof(diag));
      audio_dry_count = 0;
      diag_t0 = osGetTime();
   }
}

/* ---------- Drawing ---------- */
/* Fixed words are laid out once at the start, not every frame */
static C2D_TextBuf static_buf;
static C2D_Text txt_top_hint, txt_top_hint2, txt_bot_hint, txt_bot_hint2;
static C2D_Text txt_paused, txt_paused2, txt_paused3, txt_paused4, txt_res_cc, txt_res_sinc;
static C2D_Text txt_border_on, txt_border_off;

static void text_once(C2D_Text *t, const char *s)
{
   C2D_TextParse(t, static_buf, s);
   C2D_TextOptimize(t);
}

/* ---------- Picture filter (0.1.5) ---------- */
/* The Game Boy's 144 rows fill the 240-row screen at 1.67x. With sharp pixels
 * (nearest neighbour) that can't be even: some rows come out 2 pixels tall,
 * some 1, and when the picture scrolls the pixels seem to wiggle (Roxy saw
 * this in 0.1.4). The usual cure is sharp bilinear: scale the picture up by a
 * whole number first with sharp pixels, then shrink it to fit with bilinear,
 * so only the edges between pixels blend. mGBA's 3DS port does exactly this
 * and uses 3x by default ("Bilinear (ultrasharp)"; 2x is "pixelated"), with a
 * render-to-texture target in VRAM, as TheXTech's 3DS port does too.
 * L or R while playing cycles the modes, to compare; kept per game.
 * 2x was dropped in 0.1.7 (Roxy: barely different from 3x). Higher than 3x
 * doesn't help: shrinking a picture to less than half its size with bilinear
 * skips pixels, which brings the wiggle back (4x = 576 rows into 240), and a
 * 4x picture needs a 1024-tall texture, past the GPU's viewport limit of
 * 1016 rows (the erratum noted in mGBA's 3DS port). A non-whole step like
 * 3.5x would make the first, sharp step uneven again. */
enum { FILTER_SHARP3, FILTER_NEAREST, FILTER_BILINEAR, FILTER_INTEGER, FILTER_COUNT };
static const char *filter_names[FILTER_COUNT] = {
   "Sharp bilinear 3x", "Nearest (sharp pixels)",
   "Bilinear (smooth)", "Integer 1x (small, perfect pixels)" };
/* Stored by name, so the file stays right if modes are added or removed */
static const char *filter_keys[FILTER_COUNT] = { "sharp3", "nearest", "bilinear", "integer" };
static int filter_mode = FILTER_SHARP3;
static C3D_Tex pre_tex;               /* the whole-number scaled picture */
static C3D_RenderTarget *pre_target;
static C2D_Text txt_filter[FILTER_COUNT];
static u64 filter_shown_at;           /* the mode's name shows for 2 seconds */

static int filter_prescale(void)
{
   if (!pre_target)
      return 0;
   if (filter_mode != FILTER_SHARP3)
      return 0;
   /* With the SGB border the picture is 256x224: 3x would need 768x672,
    * past the 512x512 texture, so 2x (mGBA's "pixelated" step) */
   return border_shown() ? 2 : 3;
}

static void filter_apply(void)
{
   GPU_TEXTURE_FILTER_PARAM f = filter_mode == FILTER_BILINEAR ? GPU_LINEAR : GPU_NEAREST;
   C3D_TexSetFilter(&game_tex, f, f);
   if (border_tex.data)
      C3D_TexSetFilter(&border_tex, f, f);
}

static void filter_init(void)
{
   /* 3 x 160x144 = 480x432: fits 512x512. RGBA8 and a 16-bit depth buffer,
    * as in TheXTech's working render-to-texture setup. */
   if (C3D_TexInitVRAM(&pre_tex, 512, 512, GPU_RGBA8))
   {
      C3D_TexSetFilter(&pre_tex, GPU_LINEAR, GPU_LINEAR);
      C3D_TexSetWrap(&pre_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
      pre_target = C3D_RenderTargetCreateFromTex(&pre_tex, GPU_TEXFACE_2D, 0, GPU_RB_DEPTH16);
   }
   C3D_TexSetWrap(&game_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
   filter_apply();
}

static void filter_save(void)
{
   char p[300], t[16];
   snprintf(p, sizeof(p), "%s/filter.txt", game_dir);
   snprintf(t, sizeof(t), "%s\n", filter_keys[filter_mode]);
   write_small_file(p, t);
}

static void filter_load(void)
{
   char p[300];
   FILE *f;
   char w[16];
   int m;
   snprintf(p, sizeof(p), "%s/filter.txt", game_dir);
   if ((f = fopen(p, "r")))
   {
      if (fscanf(f, "%15s", w) == 1)
         for (m = 0; m < FILTER_COUNT; m++)
            if (!strcmp(w, filter_keys[m]))
               filter_mode = m;
      fclose(f); /* anything else (0.1.5/0.1.6 stored numbers): the default */
   }
}

static void filter_step(int dir)
{
   filter_mode = (filter_mode + dir + FILTER_COUNT) % FILTER_COUNT;
   filter_apply();
   filter_save();
   filter_shown_at = osGetTime();
}

/* The whole picture: the game alone, or (SGB) the border with the game in it */
static unsigned pic_w(void) { return border_shown() ? SGB_W : game_w; }
static unsigned pic_h(void) { return border_shown() ? SGB_H : game_h; }

/* The whole picture with its top left at x,y, s times its size */
static void draw_picture(float x, float y, float s)
{
   C2D_Image img = { &game_tex, &game_sub };
   if (border_shown())
   {
      C2D_Image b = { &border_tex, &border_sub };
      C2D_DrawImageAt(b, x, y, 0.5f, NULL, s, s);
      x += SGB_GB_X * s;
      y += SGB_GB_Y * s;
   }
   C2D_DrawImageAt(img, x, y, 0.5f, NULL, s, s);
}

/* Once a frame, before the screens: the picture, scaled up by a whole number
 * with sharp pixels, into pre_tex (sharp bilinear modes only) */
static void prescale_draw(void)
{
   int k = filter_prescale();
   if (!k)
      return;
   C2D_TargetClear(pre_target, C2D_Color32(0, 0, 0, 255));
   C2D_SceneBegin(pre_target);
   draw_picture(0.0f, 0.0f, (float)k);
}

static void game_size(float *w, float *h)
{
   float s = (float)SCR_H / pic_h();
   if (filter_mode == FILTER_INTEGER)
      s = (float)(int)s < 1.0f ? 1.0f : (float)(int)s;
   *w = pic_w() * s;
   *h = pic_h() * s;
}

/* The game on a screen, @offset pixels below that screen's top edge */
static void draw_game(int screen_w, float offset)
{
   C2D_Image img;
   Tex3DS_SubTexture pre_sub;
   float w, h, pw = pic_w(), ph = pic_h();
   int k = filter_prescale();
   game_size(&w, &h);
   if (offset <= -SCR_H || offset >= SCR_H)
      return;
   if (!k)
   {
      draw_picture((screen_w - w) / 2.0f, (SCR_H - h) / 2.0f + offset, w / pw);
      return;
   }
   /* Same layout as game_sub (TheXTech uses it for its render targets) */
   pre_sub.width  = pw * k;
   pre_sub.height = ph * k;
   pre_sub.left   = 0.0f;
   pre_sub.top    = 1.0f;
   pre_sub.right  = pw * k / 512.0f;
   pre_sub.bottom = 1.0f - ph * k / 512.0f;
   img.tex    = &pre_tex;
   img.subtex = &pre_sub;
   C2D_DrawImageAt(img, (screen_w - w) / 2.0f, (SCR_H - h) / 2.0f + offset, 0.5f,
         NULL, w / (pw * k), h / (ph * k));
}

static void draw_centered(const C2D_Text *t, float x, float y, float size, u32 color)
{
   C2D_DrawText(t, C2D_WithColor | C2D_AlignCenter, x, y, 0.6f, size, size, color);
}

/* Waiting for the screen's refresh (vsync).
 * 0.1.3's log: the emulator takes ~12.7 ms a frame on average, but busy
 * moments take 16-19 ms, just over one refresh (16.7 ms). citro2d's usual
 * C3D_FRAME_SYNCDRAW always waits for the *next* refresh after it is called,
 * so a frame that was 0.5 ms late waited a whole extra refresh: 33 ms, the
 * game ran at half speed for that frame, and the sound ran short.
 * Now, like RetroArch's 3DS driver (gspWaitForEvent(VBlank0, false) in
 * ctr_gfx.c: "wait on the *current* VBlank0 event"): if a refresh already
 * went by while the emulator ran, don't wait at all; the late frame shows one
 * refresh later and the quicker frames after it catch up. The game keeps its
 * speed and the sound keeps flowing; a busy stretch runs at ~55 FPS instead
 * of dropping to 30. */
static u32 vbl_last;
static bool wait_vsync(void)
{
   u32 now = C3D_FrameCounter(0);
   bool late = now != vbl_last;
   if (!late)
      while (C3D_FrameCounter(0) == now)
         gspWaitForAnyEvent();
   vbl_last = C3D_FrameCounter(0);
   return late;
}

static void draw_frame(bool paused)
{
   static char shown_line[160];
   static C2D_Text txt_diag;
   u32 white = C2D_Color32(240, 240, 240, 255);
   u32 dim   = C2D_Color32(140, 145, 155, 255);
   bool sliding = slide > 0.0f && slide < 1.0f;

   /* The numbers change once a second: laid out again only then */
   if (strcmp(shown_line, diag_line))
   {
      snprintf(shown_line, sizeof(shown_line), "%s", diag_line);
      C2D_TextBufClear(text_buf);
      C2D_TextParse(&txt_diag, text_buf, shown_line);
      C2D_TextOptimize(&txt_diag);
   }

   if (wait_vsync() && !paused)
   {
      late_count++;
      frame_events |= EV_LATE;
   }
   C3D_FrameBegin(0);
   prescale_draw();

   /* Top screen: the game slides down off it as slide goes 0 -> 1 */
   C2D_TargetClear(top_target, C2D_Color32(0, 0, 0, 255));
   C2D_SceneBegin(top_target);
   if (paused && game_on_bottom && !sliding)
      draw_game(TOP_W, 0.0f); /* the pause screen takes the bottom: the game shows here */
   else
      draw_game(TOP_W, slide * SCR_H);
   if (!paused && slide >= 1.0f)
   {
      draw_centered(&txt_top_hint, TOP_W / 2.0f, 100, 0.6f, dim);
      draw_centered(&txt_top_hint2, TOP_W / 2.0f, 125, 0.5f, dim);
   }
   if (show_fps && shown_line[0])
   {
      C2D_DrawRectSolid(0, 0, 0.55f, TOP_W, 30, C2D_Color32(0, 0, 0, 170));
      C2D_DrawText(&txt_diag, C2D_WithColor, 4, 1, 0.6f, 0.45f, 0.45f, white);
   }
   if (mode_shown_at && osGetTime() - mode_shown_at < 3000)
   {
      C2D_DrawRectSolid(0, SCR_H - 52, 0.55f, TOP_W, 26, C2D_Color32(0, 0, 0, 190));
      draw_centered(&txt_running, TOP_W / 2.0f, SCR_H - 48, 0.5f, white);
   }
   if (filter_shown_at && osGetTime() - filter_shown_at < 2000)
   {
      C2D_DrawRectSolid(0, SCR_H - 26, 0.55f, TOP_W, 26, C2D_Color32(0, 0, 0, 190));
      draw_centered(&txt_filter[filter_mode], TOP_W / 2.0f, SCR_H - 22, 0.5f, white);
   }

   /* Bottom screen: the game slides in from above */
   C2D_TargetClear(bot_target, C2D_Color32(0, 0, 0, 255));
   C2D_SceneBegin(bot_target);
   if (paused)
   {
      draw_centered(&txt_paused, BOT_W / 2.0f, 80, 0.8f, white);
      draw_centered(&txt_paused2, BOT_W / 2.0f, 120, 0.5f, dim);
      draw_centered(&txt_paused3, BOT_W / 2.0f, 145, 0.5f, dim);
      draw_centered(&txt_paused4, BOT_W / 2.0f, 200, 0.45f, dim);
      draw_centered(strcmp(opt_resampler, "cc") ? &txt_res_sinc : &txt_res_cc,
            BOT_W / 2.0f, 175, 0.45f, white);
      draw_centered(&txt_running, BOT_W / 2.0f, 4, 0.45f, white);
      draw_centered(&txt_header, BOT_W / 2.0f, 20, 0.4f, dim);
      draw_centered(&txt_mode, BOT_W / 2.0f, 38, 0.45f, white);
      if (sgb_game && colours == COL_SGB)
         draw_centered(border_opt ? &txt_border_on : &txt_border_off, BOT_W / 2.0f, 56, 0.45f, white);
   }
   else
   {
      draw_game(BOT_W, (slide - 1.0f) * SCR_H);
      if (slide <= 0.0f)
      {
         draw_centered(&txt_bot_hint, BOT_W / 2.0f, 95, 0.6f, dim);
         draw_centered(&txt_bot_hint2, BOT_W / 2.0f, 120, 0.5f, dim);
      }
   }
   C3D_FrameEnd(0);
}

/* ---------- Tilt (MBC7 cartridges: Kirby Tilt 'n' Tumble) (0.1.8) ---------- */
/* The cartridge itself has an accelerometer; the 3DS has one too. Our patch
 * to Gambatte (runner/core-patches/mbc7.patch) adds the MBC7 chip; here the
 * 3DS reading is handed to it each frame with gambatte_set_tilt().
 * Reading and scale follow mGBA's 3DS port, which plays this game: it reads
 * the accelerometer from HID shared memory (word 0x48) and the cartridge
 * value is 0x81D0 - reading / 8, for both axes (platform/3ds/main.c
 * _readTiltX/Y, gb/mbc/mbc.c _GBMBC7Read).
 * Level = how the 3DS is held when the game starts (most people hold it
 * tilted towards them, which would otherwise roll Kirby forward). L or R
 * sets the current position as level again; in tilt games L/R don't cycle
 * the picture filter. */
extern void gambatte_set_tilt(unsigned x, unsigned y);

static void tilt_read(int *x, int *y)
{
   accelVector a = *(accelVector*)&hidSharedMem[0x48];
   *x = a.x;
   *y = a.y;
}

static void tilt_start(void)
{
   if (!tilt_game)
      return;
   HIDUSER_EnableAccelerometer();
   tilt_level_frames = 0; /* the sensor needs a moment: level is taken a bit later */
}

static void tilt_set_level(void)
{
   tilt_read(&tilt_level_x, &tilt_level_y);
   dlog("tilt: level set at raw x %d, y %d", tilt_level_x, tilt_level_y);
}

static void tilt_update(void)
{
   if (!tilt_game)
      return;
   tilt_read(&tilt_raw_x, &tilt_raw_y);
   if (tilt_level_frames >= 0 && ++tilt_level_frames == 20)
   {
      tilt_set_level();
      tilt_level_frames = -1;
   }
   gambatte_set_tilt(0x81D0 - (tilt_raw_x - tilt_level_x) / 8,
                     0x81D0 - (tilt_raw_y - tilt_level_y) / 8);
}

/* ---------- Input ---------- */
static u32 read_pad(u32 held)
{
   u32 m = 0;
   if (held & KEY_A)      m |= 1 << RETRO_DEVICE_ID_JOYPAD_A;
   if (held & KEY_B)      m |= 1 << RETRO_DEVICE_ID_JOYPAD_B;
   if (held & KEY_SELECT) m |= 1 << RETRO_DEVICE_ID_JOYPAD_SELECT;
   if (held & KEY_START)  m |= 1 << RETRO_DEVICE_ID_JOYPAD_START;
   /* KEY_UP etc. are the D-pad or the Circle Pad */
   if (held & KEY_UP)     m |= 1 << RETRO_DEVICE_ID_JOYPAD_UP;
   if (held & KEY_DOWN)   m |= 1 << RETRO_DEVICE_ID_JOYPAD_DOWN;
   if (held & KEY_LEFT)   m |= 1 << RETRO_DEVICE_ID_JOYPAD_LEFT;
   if (held & KEY_RIGHT)  m |= 1 << RETRO_DEVICE_ID_JOYPAD_RIGHT;
   return m;
}

/* A touch while the game runs: a tap, or a swipe up or down (finger moved
 * 50+ pixels). The same rule the VCkit menu library uses. */
enum { GESTURE_NONE, GESTURE_TAP, GESTURE_UP, GESTURE_DOWN };
static int gesture_update(bool touching, int ty)
{
   static bool down;
   static int y0, y1;
   if (touching)
   {
      if (!down)
      {
         down = true;
         y0 = ty;
      }
      y1 = ty;
      return GESTURE_NONE;
   }
   if (!down)
      return GESTURE_NONE;
   down = false;
   if (y1 - y0 <= -50) return GESTURE_UP;
   if (y1 - y0 >= 50)  return GESTURE_DOWN;
   return GESTURE_TAP;
}

/* ---------- Colours switch (0.2.8) ---------- */
static struct retro_game_info game_info;

static void grey_lut_make(void)
{
   unsigned i;
   if (grey_lut || !(grey_lut = (u16*)malloc(65536 * 2)))
      return;
   for (i = 0; i < 65536; i++)
   {
      unsigned r = (i >> 11) << 3, g = ((i >> 5) & 63) << 2, b = (i & 31) << 3;
      unsigned l = (r * 77 + g * 150 + b * 29) >> 8; /* luma (BT.601) */
      grey_lut[i] = (u16)(((l >> 3) << 11) | ((l >> 2) << 5) | (l >> 3));
   }
}

/* What the game runs as and what its header says, laid out again on change */
static void mode_texts(void)
{
   char a[100], b[100], c[100];
   const char *shown;
   if (sgb_game)
      shown = colours == COL_SGB ? "Super Game Boy colours (VCkit's SGB)" :
              colours == COL_GBC ? "GBC palette (SGB running behind it)" : "Game Boy greys (SGB running behind it)";
   else if (hdr_gbc)
      shown = grey_fake ? "Game Boy Color game, shown in grey" : "Game Boy Color (the ROM's own colours)";
   else
      shown = colours == COL_GB ? "Game Boy greys" : "GBC palette";
   snprintf(a, sizeof(a), "Now: %s", shown);
   snprintf(b, sizeof(b), "ROM header: SGB support %s, GBC mode %s", hdr_sgb ? "yes" : "no",
         hdr_gbc_only ? "only" : hdr_gbc ? "yes" : "no");
   snprintf(c, sizeof(c), "A: colours, now %s", col_names[colours]);
   C2D_TextBufClear(mode_buf);
   C2D_TextParse(&txt_running, mode_buf, a);
   C2D_TextParse(&txt_header, mode_buf, b);
   C2D_TextParse(&txt_mode, mode_buf, c);
   C2D_TextOptimize(&txt_running);
   C2D_TextOptimize(&txt_header);
   C2D_TextOptimize(&txt_mode);
}

/* Before the game loads: the header, and the stored choice */
static void colours_load(void)
{
   const u8 *rom = (const u8*)game_info.data;
   char p[300], w[8] = "";
   FILE *f;
   int m;
   hdr_sgb      = game_info.size > 0x14B && rom[0x146] == 0x03 && rom[0x14B] == 0x33;
   hdr_gbc      = game_info.size > 0x143 && (rom[0x143] & 0x80);
   hdr_gbc_only = game_info.size > 0x143 && rom[0x143] == 0xC0;
   snprintf(p, sizeof(p), "%s/colours.txt", game_dir);
   if ((f = fopen(p, "r")))
   {
      if (fscanf(f, "%7s", w) == 1)
         for (m = 0; m < COL_COUNT; m++)
            if (!strcmp(w, col_keys[m]))
               colours = m;
      fclose(f);
   }
   if (colours < 0 || (colours == COL_SGB && (!hdr_sgb || hdr_gbc_only)))
      colours = hdr_sgb && !hdr_gbc ? COL_SGB : COL_GBC;
}

/* Tell the core (and the picture copy) what to show. The palette option is
 * applied by the core on its next frame. */
static void colours_apply(void)
{
   opt_colorization = colours == COL_GB ? "disabled" : "GBC";
   options_changed  = true;
   if (sgb_game)
      gambatte_sgb_show(colours == COL_SGB);
   grey_fake = !sgb_game && hdr_gbc && colours == COL_GB;
   if (grey_fake)
      grey_lut_make();
   border_serial = ~0u; /* the border comes back drawn fresh */
}

/* A while paused. Returns false if a restart was needed and failed. */
static bool colours_step(void)
{
   char p[300], txt[16];
   int next = colours;
   bool restart;
   do
      next = (next + 1) % COL_COUNT;
   while (next == COL_SGB && (!hdr_sgb || hdr_gbc_only));
   /* only a GBC game going to or from SGB needs another console */
   restart = hdr_sgb && hdr_gbc && (next == COL_SGB || colours == COL_SGB);
   colours = next;
   snprintf(p, sizeof(p), "%s/colours.txt", game_dir);
   snprintf(txt, sizeof(txt), "%s\n", col_keys[colours]);
   write_small_file(p, txt);
   if (restart)
   {
      while (io_save_busy)
         svcSleepThread(1000000); /* a background save still going: let it finish */
      saves_write(true);
      retro_unload_game();
      if (!retro_load_game(&game_info))
      {
         dlog("colours %s: the game didn't load again", col_keys[colours]);
         return false;
      }
      saves_load();
      sgb_game     = gambatte_sgb_active();
      border_ready = false;
   }
   colours_apply();
   mode_texts();
   mode_shown_at = osGetTime();
   dlog("colours: %s%s, %s", col_keys[colours], restart ? " (game restarted: other console)" : "",
         sgb_game ? "SGB running" : "no SGB");
   return true;
}

/* ---------- Start and main loop ---------- */
static void fail(const char *msg)
{
   C2D_Text a, b;
   dlog("ERROR shown: %s", msg);
   log_flush();
   C2D_TextBufClear(text_buf);
   C2D_TextParse(&a, text_buf, msg);
   C2D_TextParse(&b, text_buf, "Press START to close");
   while (aptMainLoop())
   {
      hidScanInput();
      if (hidKeysDown() & KEY_START)
         break;
      C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
      C2D_TargetClear(top_target, C2D_Color32(0, 0, 0, 255));
      C2D_SceneBegin(top_target);
      draw_centered(&a, TOP_W / 2.0f, 100, 0.6f, C2D_Color32(240, 240, 240, 255));
      draw_centered(&b, TOP_W / 2.0f, 130, 0.5f, C2D_Color32(140, 145, 155, 255));
      C2D_TargetClear(bot_target, C2D_Color32(0, 0, 0, 255));
      C3D_FrameEnd(0);
   }
}

int main(void)
{
   void *rom = NULL;
   size_t rom_len;
   u64 tid = 0;
   bool paused = false;
   FILE *f;

   gfxInitDefault();
   osSetSpeedupEnable(true);
   romfsInit();
   C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);
   C2D_Init(C2D_DEFAULT_MAX_OBJECTS);
   C2D_Prepare();
   top_target = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
   bot_target = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
   text_buf   = C2D_TextBufNew(256);
   static_buf = C2D_TextBufNew(512);
   mode_buf   = C2D_TextBufNew(256);
   text_once(&txt_top_hint,  "Swipe up on the bottom screen to play up here");
   text_once(&txt_top_hint2, "Tap the bottom screen to pause");
   text_once(&txt_bot_hint,  "Swipe down to play on this screen");
   text_once(&txt_bot_hint2, "Tap to pause");
   text_once(&txt_paused,    "Paused");
   text_once(&txt_paused2,   "Tap to carry on");
   text_once(&txt_paused3,   "START + SELECT: save and quit");
   text_once(&txt_paused4,   "Debug log: sdmc:/3ds/vckit/debug.txt");
   text_once(&txt_res_cc,    "Y: sound resampler, now cc (65 kHz)");
   text_once(&txt_res_sinc,  "Y: sound resampler, now sinc (32 kHz)");
   text_once(&txt_border_on,  "X: Super Game Boy border, now on");
   text_once(&txt_border_off, "X: Super Game Boy border, now off");
   {
      int i;
      char line[80];
      for (i = 0; i < FILTER_COUNT; i++)
      {
         snprintf(line, sizeof(line), "Filter: %s   (L / R to change)", filter_names[i]);
         text_once(&txt_filter[i], line);
      }
   }

   C3D_TexInit(&game_tex, 256, 256, GPU_RGB565);
   C3D_TexSetFilter(&game_tex, GPU_NEAREST, GPU_NEAREST);
   filter_init();
   game_linear = (u16*)linearAlloc(256 * 256 * 2);
   memset(game_linear, 0, 256 * 256 * 2);
   game_sub.width = 160; game_sub.height = 144;
   game_sub.top = 1.0f; game_sub.right = 160 / 256.0f; game_sub.bottom = 1.0f - 144 / 256.0f;
   C3D_TexInit(&border_tex, 256, 256, GPU_RGB565);
   C3D_TexSetWrap(&border_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
   border_linear = (u16*)linearAlloc(256 * 256 * 2);
   if (border_linear)
      memset(border_linear, 0, 256 * 256 * 2);

   log_open();
   {
      bool n3ds = false;
      u32 cpu_limit = 0;
      time_t now = time(NULL);
      struct tm *tm = gmtime(&now);
      APT_CheckNew3DS(&n3ds);
      APT_GetAppCpuTimeLimit(&cpu_limit);
      dlog("VCkit GB runner %s, %s, clock %04d-%02d-%02d %02d:%02d", RUNNER_VERSION,
            n3ds ? "New 3DS" : "old 3DS", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
            tm->tm_hour, tm->tm_min);
      dlog("system core time limit for us: %lu%%", (unsigned long)cpu_limit);
      log_flush();
   }

   if (!find_game())
   {
      fail("No game found (romfs:/vckit/ or sdmc:/vckit-test/)");
      goto out;
   }
   snprintf(save_path, sizeof(save_path), "%s/%s.srm", SAVE_DIR, game_name);
   snprintf(rtc_path, sizeof(rtc_path), "%s/%s.rtc", SAVE_DIR, game_name);
   APT_GetProgramID(&tid);
   snprintf(game_dir, sizeof(game_dir), "sdmc:/3ds/vckit/%016llX", (unsigned long long)tid);
   mkdirs(game_dir);
   dlog("game: %s", game_path);
   dlog("title ID %016llX, settings in %s", (unsigned long long)tid, game_dir);

   /* Where the game was last played */
   {
      char p[300], c = 0;
      snprintf(p, sizeof(p), "%s/screen.txt", game_dir);
      if ((f = fopen(p, "r")))
      {
         if (fread(&c, 1, 1, f) == 1 && c == 'b')
            game_on_bottom = 1;
         fclose(f);
      }
      slide = slide_from = slide_to = game_on_bottom ? 1.0f : 0.0f;
   }

   gambatte_prof_clock = prof_clock;
   {
      /* what one clock read costs, so the log can say how much the
       * timers themselves add */
      int i;
      unsigned long long t0 = svcGetSystemTick(), t1;
      for (i = 0; i < 10000; i++)
         t1 = prof_clock();
      prof_clock_cost = (double)(t1 - t0) / 10000.0;
      dlog("timer: one clock read costs %.3f us", prof_clock_cost / (TICKS_PER_MS / 1000.0));
   }
   /* 0.1.14: off again. The 0.1.13 log (Kirby): on core 1 the resampler took
    * ~9.5 ms at our 45% share, and everything on core 0 got slower (the
    * emulator ~3 ms a frame, the picture hand-off 0.2 -> 0.6 ms, the rest
    * 0.3 -> 1.4 ms): on the old 3DS both cores share the memory bus, so the
    * gain was eaten. Kept for the New 3DS, where it may pay off. */
   if (USE_CORE1_SOUND)
      snd_thread_start();
   retro_set_environment(environment);
   retro_set_video_refresh(video_refresh);
   retro_set_audio_sample(audio_sample);
   retro_set_audio_sample_batch(audio_batch);
   retro_set_input_poll(input_poll);
   retro_set_input_state(input_state);
   retro_init();

   if (!(rom = read_whole(game_path, &rom_len)))
   {
      fail("Couldn't read the game file");
      goto out;
   }
   memset(&game_info, 0, sizeof(game_info));
   game_info.path = game_path;
   game_info.data = rom;
   game_info.size = rom_len;
   colours_load();
   dlog("colours: %s", col_keys[colours]);
   if (!retro_load_game(&game_info))
   {
      fail("The emulator couldn't start this game");
      goto out;
   }
   sgb_game = gambatte_sgb_active();
   if (sgb_game)
   {
      char p[300], w[8] = "";
      snprintf(p, sizeof(p), "%s/border.txt", game_dir);
      if ((f = fopen(p, "r")))
      {
         if (fscanf(f, "%7s", w) == 1 && !strcmp(w, "off"))
            border_opt = false;
         fclose(f);
      }
      dlog("Super Game Boy game: SGB running, border %s", border_opt ? "on" : "off");
   }
   else if (hdr_sgb)
      dlog("made for the Super Game Boy too, but runs as GBC (it has a GBC mode; colours %s)", col_keys[colours]);
   colours_apply();
   mode_texts();
   tilt_game = rom_len > 0x147 && ((u8*)rom)[0x147] == 0x22;
   if (tilt_game)
   {
      dlog("tilt cartridge (MBC7): accelerometer on");
      tilt_start();
   }
   {
      struct retro_system_info si;
      struct retro_system_av_info av;
      retro_get_system_info(&si);
      retro_get_system_av_info(&av);
      dlog("core: %s %s, rom %u bytes, built with -%s%s", si.library_name, si.library_version,
         (unsigned)rom_len, CORE_OPT,
#ifdef CORE_LTO
         " + link-time optimisation"
#else
         ""
#endif
#if defined(CORE_PGO_RECORD)
         ", RECORDING profile (slower on purpose)"
#elif defined(CORE_PGO_USE)
         ", optimised with Kirby play profile"
#else
         ""
#endif
         );
      dlog("core picture %ux%u at %.4f fps, sound %.0f Hz", av.geometry.base_width,
            av.geometry.base_height, av.timing.fps, av.timing.sample_rate);
   }
   saves_load();
   dlog("save: %s (%u bytes)", save_path, (unsigned)retro_get_memory_size(RETRO_MEMORY_SAVE_RAM));
   io_save_len_max = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
   if (io_save_len_max)
      io_save_copy = (u8*)malloc(io_save_len_max);
   io_rtc_copy = io_rtc_buf;
   io_start();
   dlog("background writer: %s", io_thread ? "on" : "FAILED to start (writing in the game thread)");
   audio_init();
   dlog("sound: %s, played at %.1f Hz (screen %.4f Hz / game %.4f fps)",
         audio_ok ? "on" : "OFF", audio_base_rate, SCREEN_HZ, core_fps);
   filter_load();
   filter_apply();
   filter_shown_at = osGetTime(); /* say which filter is on, at the start */
   dlog("filter: %s%s", filter_names[filter_mode],
         pre_target ? "" : " (no VRAM for the sharp bilinear picture: those modes fall back to nearest)");
   dlog("game on the %s screen; running", game_on_bottom ? "bottom" : "top");
   log_flush();
   diag_t0 = osGetTime();

   while (aptMainLoop() && !quit_requested)
   {
      u32 held;
      touchPosition touch;
      u64 t_start = svcGetSystemTick(), t_core;

      hidScanInput();
      held = hidKeysHeld();
      hidTouchRead(&touch);

      switch (gesture_update((held & KEY_TOUCH) != 0, touch.py))
      {
         case GESTURE_TAP:
            paused = !paused;
            if (audio_ok)
               ndspChnSetPaused(0, paused);
            dlog(paused ? "paused" : "resumed");
            loop_prev = 0; /* the pause itself is not a stutter */
            break;
         case GESTURE_DOWN: if (!paused) { move_game(1); dlog("swipe: game to the bottom screen"); } break;
         case GESTURE_UP:   if (!paused) { move_game(0); dlog("swipe: game to the top screen"); } break;
         default: break;
      }
      if (held & KEY_TOUCH)
         frame_events |= EV_TOUCH;
      if (slide > 0.0f && slide < 1.0f)
         frame_events |= EV_SLIDE;
      /* The Game Boy has no L or R: free to cycle the picture filter,
       * or in tilt games, to set the level */
      /* While paused, L/R switches the filter in every game (0.1.14: in tilt
       * games L/R set the level while playing) */
      if (!paused && tilt_game && (hidKeysDown() & (KEY_L | KEY_R)))
         tilt_set_level();
      else if (hidKeysDown() & (KEY_L | KEY_R))
      {
         filter_step(hidKeysDown() & KEY_R ? 1 : -1);
         dlog("filter: %s", filter_names[filter_mode]);
      }
      if (paused && (hidKeysDown() & KEY_Y))
      {
         opt_resampler   = strcmp(opt_resampler, "cc") ? "cc" : "sinc";
         options_changed = true; /* the core asks on its next frame */
         dlog("sound resampler: %s", opt_resampler);
      }
      if (paused && (hidKeysDown() & KEY_A))
      {
         if (!colours_step())
         {
            reload_failed = true;
            fail("The emulator couldn't start this game again");
            break;
         }
         paused = false; /* play on, the top screen says what it runs as */
         if (audio_ok)
            ndspChnSetPaused(0, false);
         loop_prev = 0;
      }
      if (paused && sgb_game && colours == COL_SGB && (hidKeysDown() & KEY_X))
      {
         char p[300];
         border_opt = !border_opt;
         border_serial = ~0u; /* draw it again when it comes back */
         snprintf(p, sizeof(p), "%s/border.txt", game_dir);
         write_small_file(p, border_opt ? "on\n" : "off\n");
         dlog("SGB border: %s", border_opt ? "on" : "off");
      }
      if (paused && (held & KEY_START) && (held & KEY_SELECT))
      {
         quit_requested = true;
         dlog("quit (START + SELECT)");
      }

      if (!paused)
      {
         pad_mask = read_pad(held);
         tilt_update();
         {
            u64 t_run = svcGetSystemTick();
            retro_run();
            prof_run_ticks += svcGetSystemTick() - t_run;
         }
         border_update();
         prof_ds_frames += gambatte_prof_doublespeed;
      }
      t_core = svcGetSystemTick();
      if (!paused)
      {
         audio_push();
         if (++fps_frames % 600 == 0)
         {
            saves_write(false); /* about every 10 seconds, only if changed */
            frame_events |= EV_SAVE;
         }
         if (fps_frames % 300 == 150)
         {
            log_flush_async(); /* every 5 seconds, between the save checks */
            frame_events |= EV_LOG;
         }
      }
      {
         static int save_seen, log_seen;
         if (io_save_done != save_seen)
         {
            save_seen = io_save_done;
            dlog("save written in the background (%u bytes): %s, took %.1f ms",
                  (unsigned)io_save_len, io_save_ok ? "ok" : "FAILED", io_save_ms);
         }
         if (io_log_done != log_seen)
         {
            log_seen = io_log_done;
            if (io_log_ms > 2.0f)
               dlog("log written in the background, took %.1f ms", io_log_ms);
         }
      }
      slide_update();
      diag_frame(t_start, t_core, svcGetSystemTick());
      {
         u64 t_draw = svcGetSystemTick();
         float wait;
         draw_frame(paused);
         wait = (svcGetSystemTick() - t_draw) / TICKS_PER_MS;
         wait_sum += wait;
         if (wait > wait_max) wait_max = wait;
         last_frame.wait   = wait;
         last_frame.events = frame_events;
         frame_events      = 0;
      }
   }
   if (!quit_requested)
      dlog("closed from the HOME menu or power button");

   if (tilt_game)
      HIDUSER_DisableAccelerometer();
   io_stop(); /* finishes anything still being written */
   if (rec_buf && (rec_pos || rec_wrapped))
   {
      /* WAV at the emulator's own rate (Gambatte "cc": ~65536 Hz), 16-bit stereo */
      FILE *w = fopen(LOG_DIR "/sound-last20s.wav", "wb");
      if (w)
      {
         u32 n = (u32)(rec_wrapped ? rec_frames : rec_pos), rate = rec_rate, bytes = n * 4;
         u8 h[44];
         memcpy(h, "RIFF", 4);
         *(u32*)(h + 4) = 36 + bytes;
         memcpy(h + 8, "WAVEfmt ", 8);
         *(u32*)(h + 16) = 16;
         *(u16*)(h + 20) = 1;
         *(u16*)(h + 22) = 2;
         *(u32*)(h + 24) = rate;
         *(u32*)(h + 28) = rate * 4;
         *(u16*)(h + 32) = 4;
         *(u16*)(h + 34) = 16;
         memcpy(h + 36, "data", 4);
         *(u32*)(h + 40) = bytes;
         fwrite(h, 1, 44, w);
         if (rec_wrapped)
            fwrite(rec_buf + rec_pos * 2, 4, rec_frames - rec_pos, w);
         fwrite(rec_buf, 4, rec_pos, w);
         fclose(w);
         dlog("sound recording saved: %s (%u frames)", LOG_DIR "/sound-last20s.wav", (unsigned)n);
      }
   }
   free(rec_buf);
#ifdef CORE_PGO_RECORD
   pgo_write();
#endif
   log_flush();
   if (!reload_failed)
      saves_write(true);
   snd_thread_stop(); /* finishes the last frame's sound first */
   retro_unload_game();
   retro_deinit();
   if (audio_ok)
      ndspExit();
out:
   snd_thread_stop(); /* nothing if it was stopped already */
   dlog("end");
   log_close();
   free(rom);
   free(io_save_copy);
   free(grey_lut);
   C2D_TextBufDelete(text_buf);
   C2D_TextBufDelete(static_buf);
   C2D_TextBufDelete(mode_buf);
   if (pre_target)
      C3D_RenderTargetDelete(pre_target);
   if (pre_tex.data)
      C3D_TexDelete(&pre_tex);
   C2D_Fini();
   C3D_Fini();
   romfsExit();
   gfxExit();
   return 0;
}
