/* VCkit runner: a small libretro host for the 3DS that runs one game CIA.
 *
 * It links one libretro core (today: Gambatte) straight into the program and
 * does only what VCkit needs: picture on either screen (swipe to move it, with
 * a slide), sound locked to the 3DS screen's refresh, buttons, saves in
 * RetroArch's format (so tablet sync keeps working), save states, and the
 * shared VCkit menu (menu/). How and why: docs/how-it-works.md, section 8. */
#include <3ds.h>
#include <citro2d.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "libretro.h"
#include "../../menu/vckit_menu.h"

/* The default 32 KB stack is tight for the menu's drawing code */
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
/* The menu's picture, the same way (320x240 into a 512x256 texture) */
static C3D_Tex menu_tex;
static u16 *menu_linear;
static const Tex3DS_SubTexture menu_sub = { 320, 240, 0.0f, 1.0f, 320.0f / 512.0f, 1.0f - 240.0f / 256.0f };

#define TEX_FLAGS (GX_TRANSFER_FLIP_VERT(1) | GX_TRANSFER_OUT_TILED(1) | GX_TRANSFER_RAW_COPY(0) | \
      GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGB565) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB565) | \
      GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO))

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

/* ---------- Input and state ---------- */
static u32 pad_mask;
static bool quit_requested;
static u64  fps_t0;
static int  fps_frames;
static float fps_value;
static bool show_fps = true;   /* test builds: always on */
static int  scaling_fit = 1, bilinear;
static char log_line[128];

/* ---------- Core options ---------- */
/* What the core is told when it asks for a setting. NULL: its own default. */
static const char *opt_colorization = "GBC";
static const char *opt_mix_frames   = "disabled";
static const char *opt_colorfix     = "GBC only";
static bool options_changed;

static const char *core_option(const char *key)
{
   if (!strcmp(key, "gambatte_gb_colorization"))     return opt_colorization;
   if (!strcmp(key, "gambatte_mix_frames"))          return opt_mix_frames;
   if (!strcmp(key, "gambatte_gbc_color_correction")) return opt_colorfix;
   /* "cc" is the core's own 3DS default; set here so it never changes under us */
   if (!strcmp(key, "gambatte_audio_resampler"))     return "cc";
   if (!strcmp(key, "gambatte_gb_hwmode"))           return "Auto";
   if (!strcmp(key, "gambatte_gb_bootloader"))       return "disabled";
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
static void core_log(enum retro_log_level level, const char *fmt, ...)
{
   (void)level; (void)fmt;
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
         core_fps = (float)((const struct retro_system_av_info*)data)->timing.fps;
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
   for (y = 0; y < h; y++)
      memcpy(game_linear + y * 256, (const u8*)data + y * pitch, w * 2);
   game_w = w;
   game_h = h;
   GSPGPU_FlushDataCache(game_linear, 256 * 256 * 2);
   C3D_SyncDisplayTransfer((u32*)game_linear, GX_BUFFER_DIM(256, 256),
         (u32*)game_tex.data, GX_BUFFER_DIM(256, 256), TEX_FLAGS);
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
   /* ndsp needs the DSP firmware (sdmc:/3ds/dspfirm.cdc, made by DSP1) */
   if (R_FAILED(ndspInit()))
      return;
   audio_ok = true;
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
      memset(free_buf->data_pcm16, 0, staged * 4);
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
   staged = 0;
}

/* ---------- Saves (RetroArch's format: <rom>.srm and <rom>.rtc) ---------- */
static u32 save_hash;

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
   mkdirs(SAVE_DIR);
   if (write_file(save_path, ram, n))
      save_hash = h;
   if (rtc && rn)
      write_file(rtc_path, rtc, rn);
}

/* ---------- Save states, for the menu ---------- */
#define PIC_W 160
#define PIC_H 144
static u16 slot_pic[VKM_SLOTS][PIC_W * PIC_H];
static bool slot_used[VKM_SLOTS];
static char slot_date[VKM_SLOTS][32];

static void state_path(char *out, size_t len, int slot, const char *ext)
{
   snprintf(out, len, "%s/state%d.%s", game_dir, slot + 1, ext);
}

static void slots_scan(void)
{
   int i;
   for (i = 0; i < VKM_SLOTS; i++)
   {
      char p[300];
      struct stat st;
      state_path(p, sizeof(p), i, "state");
      slot_used[i] = stat(p, &st) == 0;
      if (slot_used[i])
      {
         struct tm *t = localtime(&st.st_mtime);
         strftime(slot_date[i], sizeof(slot_date[i]), "%m/%d/%Y  %H:%M", t);
         state_path(p, sizeof(p), i, "pic");
         if (read_file(p, slot_pic[i], sizeof(slot_pic[i])) != sizeof(slot_pic[i]))
            memset(slot_pic[i], 0, sizeof(slot_pic[i]));
      }
   }
}

