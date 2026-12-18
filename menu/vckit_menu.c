/* VCkit menu, built on LVGL (MIT). See vckit_menu.h for the shape.
 * Licence: MIT. */
#include "vckit_menu.h"
#include "lvgl/lvgl.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* ---- Settings: the shared list (docs/menu-settings.md) ---- */
#define BOTH (VKM_SYS_SNES | VKM_SYS_GB)
const vkm_setting vkm_settings[] = {
   { "screen",     "Game screen",        "Screen",      BOTH, { "Top", "Bottom" }, 0 },
   { "aspect",     "Shape",              "Screen",      BOTH, { "Original", "4:3 (TV)", "Fill screen" }, 0 },
   { "scaling",    "Size",               "Screen",      BOTH, { "Whole steps", "As big as fits" }, 0 },
   { "smooth",     "Smoothing",          "Screen",      VKM_SYS_GB, { "Off", "On" }, 0 },
   { "smooth_snes","Smoothing",          "Screen",      VKM_SYS_SNES, { "Off", "On", "Balanced" }, 0 },
   { "border",     "Border picture",     "Screen",      BOTH, { "Off", "On" }, 1 },
   { "fps",        "Show speed (FPS)",   "Screen",      BOTH, { "Off", "On" }, 0 },
   { "volume",     "Volume",             "Sound",       BOTH, { "50%", "75%", "100%", "125%", "150%" }, 2 },
   { "circlepad",  "Circle Pad as D-Pad","Controls",    BOTH, { "Off", "On" }, 1 },
   { "swap_combo", "Move game with",     "Controls",    BOTH, { "Swipe", "Swipe or L+R", "Swipe or Select+L" }, 0 },
   { "autosave",   "Save state on close","Save states", BOTH, { "Off", "On" }, 1 },
   { "slot_pics",  "Slot pictures",      "Save states", BOTH, { "Off", "On" }, 1 },
   { "crop",       "Crop edges",         "SNES",        VKM_SYS_SNES, { "Off", "On" }, 0 },
   { "frameskip",  "Frame skip",         "SNES",        VKM_SYS_SNES, { "Off", "1", "2" }, 0 },
   { "mode7",      "Smooth Mode 7",      "SNES",        VKM_SYS_SNES, { "Off", "On" }, 0 },
   { "gb_colors",  "GB colours",         "Game Boy",    VKM_SYS_GB, { "Green", "Grey", "GBC style" }, 0 },
   { "blend",      "Frame blending",     "Game Boy",    VKM_SYS_GB, { "Off", "On" }, 0 },
   { "colorfix",   "Colour correction",  "Game Boy",    VKM_SYS_GB, { "GBC games", "Always", "Off" }, 0 },
};
const int vkm_settings_count = sizeof(vkm_settings) / sizeof(vkm_settings[0]);

static int choices_count(const vkm_setting *s)
{
   int n = 0;
   while (n < 8 && s->choices[n])
      n++;
   return n;
}

/* ---- State ---- */
static struct
{
   vkm_host    host;
   vkm_system  sys;
   char        title[64];
   char        cfg_path[256];
   int         values[32];
   bool        open;
   lv_display_t *disp;
   lv_indev_t  *touch, *keys;
   lv_group_t  *group;
   uint32_t     now;
   bool         touching;
   int          tx, ty;
   uint32_t     buttons, prev_buttons;
   uint32_t     key_pending;
   lv_obj_t    *screen;
} m;

/* The picture. LVGL wants its draw buffer aligned (LV_DRAW_BUF_ALIGN). */
static uint16_t pixels[VKM_WIDTH * VKM_HEIGHT] __attribute__((aligned(64)));

/* ---- Colours: dark, rounded, one accent ---- */
#define C_BG      lv_color_hex(0x15171c)
#define C_CARD    lv_color_hex(0x23262e)
#define C_CARD_HI lv_color_hex(0x31353f)
#define C_TEXT    lv_color_hex(0xf2f3f5)
#define C_DIM     lv_color_hex(0x9aa0ab)
#define C_ACCENT  lv_color_hex(0x4f8cff)
#define C_DANGER  lv_color_hex(0xe5534b)

