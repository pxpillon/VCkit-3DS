/* VCkit WonderSwan runner: a small libretro host for the 3DS that runs one
 * WonderSwan / WonderSwan Color game, with the Beetle Cygne core (Mednafen's
 * wswan, libretro/beetle-wswan-libretro) linked straight in.
 *
 * Made from the Game Boy runner's host (runner/source/main.c): the same
 * picture path, sound queue, background writer, debug log, swipe between
 * screens and picture filters. The Game Boy parts (Super Game Boy, tilt,
 * Gambatte's profiling hooks) are left out. What is new here:
 *  - 75 Hz: the WonderSwan draws 75.47 frames a second, the 3DS screen 59.83.
 *    We run the emulator at its true speed (1 or 2 frames per screen refresh)
 *    and show the last one; the hidden ones aren't drawn (see frames_due).
 *  - Turning the screen: vertical games (a flag in the ROM header) start
 *    turned; SELECT turns it while playing (the core's own button).
 *  - Buttons: the WonderSwan has two 4-way pads (X and Y) plus A, B, START.
 *  - Mono palettes: A while paused cycles the core's palettes for
 *    black-and-white games, at once (no restart).
 * How and why: docs/how-it-works.md, section 9. */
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
#ifndef CORE_OPT
#define CORE_OPT "O2"
#endif

static void dlog(const char *fmt, ...); /* the debug log, below */

u32 __stacksize__ = 256 * 1024;

/* ---------- Paths ---------- */
/* Saves where RetroArch keeps them for this core (folder = the core's name),
 * so saves from RetroArch carry over both ways */
#define SAVE_DIR   "sdmc:/retroarch/cores/savefiles/Beetle WonderSwan"
#define SYSTEM_DIR "sdmc:/retroarch/cores/system"
static char game_path[300], game_name[200], save_path[400];
static char title_dir[200];  /* sdmc:/3ds/vckit/<TitleID>/: screen.txt, last-game.txt */
static char game_dir[300];   /* settings of this game: the title's folder, or (test games
                                from sdmc:/vckit-test/) a folder per game inside it */

/* ---------- Screens ---------- */
#define TOP_W 400
#define BOT_W 320
#define SCR_H 240
static C3D_RenderTarget *top_target, *bot_target;
static C2D_TextBuf text_buf;

/* The game's picture: copied (and turned, for vertical games) into a linear
 * buffer, then moved by the GPU into a tiled 256x256 texture */
static C3D_Tex game_tex;
static u16 *game_linear;
static Tex3DS_SubTexture game_sub;
static unsigned game_w = 224, game_h = 144;   /* as shown (turned for vertical games) */
static unsigned src_w = 224, src_h = 144;     /* 0.2.11: as the core made it, in the texture */
static bool game_rot;                         /* 0.2.11: shown turned 90 degrees (by the GPU) */
#define TEX_FLAGS (GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(1) | GX_TRANSFER_RAW_COPY(0) | \
      GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGB565) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB565) | \
      GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO))

/* Which screen holds the game, and the slide between them */
static int   game_on_bottom;
static float slide, slide_from, slide_to;
static u64   slide_start;
#define SLIDE_MS 300.0f

/* ---------- Timing: 75 Hz on a 60 Hz screen ---------- */
/* The WonderSwan's frame rate is 3072000 / (159 * 256) = 75.4717 Hz (the core's
 * MEDNAFEN_CORE_TIMING_FPS; 159 lines of 256 clocks at 3.072 MHz). The 3DS
 * screen refreshes at ~59.83 Hz. RetroArch's way (the core's "60Hz mode", on by
 * default there) runs 5 frames every 4 refreshes: the game then runs at 60.38
 * frames a second, 0.9% slow on our screen, and the sound is that much lower.
 * Here instead we count: each refresh adds 75.4717 / 59.8261 = 1.26 frames
 * owed, and we run every whole frame owed (usually 1, every 4th refresh 2).
 * Game speed and sound pitch are then exact. The motion looks the same as the
 * 60Hz mode (one frame in five is never seen).
 * The frame that isn't shown isn't drawn either: the core skips drawing when
 * its frameskip is on and the host says the sound is about to run out
 * (RETRO_ENVIRONMENT_SET_AUDIO_BUFFER_STATUS_CALLBACK). We say exactly that
 * before each hidden frame, and not otherwise. */
/* 0.2.4: the top screen's refresh rate is a variable now: 59.8261 normally,
 * ~75.4 in the 75 Hz mode (hz75_on). Frame pacing, the stutter check and the
 * benchmark's budget all follow it. */
#define SCREEN_HZ_60 59.8261f
static float screen_hz = SCREEN_HZ_60;
#define SCREEN_HZ screen_hz
static float core_fps = 75.4717f;
static double frames_due;
static retro_audio_buffer_status_callback_t buf_status_cb;
static int emu_frames_sec, hidden_frames_sec;
/* The core's sound mixing time (core-patches/timing.patch) */
extern unsigned long long (*vckit_prof_clock)(void);
extern unsigned long long vckit_prof_sound_ticks;

#define TICKS_PER_MS (SYSCLOCK_ARM11 / 1000.0f)
/* ---------- Measuring (0.1.3) ---------- */
/* Counts from the core (zz-measure.patch), cleared every second */
extern unsigned vckit_cnt_insn, vckit_cnt_halt_cycles, vckit_cnt_exec_cycles, vckit_cnt_tile_decode;
extern unsigned vckit_cnt_lines_bg, vckit_cnt_lines_fg, vckit_cnt_lines_spr, vckit_cnt_spr_visits;
extern int vckit_lay_on;
extern unsigned long long vckit_lay_ticks[4];
static int lay_frames, drawn_count;
/* 0.1.4: the CPU side, timed in one hidden frame of 8 (no drawing there) */
extern int vckit_cpu_on;
extern unsigned long long vckit_cpu_ticks[2];
extern unsigned vckit_cnt_snd_updates, vckit_cnt_snd_steps;
extern unsigned vckit_cnt_mem_writes, vckit_cnt_mem_reads_slow, vckit_cnt_port_writes, vckit_cnt_port_reads;
static int cpu_frames, hidden_count;
static u64 cpu_frame_ticks;

/* The ARM11's own hardware counters (CP15 performance monitor), read through
 * the kernel (svcControlPerformanceCounter; the CIA's exheader allows SVC
 * 0x3E). Two event counters plus the cycle counter. Each second measures
 * one pair of events, then the next pair, so all 8 show every 4 seconds.
 * Read before and after every WonderSwan frame and added to the drawn or
 * hidden total: hidden frames are emulation only, so drawn minus hidden is
 * what drawing the picture costs. */
static bool perf_ok;
static int  perf_pair;
static const struct { PerfCounterEvent e[2]; const char *n[2]; } perf_pairs[4] = {
   { { PERFCOUNTEREVT_CORE_DATA_CACHE_READ_MISS, PERFCOUNTEREVT_CORE_DATA_CACHE_WRITE_MISS },
     { "data cache read misses", "data cache write misses" } },
   { { PERFCOUNTEREVT_CORE_INST_CACHE_MISS, PERFCOUNTEREVT_CORE_INST_EXECUTED },
     { "instruction cache misses", "ARM instructions" } },
   { { PERFCOUNTEREVT_CORE_STALL_BY_LACK_OF_INST, PERFCOUNTEREVT_CORE_STALL_BY_DATA_HAZARD },
     { "cycles waiting for instructions", "cycles waiting for data" } },
   { { PERFCOUNTEREVT_CORE_BRANCH_MISS_PREDICTED, PERFCOUNTEREVT_CORE_MAIN_TLB_MISS },
     { "mispredicted branches", "main TLB misses" } },
};
static u64 perf_sum[2][3]; /* [drawn / hidden][event 0, event 1, cycles] */
static int perf_frames[2];

static u64 perf_get(u32 reg)
{
   u64 v = 0;
   if (R_FAILED(svcControlPerformanceCounter(&v, PERFCOUNTEROP_GET_VALUE, reg, 0)))
      return 0;
   return v;
}

static void perf_set_pair(int pair)
{
   u64 o;
   svcControlPerformanceCounter(&o, PERFCOUNTEROP_SET_EVENT, PERFCOUNTERREG_CORE_COUNT_REG_0, perf_pairs[pair].e[0]);
   svcControlPerformanceCounter(&o, PERFCOUNTEROP_SET_EVENT, PERFCOUNTERREG_CORE_COUNT_REG_1, perf_pairs[pair].e[1]);
   perf_pair = pair;
   memset(perf_sum, 0, sizeof(perf_sum));
   perf_frames[0] = perf_frames[1] = 0;
}

static void perf_init(void)
{
   u64 o;
   Result r = svcControlPerformanceCounter(&o, PERFCOUNTEROP_ENABLE, 0, 0);
   if (R_FAILED(r))
   {
      dlog("hardware counters: not available (0x%08lX)", (unsigned long)r);
      return;
   }
   svcControlPerformanceCounter(&o, PERFCOUNTEROP_SET_VIRTUAL_COUNTER_ENABLED, 1, 0);
   svcControlPerformanceCounter(&o, PERFCOUNTEROP_SET_EVENT, PERFCOUNTERREG_CORE_CYCLE_COUNTER,
         PERFCOUNTEREVT_CORE_CYCLE_COUNT);
   perf_ok = true;
   perf_set_pair(0);
   {
      /* How fast the cycle counter runs, to turn its counts into time */
      u64 c0 = perf_get(PERFCOUNTERREG_CORE_CYCLE_COUNTER), t0 = svcGetSystemTick();
      svcSleepThread(20000000);
      /* the counters only count while this app's threads run, so the 20 ms sleep reads low */
      dlog("hardware counters: on; cycle counter %.1f million a second while asleep (system tick %.1f million)",
            (perf_get(PERFCOUNTERREG_CORE_CYCLE_COUNTER) - c0) / ((svcGetSystemTick() - t0) / (double)SYSCLOCK_ARM11) / 1e6,
            SYSCLOCK_ARM11 / 1e6);
   }
}

static void perf_read(u64 v[3])
{
   v[0] = perf_get(PERFCOUNTERREG_CORE_COUNT_REG_0);
   v[1] = perf_get(PERFCOUNTERREG_CORE_COUNT_REG_1);
   v[2] = perf_get(PERFCOUNTERREG_CORE_CYCLE_COUNTER);
}

static void measure_second(int frames)
{
   int shown = drawn_count;
   if (perf_ok && (perf_frames[0] || perf_frames[1]))
   {
      char a[2][120];
      int k;
      for (k = 0; k < 2; k++)
      {
         double d = perf_frames[0] ? (double)perf_sum[0][k] / perf_frames[0] : 0;
         double h = perf_frames[1] ? (double)perf_sum[1][k] / perf_frames[1] : 0;
         snprintf(a[k], sizeof(a[k]), "%s %.0f / %.0f", perf_pairs[perf_pair].n[k], d, h);
      }
      dlog("hardware, per drawn / hidden WonderSwan frame: cycles %.0f / %.0f; %s; %s",
            perf_frames[0] ? (double)perf_sum[0][2] / perf_frames[0] : 0,
            perf_frames[1] ? (double)perf_sum[1][2] / perf_frames[1] : 0, a[0], a[1]);
      perf_set_pair((perf_pair + 1) & 3);
   }
   if (frames)
   {
      dlog("emulated, per WonderSwan frame: %u V30 instructions run in C (0.2.13: only those the assembly core hands over), %u of %u CPU cycles halted (waiting), %.1f tile rows decoded; per drawn frame: lines with background %.0f, foreground %.0f, sprites %.0f, sprite rows drawn %.0f",
            vckit_cnt_insn / frames, vckit_cnt_halt_cycles / frames, vckit_cnt_exec_cycles / frames,
            (double)vckit_cnt_tile_decode / frames,
            shown ? (double)vckit_cnt_lines_bg / shown : 0, shown ? (double)vckit_cnt_lines_fg / shown : 0,
            shown ? (double)vckit_cnt_lines_spr / shown : 0, shown ? (double)vckit_cnt_spr_visits / shown : 0);
      dlog("emulated, per WonderSwan frame: memory writes through C %u, slow memory reads %u, port writes %u, port reads %u, sound updates %u, sound steps %u",
            vckit_cnt_mem_writes / frames, vckit_cnt_mem_reads_slow / frames, vckit_cnt_port_writes / frames,
            vckit_cnt_port_reads / frames, vckit_cnt_snd_updates / frames, vckit_cnt_snd_steps / frames);
   }
   if (cpu_frames)
   {
      double all = cpu_frame_ticks / TICKS_PER_MS / cpu_frames;
      double cpu = vckit_cpu_ticks[0] / TICKS_PER_MS / cpu_frames;
      double snd = vckit_cpu_ticks[1] / TICKS_PER_MS / cpu_frames;
      dlog("CPU side, per hidden frame (%d sampled): %.2f ms; inside the V30 CPU %.2f ms, sound updates %.2f ms (mostly inside the CPU part), the rest %.2f ms",
            cpu_frames, all, cpu, snd, all - cpu);
   }
   vckit_cnt_mem_writes = vckit_cnt_mem_reads_slow = vckit_cnt_port_writes = vckit_cnt_port_reads = 0;
   vckit_cnt_snd_updates = vckit_cnt_snd_steps = 0;
   vckit_cpu_ticks[0] = vckit_cpu_ticks[1] = 0;
   cpu_frames = 0;
   cpu_frame_ticks = 0;
   hidden_count = 0;
   if (lay_frames)
      dlog("drawing, per drawn frame (%d sampled): background %.2f ms, foreground %.2f, sprites %.2f, colour pass %.2f",
            lay_frames, vckit_lay_ticks[0] / TICKS_PER_MS / lay_frames, vckit_lay_ticks[1] / TICKS_PER_MS / lay_frames,
            vckit_lay_ticks[2] / TICKS_PER_MS / lay_frames, vckit_lay_ticks[3] / TICKS_PER_MS / lay_frames);
   vckit_cnt_insn = vckit_cnt_halt_cycles = vckit_cnt_exec_cycles = vckit_cnt_tile_decode = 0;
   vckit_cnt_lines_bg = vckit_cnt_lines_fg = vckit_cnt_lines_spr = vckit_cnt_spr_visits = 0;
   memset(vckit_lay_ticks, 0, sizeof(vckit_lay_ticks));
   lay_frames = 0;
   drawn_count = 0;
}
static unsigned long long prof_clock(void) { return svcGetSystemTick(); }

