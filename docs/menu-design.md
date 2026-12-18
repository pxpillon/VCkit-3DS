# One VCkit menu: how to build it (research, 2026-12-18)

Not built yet. The settings list is in `docs/menu-settings.md`.

## How the two emulators draw their menus today

- **Snes9x 3DS** draws its menu with the CPU, pixel by pixel, straight into the 3DS screen memory
  (`gfxGetFramebuffer` in `3dsui.cpp`/`3dsmenu.cpp`). The game itself uses the GPU (citro3d). While the
  menu is open, the game is paused and the menu runs its own loop.
- **RetroArch 3DS** draws its menu (RGUI) with the CPU into a picture in memory, and the video driver
  shows that picture with the GPU (`ctr_draw_menu_texture` in `gfx/drivers/ctr_gfx.c`).

Both already do "draw the menu as a picture with the CPU, then show it". That is the shared shape.

## Plan

1. **The menu draws into a picture in memory** (a pixel buffer, 400x240 or 320x240), never to the
   screen itself. It knows nothing about Snes9x, RetroArch or the GPU. Licence: our own code, MIT.
2. **Each emulator gets a thin adapter** that:
   - shows that picture on whichever screen the game isn't on (Snes9x: copy into the
     framebuffer as its menu does; RetroArch: as a texture, as RGUI is shown);
   - passes buttons and touches to the menu;
   - does what the menu asks: pause/resume, save/load state, reset, quit, read/change a setting.
3. **The game is paused while the menu is open**, so the menu can use the CPU freely. That matters
   on the old 3DS.
4. **The same code also builds on a PC.** It can then save each menu screen as an image, so Roxy
   can see and comment on the look before any 3DS build.

## Which UI library

| | Licence | What it is | Fit |
|---|---|---|---|
| **LVGL** | MIT | Full GUI for small devices: buttons, sliders, lists, touch scrolling, animations, fonts | Best look and touch support. Proven on 3DS by `deltabeard/3ds-lvgl` (draws with the CPU into the 3DS screen, plus a PC version). Bigger (a few hundred KB). |
| Nuklear | MIT / public domain | Mid-size immediate-mode GUI, has a pure-CPU backend (`nuklear_rawfb.h`) | Works, plainer look, touch is basic. |
| microui | MIT | Tiny immediate-mode GUI, bring your own drawing | Too bare: we'd write the text and drawing ourselves. |

**Leaning LVGL**: it handles touch and smooth lists out of the box, and looks closest to a real
console menu. Still to check: that a current LVGL (9.x) builds with today's devkitARM (3ds-lvgl is
from 2022, LVGL 8), its size in the CIA, and how fast it draws on an o3ds.

## Files on the SD card (same for SNES and GB)

`sdmc:/3ds/vckit/<TitleID>/`: `menu.cfg` (the shared settings), save states and their pictures.
In-game saves stay where they are now, so tablet sync still finds them.

## Decided (Roxy, 2026-12-18)

- **Tap the bottom screen: opens the menu**, whichever screen the game is on (only the bottom
  screen is a touchscreen, so "tap the free screen" can't work when the game is on the bottom).
- **Swipe on the bottom screen: moves the game.** Swipe up = game to the top screen, swipe down =
  game to the bottom screen. Told apart from a tap by how far the touch moves. No buttons, so it
  never clashes with a game. Each game's settings can add a button combo for it as well.
- **Every emulator VCkit ships can show its game on either screen.** Where an emulator can't
  (RetroArch could not before 1.0.10), VCkit's build of it adds it, as `ctr_gfx.c` does for RetroArch.
- **The move is animated**: the game picture slides between the screens (about a third of a
  second). Costs almost nothing: the GPU draws the same picture a bit further over each frame.
- Considered and dropped: hold to swap (swipe is quicker and says where the game goes), L + R / L + Down (game buttons), the Circle Pad (Snes9x uses it as the
  D-pad by default).

## Open questions

- How to pause RetroArch cleanly from our menu (its own menu uses the runloop's menu state).
