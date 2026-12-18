# One VCkit menu: which settings overlap (research, 2026-12-18)

This compares the settings in Snes9x 3DS (matbo87 fork, `source/3dssettings.h`) with
RetroArch 3DS (master 0ef8f84: `configuration.c`, `gfx/drivers/ctr_gfx.c`) plus the Gambatte
core options (`libgambatte/libretro/libretro_core_options.h`). Nothing is built yet.

## Shared: the same setting in both (goes in the VCkit menu once)

| VCkit setting | Snes9x 3DS | RetroArch 3DS |
|---|---|---|
| Game screen (top / bottom) | `GameScreen` | VCkit's patch (1.0.10, `ctr_gfx.c`) |
| Shape: Original / 4:3 (TV) / Fill screen | `ScreenStretch` (1:1, 4:3, CRT, fit, full) | `aspect_ratio_index` |
| Size: Whole steps / As big as fits | `ScreenStretch` 1:1 vs fit | `video_scale_integer` |
| Smoothing (bilinear), **default Off** | `ScreenFilter` (sharp, smooth, balanced) | `video_smooth` |
| 3D | `Intensity3D`, `Disable3DSlider` | `video_3ds_display_mode` (3D, 2D 400px, 2D 800px) |
| Volume | `Volume` | `audio_volume` |
| Show FPS | `ShowFPS` | `fps_show` |
| Save state slot | `CurrentSaveSlot` (1 to 5) | `state_slot` |
| Auto save state on close | `AutoSavestate` | `savestate_auto_save` / `_load` |
| State picture | `SaveStateScreenshots` | `savestate_thumbnail_enable` |
| Border picture: On / Off (the picture is picked in the app) | `GameOverlay`, `GameScreenBg` | `input_overlay` (master's ctr driver draws them) |
| Circle Pad as D-Pad | `BindCirclePad` | `input_player1_analog_dpad_mode` |
| Button mapping | `ButtonMapping` | input remap file |
| Turbo buttons | `Turbo` | `input_turbo_*` (Gambatte also has `gambatte_turbo_period`) |
| Hotkeys (menu, fast forward, quick save/load, screenshot) | `ButtonHotkeys` | `input_*` hotkey binds |
| Audio buffer | `AudioBuffer` | `audio_latency` |

## Set up in the app, changed in the menu (Roxy, 2026-12-18)

- The app picks the **border picture** and packs it in the CIA, and sets each game's **starting
  choices** (shape, size, smoothing...), as it already does for SNES (`defaults.txt`).
- On the 3DS the menu can change them per game; the border can be turned on or off there.
- Smoothing starts **off** everywhere (sharp pixels).

## Only one emulator has it (the menu shows it only for that system)

- **SNES only:** game on the bottom screen (`GameScreen`), crop / overscan, scanlines, frame skip, force 60 FPS, palette fix, Mode 7 filter,
  enhanced resolution (512px), MSU-1 volume, RetroAchievements, themes/fonts.
- **Game Boy only (Gambatte):** GB colours/palette, GBC colour correction (left at default), frame
  blending (`gambatte_mix_frames`), hardware mode (GB/GBC/GBA), boot logo, link cable.
- **Leave out of the menu:** RetroArch's 3DS bottom-screen touch menu (it crashed once), rewind
  (too slow on an o3ds), shaders (the 3DS has none), updater, file browser.

## Notes

- RetroArch's `video_3ds_lcd_bottom` only turns the bottom screen's backlight on or off
  (`ctr_set_bottom_screen_enable`, a `gsp::Lcd` call). The game is always drawn on the top screen.
  Putting a GB game on the bottom screen would need a change to RetroArch's 3DS video driver.
  Roxy wants it (2026-12-18). No existing option or fork does it (searched).
- How it could work (not built): in `ctr_frame`'s normal path (`gfx/drivers/ctr_gfx.c`, the
  `GPU_SetViewport(... drawbuffers.top.left ...)` before the game's `GPU_DrawArray`), draw into
  `drawbuffers.bottom` with the bottom screen's scale vector instead, and keep the bottom-screen
  touch menu from drawing over it. The bottom screen is 320x240, so a GB picture (160x144) fits
  at 1x, or about 1.66x when stretched to full height. Master already draws to the bottom screen for
  multi-screen cores (`ctr_views_draw`), so the pieces exist. The VCkit menu would then go on the
  top screen, as Snes9x does with its "second screen".

- Snes9x's "balanced" filter has no match in RetroArch. The menu can offer sharp/smooth for both
  and keep "balanced" as an extra for SNES.
- Names differ per emulator. The menu uses plain choices (Original, 4:3 (TV), Fill screen; Whole
  steps, As big as fits) and each adapter turns them into its own values.
- Not yet checked: whether RetroArch's bottom-screen menu can be switched off cleanly, and how each
  emulator hands over the bottom screen (next research step).