#ifdef CORE_PGO_RECORD
/* 0.1.6 record build (build.sh CORE_PGO=record), the same way as the GB runner
 * (runner/source/main.c pgo_write): the core is compiled with -fprofile-generate
 * -fprofile-info-section=gcov_info, so it counts how often every branch and loop
 * runs. The 3DS has no normal profile files, so GCC's way for devices like this
 * is used (GCC manual, "Profiling and Test Coverage in Freestanding
 * Environments"): the linker gathers one pointer per source file in section
 * gcov_info, __gcov_info_to_gcda() turns each into a .gcda stream, and they all
 * go into one file, sdmc:/3ds/vckit/ws-pgo-profile.bin. The counts keep adding
 * up over the whole run, so the file is rewritten each time a game stops and
 * always holds everything played so far. On PC, gcov-tool merge-stream unpacks
 * it into the .gcda files the CORE_PGO=use build reads. */
#include <gcov.h>
#define PGO_PATH "sdmc:/3ds/vckit/ws-pgo-profile.bin"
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
   FILE *f = fopen(PGO_PATH, "wb");
   if (!f)
   {
      dlog("pgo: could not create %s", PGO_PATH);
      return;
   }
   __asm__("" : "+r"(info)); /* the compiler must not assume start == end */
   for (; info != end; info++, files++)
      __gcov_info_to_gcda(*info, pgo_name_fn, pgo_dump_fn, pgo_alloc_fn, f);
   bytes = ftell(f);
   fclose(f);
   dlog("pgo: profile of %d source files saved: %s (%ld bytes)", files, PGO_PATH, bytes);
}
#endif

/* How the core was built, for the log and bench-results.txt. 0.1.12: the
 * drawing code (gfx.c, tcache.c) can be built with its own level (GFX_OPT) */
#ifdef GFX_OPT
#define GFX_NOTE " (drawing code -" GFX_OPT ")"
#else
#define GFX_NOTE ""
#endif
static const char *build_kind(void)
{
#if defined(CORE_PGO_RECORD)
   return "-" CORE_OPT GFX_NOTE ", PGO record build (counting: slower than normal)";
#elif defined(CORE_PGO_USE)
   return "-" CORE_OPT GFX_NOTE ", PGO use (built from a recorded profile)";
#elif defined(CORE_LTO)
   return "-" CORE_OPT " + link-time optimisation";
#else
   return "-" CORE_OPT;
#endif
}

/* ---------- Sound ---------- */
/* Each screen refresh's sound (1 or 2 emulator frames) goes into one DSP
 * buffer, played at the core's own rate (the game runs at true speed). A small
 * correction keeps the queue near its target. */
#define AUDIO_BUFS     12
#define AUDIO_MAX      4096   /* stereo frames per buffer */
#define AUDIO_TARGET   4      /* buffers queued, ~67 ms */
static ndspWaveBuf wave[AUDIO_BUFS];
static s16 *wave_data[AUDIO_BUFS];
static s16  staging[AUDIO_MAX * 2];
static size_t staged;
static bool  audio_ok;
static float audio_base_rate;
static int audio_dry_count, audio_queue_now;

/* Sound recorder (test builds): the last 20 s of the emulator's own sound,
 * saved next to the game's log on quit (0.1.2: one per game), and clicks counted */
#define REC_SECONDS 20
static s16   *rec_buf;
static size_t rec_frames, rec_pos;
static bool   rec_wrapped;
static int    audio_jumps, audio_queue_min = 99, audio_clipped;
static s16    last_l, last_r;
static u32    rec_rate = 44100;
static u64 upload_ticks, upload_ticks_sec;

/* ---------- Input and state ---------- */
static u32 pad_mask;
static bool quit_requested;
static int  fps_frames;
static bool show_fps = true;   /* test builds: always on */

/* ---------- The ROM header ---------- */
/* The last 10 bytes of a WonderSwan ROM (Mednafen wswan Load(), WSdev wiki
 * "ROM header"): [0] publisher, [1] colour (bit 0: made for WonderSwan
 * Color), [2] game id, [3] revision, [4] ROM size, [5] save type, [6] flags
 * (bit 0: vertical; Mednafen upstream turns the screen from it, Beetle has
 * that line switched off), [7] mapper, [8..9] checksum. */
static bool hdr_color, hdr_vertical;
static u8   hdr_save;

/* ---------- Turning the screen ---------- */
/* The core tells us with RETRO_ENVIRONMENT_SET_ROTATION (we say yes, so it
 * always gives us the 224x144 picture): 1 = turned 90 degrees
 * counter-clockwise. 0.2.11: the GPU turns it when drawing (draw_game);
 * before, we turned it while copying, with the core's ROTATE_PIXEL_BUF
 * formula, which cost ~6 ms a drawn frame in cache misses. */
static unsigned rotation;          /* 0 or 1 */
static const char *opt_rotate;     /* "portrait"/"landscape" at the start, then "manual" */
static bool rotate_settled;

/* ---------- Mono palettes ---------- */
/* The core's own list (libretro_core_options.h, wswan_mono_palette), in its
 * order. Only black-and-white games use it (Mednafen applies it to the mono
 * display mode); colour games have their own colours. */
static const char *pal_keys[] = {
   "default", "wonderswan", "wondeswan_color", "swancrystal", "gb_dmg", "gb_pocket", "gb_light",
   "blossom_pink", "bubbles_blue", "buttercup_green", "digivice", "game_com", "gameking",
   "game_master", "golden_wild", "greenscale", "hokage_orange", "labo_fawn",
   "legendary_super_saiyan", "microvision", "million_live_gold", "odyssey_gold",
   "shiny_sky_blue", "slime_blue", "ti_83", "travel_wood", "virtual_boy" };
static const char *pal_names[] = {
   "Greyscale", "WS - WonderSwan", "WS - WonderSwan Color", "WS - SwanCrystal", "Game Boy DMG",
   "Game Boy Pocket", "Game Boy Light", "Blossom Pink", "Bubbles Blue", "Buttercup Green",
   "Digivice", "Game.com", "GameKing", "Game Master", "Golden Wild", "Greenscale",
   "Hokage Orange", "Labo Fawn", "Legendary Super Saiyan", "Microvision", "Million Live Gold",
   "Odyssey Gold", "Shiny Sky Blue", "Slime Blue", "TI-83", "Travel Wood", "Virtual Boy" };
#define PAL_COUNT ((int)(sizeof(pal_keys) / sizeof(pal_keys[0])))
static int palette;
static C2D_TextBuf mode_buf;
static C2D_Text txt_running, txt_header, txt_pal;
static u64 mode_shown_at;

/* ---------- Core options ---------- */
/* What the core is told when it asks for a setting. Every option is answered
 * on purpose: unanswered ones fall back to the core's built-in values, which
 * aren't always the defaults RetroArch shows (60Hz mode, for one). */
static bool options_changed;

