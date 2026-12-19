# One VCkit menu: which settings overlap (research, 2026-12-18)

This compares the settings in Snes9x 3DS (matbo87 fork, `source/3dssettings.h`) with
RetroArch 3DS (master 0ef8f84: `configuration.c`, `gfx/drivers/ctr_gfx.c`) plus the Gambatte
core options (`libgambatte/libretro/libretro_core_options.h`). Nothing is built yet.

## Shared: the same setting in both (goes in the VCkit menu once)

| VCkit setting | Snes9x 3DS | RetroArch 3DS |
|---|---|---|
| Game screen (top / bottom) | `GameScreen` | VCkit's patch (1.0.10, `ctr_gfx.c`) |
| Aspect ratio: Original / 4:3 / Stretch | `ScreenStretch` (1:1, 4:3, CRT, fit, full) | `aspect_ratio_index` |
| Scaling: Integer / Fit | `ScreenStretch` 1:1 vs fit | `video_scale_integer` |
| Bilinear filter, **default Off** | `ScreenFilter` (sharp, smooth, balanced) | `video_smooth` |
| 3D | `Intensity3D`, `Disable3DSlider` | `video_3ds_display_mode` (3D, 2D 400px, 2D 800px) |
| Volume | `Volume` | `audio_volume` |
| Show FPS | `ShowFPS` | `fps_show` |
| Save state slot | `CurrentSaveSlot` (1 to 5) | `state_slot` |
| Auto save state on close | `AutoSavestate` | `savestate_auto_save` / `_load` |
| State picture | `SaveStateScreenshots` | `savestate_thumbnail_enable` |
| Overlay: On / Off (the image is picked in the app) | `GameOverlay`, `GameScreenBg` | `input_overlay` (master's ctr driver draws them) |
| Circle Pad as D-Pad | `BindCirclePad` | `input_player1_analog_dpad_mode` |
| Button mapping | `ButtonMapping` | input remap file |
| Turbo buttons | `Turbo` | `input_turbo_*` (Gambatte also has `gambatte_turbo_period`) |
| Hotkeys (menu, fast forward, quick save/load, screenshot) | `ButtonHotkeys` | `input_*` hotkey binds |
| Audio buffer | `AudioBuffer` | `audio_latency` |

## Set up in the app, changed in the menu (Roxy, 2026-12-18)

- The app picks the **overlay image** and packs it in the CIA, and sets each game's **starting
  choices** (aspect ratio, scaling, filter...), as it already does for SNES (`defaults.txt`).
- On the 3DS the menu can change them per game; the overlay can be turned on or off there.
- Bilinear filtering starts **off** everywhere.

## Only one emulator has it (the menu shows it only for that system)

- **SNES only:** game on the bottom screen (`GameScreen`), crop / overscan, scanlines, frame skip, force 60 FPS, palette fix, Mode 7 filter,
  enhanced resolution (512px), MSU-1 volume, RetroAchievements, themes/fonts.
- **Game Boy only (Gambatte):** GB colorization (`gambatte_gb_colorization`: "GBC" = the palette a real
  Game Boy Color picks for that game, e.g. red for Pokémon Red; "SGB" = that game's Super Game Boy
  palette, one fixed palette only). Real Super Game Boy (runner 0.2.6, `sgb.patch`): SGB games without
  a GBC mode run as SGB, with per-screen colours; **SGB border** on/off is its own setting, on by default. Default GBC, Roxy 2026-12-18; Gambatte's own default is off), GBC colour correction (left at default), frame
  blending (`gambatte_mix_frames`), hardware mode (GB/GBC/GBA), boot logo, link cable.
- **Game Boy colours, planned (Roxy, 2026-12-18; not built, the menu comes first):**
  - The menu offers the colour palettes per game: Gambatte's built-in ones (`gambatte_gb_colorization`
    "internal": the GB / GBC / SGB named palettes, e.g. "GBC - Blue", "SGB - 1A") and custom ones.
  - **One "Colours" setting, no separate console setting (Roxy, 2026-12-18):** SGB / GBC / GB in one toggle.
    SGB = Super Game Boy colours; GBC = the game's own GBC colours (GBC-mode games) or the GBC palette (GB
    games); GB = the original grey shades (plus the palettes above). Instant where the console stays the same:
    for SGB games, keep the SGB running in the background from the start (a game only looks for an SGB at
    boot), so SGB / GBC palette / GB just change how the frame is coloured. Only a GBC-mode game going to or
    from SGB needs a different console, so that one step restarts the game by itself (a Game Boy Color and a
    Game Boy are different hardware; a save state can't carry over).
    Built in the test runner 0.2.8 (A while paused); the menu will take it over.
  - **Later idea (Roxy, 2026-12-19): switch palettes seamlessly, and pick your own colours mid-game while
    paused.** Fits the 0.2.8 design: the picture is drawn as 12 slots (background, sprites 0, sprites 1 x 4
    shades) and coloured at the end of each frame, so changing a slot's colour shows on the next frame. A picker
    would edit those 12 colours and save them as a palette file (Gambatte's .pal format) in the palette folder.
    Not built.
  - **Palette folder, later:** Gambatte already looks for custom palettes in `<system>/palettes/`, i.e.
    `sdmc:/retroarch/cores/system/palettes/` for the runner: first `<ROM file name>.pal`, then
    `<header title>.pal`, then `default.pal` (`libretro.cpp`, the "custom" colorization). The files are text,
    one colour per line (`Background0=`... `Sprite1_`... `Window`..., Gambatte's .pal format). Idea: an easier
    folder such as `sdmc:/3ds/vckit/palettes/` that the menu lists, so palettes can just be dropped in.
- **Leave out of the menu:** RetroArch's 3DS bottom-screen touch menu (it crashed once), rewind
  (too slow on an o3ds), shaders (the 3DS has none), updater, file browser.

## What the test runners have now (written down 2026-12-19)

Roxy: "write down our current per-emulator options so we won't forget what is toggleable and emulator
specific vs universal menu toggles. I want the universal menu to be clean between emulators." Today these
are pause-screen buttons in the test runners. In the full version they become menu entries.

**Rule for the menu:** an entry goes in the shared part only if every emulator has it and it means the same
thing. Anything else goes in a "<console> options" page that only shows for that console. Each runner turns
the shared choices into its own core's values (an adapter), so the shared page never shows core names.

### Shared (both runners have it, same meaning)

| Setting | GB runner (Gambatte, `runner/`) | WS runner (Beetle Cygne, `wsrunner/`) | Saved |
|---|---|---|---|
| Game screen, top / bottom | swipe up / down | swipe up / down | whole app (`screen.txt`) |
| Picture filter: sharp bilinear, nearest, bilinear, integer 1x | L / R while paused (sharp bilinear is 3x) | L / R while paused (sharp bilinear is 2x: 3x of 224 px doesn't fit the 512 px texture) | per game (`filter.txt`) |
| Pause | tap the bottom screen | tap the bottom screen | - |
| Save and quit | START + SELECT while paused | START + SELECT while paused | - |
| Saves (in-game save memory) | automatic, RetroArch's folder | automatic, RetroArch's folder | - |
| Debug log + last 20 s of sound | `sdmc:/3ds/vckit/debug.txt` | per game, `sdmc:/3ds/vckit/ws-logs/` (0.1.2) | - |

The menu shows the filter by name ("Sharp bilinear") and each runner picks its own scale.

### Game Boy only (GB runner 0.2.8)

- **Colours: SGB / GBC / GB** (A while paused, instant). Planned as one "Colours" entry (see above).
- **Super Game Boy border on / off** (X while paused, SGB games only). Default on.
- **Sound resampler: sinc (32 kHz) / cc (65 kHz)** (Y while paused). Test-only; the menu should probably
  keep one (sinc, Roxy's pick) and not offer this.
- **Tilt** (MBC7 cartridges such as Kirby Tilt 'n' Tumble): the 3DS accelerometer, on by itself for those
  games. No setting yet; a sensitivity / re-centre entry could go here later.
- Answered on purpose but not offered: frame blending (`gambatte_mix_frames`), GBC colour correction,
  hardware mode (Auto), boot logo (off).

### WonderSwan only (WS runner 0.1.2)

- **Mono palette** (A / B while paused, black-and-white games only; 27 of the core's palettes). Per game.
  Planned to become the shared "Palette" entry (below).
- **Turn the screen** (SELECT in game) for vertical games; starts from the cartridge header.
- **Benchmark spot** (Y while paused, 0.1.6): test builds only, a speed-measuring tool, not a menu entry.
- **Game list / change game** (X while paused): test builds only. A game CIA has one game, so the full
  version doesn't need it.
- **Audio filter** (`wswan_sound_low_pass`, the core's low-pass filter "to soften the sometimes harsh
  chiptunes"): off now. Roxy (2026-12-19): an option for the full version, not the test runner.
- Answered on purpose but not offered: buttons follow the turn (`rotate_keymap` auto), 16-bit colour,
  frame skip (driven by our pacing), 60 Hz mode off (we pace 75 Hz), language English, owner name from the
  3DS profile.

### Shared palettes for black-and-white games (Roxy's idea, 2026-12-19; planned, not built)

Game Boy (non-colour games) and WonderSwan mono games can share one "Palette" entry and one palette folder.
How the two work today (checked in the code):

- **Game Boy (Gambatte):** 4 shades, and a palette has 12 colours (4 for the background, 4 each for the two
  sprite palettes), as in Gambatte's `.pal` files.
- **WonderSwan (Beetle Cygne):** 16 grey levels (a game picks 8 of them for its shade table). A palette is only
  2 colours, darkest and lightest; `WSwan_SetMonoPalette` (gfx.c) fills the 16 levels in a straight line
  between them. Several of its 27 are Game Boy looks already (`gb_dmg`, `gb_pocket`, `gb_light`).

Plan: one VCkit palette = 4 colours, dark to light (optionally 12, GB-style).
- Game Boy: used as is (the same 4 for background and sprites, or all 12 if the file has them).
- WonderSwan: a small core change makes the 16 levels follow a curve through the 4 colours (levels 0, 5, 10,
  15 = the 4 colours, the rest blended between neighbours) instead of a straight line between 2. The core's
  2-colour palettes still work (their middle colours are just the blend).
- Sprite colours (GB's extra 8) have nothing to map to on the WonderSwan (its sprites use the same grey
  levels), so only the 4 background colours carry over.
- The menu shows "Palette" in the shared part, only for black-and-white games; colour games hide it.

### Not in any runner yet, but planned for the shared menu

Save states, volume, show FPS, button mapping, Circle Pad as D-Pad, overlay on / off, aspect ratio
(see the "Shared" table at the top: those came from Snes9x 3DS and RetroArch).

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
- Names differ per emulator. The menu uses one set of choices (Original, 4:3, Stretch; Integer, Fit) and each adapter turns them into its own values.
- Not yet checked: whether RetroArch's bottom-screen menu can be switched off cleanly, and how each
  emulator hands over the bottom screen (next research step).

## Screen refresh-rate test (Up while paused, 0.2.2): test builds only

Tries faster refresh rates on the top screen (65, 70, 75.4 Hz) to see if the o3ds LCD accepts them. Left / Right
picks a rate, A tries it, A again keeps it, B goes back to normal and leaves. Without the second A it goes back to
normal after 10 seconds by itself. The bottom screen shows the measured rate.

## 75 Hz screen (Down while paused, 0.2.4)

Runs the top screen at ~75 Hz, the WonderSwan's own rate, so motion is smooth (no judder). Saved per game in
`refresh.txt`. If the emulator can't keep up, a picture is shown twice now and then; the game's speed and music
stay right. Turns off by itself when the game closes, on HOME and when the lid is closed.