static void host_save_state(void *ud, int slot)
{
   char p[300];
   size_t n = retro_serialize_size();
   void *buf = malloc(n);
   unsigned y;
   (void)ud;
   if (!buf)
      return;
   if (retro_serialize(buf, n))
   {
      state_path(p, sizeof(p), slot, "state");
      write_file(p, buf, n);
      /* The picture: the game's last frame, rows top to bottom */
      for (y = 0; y < PIC_H; y++)
         memcpy(slot_pic[slot] + y * PIC_W, game_linear + y * 256, PIC_W * 2);
      state_path(p, sizeof(p), slot, "pic");
      write_file(p, slot_pic[slot], sizeof(slot_pic[slot]));
   }
   free(buf);
   slots_scan();
}

static void host_load_state(void *ud, int slot)
{
   char p[300];
   size_t n;
   void *buf;
   (void)ud;
   state_path(p, sizeof(p), slot, "state");
   if ((buf = read_whole(p, &n)))
   {
      retro_unserialize(buf, n);
      free(buf);
   }
}

static bool host_slot_info(void *ud, int slot, char *date, int len,
      const uint16_t **pic, int *w, int *h)
{
   (void)ud;
   if (!slot_used[slot])
      return false;
   snprintf(date, len, "%s", slot_date[slot]);
   *pic = slot_pic[slot];
   *w   = PIC_W;
   *h   = PIC_H;
   return true;
}

/* ---------- Menu ---------- */
static void move_game(int to_bottom);

static void host_resume(void *ud)
{
   (void)ud;
   if (audio_ok)
      ndspChnSetPaused(0, false);
}
static void host_reset(void *ud) { (void)ud; retro_reset(); }
static void host_quit(void *ud)  { (void)ud; quit_requested = true; }

/* Settings that act now; the rest are kept in menu.cfg for later builds */
static void apply_setting(const char *key, int v)
{
   if (!strcmp(key, "screen"))
      move_game(v == 1);
   else if (!strcmp(key, "scaling"))
      scaling_fit = v == 1;
   else if (!strcmp(key, "smooth"))
   {
      bilinear = v == 1;
      C3D_TexSetFilter(&game_tex, bilinear ? GPU_LINEAR : GPU_NEAREST,
            bilinear ? GPU_LINEAR : GPU_NEAREST);
   }
   else if (!strcmp(key, "volume"))
   {
      static const float vols[] = { 0.5f, 0.75f, 1.0f, 1.25f, 1.5f };
      volume = vols[v];
   }
   else if (!strcmp(key, "gb_colors"))
   {
      static const char *vals[] = { "GBC", "SGB", "disabled" };
      opt_colorization = vals[v];
      options_changed  = true;
   }
   else if (!strcmp(key, "blend"))
   {
      opt_mix_frames  = v ? "mix" : "disabled";
      options_changed = true;
   }
   else if (!strcmp(key, "colorfix"))
   {
      static const char *vals[] = { "GBC only", "always", "disabled" };
      opt_colorfix    = vals[v];
      options_changed = true;
   }
}

static void host_setting_changed(void *ud, const char *key, int value)
{
   (void)ud;
   apply_setting(key, value);
}

static void menu_upload(void)
{
   const uint16_t *px = vkm_pixels();
   int y;
   for (y = 0; y < VKM_HEIGHT; y++)
      memcpy(menu_linear + y * 512, px + y * VKM_WIDTH, VKM_WIDTH * 2);
   GSPGPU_FlushDataCache(menu_linear, 512 * 256 * 2);
   C3D_SyncDisplayTransfer((u32*)menu_linear, GX_BUFFER_DIM(512, 256),
         (u32*)menu_tex.data, GX_BUFFER_DIM(512, 256), TEX_FLAGS);
}