static const char *core_option(const char *key)
{
   if (!strcmp(key, "wswan_rotate_display"))      return opt_rotate;
   if (!strcmp(key, "wswan_rotate_keymap"))       return "auto"; /* buttons follow the turn */
   if (!strcmp(key, "wswan_mono_palette"))        return pal_keys[palette];
   if (!strcmp(key, "wswan_gfx_colors"))          return "16bit"; /* RGB565, what the GPU takes */
   if (!strcmp(key, "wswan_frameskip"))           return "auto";  /* driven by us: hidden frames */
   if (!strcmp(key, "wswan_frameskip_threshold")) return "33";
   if (!strcmp(key, "wswan_60hz_mode"))           return "disabled"; /* we pace 75 Hz ourselves */
   if (!strcmp(key, "wswan_sound_sample_rate"))   return "44100";
   if (!strcmp(key, "wswan_sound_low_pass"))      return "disabled";
   if (!strcmp(key, "wswan_language"))            return "english";
   if (!strcmp(key, "wswan_name_source"))         return "frontend"; /* the 3DS profile name */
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
   /* A temporary name first, then renamed: a power cut never leaves a
    * half-written save */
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
/* 0.1.2: one log per game, sdmc:/3ds/vckit/ws-logs/<game>.txt (the previous
 * run of that game: <game>-old.txt), and its sound recording <game>.wav, so
 * testing several games never overwrites one with another (Roxy). Lines
 * collect in memory and go to the SD card every 5 seconds, from the
 * background writer; lines from before a game is picked wait in memory and
 * go into that game's log. */
#define LOG_DIR  "sdmc:/3ds/vckit/ws-logs"
static char log_path[400], wav_path[400];
static FILE  *log_f;
static char   log_buf[32768];
static size_t log_len;
static int    log_dropped;
static u64    log_t0;

static void dlog(const char *fmt, ...)
{
   va_list ap;
   int n;
   size_t room = sizeof(log_buf) - log_len;
   char stamp[16];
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

static void log_flush(void)
{
   if (!log_f || !log_len)
      return;
   fwrite(log_buf, 1, log_len, log_f);
   if (log_dropped)
   {
      char tmp[64];
      int n = snprintf(tmp, sizeof(tmp), "        (%d lines lost: too many at once)\n", log_dropped);
      fwrite(tmp, 1, n, log_f);
      log_dropped = 0;
   }
   fflush(log_f);
   log_len = 0;
}

/* ---------- Background writer ---------- */
/* Saves, the log and small settings files are written by a second thread, so
 * the slow SD card never stalls the game (Game Boy runner 0.1.4). */
static Thread     io_thread;
static LightEvent io_wake;
static volatile bool io_quit;
static volatile bool io_save_busy, io_log_busy;
static u8   *io_save_copy;
static size_t io_save_len;
static char  io_log_copy[sizeof(log_buf)];
static size_t io_log_len;
static volatile float io_save_ms, io_log_ms;
static volatile int   io_save_done, io_save_ok, io_log_done;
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
   io_thread = threadCreate(io_main, NULL, 16 * 1024, prio + 1 < 0x3F ? prio + 1 : 0x3F, 0, false);
}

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

static void write_small_file(const char *path, const char *text)
{
   FILE *f;
   if (io_thread)
   {
      int tries = 0;
      while (io_small_busy && tries++ < 50)
         svcSleepThread(1000000);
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

static void log_flush_async(void)
{
   if (!io_thread)
   {
      log_flush();
      return;
   }
   if (!log_f || !log_len || io_log_busy)
      return;
   memcpy(io_log_copy, log_buf, log_len);
   io_log_len = log_len;
   log_len = 0;
   io_log_busy = true;
   LightEvent_Signal(&io_wake);
}

static void log_open(void)
{
   char old[420];
   mkdirs(LOG_DIR);
   snprintf(log_path, sizeof(log_path), "%s/%s.txt", LOG_DIR, game_name);
   snprintf(wav_path, sizeof(wav_path), "%s/%s.wav", LOG_DIR, game_name);
   snprintf(old, sizeof(old), "%s/%s-old.txt", LOG_DIR, game_name);
   remove(old);
   rename(log_path, old);
   log_f = fopen(log_path, "w");
   log_flush(); /* the lines from before the game was picked */
}

static void log_close(void)
{
   log_flush();
   if (log_f)
      fclose(log_f);
   log_f = NULL;
}

/* ---------- Finding the games ---------- */
/* The ROM packed in romfs:/vckit/ (a game CIA: that one only), or (test
 * builds) every WonderSwan game in sdmc:/vckit-test/, sorted by name (Game Boy
 * files there are left for the GB runner). 0.1.2: with more than one, a list
 * to pick from at the start and from the pause screen (X). */
#define MAX_GAMES 64
static char games[MAX_GAMES][200];
static int  game_count, game_pick;
static bool games_from_romfs;

static int name_cmp(const void *a, const void *b) { return strcasecmp((const char*)a, (const char*)b); }

static void find_games(void)
{
   const char *folders[2] = { "romfs:/vckit", "sdmc:/vckit-test" };
   int i;
   for (i = 0; i < 2 && !game_count; i++)
   {
      DIR *dir = opendir(folders[i]);
      struct dirent *ent;
      if (!dir)
         continue;
      while ((ent = readdir(dir)) && game_count < MAX_GAMES)
      {
         const char *dot = strrchr(ent->d_name, '.');
         if (ent->d_name[0] == '.' || !dot)
            continue;
         if (strcasecmp(dot, ".ws") && strcasecmp(dot, ".wsc") && strcasecmp(dot, ".pc2"))
            continue;
         snprintf(games[game_count++], sizeof(games[0]), "%s", ent->d_name);
      }
      closedir(dir);
      games_from_romfs = i == 0 && game_count;
   }
   qsort(games, game_count, sizeof(games[0]), name_cmp);
}

static void game_select(int i)
{
   const char *dot = strrchr(games[i], '.');
   game_pick = i;
   snprintf(game_path, sizeof(game_path), "%s/%s", games_from_romfs ? "romfs:/vckit" : "sdmc:/vckit-test", games[i]);
   snprintf(game_name, sizeof(game_name), "%.*s", (int)(dot - games[i]), games[i]);
   if (games_from_romfs)
      snprintf(game_dir, sizeof(game_dir), "%s", title_dir);
   else
      snprintf(game_dir, sizeof(game_dir), "%s/%s", title_dir, game_name);
   mkdirs(game_dir);
}

/* ---------- libretro callbacks ---------- */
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

static void audio_rate_set(float rate);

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
      case RETRO_ENVIRONMENT_SET_ROTATION:
         {
            unsigned r = *(const unsigned*)data;
            if (r > 1)
               return false; /* the core only asks for 0 or 1 */
            if (r != rotation)
               dlog("screen turned: %s", r ? "vertical (90 degrees)" : "horizontal");
            rotation = r;
            return true;
         }
      case RETRO_ENVIRONMENT_GET_USERNAME:
         /* The console's owner name (some games greet the player with it):
          * the 3DS profile name, config block 0x000A0000 (3dbrew "Config
          * Savegame": UTF-16, up to 10 characters). The core keeps only
          * A-Z, a-z, 0-9 and spaces. */
         {
            static char name[11];
            u16 w[0x1C / 2];
            int i, n = 0;
            if (!name[0] && R_SUCCEEDED(cfguInit()))
            {
               memset(w, 0, sizeof(w));
               if (R_SUCCEEDED(CFGU_GetConfigInfoBlk2(sizeof(w), 0x000A0000, w)))
                  for (i = 0; i < 10 && w[i]; i++)
                     if (w[i] < 0x80)
                        name[n++] = (char)w[i];
               name[n] = 0;
               cfguExit();
               dlog("owner name for the game: \"%s\" (from the 3DS profile)", name);
            }
            if (!name[0])
               return false;
            *(const char**)data = name;
            return true;
         }
      case RETRO_ENVIRONMENT_SET_GEOMETRY:
         return true; /* the size comes with each frame */
      case RETRO_ENVIRONMENT_SET_AUDIO_BUFFER_STATUS_CALLBACK:
         {
            const struct retro_audio_buffer_status_callback *cb =
                  (const struct retro_audio_buffer_status_callback*)data;
            buf_status_cb = cb ? cb->callback : NULL;
            return true;
         }
      case RETRO_ENVIRONMENT_SET_MINIMUM_AUDIO_LATENCY:
         return true; /* our queue is fixed (~67 ms) */
      case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
         {
            const struct retro_system_av_info *av = (const struct retro_system_av_info*)data;
            core_fps = (float)av->timing.fps;
            if (av->timing.sample_rate > 0)
               audio_rate_set((float)av->timing.sample_rate);
         }
         return true;
      case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
         return false; /* the core falls back to the old way of listing options */
      case RETRO_ENVIRONMENT_SET_VARIABLES:
      case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
      case RETRO_ENVIRONMENT_SET_PERFORMANCE_LEVEL:
      case RETRO_ENVIRONMENT_SET_MEMORY_MAPS:
      case RETRO_ENVIRONMENT_SET_SERIALIZATION_QUIRKS:
      case RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS:
         return true;
      default:
         return false;
   }
}

/* The core's frame (224x144, RGB565), copied into the texture as it comes */
static u64 bench_vid_ticks; /* 0.1.9: time in video_refresh, for the benchmark */
static void video_refresh_body(const void *data, unsigned w, unsigned h, size_t pitch);
static void video_refresh(const void *data, unsigned w, unsigned h, size_t pitch)
{
   u64 t0;
   if (!data)
      return; /* a hidden frame: nothing drawn */
   t0 = svcGetSystemTick();
   video_refresh_body(data, w, h, pitch);
   bench_vid_ticks += svcGetSystemTick() - t0;
}
static void video_refresh_body(const void *data, unsigned w, unsigned h, size_t pitch)
{
   unsigned y;
   /* 0.2.11: vertical games are no longer turned here pixel by pixel. That
    * wrote each pixel 512 bytes from the last, so nearly every one missed the
    * data cache (Judgement Silversword's benchmark: picture hand-off 7.2 ms
    * per drawn frame instead of 0.87). The rows are copied as they come and
    * the GPU turns the picture when it draws it (draw_game). */
   if (w > 256) w = 256;
   if (h > 256) h = 256;
   for (y = 0; y < h; y++)
      memcpy(game_linear + y * 256, (const u8*)data + y * pitch, w * 2);
   src_w    = w;
   src_h    = h;
   game_rot = rotation != 0;
   game_w   = game_rot ? h : w;
   game_h   = game_rot ? w : h;
   {
      u64 t0 = svcGetSystemTick();
      /* 0.2.8: only the rows this frame wrote (144, or 224 turned), not all 256 */
      GSPGPU_FlushDataCache(game_linear, h * 256 * 2);
      C3D_SyncDisplayTransfer((u32*)game_linear, GX_BUFFER_DIM(256, 256),
            (u32*)game_tex.data, GX_BUFFER_DIM(256, 256), TEX_FLAGS);
      upload_ticks += svcGetSystemTick() - t0;
      upload_ticks_sec += svcGetSystemTick() - t0;
   }
   game_sub.width  = src_w;
   game_sub.height = src_h;
   game_sub.left   = 0.0f;
   game_sub.top    = 1.0f;
   game_sub.right  = src_w / 256.0f;
   game_sub.bottom = 1.0f - src_h / 256.0f;
}

static bool bench_on; /* benchmark running: sound thrown away */
static size_t audio_batch(const int16_t *data, size_t frames)
{
   size_t room;
   if (bench_on)
      return frames;
   room = AUDIO_MAX - staged;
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
static void audio_rate_set(float rate)
{
   rec_rate        = (u32)(rate + 0.5f);
   audio_base_rate = rate; /* true speed: no stretch */
   if (audio_ok)
      ndspChnSetRate(0, audio_base_rate);
}

static void audio_init(void)
{
   int i;
   struct retro_system_av_info av;
   float mix[12] = { 1.0f, 1.0f };
   retro_get_system_av_info(&av);
   core_fps = (float)av.timing.fps;
   audio_rate_set((float)av.timing.sample_rate);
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

/* Once a screen refresh, after the core ran: hand its sound to the DSP */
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
   /* Ran dry: one buffer of the last sample held, so the queue refills
    * instead of crackling */
   if (queued == 0 && free_buf)
   {
      size_t k;
      audio_dry_count++;
      for (k = 0; k < staged; k++)
      {
         free_buf->data_pcm16[k * 2]     = last_l;
         free_buf->data_pcm16[k * 2 + 1] = last_r;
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
      memcpy(free_buf->data_pcm16, staging, staged * 4);
      free_buf->nsamples = staged;
      DSP_FlushDataCache(free_buf->data_pcm16, staged * 4);
      ndspChnWaveBufAdd(0, free_buf);
      queued++;
   }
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

/* ---------- Saves (RetroArch's format: <rom>.srm) ---------- */
/* The core's save memory is the cartridge's EEPROM or SRAM, whichever it has
 * (retro_get_memory_data). The console's own EEPROM (owner name) isn't kept. */
static u32 save_hash;
static size_t io_save_len_max;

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
   if (ram && n)
   {
      size_t got = read_file(save_path, ram, n);
      save_hash = hash_bytes(ram, n);
      dlog("save: %s (%u bytes, %s)", save_path, (unsigned)n, got ? "loaded" : "none yet");
   }
   else
      dlog("save: this game has no save memory");
}

static void saves_write(bool force)
{
   u8 *ram   = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
   size_t n  = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
   u32 h;
   if (!ram || !n)
      return;
   h = hash_bytes(ram, n);
   if (!force && h == save_hash)
      return;
   if (!force && io_thread && io_save_copy && n <= io_save_len_max)
   {
      if (io_save_busy)
         return;
      memcpy(io_save_copy, ram, n);
      io_save_len  = n;
      save_hash    = h;
      io_save_busy = true;
      LightEvent_Signal(&io_wake);
      return;
   }
   {
      u64 t0 = svcGetSystemTick();
      bool ok;
      mkdirs(SAVE_DIR);
      ok = write_file(save_path, ram, n);
      if (ok)
         save_hash = h;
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
   snprintf(p, sizeof(p), "%s/screen.txt", title_dir);
   write_small_file(p, to_bottom ? "bottom\n" : "top\n");
}

static void slide_update(void)
{
   float t = (osGetTime() - slide_start) / SLIDE_MS;
   if (t >= 1.0f)
      slide = slide_to;
   else
   {
      t     = t * t * (3.0f - 2.0f * t);
      slide = slide_from + (slide_to - slide_from) * t;
   }
}

/* ---------- Measuring (test builds) ---------- */
/* Top screen, once a second:
 *   FPS   = screen refreshes we drew; emu = WonderSwan frames run (75 = full speed)
 *   core  = the emulator's work per refresh (1 or 2 frames), avg / worst ms
 *   frame = per WonderSwan frame: under 13.2 ms keeps full speed
 *           (16.7 ms a refresh / 1.26 frames)
 *   late / missed / dry / queue as in the GB runner */
static struct { float core_sum, core_max, up_sum, up_max, draw_sum, draw_max; int frames, missed; } diag;
static char diag_line[200];
static u64 diag_t0, loop_prev;
static u64 emu_ticks_sec;      /* time in retro_run this second */
static u64 emu_ticks_shown, emu_ticks_hidden; /* split: drawn vs hidden frames */
enum { EV_LOG = 1, EV_SAVE = 2, EV_TOUCH = 4, EV_SLIDE = 8, EV_LATE = 16 };
static struct { float core, gpu, other, wait; int events; } last_frame;
static float wait_sum, wait_max;
static int stutters_logged_this_second;
static int frame_events;
static int late_count;
static int behind_count;       /* refreshes where we owed more than 2 frames */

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
   loop_prev = t_start;
   last_frame.core  = core;
   last_frame.gpu   = up;
   last_frame.other = draw;
   diag.frames++;
   if (osGetTime() - diag_t0 >= 1000)
   {
      int shown = emu_frames_sec - hidden_frames_sec;
      double per_frame = emu_frames_sec ? emu_ticks_sec / TICKS_PER_MS / emu_frames_sec : 0.0;
      snprintf(diag_line, sizeof(diag_line),
            "%d FPS (%d drawn)  emu %d/75  frame %.1f ms  core %.1f/%.1f\nlate %d  missed %d  sound dry %d  queue %d%s",
            diag.frames, shown, emu_frames_sec, per_frame, diag.core_sum / diag.frames, diag.core_max,
            late_count, diag.missed, audio_dry_count, audio_queue_now,
            audio_ok ? "" : "  NO SOUND: run DSP1 once");
      dlog("second: %d refreshes, %d WonderSwan frames (%d hidden), core %.1f/%.1f ms, gpu %.1f/%.1f, other %.1f/%.1f, wait %.1f/%.1f, late %d, missed %d, behind %d, sound dry %d, queue %d",
            diag.frames, emu_frames_sec, hidden_frames_sec, diag.core_sum / diag.frames, diag.core_max,
            diag.up_sum / diag.frames, diag.up_max, diag.draw_sum / diag.frames, diag.draw_max,
            wait_sum / diag.frames, wait_max, late_count, diag.missed, behind_count,
            audio_dry_count, audio_queue_now);
      {
         double drawn = shown ? emu_ticks_shown / TICKS_PER_MS / shown : 0.0;
         double hid   = hidden_frames_sec ? emu_ticks_hidden / TICKS_PER_MS / hidden_frames_sec : 0.0;
         double snd   = emu_frames_sec ? vckit_prof_sound_ticks / TICKS_PER_MS / emu_frames_sec : 0.0;
         dlog("per WonderSwan frame: %.2f ms on average; drawn frames %.2f ms, hidden (not drawn) %.2f ms; picture hand-off %.2f ms per refresh",
               per_frame, drawn, hid, upload_ticks_sec / TICKS_PER_MS / diag.frames);
         if (shown && hidden_frames_sec)
            dlog("split per WonderSwan frame: drawing the picture ~%.2f ms (drawn - hidden), sound mixing %.2f ms, CPU and the rest ~%.2f ms",
                  drawn - hid, snd, hid - snd);
      }
      vckit_prof_sound_ticks = 0;
      measure_second(emu_frames_sec);
      if (audio_jumps || audio_clipped || audio_queue_min < 2)
         dlog("sound: %d sudden jumps, %d clipped samples, queue low point %d",
               audio_jumps, audio_clipped, audio_queue_min);
      audio_jumps = audio_clipped = 0;
      audio_queue_min = 99;
      wait_sum = wait_max = 0;
      late_count = behind_count = 0;
      emu_frames_sec = hidden_frames_sec = 0;
      emu_ticks_sec = emu_ticks_shown = emu_ticks_hidden = upload_ticks_sec = 0;
      stutters_logged_this_second = 0;
      memset(&diag, 0, sizeof(diag));
      audio_dry_count = 0;
      diag_t0 = osGetTime();
   }
}

/* ---------- Drawing ---------- */
static C2D_TextBuf static_buf;
static C2D_Text txt_top_hint, txt_top_hint2, txt_bot_hint, txt_bot_hint2;
static C2D_Text txt_paused, txt_paused2, txt_paused3, txt_paused5;
static C2D_Text txt_logpath, txt_change, txt_bench_hint;
static C2D_Text txt_screen_hint; /* 0.2.2 */
static C2D_Text txt_hz75[2];     /* 0.2.4 */
static bool hz75_active;         /* 0.2.4: top screen at 75 Hz now */
static u32 refresh_last;
static C2D_Text txt_bench_saved; /* "Benchmark spot saved", 3 s on the top screen */
static u64 bench_saved_at;

static void text_once(C2D_Text *t, const char *s)
{
   C2D_TextParse(t, static_buf, s);
   C2D_TextOptimize(t);
}

/* ---------- Picture filter ---------- */
/* As in the GB runner (sharp bilinear: scale up by a whole number with sharp
 * pixels into a 512x512 VRAM texture, then fit with bilinear). The
 * WonderSwan's 224 pixels at 3x would be 672: past the 512 texture, so 2x
 * (mGBA's "pixelated" step); 2x of 224x144 is 448x288. */
enum { FILTER_SHARP2, FILTER_NEAREST, FILTER_BILINEAR, FILTER_INTEGER, FILTER_COUNT };
static const char *filter_names[FILTER_COUNT] = {
   "Sharp bilinear 2x", "Nearest (sharp pixels)",
   "Bilinear (smooth)", "Integer 1x (small, perfect pixels)" };
static const char *filter_keys[FILTER_COUNT] = { "sharp2", "nearest", "bilinear", "integer" };
static int filter_mode = FILTER_SHARP2;
static C3D_Tex pre_tex;
static C3D_RenderTarget *pre_target;
static C2D_Text txt_filter[FILTER_COUNT];
static u64 filter_shown_at;

static int filter_prescale(void)
{
   if (!pre_target || filter_mode != FILTER_SHARP2)
      return 0;
   return 2;
}

static void filter_apply(void)
{
   GPU_TEXTURE_FILTER_PARAM f = filter_mode == FILTER_BILINEAR ? GPU_LINEAR : GPU_NEAREST;
   C3D_TexSetFilter(&game_tex, f, f);
}

static void filter_init(void)
{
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
   char p[300], w[16];
   FILE *f;
   int m;
   snprintf(p, sizeof(p), "%s/filter.txt", game_dir);
   if ((f = fopen(p, "r")))
   {
      if (fscanf(f, "%15s", w) == 1)
         for (m = 0; m < FILTER_COUNT; m++)
            if (!strcmp(w, filter_keys[m]))
               filter_mode = m;
      fclose(f);
   }
}

static void filter_step(int dir)
{
   filter_mode = (filter_mode + dir + FILTER_COUNT) % FILTER_COUNT;
   filter_apply();
   filter_save();
   filter_shown_at = osGetTime();
}

static void prescale_draw(void)
{
   int k = filter_prescale();
   C2D_Image img = { &game_tex, &game_sub };
   if (!k)
      return;
   C2D_TargetClear(pre_target, C2D_Color32(0, 0, 0, 255));
   C2D_SceneBegin(pre_target);
   C2D_DrawImageAt(img, 0.0f, 0.0f, 0.5f, NULL, (float)k, (float)k);
}

/* As big as fits the screen, aspect ratio kept (the WonderSwan's pixels are
 * square). Horizontal on the top screen: 1.67x, 373x240; on the bottom
 * screen the width limits it: 1.43x, 320x206. Vertical: 1.07x, 154x240. */
static void game_size(int screen_w, float *w, float *h)
{
   float sx = (float)screen_w / game_w, sy = (float)SCR_H / game_h;
   float s = sx < sy ? sx : sy;
   if (filter_mode == FILTER_INTEGER)
      s = (float)(int)s < 1.0f ? 1.0f : (float)(int)s;
   *w = game_w * s;
   *h = game_h * s;
}

static void draw_game(int screen_w, float offset)
{
   C2D_Image img;
   Tex3DS_SubTexture pre_sub;
   float w, h, cx, cy, sc;
   int k = filter_prescale();
   game_size(screen_w, &w, &h);
   if (offset <= -SCR_H || offset >= SCR_H)
      return;
   sc = w / game_w;                 /* the same scale both ways (aspect ratio kept) */
   cx = screen_w / 2.0f;
   cy = SCR_H / 2.0f + offset;
   if (!k)
   {
      img.tex    = &game_tex;
      img.subtex = &game_sub;
   }
   else
   {
      /* sharp bilinear: the 2x picture in pre_tex, as the core made it */
      pre_sub.width  = src_w * k;
      pre_sub.height = src_h * k;
      pre_sub.left   = 0.0f;
      pre_sub.top    = 1.0f;
      pre_sub.right  = src_w * k / 512.0f;
      pre_sub.bottom = 1.0f - src_h * k / 512.0f;
      img.tex    = &pre_tex;
      img.subtex = &pre_sub;
      sc /= k;
   }
   /* 0.2.11: a vertical game is turned 90 degrees counter-clockwise, the same
    * turn as the old pixel copy (the picture's top row becomes its left
    * column). citro2d's angle turns clockwise on screen (y points down), so
    * it's -90 degrees. */
   if (game_rot)
      C2D_DrawImageAtRotated(img, cx, cy, 0.5f, -1.57079633f, NULL, sc, sc);
   else
      C2D_DrawImageAt(img, cx - w / 2.0f, cy - h / 2.0f, 0.5f, NULL, sc, sc);
}

static void draw_centered(const C2D_Text *t, float x, float y, float size, u32 color)
{
   C2D_DrawText(t, C2D_WithColor | C2D_AlignCenter, x, y, 0.6f, size, size, color);
}

/* Waiting for the screen's refresh: if one already went by while the
 * emulator ran, don't wait (GB runner 0.1.4, as RetroArch's 3DS driver) */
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
   static char shown_line[200];
   static C2D_Text txt_diag;
   u32 white = C2D_Color32(240, 240, 240, 255);
   u32 dim   = C2D_Color32(140, 145, 155, 255);
   bool sliding = slide > 0.0f && slide < 1.0f;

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

   C2D_TargetClear(top_target, C2D_Color32(0, 0, 0, 255));
   C2D_SceneBegin(top_target);
   if (paused && game_on_bottom && !sliding)
      draw_game(TOP_W, 0.0f);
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
      draw_centered(&txt_pal, TOP_W / 2.0f, SCR_H - 48, 0.5f, white);
   }
   if (filter_shown_at && osGetTime() - filter_shown_at < 2000)
   {
      C2D_DrawRectSolid(0, SCR_H - 26, 0.55f, TOP_W, 26, C2D_Color32(0, 0, 0, 190));
      draw_centered(&txt_filter[filter_mode], TOP_W / 2.0f, SCR_H - 22, 0.5f, white);
   }
   if (bench_saved_at && osGetTime() - bench_saved_at < 3000)
   {
      C2D_DrawRectSolid(0, SCR_H - 78, 0.55f, TOP_W, 26, C2D_Color32(0, 0, 0, 190));
      draw_centered(&txt_bench_saved, TOP_W / 2.0f, SCR_H - 74, 0.5f, white);
   }

   C2D_TargetClear(bot_target, C2D_Color32(0, 0, 0, 255));
   C2D_SceneBegin(bot_target);
   if (paused)
   {
      draw_centered(&txt_running, BOT_W / 2.0f, 6, 0.45f, white);
      draw_centered(&txt_header, BOT_W / 2.0f, 24, 0.4f, dim);
      draw_centered(&txt_pal, BOT_W / 2.0f, 46, 0.45f, white);
      draw_centered(&txt_paused, BOT_W / 2.0f, 80, 0.8f, white);
      draw_centered(&txt_paused2, BOT_W / 2.0f, 120, 0.5f, dim);
      draw_centered(&txt_paused3, BOT_W / 2.0f, 145, 0.5f, dim);
      draw_centered(&txt_paused5, BOT_W / 2.0f, 170, 0.45f, dim);
      draw_centered(&txt_logpath, BOT_W / 2.0f, 212, 0.35f, dim);
      if (game_count > 1)
         draw_centered(&txt_change, BOT_W / 2.0f, 190, 0.45f, dim);
      draw_centered(&txt_bench_hint, BOT_W / 2.0f, 104, 0.45f, dim);
      draw_centered(&txt_screen_hint, BOT_W / 2.0f, 226, 0.35f, dim);
      draw_centered(&txt_hz75[hz75_active], BOT_W / 2.0f, 62, 0.4f, dim);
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

/* ---------- Input ---------- */
/* What the core reads (its update_input, "auto" key map):
 *  horizontal: X pad = D-pad (or Circle Pad); Y pad = L (left), R (right),
 *              R2 (up), L2 (down); A, B, START
 *  vertical:   Y pad = D-pad; X pad = Y (up), X (right), A (down), B (left);
 *              WonderSwan A = L, B = R
 * The old 3DS has no ZL/ZR (L2/R2), so 3DS X also sends R2 (Y pad up) and
 * 3DS Y also sends L2 (Y pad down); in a horizontal game the core doesn't read
 * the X and Y ids, and in a vertical one it doesn't read L2/R2, so nothing
 * is pressed twice. ZL/ZR (New 3DS) send L2/R2 too. SELECT turns the screen.
 * L and R are WonderSwan buttons here, so the picture filter moved to L/R
 * while paused. */
static u32 read_pad(u32 held)
{
   u32 m = 0;
   if (held & KEY_A)      m |= 1 << RETRO_DEVICE_ID_JOYPAD_A;
   if (held & KEY_B)      m |= 1 << RETRO_DEVICE_ID_JOYPAD_B;
   if (held & KEY_X)      m |= (1 << RETRO_DEVICE_ID_JOYPAD_X) | (1 << RETRO_DEVICE_ID_JOYPAD_R2);
   if (held & KEY_Y)      m |= (1 << RETRO_DEVICE_ID_JOYPAD_Y) | (1 << RETRO_DEVICE_ID_JOYPAD_L2);
   if (held & KEY_L)      m |= 1 << RETRO_DEVICE_ID_JOYPAD_L;
   if (held & KEY_R)      m |= 1 << RETRO_DEVICE_ID_JOYPAD_R;
   if (held & KEY_ZL)     m |= 1 << RETRO_DEVICE_ID_JOYPAD_L2;
   if (held & KEY_ZR)     m |= 1 << RETRO_DEVICE_ID_JOYPAD_R2;
   if (held & KEY_SELECT) m |= 1 << RETRO_DEVICE_ID_JOYPAD_SELECT;
   if (held & KEY_START)  m |= 1 << RETRO_DEVICE_ID_JOYPAD_START;
   if (held & KEY_UP)     m |= 1 << RETRO_DEVICE_ID_JOYPAD_UP;
   if (held & KEY_DOWN)   m |= 1 << RETRO_DEVICE_ID_JOYPAD_DOWN;
   if (held & KEY_LEFT)   m |= 1 << RETRO_DEVICE_ID_JOYPAD_LEFT;
   if (held & KEY_RIGHT)  m |= 1 << RETRO_DEVICE_ID_JOYPAD_RIGHT;
   return m;
}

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

/* ---------- Palette and header texts ---------- */
static void mode_texts(void)
{
   char a[100], b[120], c[100];
   snprintf(a, sizeof(a), "%s game, %s", hdr_color ? "WonderSwan Color" : "WonderSwan (black and white)",
         rotation ? "screen vertical" : "screen horizontal");
   snprintf(b, sizeof(b), "ROM header: %s, %s, save type 0x%02X", hdr_color ? "colour" : "mono",
         hdr_vertical ? "vertical" : "horizontal", hdr_save);
   if (hdr_color)
      snprintf(c, sizeof(c), "Colour game: its own colours (no palette)");
   else
      snprintf(c, sizeof(c), "A: palette, now %s (%d of %d)", pal_names[palette], palette + 1, PAL_COUNT);
   C2D_TextBufClear(mode_buf);
   C2D_TextParse(&txt_running, mode_buf, a);
   C2D_TextParse(&txt_header, mode_buf, b);
   C2D_TextParse(&txt_pal, mode_buf, c);
   C2D_TextOptimize(&txt_running);
   C2D_TextOptimize(&txt_header);
   C2D_TextOptimize(&txt_pal);
}

static void palette_load(void)
{
   char p[300], w[32];
   FILE *f;
   int m;
   snprintf(p, sizeof(p), "%s/palette.txt", game_dir);
   if ((f = fopen(p, "r")))
   {
      if (fscanf(f, "%31s", w) == 1)
         for (m = 0; m < PAL_COUNT; m++)
            if (!strcmp(w, pal_keys[m]))
               palette = m;
      fclose(f);
   }
}

/* A while paused: the next palette. The core applies it on its next frame
 * (check_variables -> WSwan_SetMonoPalette, read per line while drawing). */
static void palette_step(int dir)
{
   char p[300], t[40];
   palette = (palette + dir + PAL_COUNT) % PAL_COUNT;
   options_changed = true;
   snprintf(p, sizeof(p), "%s/palette.txt", game_dir);
   snprintf(t, sizeof(t), "%s\n", pal_keys[palette]);
   write_small_file(p, t);
   mode_texts();
   mode_shown_at = osGetTime();
   dlog("palette: %s", pal_keys[palette]);
}

/* ---------- Start and main loop ---------- */
/* ---- 0.2.2: top screen refresh-rate test (75 Hz research, docs/research.md) ----
 * The top LCD's timing is set by the display controller PDC0 (GSP registers
 * 0x400400 and up). Refresh = pixel clock / (horizontal total x vertical
 * total); the console uses 450 x 413 = 59.83 Hz. The vertical total can't go
 * below the 400 visible lines, so a faster rate needs shorter lines: a smaller
 * horizontal total, with the horizontal position registers moved down by the
 * same amount (the 240 visible pixels and the sync stay the same length; only
 * the blank part before the picture gets shorter). Values from fastboot3DS's
 * setupDislayController. Only the top screen (PDC0) is touched; the bottom
 * screen shows the controls and the measured rate. A new rate switches back by
 * itself after 10 s unless A is pressed, and always when the test is left,
 * HOME is pressed, the lid is closed or the app exits. */
#define PDC0_REGS 0x400400
#define ST_WORDS  26                 /* PDC0 0x00-0x64 */
static u32  st_orig[ST_WORDS];
static bool st_changed;
static const u32 st_expect_h[8] = { 450, 209, 449, 449, 0, 207, 209, 453u << 16 | 449 };
static const struct { const char *name; u32 htotal; } st_modes[] = {
   { "normal (59.83 Hz)", 450 },
   { "65 Hz", 414 },
   { "70 Hz", 385 },
   { "75.4 Hz (WonderSwan 75.47)", 357 },
};
#define ST_MODES (int)(sizeof(st_modes) / sizeof(st_modes[0]))

static u32 st_shift(u32 v, u32 d)   /* moves each 16-bit position down by d (0 stays 0) */
{
   u32 lo = v & 0xFFFF, hi = v >> 16;
   if (lo >= d) lo -= d;
   if (hi >= d) hi -= d;
   return hi << 16 | lo;
}

static Result st_res;   /* 0.2.3: first failing GSPGPU_WriteHWRegs result, logged */
static void st_write(u32 reg, const u32 *d, u8 n)
{
   Result r = GSPGPU_WriteHWRegs(reg, d, n);
   if (R_FAILED(r) && !R_FAILED(st_res)) st_res = r;
}

/* ---- 0.2.6: safety reset of the top screen's timing ----
 * After the 75 Hz mode, Roxy's HOME menu ran slow: the top screen was left at
 * ~75 Hz, and the HOME menu paces itself to the screen. Cause found in
 * libctru's apt.c: closing from the HOME menu first wakes the app
 * (APTCMD_WAKEUP_EXIT), which calls the ONRESTORE hook, so hz75_hook turned
 * 75 Hz back on just before the app closed. So now: the normal timing is
 * written from constants (st_expect_h, not from a copy read earlier), read back
 * and written again if it didn't take; this runs on every switch back to
 * normal, at app start (in case an earlier run crashed at 75 Hz) and at app
 * exit while the GPU service is still open (the ONEXIT hook runs after
 * gfxExit, too late to write). */
/* 0.2.9: -1 = couldn't read (no GPU access: the app is being suspended or
 * closed; the screen belongs to the HOME menu then), 0 = not normal, 1 = normal */
static int st_state(void)
{
   u32 r[ST_WORDS];
   int i;
   if (R_FAILED(GSPGPU_ReadHWRegs(PDC0_REGS, r, sizeof(r)))) return -1;
   for (i = 0; i < 8; i++)
      if (r[i] != st_expect_h[i]) return 0;
   return r[24] == (449u << 16 | 209);
}

static bool st_is_default(void) { return st_state() == 1; }

static int st_force_default(void)      /* 0: was normal, 1: reset, -1: failed, -2: no access */
{
   u32 disp = 449u << 16 | 209;
   int t, st = st_state();
   if (st == 1) return 0;
   if (st < 0) return -2;   /* 0.2.9: nothing we could write would take either */
   for (t = 0; t < 3; t++)
   {
      st_write(PDC0_REGS, &st_expect_h[0], 4);        /* total first (growing) */
      st_write(PDC0_REGS + 4, &st_expect_h[1], 7 * 4);
      st_write(PDC0_REGS + 0x60, &disp, 4);
      if (st_is_default()) return 1;
   }
   return -1;
}

static void st_apply(int m)
{
   u32 h[8], disp, d = 450 - st_modes[m].htotal;
   int i;
   if (m == 0)
   {
      int r = st_force_default();
      if (r == -1)
         dlog("screen timing: couldn't put the top screen back to normal (result %08lx)", (unsigned long)st_res);
      else if (r == -2)
         dlog("screen timing: no GPU access right now (app suspended or closing); nothing to undo");
      st_changed = false;
      return;
   }
   for (i = 1; i < 8; i++) h[i] = st_shift(st_orig[i], d);
   h[0] = st_modes[m].htotal;
   disp = st_shift(st_orig[24], d);
   if (st_changed)   /* from another faster mode: back to normal first */
      st_apply(0);
   st_write(PDC0_REGS + 4, &h[1], 7 * 4);           /* positions first (shrinking) */
   st_write(PDC0_REGS + 0x60, &disp, 4);
   st_write(PDC0_REGS, &h[0], 4);
   st_changed = true;
}

static void st_hook(APT_HookType hook, void *param)
{
   (void)param;
   if (hook == APTHOOK_ONSUSPEND || hook == APTHOOK_ONSLEEP || hook == APTHOOK_ONEXIT)
      st_apply(0);
}

/* ---- 0.2.4: 75 Hz mode ----
 * With hz75_on the top screen runs at ~75.4 Hz (the screen test's 357 mode,
 * measured 75.33 Hz on Roxy's o3ds) while a game is loaded, so each
 * WonderSwan frame (75.47 Hz) gets its own refresh: no judder. The pacing in
 * run_frames already works from the refresh count, so with screen_hz ~75.4 it
 * runs one frame per refresh, and two (one not drawn) when it falls behind or
 * the 0.1% difference adds up; the sound's rate control (+-0.5%) absorbs the
 * difference. Saved per game in refresh.txt ("75" or "60"); Down while paused
 * switches it. Back to normal when the game closes, on HOME, on closing the lid
 * and on exit (hz75_hook); back to 75 Hz on returning. */
#define HZ75_MODE 3   /* st_modes[3]: horizontal total 357 */
static bool hz75_on, hz75_ok = true, game_loaded;
static int  st_start_reset;   /* 0.2.6: st_force_default() result at app start */
static aptHookCookie hz75_cookie;
static u64 hz75_frames, hz75_hidden;   /* frames run / not drawn while at 75 Hz */

static bool st_read_check(void)        /* reads the normal timing into st_orig */
{
   int i;
   if (st_changed) return true;
   GSPGPU_ReadHWRegs(PDC0_REGS, st_orig, sizeof(st_orig));
   for (i = 0; i < 8; i++)
      if (st_orig[i] != st_expect_h[i]) return false;
   return st_orig[24] == (449u << 16 | 209);
}

static void hz75_set(bool on)
{
   if (on && !hz75_active)
   {
      /* 0.2.9: not while the app is closing or in the background: the GPU
       * isn't ours then (Roxy's 0.2.8 log: HOME pressed during loading, the
       * write failed with d8202a06 and the mode was still marked on) */
      if (aptShouldClose() || !aptIsActive())
      {
         dlog("75 Hz mode: not now (app closing or in the background)");
         return;
      }
      if (!st_read_check())
      {
         dlog("75 Hz mode: the screen's timing isn't the known one; staying at 60 Hz");
         hz75_ok = false;
         return;
      }
      st_res = 0;
      st_apply(HZ75_MODE);
      if (R_FAILED(st_res))
      {
         dlog("75 Hz mode: the screen didn't take it (write result %08lx); staying at 60 Hz", (unsigned long)st_res);
         st_apply(0);
         return;
      }
      hz75_active = true;
      screen_hz = SCREEN_HZ_60 * 450.0f / (float)st_modes[HZ75_MODE].htotal;
      dlog("75 Hz mode: top screen on (horizontal total %lu, %.2f Hz expected, write result %08lx)",
            (unsigned long)st_modes[HZ75_MODE].htotal, screen_hz, (unsigned long)st_res);
   }
   else if (!on)
   {
      bool was = hz75_active;
      st_apply(0);   /* 0.2.6: always checked, even if the flag says it's off */
      hz75_active = false;
      screen_hz = SCREEN_HZ_60;
      if (was)
      {
         int st = st_state();
         dlog("75 Hz mode: top screen back to normal (checked: %s)",
               st > 0 ? "yes" : st == 0 ? "NO" : "couldn't read, app closing");
      }
   }
   refresh_last = 0;    /* pacing: start counting refreshes again */
   frames_due = 0.0;
}

static void hz75_hook(APT_HookType hook, void *param)
{
   (void)param;
   if (hook == APTHOOK_ONSUSPEND || hook == APTHOOK_ONSLEEP)
   {
      st_apply(0);   /* 0.2.6: always, not only when hz75_active says so */
      hz75_active = false;
      screen_hz = SCREEN_HZ_60;
   }
   /* 0.2.6: not when the wake-up is the system closing the app (see above);
    * ONEXIT is left out: it runs after gfxExit, the exit code resets instead */
   else if ((hook == APTHOOK_ONRESTORE || hook == APTHOOK_ONWAKEUP) && hz75_on && hz75_ok && game_loaded
         && !aptShouldClose())
      hz75_set(true);
}

static void hz75_load(void)
{
   char p[300], w[8];
   FILE *f;
   hz75_on = false;
   snprintf(p, sizeof(p), "%s/refresh.txt", game_dir);
   if ((f = fopen(p, "r")))
   {
      if (fscanf(f, "%7s", w) == 1 && !strcmp(w, "75"))
         hz75_on = true;
      fclose(f);
   }
}

static void hz75_toggle(void)
{
   char p[300];
   hz75_on = !hz75_on;
   snprintf(p, sizeof(p), "%s/refresh.txt", game_dir);
   write_small_file(p, hz75_on ? "75\n" : "60\n");
   hz75_set(hz75_on && hz75_ok);
   dlog("75 Hz mode %s (Down while paused)", hz75_on ? "turned on" : "turned off");
}

static void screen_test(void)
{
   aptHookCookie cookie;
   C2D_TextBuf buf = C2D_TextBufNew(1024);
   int sel = 0, applied = 0, i;
   bool keep = true, ok = true;
   u64 applied_at = 0, m_t0 = svcGetSystemTick();
   u32 m_f0 = C3D_FrameCounter(0), frame = 0;
   float hz = 0.0f;
   char msg[160] = "";

   bool was75 = hz75_active;
   if (was75) hz75_set(false);   /* 0.2.4: the test starts from the normal timing */
   GSPGPU_ReadHWRegs(PDC0_REGS, st_orig, sizeof(st_orig));
   {
      char line[400]; int n = 0;
      for (i = 0; i < ST_WORDS; i++)
         n += snprintf(line + n, sizeof(line) - n, "%s%lx", i ? " " : "", (unsigned long)st_orig[i]);
      dlog("screen test: PDC0 0x00-0x64 = %s", line);
   }
   for (i = 0; i < 8; i++)
      if (st_orig[i] != st_expect_h[i]) ok = false;
   if (st_orig[24] != (449u << 16 | 209)) ok = false;
   if (!ok)
   {
      dlog("screen test: horizontal timing isn't the expected 450/209/449...; rates not offered");
      snprintf(msg, sizeof(msg), "This screen's timing isn't the known one: test off");
   }
   aptHook(&cookie, st_hook, NULL);

   while (aptMainLoop())
   {
      u32 down;
      u64 now = svcGetSystemTick();
      C2D_Text t1, t2, t3, t4, t5, t6;
      char l1[120], l2[120], l3[120], l4[160];

      hidScanInput();
      down = hidKeysDown();
      if (down) dlog("screen test: keys %08lx", (unsigned long)down);
      if (down & KEY_B) break;
      /* 0.2.3: D-pad, circle pad, or L / R (0.2.2 took the D-pad only) */
      if (ok && (down & (KEY_RIGHT | KEY_R))) sel = (sel + 1) % ST_MODES;
      if (ok && (down & (KEY_LEFT | KEY_L)))  sel = (sel + ST_MODES - 1) % ST_MODES;
      if (ok && (down & KEY_A))
      {
         if (sel != applied)
         {
            u32 back[ST_WORDS];
            st_res = 0;
            st_apply(sel);
            applied = sel;
            GSPGPU_ReadHWRegs(PDC0_REGS, back, sizeof(back));
            dlog("screen test: write result %08lx; read back 0x00 %lx 0x04 %lx 0x14 %lx 0x1C %lx 0x60 %lx",
                  (unsigned long)st_res, (unsigned long)back[0], (unsigned long)back[1],
                  (unsigned long)back[5], (unsigned long)back[7], (unsigned long)back[24]);
            keep = sel == 0;
            applied_at = osGetTime();
            m_t0 = now; m_f0 = C3D_FrameCounter(0); hz = 0.0f;
            dlog("screen test: switched to %s (horizontal total %lu)", st_modes[sel].name,
                  (unsigned long)st_modes[sel].htotal);
            msg[0] = 0;
         }
         else if (!keep)
         {
            keep = true;
            dlog("screen test: kept %s", st_modes[applied].name);
         }
      }
      if (applied && !keep && osGetTime() - applied_at > 10000)
      {
         st_apply(0);
         dlog("screen test: %s not confirmed in 10 s, switched back", st_modes[applied].name);
         snprintf(msg, sizeof(msg), "%s not confirmed: switched back", st_modes[applied].name);
         applied = 0; keep = true;
         m_t0 = now; m_f0 = C3D_FrameCounter(0); hz = 0.0f;
      }
      if (now - m_t0 >= SYSCLOCK_ARM11)   /* refreshes counted over each second */
      {
         u32 f = C3D_FrameCounter(0);
         hz = (float)(f - m_f0) * (float)SYSCLOCK_ARM11 / (float)(now - m_t0);
         dlog("screen test: %s: measured %.2f refreshes per second", st_modes[applied].name, hz);
         m_t0 = now; m_f0 = f;
      }

      C2D_TextBufClear(buf);
      snprintf(l1, sizeof(l1), "Screen test. Now: %s", st_modes[applied].name);
      snprintf(l2, sizeof(l2), "Measured: %.2f refreshes per second", hz);
      snprintf(l3, sizeof(l3), "< %s >   (Left / Right or L / R)", st_modes[sel].name);
      if (applied && !keep)
         snprintf(l4, sizeof(l4), "A: keep it (switches back in %d s)",
               10 - (int)((osGetTime() - applied_at) / 1000));
      else
         snprintf(l4, sizeof(l4), "A: try it");
      C2D_TextParse(&t1, buf, l1); C2D_TextParse(&t2, buf, l2); C2D_TextParse(&t3, buf, l3);
      C2D_TextParse(&t4, buf, l4); C2D_TextParse(&t5, buf, "B: back to normal and leave");
      C2D_TextParse(&t6, buf, msg);

      C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
      /* top: a bar moving 4 pixels per refresh, and a square that swaps colour
       * every refresh: smooth motion and a steady square = every refresh shown */
      C2D_TargetClear(top_target, C2D_Color32(0, 0, 0, 255));
      C2D_SceneBegin(top_target);
      C2D_DrawRectSolid((float)((frame * 4) % TOP_W), 0, 0.5f, 8, SCR_H, C2D_Color32(255, 255, 255, 255));
      C2D_DrawRectSolid(8, 8, 0.5f, 32, 32, (frame & 1) ? C2D_Color32(255, 0, 0, 255) : C2D_Color32(0, 255, 0, 255));
      for (i = 0; i < 10; i++)   /* edge marks: a shifted or cut picture shows here */
      {
         C2D_DrawRectSolid(0, i * 24.0f, 0.5f, 4, 12, C2D_Color32(0, 128, 255, 255));
         C2D_DrawRectSolid(TOP_W - 4, i * 24.0f, 0.5f, 4, 12, C2D_Color32(0, 128, 255, 255));
      }
      C2D_TargetClear(bot_target, C2D_Color32(0, 0, 0, 255));
      C2D_SceneBegin(bot_target);
      draw_centered(&t1, BOT_W / 2.0f, 30, 0.5f, C2D_Color32(240, 240, 240, 255));
      draw_centered(&t2, BOT_W / 2.0f, 60, 0.5f, C2D_Color32(240, 240, 240, 255));
      draw_centered(&t3, BOT_W / 2.0f, 110, 0.5f, C2D_Color32(240, 240, 240, 255));
      draw_centered(&t4, BOT_W / 2.0f, 140, 0.5f, C2D_Color32(240, 240, 240, 255));
      draw_centered(&t5, BOT_W / 2.0f, 170, 0.45f, C2D_Color32(140, 145, 155, 255));
      draw_centered(&t6, BOT_W / 2.0f, 205, 0.45f, C2D_Color32(255, 200, 80, 255));
      C3D_FrameEnd(0);
      frame++;
   }
   st_apply(0);
   aptUnhook(&cookie);
   C2D_TextBufDelete(buf);
   dlog("screen test: left, top screen back to normal");
   if (was75) hz75_set(true);
   vbl_last = C3D_FrameCounter(0);
}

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

/* Emulation for the time since the last loop: every whole frame owed, the
 * last one drawn, the others hidden (not drawn, so cheaper).
 * 0.1.1: owed frames follow the screen's real refresh count (C3D_FrameCounter),
 * not the number of loops. 0.1.0 counted loops, so when a loop took longer
 * than a refresh the game went into slow motion and the sound ran dry (the
 * first logs: Kerorican ~58 of 75 frames a second). Now a slow stretch hides
 * more frames instead: game speed and sound stay right, the picture updates
 * less often. Capped at 4 frames per loop (then the game does slow down). */
static void run_frames(void)
{
   int n, i;
   u32 now = C3D_FrameCounter(0);
   u32 elapsed = refresh_last ? now - refresh_last : 1;
   refresh_last = now;
   if (elapsed < 1)
      elapsed = 1; /* the first loop after a wait for vsync */
   if (elapsed > 4)
      elapsed = 4;
   frames_due += elapsed * (core_fps / SCREEN_HZ);
   n = (int)frames_due;
   /* 0.2.5: at most 2 frames per refresh (one of them not drawn). Before, up to
    * 4: in Kerorican's screen transitions (game CPU busy 4x more than in play)
    * that kept the game's speed but showed ~14 pictures a second in jumps.
    * Now the frames it can't catch up are dropped: the game slows down a
    * little there, the picture keeps moving. */
   if (n > 2)
   {
      behind_count++;
      frames_due = 2.0;
      n = 2;
   }
   frames_due -= n;
   for (i = 0; i < n; i++)
   {
      bool hidden = i < n - 1;
      u64 t0, dt, pv0[3], pv1[3];
      if (buf_status_cb)
         buf_status_cb(true, 50, hidden); /* "sound about to run out" = skip drawing */
      if (!hidden)
      {
         drawn_count++;
         vckit_lay_on = (drawn_count & 7) == 1; /* time the layers in one drawn frame of 8 */
      }
      else
      {
         hidden_count++;
         vckit_cpu_on = (hidden_count & 7) == 1; /* time the CPU side in one hidden frame of 8 */
      }
      if (perf_ok)
         perf_read(pv0);
      t0 = svcGetSystemTick();
      retro_run();
      dt = svcGetSystemTick() - t0;
      if (perf_ok)
      {
         int k;
         perf_read(pv1);
         for (k = 0; k < 3; k++)
            perf_sum[hidden][k] += pv1[k] - pv0[k];
         perf_frames[hidden]++;
      }
      if (vckit_lay_on)
      {
         lay_frames++;
         vckit_lay_on = 0;
      }
      if (vckit_cpu_on)
      {
         cpu_frames++;
         cpu_frame_ticks += dt;
         vckit_cpu_on = 0;
      }
      emu_ticks_sec += dt;
      if (hidden)
      {
         emu_ticks_hidden += dt;
         hidden_frames_sec++;
      }
      else
         emu_ticks_shown += dt;
      emu_frames_sec++;
      if (hz75_active)
      {
         hz75_frames++;
         if (hidden) hz75_hidden++;
      }
      if (!rotate_settled)
      {
         /* The start's turn (from the header) is done: SELECT turns it from now on */
         rotate_settled  = true;
         opt_rotate      = "manual";
         options_changed = true;
         mode_texts();
      }
   }
}

/* ---------- The game list (test builds, 0.1.2) ---------- */
/* Up / down (D-pad or Circle Pad) and A to play; START + SELECT quits. The
 * last game played is picked to start with (last-game.txt). Returns the
 * game's number, or -1 to quit. */
static int pick_game(void)
{
   C2D_TextBuf buf = C2D_TextBufNew(4096);
   C2D_Text t;
   u32 white = C2D_Color32(240, 240, 240, 255), dim = C2D_Color32(140, 145, 155, 255);
   int sel = game_pick, top = 0, rows = 11, result = -1;
   u64 repeat_at = 0;
   if (sel < 0 || sel >= game_count)
      sel = 0;
   while (aptMainLoop())
   {
      u32 down, held;
      int i;
      hidScanInput();
      down = hidKeysDown();
      held = hidKeysHeld();
      if ((held & KEY_START) && (held & KEY_SELECT))
         break;
      if (down & KEY_A)
      {
         result = sel;
         break;
      }
      /* held: moves again every 120 ms after 400 ms */
      if (down & (KEY_UP | KEY_DOWN))
      {
         sel += (down & KEY_DOWN) ? 1 : -1;
         repeat_at = osGetTime() + 400;
      }
      else if ((held & (KEY_UP | KEY_DOWN)) && osGetTime() >= repeat_at)
      {
         sel += (held & KEY_DOWN) ? 1 : -1;
         repeat_at = osGetTime() + 120;
      }
      if (down & (KEY_LEFT | KEY_L))  sel -= rows;
      if (down & (KEY_RIGHT | KEY_R)) sel += rows;
      if (sel < 0) sel = 0;
      if (sel >= game_count) sel = game_count - 1;
      if (sel < top) top = sel;
      if (sel >= top + rows) top = sel - rows + 1;

      C2D_TextBufClear(buf);
      C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
      C2D_TargetClear(top_target, C2D_Color32(0, 0, 0, 255));
      C2D_SceneBegin(top_target);
      C2D_TextParse(&t, buf, "Pick a WonderSwan game (sdmc:/vckit-test/)");
      C2D_DrawText(&t, C2D_WithColor, 8, 4, 0.6f, 0.5f, 0.5f, white);
      for (i = top; i < game_count && i < top + rows; i++)
      {
         float y = 28 + (i - top) * 19;
         if (i == sel)
            C2D_DrawRectSolid(0, y - 1, 0.5f, TOP_W, 19, C2D_Color32(40, 70, 120, 255));
         C2D_TextParse(&t, buf, games[i]);
         C2D_DrawText(&t, C2D_WithColor, 10, y, 0.6f, 0.5f, 0.5f, i == sel ? white : dim);
      }
      C2D_TargetClear(bot_target, C2D_Color32(0, 0, 0, 255));
      C2D_SceneBegin(bot_target);
      C2D_TextParse(&t, buf, "Up / down: choose (L / R: a page)\nA: play\nSTART + SELECT: quit\n\nEach game keeps its own log and sound\nrecording in sdmc:/3ds/vckit/ws-logs/\nand its own palette and filter.\nWhile paused, X brings this list back.");
      C2D_DrawText(&t, C2D_WithColor | C2D_AlignCenter, BOT_W / 2.0f, 40, 0.6f, 0.5f, 0.5f, dim);
      C3D_FrameEnd(0);
   }
   C2D_TextBufDelete(buf);
   if (result >= 0)
   {
      char p[300], line[210];
      snprintf(p, sizeof(p), "%s/last-game.txt", title_dir);
      snprintf(line, sizeof(line), "%s\n", games[result]);
      write_small_file(p, line);
   }
   return result;
}

static void last_game_load(void)
{
   char p[300], line[210];
   FILE *f;
   int i;
   snprintf(p, sizeof(p), "%s/last-game.txt", title_dir);
   if (!(f = fopen(p, "r")))
      return;
   if (fgets(line, sizeof(line), f))
   {
      line[strcspn(line, "\r\n")] = 0;
      for (i = 0; i < game_count; i++)
         if (!strcmp(games[i], line))
            game_pick = i;
   }
   fclose(f);
}

/* The sound recording, next to the game's log */
static void wav_write(void)
{
   FILE *w;
   if (!rec_buf || !(rec_pos || rec_wrapped) || !(w = fopen(wav_path, "wb")))
      return;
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
      dlog("sound recording saved: %s (%u frames)", wav_path, (unsigned)n);
   }
}

/* Between games: empty the sound queue (the DSP no longer holds our
 * buffers once cleared, so they are all free again) and the recorder */
static void audio_reset(void)
{
   int i;
   if (!audio_ok)
      return;
   ndspChnWaveBufClear(0);
   for (i = 0; i < AUDIO_BUFS; i++)
      wave[i].status = NDSP_WBUF_DONE;
   ndspChnSetPaused(0, false);
   staged = 0;
   rec_pos = 0;
   rec_wrapped = false;
   last_l = last_r = 0;
}


/* ---------- Benchmark spot (0.1.6) ---------- */
/* Y while paused saves the game's exact moment (a save state, the core's
 * retro_serialize) as bench.state in the game's settings folder. When that
 * game starts later, the runner first replays the same stretch from there:
 * 600 frames with no buttons pressed and the sound thrown away, every other
 * frame hidden, the rest drawn (about the mix gameplay has: 43-47 of 75
 * frames drawn). Only the emulator's own time per frame (retro_run) is
 * measured, so every build can be compared on exactly the same work, which
 * normal play can't give. Afterwards the game is unloaded and loaded fresh,
 * and only then is her own save read: the benchmark never touches it.
 * Results go in the log and are added to bench-results.txt next to the state.
 * B while it runs skips it; deleting bench.state turns it off. */
#define BENCH_FRAMES 600   /* per pass; 0.1.13: two passes */

static void bench_path(char *p, size_t n, const char *file)
{
   snprintf(p, n, "%s/%s", game_dir, file);
}

static void bench_save(void)
{
   char p[340], line[200];
   size_t n = retro_serialize_size();
   void *buf = n ? malloc(n) : NULL;
   bool ok = buf && retro_serialize(buf, n);
   bench_path(p, sizeof(p), "bench.state");
   if (ok)
      ok = write_file(p, buf, n);
   free(buf);
   dlog("benchmark spot: %s (%u bytes): %s", p, (unsigned)n, ok ? "saved" : "FAILED");
   snprintf(line, sizeof(line), ok ? "Benchmark spot saved: it runs each time this game starts"
                                   : "Couldn't save the benchmark spot");
   {
      static C2D_TextBuf buf;
      if (!buf)
         buf = C2D_TextBufNew(128);
      C2D_TextBufClear(buf);
      C2D_TextParse(&txt_bench_saved, buf, line);
   }
   C2D_TextOptimize(&txt_bench_saved);
   bench_saved_at = osGetTime();
}

/* One screen while the benchmark runs (not timed) */
static void bench_screen(const char *a, const char *b, const char *c)
{
   C2D_TextBuf buf = C2D_TextBufNew(512);
   C2D_Text ta, tb, tc;
   C2D_TextParse(&ta, buf, a);
   C2D_TextParse(&tb, buf, b);
   C2D_TextParse(&tc, buf, c);
   C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
   C2D_TargetClear(top_target, C2D_Color32(0, 0, 0, 255));
   C2D_SceneBegin(top_target);
   draw_centered(&ta, TOP_W / 2.0f, 80, 0.6f, C2D_Color32(240, 240, 240, 255));
   draw_centered(&tb, TOP_W / 2.0f, 110, 0.5f, C2D_Color32(240, 240, 240, 255));
   draw_centered(&tc, TOP_W / 2.0f, 140, 0.45f, C2D_Color32(140, 145, 155, 255));
   C2D_TargetClear(bot_target, C2D_Color32(0, 0, 0, 255));
   C3D_FrameEnd(0);
   C2D_TextBufDelete(buf);
}

/* Runs the benchmark if this game has a bench.state. The game is loaded
 * (gi) when called; it is loaded fresh again before returning. false: the
 * fresh load failed. */
static bool bench_run(struct retro_game_info *gi)
{
   char p[340], line[300], line2[200];
   size_t n;
   void *st;
   u64 sum[2] = { 0, 0 }, max[2] = { 0, 0 };
   int count[2] = { 0, 0 }, i;
   bool skipped = false;
   float avg[2], mx[2], per_refresh;
   /* 0.1.9: drawing breakdown. One drawn frame in 4 is "sampled": the core
    * times its layers there (5 clock reads per line), which itself costs a
    * little, so those frames are kept out of the main drawn average and
    * their extra time is shown as the clock cost. */
   u64 samp_sum = 0, vid_sum = 0, tiles[2] = { 0, 0 };
   int samp_count = 0;
   /* 0.1.11: in one drawn and one hidden frame of 4 (others than the layer
    * samples) the V30 is timed (vckit_cpu_on: 3 clock reads per line).
    * Those frames are left out of the main averages too. */
   u64 cpu_t[2] = { 0, 0 }, cpu_frame_t[2] = { 0, 0 };
   int cpu_n[2] = { 0, 0 };
   /* 0.1.13: two passes from the same moment, the second with drawn and
    * hidden frames swapped. A game with a 2-frame rhythm (heavy work every
    * other frame, like Kerorican) put all its heavy frames on the drawn side
    * of a single pass; averaged over both passes, drawn - hidden is the real
    * cost of drawing. Per pass: time and V30 instructions per frame. */
   u64 psum[2][2], pinsn[2][2];
   int pn[2][2], tn[2][2];
   u64 hw[4][2][3];       /* hardware counters: [pair][drawn / hidden][event 0, event 1, cycles] */
   int hw_frames[4][2];
   unsigned lines_bg, lines_fg, lines_spr, spr_visits;
   memset(psum, 0, sizeof(psum));
   memset(pinsn, 0, sizeof(pinsn));
   memset(pn, 0, sizeof(pn));
   memset(tn, 0, sizeof(tn));
   memset(hw, 0, sizeof(hw));
   memset(hw_frames, 0, sizeof(hw_frames));
   memset(vckit_lay_ticks, 0, sizeof(vckit_lay_ticks));
   vckit_cnt_lines_bg = vckit_cnt_lines_fg = vckit_cnt_lines_spr = vckit_cnt_spr_visits = 0;

   bench_path(p, sizeof(p), "bench.state");
   if (!(st = read_whole(p, &n)))
      return true;
   dlog("benchmark: %s found (%u bytes)", p, (unsigned)n);
   if (!retro_unserialize(st, n))
   {
      dlog("benchmark: the core couldn't load it (made by another version?); skipped");
      free(st);
      return true;
   }
   bench_on = true;
   pad_mask = 0;
   for (i = 0; i < 2 * BENCH_FRAMES && aptMainLoop(); i++)
   {
      int j = i % BENCH_FRAMES, pass = i / BENCH_FRAMES;
      int hidden = pass ? (j & 1) : !(j & 1);
      int sampled = !hidden && ((j >> 1) & 3) == 0;
      int cpu_sampled = ((j >> 1) & 3) == 2;
      u64 c0 = vckit_cpu_ticks[0];
      int pair = i / (2 * BENCH_FRAMES / 4);
      unsigned tiles0 = vckit_cnt_tile_decode, insn0 = vckit_cnt_insn;
      u64 t0, dt, pv0[3], pv1[3];
      if (pass && !j && !retro_unserialize(st, n))
      {
         dlog("benchmark: couldn't load the state again for pass 2");
         skipped = true;
         break;
      }
      if (i % 60 == 0)
      {
         snprintf(line, sizeof(line), "%d of %d frames", i, 2 * BENCH_FRAMES);
         bench_screen("Benchmark running (no sound)", line, "B: skip it");
         hidScanInput();
         if (hidKeysHeld() & KEY_B)
         {
            skipped = true;
            break;
         }
      }
      if (perf_ok && i % (2 * BENCH_FRAMES / 4) == 0)
         perf_set_pair(pair); /* each quarter of the run measures another pair of events */
      if (buf_status_cb)
         buf_status_cb(true, 50, hidden);
      vckit_lay_on = sampled;
      vckit_cpu_on = cpu_sampled;
      bench_vid_ticks = 0;
      if (perf_ok)
         perf_read(pv0);
      t0 = svcGetSystemTick();
      retro_run();
      dt = svcGetSystemTick() - t0;
      if (perf_ok)
      {
         int k;
         perf_read(pv1);
         for (k = 0; k < 3; k++)
            hw[pair][hidden][k] += pv1[k] - pv0[k];
         hw_frames[pair][hidden]++;
      }
      vckit_lay_on = 0;
      vckit_cpu_on = 0;
      tiles[hidden] += vckit_cnt_tile_decode - tiles0;
      pinsn[pass][hidden] += vckit_cnt_insn - insn0;
      tn[pass][hidden]++;
      if (!sampled && !cpu_sampled)
      {
         psum[pass][hidden] += dt;
         pn[pass][hidden]++;
      }
      if (cpu_sampled)
      {
         cpu_t[hidden] += vckit_cpu_ticks[0] - c0;
         cpu_frame_t[hidden] += dt;
         cpu_n[hidden]++;
         continue;
      }
      if (sampled)
      {
         samp_sum += dt;
         samp_count++;
         continue;
      }
      if (!hidden)
         vid_sum += bench_vid_ticks;
      sum[hidden] += dt;
      count[hidden]++;
      if (dt > max[hidden])
         max[hidden] = dt;
   }
   bench_on = false;
   lines_bg = vckit_cnt_lines_bg; lines_fg = vckit_cnt_lines_fg;
   lines_spr = vckit_cnt_lines_spr; spr_visits = vckit_cnt_spr_visits;
   free(st);
   staged = 0;

   if (skipped || !count[0] || !count[1])
      dlog("benchmark: skipped (B) after %d frames", i);
   else
   {
      for (i = 0; i < 2; i++)
      {
         avg[i] = sum[i] / TICKS_PER_MS / count[i];
         mx[i]  = max[i] / TICKS_PER_MS;
      }
      /* each screen refresh owes 1.26 WonderSwan frames: one drawn, the rest hidden */
      per_refresh = avg[0] + (core_fps / SCREEN_HZ - 1.0f) * avg[1];
      snprintf(line, sizeof(line), "drawn %.2f ms (max %.2f), hidden %.2f ms (max %.2f); "
            "per refresh about %.2f of %.2f ms", avg[0], mx[0], avg[1], mx[1], per_refresh, 1000.0f / SCREEN_HZ);
      dlog("benchmark (2 passes, %d drawn + %d hidden frames, emulator only): %s", count[0], count[1], line);
      for (i = 0; i < 2; i++)
         if (pn[i][0] && pn[i][1])
            dlog("benchmark pass %d (%s): drawn %.2f ms, hidden %.2f ms; V30 instructions run in C per frame: drawn %.0f, hidden %.0f",
                  i + 1, i ? "drawn frames on the even frames" : "drawn frames on the odd frames",
                  psum[i][0] / TICKS_PER_MS / pn[i][0], psum[i][1] / TICKS_PER_MS / pn[i][1],
                  (double)pinsn[i][0] / tn[i][0], (double)pinsn[i][1] / tn[i][1]);
      /* 0.1.9: where a drawn frame's extra time goes */
      if (samp_count)
      {
         int d = count[0] + samp_count + cpu_n[0]; /* all drawn frames, for the per-frame counts */
         double lay[4], lsum = 0, samp = samp_sum / TICKS_PER_MS / samp_count;
         double vid = vid_sum / TICKS_PER_MS / count[0];
         int k;
         for (k = 0; k < 4; k++)
            lsum += lay[k] = vckit_lay_ticks[k] / TICKS_PER_MS / samp_count;
         dlog("benchmark drawing: drawn - hidden = %.2f ms. Layers (%d sampled frames): background %.2f ms, "
               "foreground %.2f, sprites %.2f, colour pass %.2f (together %.2f, of which ~%.2f is the clock reads: "
               "sampled frames took %.2f ms); picture hand-off (video_refresh) %.2f ms; the rest %.2f ms",
               avg[0] - avg[1], samp_count, lay[0], lay[1], lay[2], lay[3], lsum, samp - avg[0], samp, vid,
               (avg[0] - avg[1]) - (lsum - (samp - avg[0])) - vid);
         dlog("benchmark drawing, per drawn frame: lines with background %.0f, foreground %.0f, sprites %.0f, "
               "sprite rows drawn %.0f; tile rows decoded %.1f per drawn frame, %.1f per hidden frame",
               (double)lines_bg / d, (double)lines_fg / d, (double)lines_spr / d, (double)spr_visits / d,
               (double)tiles[0] / d, count[1] ? (double)tiles[1] / count[1] : 0);
      }
      if (cpu_n[0] && cpu_n[1])
         dlog("benchmark V30 CPU (timed frames): drawn frames %.2f ms, hidden frames %.2f ms "
               "(%d / %d frames; those frames took %.2f / %.2f ms in all)",
               cpu_t[0] / TICKS_PER_MS / cpu_n[0], cpu_t[1] / TICKS_PER_MS / cpu_n[1], cpu_n[0], cpu_n[1],
               cpu_frame_t[0] / TICKS_PER_MS / cpu_n[0], cpu_frame_t[1] / TICKS_PER_MS / cpu_n[1]);
      if (perf_ok)
      {
         int pr;
         for (pr = 0; pr < 4; pr++)
         {
            double c[2][3];
            int h, k;
            for (h = 0; h < 2; h++)
               for (k = 0; k < 3; k++)
                  c[h][k] = hw_frames[pr][h] ? (double)hw[pr][h][k] / hw_frames[pr][h] : 0;
            dlog("benchmark hardware, per drawn / hidden frame: cycles %.0f / %.0f; %s %.0f / %.0f; %s %.0f / %.0f",
                  c[0][2], c[1][2], perf_pairs[pr].n[0], c[0][0], c[1][0], perf_pairs[pr].n[1], c[0][1], c[1][1]);
         }
         perf_set_pair(0);
      }
      {
         FILE *f;
         time_t now = time(NULL);
         struct tm *tm = gmtime(&now);
         bench_path(p, sizeof(p), "bench-results.txt");
         if ((f = fopen(p, "a")))
         {
            fprintf(f, "%04d-%02d-%02d %02d:%02d  %s  %s  2 passes: %s\n", tm->tm_year + 1900, tm->tm_mon + 1,
                  tm->tm_mday, tm->tm_hour, tm->tm_min, VCKIT_VERSION, build_kind(), line);
            fclose(f);
         }
      }
      snprintf(line, sizeof(line), "Drawn frame %.2f ms, hidden frame %.2f ms", avg[0], avg[1]);
      snprintf(line2, sizeof(line2), "Per refresh about %.2f of %.2f ms. A: play", per_refresh, 1000.0f / SCREEN_HZ);
      while (aptMainLoop())
      {
         bench_screen("Benchmark done (saved in bench-results.txt)", line, line2);
         hidScanInput();
         if (hidKeysDown() & (KEY_A | KEY_B))
            break;
      }
   }

   /* the per-second counters start clean after the benchmark */
   vckit_cnt_insn = vckit_cnt_halt_cycles = vckit_cnt_exec_cycles = vckit_cnt_tile_decode = 0;
   vckit_cnt_lines_bg = vckit_cnt_lines_fg = vckit_cnt_lines_spr = vckit_cnt_spr_visits = 0;
   vckit_cnt_mem_writes = vckit_cnt_mem_reads_slow = vckit_cnt_port_writes = vckit_cnt_port_reads = 0;
   vckit_cnt_snd_updates = vckit_cnt_snd_steps = 0;
   memset(vckit_lay_ticks, 0, sizeof(vckit_lay_ticks));

   /* Fresh start, so nothing from the benchmark (state, save memory) is kept */
   retro_unload_game();
   if (!retro_load_game(gi))
      return false;
   dlog("benchmark: game loaded fresh");
   return true;
}

/* Loads the picked game. false: it failed (the message is shown). */
static bool game_start(void **rom_out, size_t *rom_len_out)
{
   void *rom;
   size_t rom_len;
   struct retro_game_info gi;
   static C2D_TextBuf path_buf;
   char line[460];

   log_open();
   dlog("game: %s", game_path);
   if (st_start_reset)
   {
      dlog("screen timing: the top screen wasn't at its normal timing when the app started; %s",
            st_start_reset > 0 ? "put back to normal" : "couldn't put it back");
      st_start_reset = 0;
   }
   dlog("settings in %s", game_dir);
   if (!(rom = read_whole(game_path, &rom_len)) || rom_len < 65536)
   {
      free(rom);
      fail(rom ? "This file is too small to be a WonderSwan game" : "Couldn't read the game file");
      return false;
   }
   {
      const u8 *h = (const u8*)rom + rom_len - 10;
      hdr_color    = h[1] & 1;
      hdr_vertical = h[6] & 1;
      hdr_save     = h[5];
      dlog("header: publisher 0x%02X, %s, game 0x%02X, save type 0x%02X, flags 0x%02X (%s)",
            h[0], hdr_color ? "colour" : "mono", h[2], h[5], h[6], hdr_vertical ? "vertical" : "horizontal");
   }
   opt_rotate     = hdr_vertical ? "portrait" : "landscape";
   rotate_settled = false;
   rotation       = 0;
   palette        = 0;
   palette_load();
   snprintf(save_path, sizeof(save_path), "%s/%s.srm", SAVE_DIR, game_name);

   memset(&gi, 0, sizeof(gi));
   gi.path = game_path;
   gi.data = rom;
   gi.size = rom_len;
   if (!retro_load_game(&gi))
   {
      free(rom);
      fail("The emulator couldn't start this game");
      return false;
   }
   hz75_load();   /* 0.2.4: the benchmark's budget follows the game's refresh setting */
   if (hz75_on)
      screen_hz = SCREEN_HZ_60 * 450.0f / (float)st_modes[HZ75_MODE].htotal;
   if (!bench_run(&gi))
   {
      free(rom);
      fail("The emulator couldn't start this game again after the benchmark");
      return false;
   }
   mode_texts();
   {
      struct retro_system_info si;
      struct retro_system_av_info av;
      retro_get_system_info(&si);
      retro_get_system_av_info(&av);
      dlog("core: %s %s, rom %u bytes, built with %s", si.library_name, si.library_version,
            (unsigned)rom_len, build_kind());
      dlog("core picture %ux%u at %.4f fps, sound %.0f Hz; frame skip for hidden frames: %s",
            av.geometry.base_width, av.geometry.base_height, av.timing.fps, av.timing.sample_rate,
            buf_status_cb ? "on" : "OFF (the core didn't ask)");
   }
   saves_load();
   free(io_save_copy);
   io_save_copy    = NULL;
   io_save_len_max = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
   if (io_save_len_max)
      io_save_copy = (u8*)malloc(io_save_len_max);
   filter_mode = FILTER_SHARP2;
   filter_load();
   filter_apply();
   filter_shown_at = osGetTime();
   dlog("filter: %s%s", filter_names[filter_mode],
         pre_target ? "" : " (no VRAM for the sharp bilinear picture: those modes fall back to nearest)");
   dlog("palette: %s%s", pal_keys[palette], hdr_color ? " (colour game: not used)" : "");
   dlog("sound: %s, played at %.1f Hz; %.4f WonderSwan frames per screen refresh",
         audio_ok ? "on" : "OFF", audio_base_rate, core_fps / SCREEN_HZ);
   dlog("game on the %s screen; running", game_on_bottom ? "bottom" : "top");
   log_flush();

   if (!path_buf)
      path_buf = C2D_TextBufNew(256);
   C2D_TextBufClear(path_buf);
   snprintf(line, sizeof(line), "Log: %s", log_path);
   C2D_TextParse(&txt_logpath, path_buf, line);
   C2D_TextOptimize(&txt_logpath);

   frames_due = 0.0;
   refresh_last = 0;
   loop_prev = 0;
   diag_t0 = osGetTime();
   game_loaded = true;
   hz75_frames = hz75_hidden = 0;
   screen_hz = SCREEN_HZ_60;
   hz75_set(hz75_on && hz75_ok);
   dlog("refresh: %s", hz75_active ? "75 Hz mode" : "normal 60 Hz");
   *rom_out = rom;
   *rom_len_out = rom_len;
   return true;
}

/* Ends the game: save, sound recording, log closed, core unloaded */
/* ---- 0.2.5: send-to-claude.zip ----
 * One file with what Claude asks for after a test, written when a game
 * closes: the text logs (the .txt files in ws-logs, not the .wav recordings), every
 * game folder's small text files (bench-results, filter, palette, refresh)
 * and the title folder's, plus the PGO profile if there is one. Roxy opens
 * 3dsDL in her tablet's browser, downloads this one file and uploads it.
 * A plain zip without compression ("stored"): local header + data per file,
 * then the central directory; CRC-32 as zip wants it. */
#define ZIP_PATH "sdmc:/3ds/vckit/send-to-claude.zip"
#define ZIP_MAX_FILES 64
static u32 crc_tab[256];
static u32 zip_crc(const u8 *p, size_t n)
{
   u32 c = 0xFFFFFFFFu;
   size_t i;
   if (!crc_tab[1])
   {
      u32 k, j, v;
      for (k = 0; k < 256; k++)
      {
         for (v = k, j = 0; j < 8; j++) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1;
         crc_tab[k] = v;
      }
   }
   for (i = 0; i < n; i++) c = crc_tab[(c ^ p[i]) & 0xFF] ^ (c >> 8);
   return c ^ 0xFFFFFFFFu;
}
static void zip_le(u8 *b, u32 v, int n) { int i; for (i = 0; i < n; i++) b[i] = (u8)(v >> (8 * i)); }

static struct { char name[200]; u32 crc, size, off; } zip_ent[ZIP_MAX_FILES];
static int zip_n;
static u32 zip_pos, zip_dtime, zip_ddate;

static void zip_add(FILE *z, const char *path, const char *name)
{
   size_t len;
   u8 *d, h[30];
   size_t nl = strlen(name);
   if (zip_n >= ZIP_MAX_FILES || nl >= sizeof(zip_ent[0].name)) return;
   if (!(d = read_whole(path, &len))) return;
   zip_le(h, 0x04034b50, 4); zip_le(h + 4, 20, 2); zip_le(h + 6, 0, 2); zip_le(h + 8, 0, 2);
   zip_le(h + 10, zip_dtime, 2); zip_le(h + 12, zip_ddate, 2);
   zip_ent[zip_n].crc = zip_crc(d, len);
   zip_le(h + 14, zip_ent[zip_n].crc, 4); zip_le(h + 18, (u32)len, 4); zip_le(h + 22, (u32)len, 4);
   zip_le(h + 26, (u32)nl, 2); zip_le(h + 28, 0, 2);
   fwrite(h, 1, 30, z); fwrite(name, 1, nl, z); fwrite(d, 1, len, z);
   strcpy(zip_ent[zip_n].name, name);
   zip_ent[zip_n].size = (u32)len;
   zip_ent[zip_n].off = zip_pos;
   zip_pos += 30 + (u32)nl + (u32)len;
   zip_n++;
   free(d);
}

static bool zip_wanted(const char *f, bool logs)
{
   size_t n = strlen(f);
   (void)logs;   /* both: text files only (logs, settings, results; not .wav, saves or bench.state) */
   return n > 4 && !strcasecmp(f + n - 4, ".txt");
}

static void zip_dir(FILE *z, const char *dir, const char *prefix, bool logs, int depth)
{
   DIR *d = opendir(dir);
   struct dirent *e;
   char path[600], name[400];
   if (!d) return;
   while ((e = readdir(d)))
   {
      struct stat st;
      if (e->d_name[0] == '.') continue;
      snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
      snprintf(name, sizeof(name), "%s%s", prefix, e->d_name);
      if (stat(path, &st)) continue;
      if (S_ISDIR(st.st_mode))
      {
         if (depth > 0)
         {
            char sub[400];
            snprintf(sub, sizeof(sub), "%s/", name);
            zip_dir(z, path, sub, logs, depth - 1);
         }
      }
      else if (zip_wanted(e->d_name, logs) && st.st_size < 1024 * 1024)
         zip_add(z, path, name);
   }
   closedir(d);
}

static void write_send_zip(void)
{
   FILE *z = fopen(ZIP_PATH, "wb");
   u8 c[46], e[22];
   u32 cd_start, cd_size = 0;
   int i;
   if (!z) return;
   {
      time_t t = time(NULL);
      struct tm *tm = gmtime(&t);
      zip_dtime = (u32)(tm->tm_hour << 11 | tm->tm_min << 5 | tm->tm_sec / 2);
      zip_ddate = (u32)((tm->tm_year - 80) << 9 | (tm->tm_mon + 1) << 5 | tm->tm_mday);
   }
   zip_n = 0; zip_pos = 0;
   zip_dir(z, LOG_DIR, "ws-logs/", true, 0);
   zip_dir(z, title_dir, "game-folders/", false, 1);
   zip_add(z, "sdmc:/3ds/vckit/ws-pgo-profile.bin", "ws-pgo-profile.bin");
   cd_start = zip_pos;
   for (i = 0; i < zip_n; i++)
   {
      u32 nl = (u32)strlen(zip_ent[i].name);
      memset(c, 0, sizeof(c));
      zip_le(c, 0x02014b50, 4); zip_le(c + 4, 20, 2); zip_le(c + 6, 20, 2);
      zip_le(c + 12, zip_dtime, 2); zip_le(c + 14, zip_ddate, 2);
      zip_le(c + 16, zip_ent[i].crc, 4); zip_le(c + 20, zip_ent[i].size, 4); zip_le(c + 24, zip_ent[i].size, 4);
      zip_le(c + 28, nl, 2); zip_le(c + 42, zip_ent[i].off, 4);
      fwrite(c, 1, 46, z); fwrite(zip_ent[i].name, 1, nl, z);
      cd_size += 46 + nl;
   }
   memset(e, 0, sizeof(e));
   zip_le(e, 0x06054b50, 4); zip_le(e + 8, (u32)zip_n, 2); zip_le(e + 10, (u32)zip_n, 2);
   zip_le(e + 12, cd_size, 4); zip_le(e + 16, cd_start, 4);
   fwrite(e, 1, 22, z);
   fclose(z);
}

static void game_stop(void *rom)
{
   while (io_save_busy || io_log_busy || io_small_busy)
      svcSleepThread(1000000); /* background writes still going: let them finish */
   saves_write(true);
   wav_write();
   if (hz75_frames)
      dlog("75 Hz mode: %llu frames, %llu not drawn (%.2f%%: each is a repeated picture on screen)",
            hz75_frames, hz75_hidden, 100.0 * (double)hz75_hidden / (double)hz75_frames);
   hz75_set(false);
   game_loaded = false;
   retro_unload_game();
   audio_reset();
   dlog("game closed");
#ifdef CORE_PGO_RECORD
   pgo_write();
#endif
   log_close();
   write_send_zip();   /* 0.2.5: after the log is closed, so it's complete */
   free(rom);
}

int main(void)
{
   void *rom = NULL;
   size_t rom_len = 0;
   u64 tid = 0;
   bool change_game = false;
   FILE *f;

   gfxInitDefault();
   st_start_reset = st_force_default();   /* 0.2.6: logged in game_start */
   osSetSpeedupEnable(true);
   romfsInit();
   C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);
   C2D_Init(C2D_DEFAULT_MAX_OBJECTS);
   C2D_Prepare();
   top_target = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
   bot_target = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
   text_buf   = C2D_TextBufNew(256);
   static_buf = C2D_TextBufNew(1024);
   aptHook(&hz75_cookie, hz75_hook, NULL);   /* 0.2.4: 75 Hz mode off on HOME / lid / exit */
   mode_buf   = C2D_TextBufNew(256);
   text_once(&txt_top_hint,  "Swipe up on the bottom screen to play up here");
   text_once(&txt_top_hint2, "Tap the bottom screen to pause");
   text_once(&txt_bot_hint,  "Swipe down to play on this screen");
   text_once(&txt_bot_hint2, "Tap to pause");
   text_once(&txt_paused,    "Paused");
   text_once(&txt_paused2,   "Tap to carry on");
   text_once(&txt_paused3,   "START + SELECT: save and quit");
   text_once(&txt_paused5,   "L / R: picture filter.  SELECT in game: turn screen");
   text_once(&txt_change,    "X: save and change game");
   text_once(&txt_bench_hint, "Y: save this spot as the benchmark");
   text_once(&txt_screen_hint, "Up: screen refresh-rate test");
   text_once(&txt_hz75[0], "Down: 75 Hz screen (now 60 Hz)");
   text_once(&txt_hz75[1], "Down: 60 Hz screen (now 75 Hz)");
   {
      int i;
      char line[80];
      for (i = 0; i < FILTER_COUNT; i++)
      {
         snprintf(line, sizeof(line), "Filter: %s   (L / R while paused)", filter_names[i]);
         text_once(&txt_filter[i], line);
      }
   }

   C3D_TexInit(&game_tex, 256, 256, GPU_RGB565);
   C3D_TexSetFilter(&game_tex, GPU_NEAREST, GPU_NEAREST);
   filter_init();
   game_linear = (u16*)linearAlloc(256 * 256 * 2);
   memset(game_linear, 0, 256 * 256 * 2);
   game_sub.width = 224; game_sub.height = 144;
   game_sub.top = 1.0f; game_sub.right = 224 / 256.0f; game_sub.bottom = 1.0f - 144 / 256.0f;

   log_t0 = osGetTime();
   {
      bool n3ds = false;
      time_t now = time(NULL);
      struct tm *tm = gmtime(&now);
      APT_CheckNew3DS(&n3ds);
      dlog("VCkit WonderSwan runner %s, %s, clock %04d-%02d-%02d %02d:%02d", VCKIT_VERSION,
            n3ds ? "New 3DS" : "old 3DS", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
            tm->tm_hour, tm->tm_min);
   }
   APT_GetProgramID(&tid);
   snprintf(title_dir, sizeof(title_dir), "sdmc:/3ds/vckit/%016llX", (unsigned long long)tid);
   mkdirs(title_dir);
   dlog("title ID %016llX", (unsigned long long)tid);
   {
      char p[300], c = 0;
      snprintf(p, sizeof(p), "%s/screen.txt", title_dir);
      if ((f = fopen(p, "r")))
      {
         if (fread(&c, 1, 1, f) == 1 && c == 'b')
            game_on_bottom = 1;
         fclose(f);
      }
      slide = slide_from = slide_to = game_on_bottom ? 1.0f : 0.0f;
   }

   find_games();
   if (!game_count)
   {
      game_name[0] = 0;
      snprintf(game_name, sizeof(game_name), "no-game");
      log_open();
      fail("No WonderSwan game found (romfs:/vckit/ or sdmc:/vckit-test/)");
      goto out;
   }
   dlog("%d WonderSwan game%s found in %s", game_count, game_count == 1 ? "" : "s",
         games_from_romfs ? "romfs:/vckit" : "sdmc:/vckit-test");
   last_game_load();

   vckit_prof_clock = prof_clock;
   retro_set_environment(environment);
   retro_set_video_refresh(video_refresh);
   retro_set_audio_sample(audio_sample);
   retro_set_audio_sample_batch(audio_batch);
   retro_set_input_poll(input_poll);
   retro_set_input_state(input_state);
   retro_init();
   perf_init();
   io_start();
   dlog("background writer: %s", io_thread ? "on" : "FAILED to start (writing in the game thread)");
   audio_init();

   do
   {
      bool paused = false;
      unsigned last_rotation;
      int pick = game_pick;
      if (game_count > 1)
         pick = pick_game();
      if (pick < 0)
         break;
      game_select(pick);
      change_game = false;
      quit_requested = false;
      if (!game_start(&rom, &rom_len))
         break;
      last_rotation = rotation;
      while (aptMainLoop() && !quit_requested)
      {
         u32 held, down;
         touchPosition touch;
         u64 t_start = svcGetSystemTick(), t_core;

         hidScanInput();
         held = hidKeysHeld();
         down = hidKeysDown();
         hidTouchRead(&touch);

         switch (gesture_update((held & KEY_TOUCH) != 0, touch.py))
         {
            case GESTURE_TAP:
               paused = !paused;
               if (audio_ok)
                  ndspChnSetPaused(0, paused);
               dlog(paused ? "paused" : "resumed");
               loop_prev = 0;
               frames_due = 0.0;
               refresh_last = 0;
               break;
            case GESTURE_DOWN: if (!paused) { move_game(1); dlog("swipe: game to the bottom screen"); } break;
            case GESTURE_UP:   if (!paused) { move_game(0); dlog("swipe: game to the top screen"); } break;
            default: break;
         }
         if (held & KEY_TOUCH)
            frame_events |= EV_TOUCH;
         if (slide > 0.0f && slide < 1.0f)
            frame_events |= EV_SLIDE;
         if (paused && (down & (KEY_L | KEY_R)))
         {
            filter_step(down & KEY_R ? 1 : -1);
            dlog("filter: %s", filter_names[filter_mode]);
         }
         if (paused && !hdr_color && (down & (KEY_A | KEY_B)))
            palette_step(down & KEY_A ? 1 : -1);
         if (paused && (down & KEY_Y))
            bench_save();
         if (paused && (down & KEY_DDOWN))
         {
            hz75_toggle();
            loop_prev = 0;
         }
         if (paused && (down & KEY_DUP))
         {
            dlog("screen test (Up while paused)");
            screen_test();
            loop_prev = 0;
            refresh_last = 0;
         }
         if (paused && (held & KEY_START) && (held & KEY_SELECT))
         {
            quit_requested = true;
            dlog("quit (START + SELECT)");
         }
         if (paused && game_count > 1 && (down & KEY_X))
         {
            change_game = quit_requested = true;
            dlog("change game (X)");
         }

         if (!paused)
         {
            pad_mask = read_pad(held);
            run_frames();
            if (rotation != last_rotation)
            {
               last_rotation = rotation;
               mode_texts();
            }
         }
         t_core = svcGetSystemTick();
         if (!paused)
         {
            audio_push();
            if (++fps_frames % 600 == 0)
            {
               saves_write(false);
               frame_events |= EV_SAVE;
            }
            if (fps_frames % 300 == 150)
            {
               log_flush_async();
               frame_events |= EV_LOG;
            }
         }
         {
            static int save_seen, log_seen;
            if (io_save_done != save_seen)
            {
               save_seen = io_save_done;
               if (!io_save_ok)
                  save_hash = 0;   /* 0.2.8: a failed background save is tried again 10 s later */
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
      game_stop(rom);
      rom = NULL;
   } while (change_game);

   io_stop();
   free(rec_buf);
   retro_deinit();
   if (audio_ok)
      ndspExit();
out:
   dlog("end");
   log_close();
   free(io_save_copy);
   C2D_TextBufDelete(text_buf);
   C2D_TextBufDelete(static_buf);
   C2D_TextBufDelete(mode_buf);
   if (pre_target)
      C3D_RenderTargetDelete(pre_target);
   if (pre_tex.data)
      C3D_TexDelete(&pre_tex);
   aptUnhook(&hz75_cookie);
   st_force_default();   /* 0.2.6: while the GPU service is still open */
   C2D_Fini();
   C3D_Fini();
   romfsExit();
   gfxExit();
   return 0;
}