/* ---- menu.cfg: "key=value" lines, value is the choice's index ---- */
static void cfg_load(void)
{
   char line[128];
   FILE *f = fopen(m.cfg_path, "r");
   int i;
   for (i = 0; i < vkm_settings_count; i++)
      m.values[i] = vkm_settings[i].def;
   if (!f)
      return;
   while (fgets(line, sizeof(line), f))
   {
      char *eq = strchr(line, '=');
      if (!eq)
         continue;
      *eq = 0;
      for (i = 0; i < vkm_settings_count; i++)
         if (!strcmp(line, vkm_settings[i].key))
         {
            int v = atoi(eq + 1);
            if (v >= 0 && v < choices_count(&vkm_settings[i]))
               m.values[i] = v;
         }
   }
   fclose(f);
}

static void cfg_save(void)
{
   int i;
   FILE *f = fopen(m.cfg_path, "w");
   if (!f)
      return;
   for (i = 0; i < vkm_settings_count; i++)
      fprintf(f, "%s=%d\n", vkm_settings[i].key, m.values[i]);
   fclose(f);
}

int vkm_get(const char *key)
{
   int i;
   for (i = 0; i < vkm_settings_count; i++)
      if (!strcmp(key, vkm_settings[i].key))
         return m.values[i];
   return -1;
}

/* ---- LVGL glue ---- */
static uint32_t tick_cb(void) { return m.now; }

static void flush_cb(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
   (void)a; (void)px;
   lv_display_flush_ready(d); /* DIRECT mode: pixels is the picture */
}

static void touch_cb(lv_indev_t *i, lv_indev_data_t *d)
{
   (void)i;
   d->point.x = m.tx;
   d->point.y = m.ty;
   d->state   = m.touching ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

/* D-pad and A/B: one key per press, sent as press then release */
static void keys_cb(lv_indev_t *i, lv_indev_data_t *d)
{
   static uint32_t last_key;
   (void)i;
   if (m.key_pending)
   {
      last_key        = m.key_pending;
      d->key          = m.key_pending;
      d->state        = LV_INDEV_STATE_PRESSED;
      m.key_pending   = 0;
   }
   else
   {
      d->key   = last_key;
      d->state = LV_INDEV_STATE_RELEASED;
   }
}

/* ---- Building blocks ---- */
static lv_obj_t *new_screen(const char *heading, bool back)
{
   lv_obj_t *scr = lv_obj_create(NULL);
   lv_obj_t *bar, *lbl;
   lv_obj_set_style_bg_color(scr, C_BG, 0);
   lv_obj_set_style_text_color(scr, C_TEXT, 0);
   lv_obj_set_style_pad_all(scr, 0, 0);

   bar = lv_obj_create(scr);
   lv_obj_remove_style_all(bar);
   lv_obj_set_size(bar, VKM_WIDTH, 32);
   lv_obj_set_style_bg_color(bar, C_CARD, 0);
   lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);

   lbl = lv_label_create(bar);
   lv_label_set_text(lbl, heading);
   lv_label_set_long_mode(lbl, LV_LABEL_LONG_MODE_DOTS);
   lv_obj_set_width(lbl, back ? 250 : 300);
   lv_obj_set_style_text_font(lbl, &lv_font_montserrat_18, 0);
   lv_obj_align(lbl, LV_ALIGN_LEFT_MID, back ? 40 : 12, 0);

   if (back)
   {
      lbl = lv_label_create(bar);
      lv_label_set_text(lbl, LV_SYMBOL_LEFT);
      lv_obj_set_style_text_color(lbl, C_DIM, 0);
      lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 14, 0);
   }
   return scr;
}

static void style_button(lv_obj_t *b, lv_color_t col)
{
   lv_obj_set_style_bg_color(b, col, 0);
   lv_obj_set_style_bg_color(b, C_CARD_HI, LV_STATE_PRESSED);
   lv_obj_set_style_radius(b, 10, 0);
   lv_obj_set_style_shadow_width(b, 0, 0);
   lv_obj_set_style_border_width(b, 0, 0);
   lv_obj_set_style_border_color(b, C_ACCENT, LV_STATE_FOCUS_KEY);
   lv_obj_set_style_border_width(b, 2, LV_STATE_FOCUS_KEY);
   lv_obj_set_style_outline_width(b, 0, LV_STATE_FOCUS_KEY);
}

static void go(vkm_page page);
static void show_screen(lv_obj_t *scr)
{
   lv_obj_t *old = m.screen;
   m.screen = scr;
   lv_screen_load(scr);
   if (old)
      lv_obj_delete(old);
}