/* ---------- Moving the game between screens ---------- */
static void move_game(int to_bottom)
{
   FILE *f;
   char p[300];
   if (to_bottom == game_on_bottom)
      return;
   game_on_bottom = to_bottom;
   slide_from     = slide;
   slide_to       = to_bottom ? 1.0f : 0.0f;
   slide_start    = osGetTime();
   /* Kept with the game's other settings, so the menu shows it too */
   snprintf(p, sizeof(p), "%s/screen.txt", game_dir);
   if ((f = fopen(p, "w")))
   {
      fputs(to_bottom ? "bottom\n" : "top\n", f);
      fclose(f);
   }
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

/* ---------- Drawing ---------- */
static void game_size(float *w, float *h)
{
   float s = (float)SCR_H / game_h;
   if (!scaling_fit)
      s = (float)(int)s < 1.0f ? 1.0f : (float)(int)s;
   *w = game_w * s;
   *h = game_h * s;
}

/* The game on a screen, @offset pixels below that screen's top edge */
static void draw_game(int screen_w, float offset)
{
   C2D_Image img = { &game_tex, &game_sub };
   float w, h;
   game_size(&w, &h);
   if (offset <= -SCR_H || offset >= SCR_H)
      return;
   C2D_DrawImageAt(img, (screen_w - w) / 2.0f, (SCR_H - h) / 2.0f + offset, 0.5f,
         NULL, w / game_w, h / game_h);
}

static void draw_text(float x, float y, float size, u32 color, const char *s)
{
   C2D_Text t;
   C2D_TextParse(&t, text_buf, s);
   C2D_TextOptimize(&t);
   C2D_DrawText(&t, C2D_WithColor | C2D_AlignCenter, x, y, 0.6f, size, size, color);
}

static void draw_frame(bool menu_open)
{
   char line[64];
   u32 white = C2D_Color32(240, 240, 240, 255);
   u32 dim   = C2D_Color32(140, 145, 155, 255);
   bool sliding = slide > 0.0f && slide < 1.0f;

   C2D_TextBufClear(text_buf);
   C3D_FrameBegin(C3D_FRAME_SYNCDRAW);

   /* Top screen: the game slides down off it as slide goes 0 -> 1 */
   C2D_TargetClear(top_target, C2D_Color32(0, 0, 0, 255));
   C2D_SceneBegin(top_target);
   if (menu_open && game_on_bottom && !sliding)
      draw_game(TOP_W, 0.0f); /* the menu takes the bottom: the paused game shows here */
   else
      draw_game(TOP_W, slide * SCR_H);
   if (!menu_open && slide >= 1.0f)
   {
      draw_text(TOP_W / 2.0f, 100, 0.6f, dim, "Swipe up on the bottom screen to play up here");
      draw_text(TOP_W / 2.0f, 125, 0.5f, dim, "Tap the bottom screen for the menu");
   }
   if (show_fps)
   {
      snprintf(line, sizeof(line), "%.1f FPS%s", fps_value, audio_ok ? "" : "  (no sound: run DSP1 once)");
      C2D_DrawRectSolid(0, 0, 0.55f, 200, 18, C2D_Color32(0, 0, 0, 160));
      {
         C2D_Text t;
         C2D_TextParse(&t, text_buf, line);
         C2D_DrawText(&t, C2D_WithColor, 4, 1, 0.6f, 0.5f, 0.5f, white);
      }
   }
   if (log_line[0])
      draw_text(TOP_W / 2.0f, 210, 0.5f, white, log_line);

   /* Bottom screen: the game slides in from above */
   C2D_TargetClear(bot_target, C2D_Color32(0, 0, 0, 255));
   C2D_SceneBegin(bot_target);
   if (menu_open)
   {
      C2D_Image img = { &menu_tex, &menu_sub };
      C2D_DrawImageAt(img, 0, 0, 0.5f, NULL, 1.0f, 1.0f);
   }
   else
   {
      draw_game(BOT_W, (slide - 1.0f) * SCR_H);
      if (slide <= 0.0f)
      {
         draw_text(BOT_W / 2.0f, 95, 0.6f, dim, "Swipe down to play on this screen");
         draw_text(BOT_W / 2.0f, 120, 0.5f, dim, "Tap for the menu");
      }
   }
   C3D_FrameEnd(0);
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

static u32 menu_buttons(u32 held)
{
   u32 b = 0;
   if (held & KEY_UP)    b |= VKM_BTN_UP;
   if (held & KEY_DOWN)  b |= VKM_BTN_DOWN;
   if (held & KEY_LEFT)  b |= VKM_BTN_LEFT;
   if (held & KEY_RIGHT) b |= VKM_BTN_RIGHT;
   if (held & KEY_A)     b |= VKM_BTN_A;
   if (held & KEY_B)     b |= VKM_BTN_B;
   return b;
}

/* ---------- Start and main loop ---------- */
static void fail(const char *msg)
{
   /* A screen that says what went wrong, until HOME or START */
   while (aptMainLoop())
   {
      hidScanInput();
      if (hidKeysDown() & KEY_START)
         break;
      C2D_TextBufClear(text_buf);
      C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
      C2D_TargetClear(top_target, C2D_Color32(0, 0, 0, 255));
      C2D_SceneBegin(top_target);
      draw_text(TOP_W / 2.0f, 100, 0.6f, C2D_Color32(240, 240, 240, 255), msg);
      draw_text(TOP_W / 2.0f, 130, 0.5f, C2D_Color32(140, 145, 155, 255), "Press START to close");
      C2D_TargetClear(bot_target, C2D_Color32(0, 0, 0, 255));
      C3D_FrameEnd(0);
   }
}

int main(void)
{
   struct retro_game_info info;
   vkm_host host;
   void *rom;
   size_t rom_len;
   u64 tid = 0;
   int i;
   FILE *f;

   gfxInitDefault();
   osSetSpeedupEnable(true);
   romfsInit();
   C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);
   C2D_Init(C2D_DEFAULT_MAX_OBJECTS);
   C2D_Prepare();
   top_target = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
   bot_target = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
   text_buf   = C2D_TextBufNew(512);

   C3D_TexInit(&game_tex, 256, 256, GPU_RGB565);
   C3D_TexSetFilter(&game_tex, GPU_NEAREST, GPU_NEAREST);
   game_linear = (u16*)linearAlloc(256 * 256 * 2);
   memset(game_linear, 0, 256 * 256 * 2);
   C3D_TexInit(&menu_tex, 512, 256, GPU_RGB565);
   C3D_TexSetFilter(&menu_tex, GPU_NEAREST, GPU_NEAREST);
   menu_linear = (u16*)linearAlloc(512 * 256 * 2);
   game_sub.width = 160; game_sub.height = 144;
   game_sub.top = 1.0f; game_sub.right = 160 / 256.0f; game_sub.bottom = 1.0f - 144 / 256.0f;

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

   /* The menu; its saved settings are applied before the game starts */
   memset(&host, 0, sizeof(host));
   host.resume          = host_resume;
   host.save_state      = host_save_state;
   host.load_state      = host_load_state;
   host.reset           = host_reset;
   host.quit            = host_quit;
   host.setting_changed = host_setting_changed;
   host.slot_info       = host_slot_info;
   {
      char cfg[300];
      snprintf(cfg, sizeof(cfg), "%s/menu.cfg", game_dir);
      vkm_init(&host, VKM_SYS_GB, game_name, cfg);
   }
   for (i = 0; i < vkm_settings_count; i++)
      if (strcmp(vkm_settings[i].key, "screen") && (vkm_settings[i].systems & VKM_SYS_GB))
         apply_setting(vkm_settings[i].key, vkm_get(vkm_settings[i].key));
   options_changed = false;
   slots_scan();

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
   memset(&info, 0, sizeof(info));
   info.path = game_path;
   info.data = rom;
   info.size = rom_len;
   if (!retro_load_game(&info))
   {
      fail("The emulator couldn't start this game");
      goto out;
   }
   saves_load();
   audio_init();
   fps_t0 = osGetTime();

   while (aptMainLoop() && !quit_requested)
   {
      u32 held, down;
      touchPosition touch;
      bool touching;

      hidScanInput();
      held = hidKeysHeld();
      down = hidKeysDown();
      hidTouchRead(&touch);
      touching = (held & KEY_TOUCH) != 0;

      if (vkm_is_open())
      {
         vkm_frame((u32)osGetTime(), touching, touch.px, touch.py, menu_buttons(held));
         if (vkm_is_open())
            menu_upload();
      }
      else
      {
         switch (vkm_gesture_update(touching, touch.px, touch.py))
         {
            case VKM_GESTURE_TAP:
               if (audio_ok)
                  ndspChnSetPaused(0, true);
               slots_scan();
               vkm_open();
               vkm_frame((u32)osGetTime(), false, 0, 0, 0);
               menu_upload();
               break;
            case VKM_GESTURE_SWIPE_DOWN: move_game(1); break;
            case VKM_GESTURE_SWIPE_UP:   move_game(0); break;
            default: break;
         }
         if (!vkm_is_open())
         {
            /* While a finger is on the screen the game still gets its buttons */
            pad_mask = read_pad(held);
            retro_run();
            audio_push();
            if (++fps_frames % 600 == 0)
               saves_write(false); /* about every 10 seconds, only if changed */
         }
      }
      (void)down;
      slide_update();
      draw_frame(vkm_is_open());

      /* Frames drawn per second, over the last second */
      {
         u64 now = osGetTime();
         static int counted;
         counted++;
         if (now - fps_t0 >= 1000)
         {
            fps_value = counted * 1000.0f / (float)(now - fps_t0);
            counted   = 0;
            fps_t0    = now;
         }
      }
   }

   saves_write(true);
   retro_unload_game();
   retro_deinit();
   free(rom);
   if (audio_ok)
      ndspExit();
out:
   C2D_TextBufDelete(text_buf);
   C2D_Fini();
   C3D_Fini();
   romfsExit();
   gfxExit();
   return 0;
}
