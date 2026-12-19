/* Runs a WonderSwan core (.so) on a ROM and prints one hash line per frame:
 * picture (drawn frames), sound, and the full save state (CPU, RAM, video
 * registers...). Used to check that two builds of the core behave identically. */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "libretro.h"

static uint64_t h_pic, h_snd;
static int drawn;
static retro_audio_buffer_status_callback_t bs_cb;
static unsigned pad;

static uint64_t fnv(uint64_t h, const void *p, size_t n)
{ const uint8_t *b = p; while (n--) { h ^= *b++; h *= 1099511628211ULL; } return h; }

static bool env(unsigned cmd, void *data)
{
   switch (cmd)
   {
      case RETRO_ENVIRONMENT_GET_VARIABLE: {
         struct retro_variable *v = data;
         v->value = NULL;
         if (!strcmp(v->key, "wswan_frameskip")) v->value = "auto";
         if (!strcmp(v->key, "wswan_gfx_colors")) v->value = "16bit";
         return v->value != NULL;
      }
      case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: return *(enum retro_pixel_format*)data == RETRO_PIXEL_FORMAT_RGB565;
      case RETRO_ENVIRONMENT_SET_AUDIO_BUFFER_STATUS_CALLBACK: {
         const struct retro_audio_buffer_status_callback *c = data;
         bs_cb = c ? c->callback : NULL;
         return true;
      }
      case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
      case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: *(const char**)data = "/tmp"; return true;
      default: return false;
   }
}
static void video(const void *d, unsigned w, unsigned h, size_t pitch)
{
   unsigned y;
   if (!d) return;
   drawn = 1;
   for (y = 0; y < h; y++) h_pic = fnv(h_pic, (const uint8_t*)d + y * pitch, w * 2);
}
static size_t audio_b(const int16_t *d, size_t n) { h_snd = fnv(h_snd, d, n * 4); return n; }
static void audio_s(int16_t l, int16_t r) { int16_t s[2] = {l, r}; audio_b(s, 1); }
static void poll(void) {}
static int16_t input(unsigned port, unsigned dev, unsigned idx, unsigned id)
{
   if (port || dev != RETRO_DEVICE_JOYPAD) return 0;
   if (id == RETRO_DEVICE_ID_JOYPAD_MASK) return pad;
   return (pad >> id) & 1;
}

#define SYM(n) n##_t n = (n##_t)dlsym(lib, #n)
typedef void (*retro_init_t)(void); typedef void (*retro_deinit_t)(void);
typedef void (*retro_run_t)(void); typedef bool (*retro_load_game_t)(const struct retro_game_info*);
typedef size_t (*retro_serialize_size_t)(void); typedef bool (*retro_serialize_t)(void*, size_t);
typedef void (*retro_set_environment_t)(retro_environment_t);
typedef void (*retro_set_video_refresh_t)(retro_video_refresh_t);
typedef void (*retro_set_audio_sample_t)(retro_audio_sample_t);
typedef void (*retro_set_audio_sample_batch_t)(retro_audio_sample_batch_t);
typedef void (*retro_set_input_poll_t)(retro_input_poll_t);
typedef void (*retro_set_input_state_t)(retro_input_state_t);

int main(int argc, char **argv)
{
   void *lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
   FILE *f = fopen(argv[2], "rb");
   int frames = atoi(argv[3]), i;
   unsigned seed = argc > 4 ? atoi(argv[4]) : 1;
   static uint8_t rom[16 << 20], st[1 << 20];
   struct retro_game_info gi = {0};
   if (!lib || !f) { fprintf(stderr, "open failed %s\n", dlerror()); return 1; }
   gi.path = argv[2]; gi.size = fread(rom, 1, sizeof(rom), f); gi.data = rom; fclose(f);
   SYM(retro_set_environment); SYM(retro_set_video_refresh); SYM(retro_set_audio_sample);
   SYM(retro_set_audio_sample_batch); SYM(retro_set_input_poll); SYM(retro_set_input_state);
   SYM(retro_init); SYM(retro_load_game); SYM(retro_run); SYM(retro_serialize_size); SYM(retro_serialize);
   retro_set_environment(env); retro_set_video_refresh(video); retro_set_audio_sample(audio_s);
   retro_set_audio_sample_batch(audio_b); retro_set_input_poll(poll); retro_set_input_state(input);
   retro_init();
   /* VCKIT_ASM_OFF=lo-hi (hex opcodes): those opcodes go to the C core instead
    * of the assembly core's handlers (to find which handler differs) */
   if (getenv("VCKIT_ASM_OFF"))
   {
      void **optab = dlsym(lib, "vckit_v30_optab"), **pftab = dlsym(lib, "vckit_v30_pftab");
      void *fb = dlsym(lib, "vckit_v30_fb"), *fbp = dlsym(lib, "vckit_v30_fbp");
      unsigned lo = 0, hi = 255, op;
      sscanf(getenv("VCKIT_ASM_OFF"), "%x-%x", &lo, &hi);
      if (optab && pftab && fb && fbp)
         for (op = lo; op <= hi && op < 256; op++)
            if (getenv("VCKIT_ASM_PFX_OFF") || (op != 0x26 && op != 0x2e && op != 0x36 && op != 0x3e)) { optab[op] = fb; pftab[op] = fbp; }
   }
   if (!retro_load_game(&gi)) { printf("load failed\n"); return 0; }
   int *trace = dlsym(lib, "vckit_trace"), trace_from = getenv("VCKIT_TRACE_FROM") ? atoi(getenv("VCKIT_TRACE_FROM")) : -1;
   for (i = 0; i < frames; i++)
   {
      size_t n;
      if (trace && trace_from >= 0) *trace = i >= trace_from && i <= trace_from + (getenv("VCKIT_TRACE_N") ? atoi(getenv("VCKIT_TRACE_N")) : 1);
      int hidden;
      seed = seed * 1103515245u + 12345u;
      hidden = (seed >> 16) % 3 == 0;   /* about a third of the frames hidden */
      pad = (seed >> 8) & 0x7ff;        /* random buttons */
      if (bs_cb) bs_cb(true, 50, hidden);
      h_pic = h_snd = 1469598103934665603ULL; drawn = 0;
      retro_run();
      n = retro_serialize_size();
      if (n > sizeof(st)) n = sizeof(st);
      memset(st, 0, n);
      retro_serialize(st, n);
      if (getenv("VCKIT_DUMP_STATE") && i == atoi(getenv("VCKIT_DUMP_STATE")))
      {
         FILE *o = fopen("state.bin", "wb");
         if (o) { fwrite(st, 1, n, o); fclose(o); }
      }
      printf("%d %d %016llx %016llx %016llx\n", i, drawn, drawn ? (unsigned long long)h_pic : 0ULL,
            (unsigned long long)h_snd, (unsigned long long)fnv(1469598103934665603ULL, st, n));
   }
   return 0;
}