/* ---- Main page: six big buttons ---- */
enum { ACT_RESUME, ACT_SAVE, ACT_LOAD, ACT_RESET, ACT_SETTINGS, ACT_QUIT };

static void close_menu(void)
{
   m.open = false;
   if (m.host.resume)
      m.host.resume(m.host.ud);
}

static void main_cb(lv_event_t *e)
{
   switch ((int)(intptr_t)lv_event_get_user_data(e))
   {
      case ACT_RESUME:   close_menu(); break;
      case ACT_SAVE:     go(VKM_PAGE_SAVE); break;
      case ACT_LOAD:     go(VKM_PAGE_LOAD); break;
      case ACT_RESET:    go(VKM_PAGE_CONFIRM_RESET); break;
      case ACT_SETTINGS: go(VKM_PAGE_SETTINGS); break;
      case ACT_QUIT:     go(VKM_PAGE_CONFIRM_QUIT); break;
   }
}

static void page_main(void)
{
   static const char *names[] = { "Resume", "Save state", "Load state",
      "Reset", "Settings", "Quit" };
   static const char *icons[] = { LV_SYMBOL_PLAY, LV_SYMBOL_SAVE, LV_SYMBOL_UPLOAD,
      LV_SYMBOL_REFRESH, LV_SYMBOL_SETTINGS, LV_SYMBOL_POWER };
   lv_obj_t *scr = new_screen(m.title, false);
   lv_obj_t *grid = lv_obj_create(scr), *hint;
   int i;
   lv_obj_remove_style_all(grid);
   lv_obj_set_size(grid, VKM_WIDTH, 180);
   lv_obj_set_pos(grid, 0, 36);
   lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
   lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_SPACE_EVENLY,
         LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_SPACE_EVENLY);
   lv_obj_set_style_pad_row(grid, 8, 0);

   for (i = 0; i < 6; i++)
   {
      lv_obj_t *b = lv_button_create(grid), *ic, *tx;
      style_button(b, i == ACT_RESUME ? C_ACCENT : C_CARD);
      lv_obj_set_size(b, 96, 78);
      lv_obj_add_event_cb(b, main_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
      ic = lv_label_create(b);
      lv_label_set_text(ic, icons[i]);
      lv_obj_set_style_text_font(ic, &lv_font_montserrat_18, 0);
      lv_obj_set_style_text_color(ic, i == ACT_QUIT ? C_DANGER : C_TEXT, 0);
      lv_obj_align(ic, LV_ALIGN_CENTER, 0, -10);
      tx = lv_label_create(b);
      lv_label_set_text(tx, names[i]);
      lv_obj_set_style_text_font(tx, &lv_font_montserrat_12, 0);
      lv_obj_align(tx, LV_ALIGN_CENTER, 0, 18);
      lv_group_add_obj(m.group, b);
   }

   hint = lv_label_create(scr);
   lv_label_set_text(hint, "Swipe up or down during the game to move it");
   lv_obj_set_style_text_font(hint, &lv_font_montserrat_12, 0);
   lv_obj_set_style_text_color(hint, C_DIM, 0);
   lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -6);
   show_screen(scr);
}

/* ---- Save / load: five slots with a picture and a date ---- */
static bool page_is_save;

static void slot_cb(lv_event_t *e)
{
   int slot = (int)(intptr_t)lv_event_get_user_data(e);
   if (page_is_save && m.host.save_state)
      m.host.save_state(m.host.ud, slot);
   if (!page_is_save && m.host.load_state)
      m.host.load_state(m.host.ud, slot);
   close_menu();
}

