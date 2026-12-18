/* VCkit menu: one in-game menu shared by every emulator VCkit ships.
 *
 * The menu draws into a 320x240 RGB565 picture in memory (vkm_pixels) and
 * knows nothing about the emulator or the GPU. Each emulator's adapter shows
 * that picture on the bottom screen, feeds it touches and buttons, and does
 * what the vkm_host callbacks ask.
 *
 * Licence: MIT (see menu/LICENSE), so it can be linked into both the Snes9x
 * build (non-commercial licence) and the RetroArch build (GPL). */
#ifndef VCKIT_MENU_H
#define VCKIT_MENU_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VKM_WIDTH  320
#define VKM_HEIGHT 240
#define VKM_SLOTS  5

/* Which emulator family the game runs on: decides which settings show */
typedef enum { VKM_SYS_SNES = 1, VKM_SYS_GB = 2 } vkm_system;

/* Buttons the adapter passes in, as a bit mask */
enum
{
   VKM_BTN_UP    = 1 << 0, VKM_BTN_DOWN  = 1 << 1,
   VKM_BTN_LEFT  = 1 << 2, VKM_BTN_RIGHT = 1 << 3,
   VKM_BTN_A     = 1 << 4, VKM_BTN_B     = 1 << 5
};

/* What the menu asks the emulator to do */
typedef struct
{
   void *ud;
   void (*resume)(void *ud);
   void (*save_state)(void *ud, int slot);
   void (*load_state)(void *ud, int slot);
   void (*reset)(void *ud);
   void (*quit)(void *ud);
   /* A setting changed: key as in vkm_settings, value an index into its choices */
   void (*setting_changed)(void *ud, const char *key, int value);
   /* Slot info for the save-state screens. picture: RGB565, may be NULL */
   bool (*slot_info)(void *ud, int slot, char *date, int date_len,
         const uint16_t **picture, int *pic_w, int *pic_h);
} vkm_host;

/* One setting the menu offers */
typedef struct
{
   const char *key;       /* name in menu.cfg */
   const char *label;     /* shown to the player */
   const char *section;   /* heading it sits under */
   unsigned    systems;   /* VKM_SYS_* mask */
   const char *choices[8];
   int         def;       /* starting choice */
} vkm_setting;

extern const vkm_setting vkm_settings[];
extern const int         vkm_settings_count;

/* Start once. cfg_path: this game's menu.cfg (read now, written on change) */
void vkm_init(const vkm_host *host, vkm_system sys, const char *title,
      const char *cfg_path);
/* Open the menu (the game is paused by the adapter) */
void vkm_open(void);
bool vkm_is_open(void);
/* Once per frame while open: input in, picture updated. now_ms: a clock */
void vkm_frame(uint32_t now_ms, bool touching, int tx, int ty, uint32_t buttons);
/* The picture: VKM_WIDTH x VKM_HEIGHT RGB565, rows top to bottom */
const uint16_t *vkm_pixels(void);
/* Current value of a setting (index into its choices), -1 if unknown */
int vkm_get(const char *key);

/* Touch while the game runs: what the adapter should do with it */
typedef enum { VKM_GESTURE_NONE, VKM_GESTURE_TAP,
   VKM_GESTURE_SWIPE_UP, VKM_GESTURE_SWIPE_DOWN } vkm_gesture;
/* Call every frame while the game runs; reports a gesture when the touch ends */
vkm_gesture vkm_gesture_update(bool touching, int tx, int ty);

/* For the PC preview: jump straight to a page */
typedef enum { VKM_PAGE_MAIN, VKM_PAGE_SAVE, VKM_PAGE_LOAD,
   VKM_PAGE_SETTINGS, VKM_PAGE_CONFIRM_RESET, VKM_PAGE_CONFIRM_QUIT } vkm_page;
void vkm_show(vkm_page page);

#ifdef __cplusplus
}
#endif
#endif
