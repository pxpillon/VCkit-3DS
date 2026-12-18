/* PC preview: draws each menu page and saves it as a picture (PPM), so the
 * look can be checked before any 3DS build. Usage: preview <out-dir> <snes|gb> */
#include "../vckit_menu.h"
#include <stdio.h>
#include <string.h>

static uint16_t fake_pic[VKM_SLOTS][160 * 144];

/* Slots 1 and 3 hold a state; their picture is a made-up "game" */
static bool slot_info(void *ud, int slot, char *date, int len,
      const uint16_t **pic, int *w, int *h)
{
   int x, y;
   (void)ud;
   if (slot != 0 && slot != 2)
      return false;
   for (y = 0; y < 144; y++)
      for (x = 0; x < 160; x++)
      {
         int g = ((x / 8 + y / 8 + slot) & 1) ? 20 : 12;
         if (y > 110) g = 8;                       /* ground */
         if ((x - 60 - slot * 10) * (x - 60 - slot * 10) + (y - 70) * (y - 70) < 150) g = 4; /* hero */
         fake_pic[slot][y * 160 + x] = (uint16_t)((g / 2) << 11 | g << 5 | (g / 3));
      }
   *pic = fake_pic[slot];
   *w = 160;
   *h = 144;
   snprintf(date, len, slot ? "12/17/2026  9:41 pm" : "12/18/2026  3:02 pm");
   return true;
}

static void save_ppm(const char *dir, const char *name)
{
   char path[512];
   const uint16_t *px = vkm_pixels();
   FILE *f;
   int i;
   snprintf(path, sizeof(path), "%s/%s.ppm", dir, name);
   f = fopen(path, "wb");
   fprintf(f, "P6\n%d %d\n255\n", VKM_WIDTH, VKM_HEIGHT);
   for (i = 0; i < VKM_WIDTH * VKM_HEIGHT; i++)
   {
      unsigned char rgb[3];
      rgb[0] = (px[i] >> 11 & 31) * 255 / 31;
      rgb[1] = (px[i] >> 5 & 63) * 255 / 63;
      rgb[2] = (px[i] & 31) * 255 / 31;
      fwrite(rgb, 1, 3, f);
   }
   fclose(f);
}

static uint32_t now;
static void frames(int n, bool touch, int x, int y, uint32_t b)
{
   while (n--)
      vkm_frame(now += 16, touch, x, y, b);
}
static void press(uint32_t b) { frames(1, false, 0, 0, b); frames(3, false, 0, 0, 0); }

int main(int argc, char **argv)
{
   vkm_host host;
   const char *dir = argc > 1 ? argv[1] : ".";
   bool gb = argc > 2 && !strcmp(argv[2], "gb");
   memset(&host, 0, sizeof(host));
   host.slot_info = slot_info;
   vkm_init(&host, gb ? VKM_SYS_GB : VKM_SYS_SNES,
         gb ? "Pokemon Crystal" : "Super Mario World", "/tmp/vkm-preview.cfg");
   remove("/tmp/vkm-preview.cfg");

   vkm_open();
   frames(10, false, 0, 0, 0);
   save_ppm(dir, "1-main");
   press(VKM_BTN_RIGHT);                     /* D-pad: focus moves to "Save state" */
   frames(10, false, 0, 0, 0);
   save_ppm(dir, "2-main-dpad");
   vkm_show(VKM_PAGE_SAVE);  frames(10, false, 0, 0, 0); save_ppm(dir, "3-save");
   vkm_show(VKM_PAGE_LOAD);  frames(10, false, 0, 0, 0); save_ppm(dir, "4-load");
   vkm_show(VKM_PAGE_SETTINGS); frames(10, false, 0, 0, 0); save_ppm(dir, "5-settings");
   /* Scroll the settings list with a touch drag */
   frames(2, true, 160, 200, 0);
   {
      int y;
      for (y = 200; y > 40; y -= 8)
         frames(1, true, 160, y, 0);
   }
   frames(40, false, 0, 0, 0);
   save_ppm(dir, "6-settings-scrolled");
   vkm_show(VKM_PAGE_CONFIRM_QUIT); frames(10, false, 0, 0, 0); save_ppm(dir, "7-quit");
   return 0;
}