static void page_slots(bool save)
{
   lv_obj_t *scr = new_screen(save ? "Save state" : "Load state", true);
   lv_obj_t *list = lv_obj_create(scr);
   int i;
   page_is_save = save;
   lv_obj_remove_style_all(list);
   lv_obj_set_size(list, VKM_WIDTH, VKM_HEIGHT - 32);
   lv_obj_set_pos(list, 0, 32);
   lv_obj_set_flex_flow(list, LV_FLEX_FLOW_ROW);
   lv_obj_set_style_pad_all(list, 10, 0);
   lv_obj_set_style_pad_column(list, 10, 0);
   lv_obj_set_scroll_dir(list, LV_DIR_HOR);
   lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);

   for (i = 0; i < VKM_SLOTS; i++)
   {
      char date[32] = "";
      const uint16_t *pic = NULL;
      int pw = 0, ph = 0;
      bool used = m.host.slot_info
         && m.host.slot_info(m.host.ud, i, date, sizeof(date), &pic, &pw, &ph);
      lv_obj_t *card = lv_button_create(list), *frame, *l;
      char name[16];

      style_button(card, C_CARD);
      lv_obj_set_size(card, 140, 186);
      lv_obj_add_event_cb(card, slot_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
      if (!save && !used)
      {
         /* Nothing to load: dimmed, and taps do nothing */
         lv_obj_add_state(card, LV_STATE_DISABLED);
         lv_obj_set_style_bg_color(card, C_CARD, LV_STATE_DISABLED);
         lv_obj_set_style_opa(card, LV_OPA_50, LV_STATE_DISABLED);
      }
      lv_group_add_obj(m.group, card);

      frame = lv_obj_create(card);
      lv_obj_remove_style_all(frame);
      lv_obj_set_size(frame, 120, 108);
      lv_obj_align(frame, LV_ALIGN_TOP_MID, 0, 0);
      lv_obj_set_style_bg_color(frame, C_BG, 0);
      lv_obj_set_style_bg_opa(frame, LV_OPA_COVER, 0);
      lv_obj_set_style_radius(frame, 6, 0);
      lv_obj_set_style_clip_corner(frame, true, 0);
      lv_obj_set_clickable(frame, false);

      if (used && pic)
      {
         /* The adapter's picture, scaled into the frame */
         lv_image_dsc_t *dsc = lv_malloc_zeroed(sizeof(*dsc));
         lv_obj_t *img = lv_image_create(frame);
         dsc->header.magic  = LV_IMAGE_HEADER_MAGIC;
         dsc->header.cf     = LV_COLOR_FORMAT_RGB565;
         dsc->header.w      = pw;
         dsc->header.h      = ph;
         dsc->header.stride = pw * 2;
         dsc->data          = (const uint8_t*)pic;
         dsc->data_size     = pw * ph * 2;
         lv_image_set_src(img, dsc);
         lv_image_set_inner_align(img, LV_IMAGE_ALIGN_CONTAIN);
         lv_obj_set_size(img, 120, 108);
         lv_obj_center(img);
      }
      else
      {
         l = lv_label_create(frame);
         lv_label_set_text(l, "Empty");
         lv_obj_set_style_text_color(l, C_DIM, 0);
         lv_obj_center(l);
      }

      snprintf(name, sizeof(name), "Slot %d", i + 1);
      l = lv_label_create(card);
      lv_label_set_text(l, name);
      lv_obj_align(l, LV_ALIGN_BOTTOM_LEFT, 0, -18);
      l = lv_label_create(card);
      lv_label_set_text(l, used ? date : (save ? "Tap to save here" : ""));
      lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
      lv_obj_set_style_text_color(l, C_DIM, 0);
      lv_obj_align(l, LV_ALIGN_BOTTOM_LEFT, 0, 0);
   }
   show_screen(scr);
}

/* ---- Settings: rows of "label   < value >" ---- */
static void row_set(lv_obj_t *row, int idx, int v)
{
   lv_obj_t *val = lv_obj_get_child(row, 1);
   const vkm_setting *s = &vkm_settings[idx];
   m.values[idx] = v;
   lv_label_set_text_fmt(val, LV_SYMBOL_LEFT "  %s  " LV_SYMBOL_RIGHT, s->choices[v]);
}

static void row_step(lv_obj_t *row, int dir)
{
   int idx = (int)(intptr_t)lv_obj_get_user_data(row);
   int n   = choices_count(&vkm_settings[idx]);
   int v   = (m.values[idx] + dir + n) % n;
   row_set(row, idx, v);
   cfg_save();
   if (m.host.setting_changed)
      m.host.setting_changed(m.host.ud, vkm_settings[idx].key, v);
}

static void row_cb(lv_event_t *e)
{
   lv_obj_t *row = lv_event_get_target(e);
   if (lv_event_get_code(e) == LV_EVENT_KEY)
   {
      uint32_t k = lv_event_get_key(e);
      if (k == LV_KEY_LEFT)  row_step(row, -1);
      if (k == LV_KEY_RIGHT) row_step(row, +1);
   }
   else
   {
      /* A tap on the left arrow steps back, anywhere else steps on */
      lv_point_t p;
      lv_obj_t *val = lv_obj_get_child(row, 1);
      lv_area_t a;
      lv_indev_get_point(lv_indev_active(), &p);
      lv_obj_get_coords(val, &a);
      row_step(row, p.x < a.x1 + 16 ? -1 : +1);
   }
}

static void page_settings(void)
{
   lv_obj_t *scr  = new_screen("Settings", true);
   lv_obj_t *list = lv_obj_create(scr);
   const char *section = NULL;
   int i;
   lv_obj_remove_style_all(list);
   lv_obj_set_size(list, VKM_WIDTH, VKM_HEIGHT - 32);
   lv_obj_set_pos(list, 0, 32);
   lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
   lv_obj_set_style_pad_hor(list, 8, 0);
   lv_obj_set_style_pad_ver(list, 6, 0);
   lv_obj_set_style_pad_row(list, 4, 0);
   lv_obj_set_scroll_dir(list, LV_DIR_VER);
   lv_obj_set_style_bg_color(list, C_ACCENT, LV_PART_SCROLLBAR);

   for (i = 0; i < vkm_settings_count; i++)
   {
      const vkm_setting *s = &vkm_settings[i];
      lv_obj_t *row, *l;
      if (!(s->systems & m.sys))
         continue;
      if (!section || strcmp(section, s->section))
      {
         section = s->section;
         l = lv_label_create(list);
         lv_label_set_text(l, section);
         lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
         lv_obj_set_style_text_color(l, C_ACCENT, 0);
         lv_obj_set_style_pad_top(l, 6, 0);
      }
      row = lv_button_create(list);
      style_button(row, C_CARD);
      lv_obj_set_size(row, LV_PCT(100), 34);
      lv_obj_set_style_radius(row, 8, 0);
      lv_obj_set_user_data(row, (void*)(intptr_t)i);
      lv_obj_add_event_cb(row, row_cb, LV_EVENT_CLICKED, NULL);
      lv_obj_add_event_cb(row, row_cb, LV_EVENT_KEY, NULL);
      l = lv_label_create(row);
      lv_label_set_text(l, s->label);
      lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
      l = lv_label_create(row);
      lv_obj_set_style_text_color(l, C_DIM, 0);
      lv_obj_align(l, LV_ALIGN_RIGHT_MID, 0, 0);
      row_set(row, i, m.values[i]);
      lv_group_add_obj(m.group, row);
   }
   show_screen(scr);
}

/* ---- Are you sure? ---- */
static bool confirm_is_quit;

static void confirm_cb(lv_event_t *e)
{
   if (!lv_event_get_user_data(e))
   {
      go(VKM_PAGE_MAIN);
      return;
   }
   if (confirm_is_quit)
   {
      if (m.host.quit)
         m.host.quit(m.host.ud);
      m.open = false;
   }
   else
   {
      if (m.host.reset)
         m.host.reset(m.host.ud);
      close_menu();
   }
}

static void page_confirm(bool quit)
{
   lv_obj_t *scr = new_screen(quit ? "Quit" : "Reset", true);
   lv_obj_t *msg = lv_label_create(scr);
   int i;
   confirm_is_quit = quit;
   lv_label_set_text(msg, quit
         ? "Close the game?\nYour in-game save is kept."
         : "Start the game over?\nProgress since your last save is lost.");
   lv_obj_set_style_text_align(msg, LV_TEXT_ALIGN_CENTER, 0);
   lv_obj_align(msg, LV_ALIGN_CENTER, 0, -24);
   for (i = 0; i < 2; i++)
   {
      lv_obj_t *b = lv_button_create(scr), *l;
      style_button(b, i ? C_DANGER : C_CARD);
      lv_obj_set_size(b, 120, 44);
      lv_obj_align(b, LV_ALIGN_BOTTOM_MID, i ? 66 : -66, -24);
      lv_obj_add_event_cb(b, confirm_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
      l = lv_label_create(b);
      lv_label_set_text(l, i ? (quit ? "Quit" : "Reset") : "Cancel");
      lv_obj_center(l);
      lv_group_add_obj(m.group, b);
   }
   show_screen(scr);
}

/* ---- Navigation ---- */
static vkm_page current = VKM_PAGE_MAIN;

static void go(vkm_page page)
{
   current = page;
   lv_group_remove_all_objs(m.group);
   switch (page)
   {
      case VKM_PAGE_MAIN:           page_main(); break;
      case VKM_PAGE_SAVE:           page_slots(true); break;
      case VKM_PAGE_LOAD:           page_slots(false); break;
      case VKM_PAGE_SETTINGS:       page_settings(); break;
      case VKM_PAGE_CONFIRM_RESET:  page_confirm(false); break;
      case VKM_PAGE_CONFIRM_QUIT:   page_confirm(true); break;
   }
}

void vkm_show(vkm_page page) { go(page); }

/* A tap on the bar's back arrow, or B, goes back */
static void back(void)
{
   if (current == VKM_PAGE_MAIN)
      close_menu();
   else
      go(VKM_PAGE_MAIN);
}

void vkm_init(const vkm_host *host, vkm_system sys, const char *title,
      const char *cfg_path)
{
   memset(&m, 0, sizeof(m));
   m.host = *host;
   m.sys  = sys;
   snprintf(m.title, sizeof(m.title), "%s", title);
   snprintf(m.cfg_path, sizeof(m.cfg_path), "%s", cfg_path);
   cfg_load();

   lv_init();
   lv_tick_set_cb(tick_cb);
   m.disp = lv_display_create(VKM_WIDTH, VKM_HEIGHT);
   lv_display_set_color_format(m.disp, LV_COLOR_FORMAT_RGB565);
   lv_display_set_buffers(m.disp, pixels, NULL, sizeof(pixels),
         LV_DISPLAY_RENDER_MODE_DIRECT);
   lv_display_set_flush_cb(m.disp, flush_cb);

   m.touch = lv_indev_create();
   lv_indev_set_type(m.touch, LV_INDEV_TYPE_POINTER);
   lv_indev_set_read_cb(m.touch, touch_cb);
   m.keys = lv_indev_create();
   lv_indev_set_type(m.keys, LV_INDEV_TYPE_KEYPAD);
   lv_indev_set_read_cb(m.keys, keys_cb);
   m.group = lv_group_create();
   lv_indev_set_group(m.keys, m.group);
}

void vkm_open(void)
{
   m.open = true;
   go(VKM_PAGE_MAIN);
}

bool vkm_is_open(void) { return m.open; }

void vkm_frame(uint32_t now_ms, bool touching, int tx, int ty, uint32_t buttons)
{
   uint32_t pressed = buttons & ~m.prev_buttons;
   m.now      = now_ms;
   m.touching = touching;
   m.tx       = tx;
   m.ty       = ty;
   m.prev_buttons = buttons;

   /* Back arrow in the bar */
   if (touching && !m.buttons && ty < 32 && tx < 40 && current != VKM_PAGE_MAIN)
   {
      m.buttons = 1;
      back();
   }
   if (!touching)
      m.buttons = 0;

   if (pressed & VKM_BTN_B)
      back();
   else if (pressed & VKM_BTN_A)     m.key_pending = LV_KEY_ENTER;
   else if (pressed & VKM_BTN_DOWN)  m.key_pending = LV_KEY_NEXT;
   else if (pressed & VKM_BTN_UP)    m.key_pending = LV_KEY_PREV;
   else if (pressed & VKM_BTN_LEFT)
      m.key_pending = current == VKM_PAGE_SETTINGS ? LV_KEY_LEFT  : LV_KEY_PREV;
   else if (pressed & VKM_BTN_RIGHT)
      m.key_pending = current == VKM_PAGE_SETTINGS ? LV_KEY_RIGHT : LV_KEY_NEXT;

   if (m.open)
      lv_timer_handler();
}

const uint16_t *vkm_pixels(void) { return pixels; }

/* ---- Gestures while the game runs ---- */
#define SWIPE_MIN 50 /* pixels up or down to count as a swipe */
vkm_gesture vkm_gesture_update(bool touching, int tx, int ty)
{
   static bool down;
   static int x0, y0, x1, y1;
   (void)x0; (void)x1;
   if (touching)
   {
      if (!down)
      {
         down = true;
         x0 = tx; y0 = ty;
      }
      x1 = tx; y1 = ty;
      return VKM_GESTURE_NONE;
   }
   if (!down)
      return VKM_GESTURE_NONE;
   down = false;
   if (y1 - y0 <= -SWIPE_MIN)
      return VKM_GESTURE_SWIPE_UP;
   if (y1 - y0 >= SWIPE_MIN)
      return VKM_GESTURE_SWIPE_DOWN;
   return VKM_GESTURE_TAP;
}
