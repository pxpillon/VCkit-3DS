# Handoff (2026-12-18)

Read this first in a new session, then `docs/how-it-works.md` (what the code does and why).
Branch: `claude/vigilant-dijkstra-keo4j9` (earlier: `claude/admiring-mayer-hhxkhd`). App 0.7.3+14, VCkit Link 0.2.2.

## Who and how

- Roxy: new to the technical side, Galaxy Tab S7 (no PC), original 3DS (o3ds) with Luma.
- Use the real technical terms (aspect ratio, scaling, bilinear filter...): she knows them, don't dumb them down.
- Short, plain replies. No code blocks for prose. Say what's confirmed vs guessed.
- **Research first** (how it's normally done, better existing tools) before building. She will call you
  out ("research ya dingus") if you guess.
- Document every feature in `docs/how-it-works.md` in the same commit.
- "Hypothetical" = don't build it.
- She is tired of long bug-testing loops: bundle fixes, one test per build, make screens self-explain.
- Never commit ROMs or secrets. Signing key is in GitHub secrets (see `docs/signing.md`).
- VCkit is planned to be free (Roxy, 2026-12-18).
- Scope: VC games + plain ROM files. Not now: real 3DS game CIAs, Checkpoint/Azahar save sync, pictures.

## State

Working on her 3DS: SNES VC CIAs (Snes9x 3DS, matbo87 fork + `proof/snes9x/vckit-autoboot.patch`),
per-game settings, RetroArch save import, VCkit Link listing games + icons.

**Repo is PUBLIC right now** (Roxy flipped it so the 3DS can download builds by QR). Remind her to set it
back to Private (Settings > Danger Zone > Change visibility) when she's done. Claude can't change it
(proxy blocks repo settings writes).

### Game Boy / Color via RetroArch + Gambatte (current focus)

- `proof/gambatte/`: `build.sh`, `vckit-autoboot.patch` (RetroArch `os/ctr/ctr_system.c` +
  `frontend/drivers/platform_ctr.c`), `builds/vckit-gambatte-test.cia` (test build, ID 0xF7C20).
- Built from RetroArch **master 0ef8f84** (stable 1.22.2 doesn't compile with current libctru:
  `gfxTopRightFramebuffers`, `mcuHwcGetBatteryLevel`). Gambatte-libretro c29be25.
- Patch: boots the ROM in `romfs:/vckit/` (test builds: first file in `sdmc:/vckit-test/`); own settings
  `sdmc:/retroarch/vckit.cfg` (sets `g_defaults.path_config`; `-c` doesn't work on 3DS); writes
  `sdmc:/retroarch/vckit-fixed.cfg` every start, passed with `--appendconfig`.
- Test 1.0.9 on her o3ds: ~59 FPS, sound "seamless for the most part", mild stutter. Key finding: master's
  new threaded audio pipeline must stay ON for speed, but `audio_sink_rate_estimation` OFF or music goes
  off-beat. History of each build is in how-it-works.md section 6.
- Closing got faster after 1.0.5 (Roxy confirmed 2026-12-18).
  Tapping the bottom screen crashed once (RetroArch's 3DS bottom-screen touch menu). Startup slow.
- **Test 1.0.10 (2026-12-18): works on her o3ds** (Roxy: "No way it works"; speed same as top screen, no slowdown): game on either screen (tap
  the bottom screen to swap), RetroArch's touch menu off (the tap crash), RetroArch menu on
  L+R+Start+Select. See how-it-works.md section 6. Next after her test: the VCkit menu.
- Colour correction: leave at Gambatte default (her call, it's taste).

### What she wants next: one VCkit menu for every emulator

Roxy's plan (2026-12-18): take the bare emulators (no UI of their own) and build **one VCkit menu** that
both use, looking and working the same; where settings overlap (screen size, filter, volume, save
states...) they are the same settings in the same place.

- Clean on licenses if the menu is **our own code under a permissive licence (MIT or zlib)**: that can be
  linked into both the Snes9x build (non-commercial licence) and the RetroArch build (GPL). Don't copy
  Snes9x 3DS's menu code (`3dsmenu.cpp`/`3dsui.cpp`) or RetroArch's menu code into it.
- Suggested shape (not built, not researched yet): a small C library, e.g. `menu/` in this repo, that draws
  on the bottom screen (citro2d or plain framebuffer) and talks to each emulator through a few hooks:
  pause/resume, save/load state (slot), reset, quit, screenshot for the state preview, and get/set for
  each setting. Each emulator gets a thin adapter (Snes9x: its own state/settings calls; RetroArch:
  `command_event(CMD_EVENT_SAVE_STATE...)` and its settings struct). The emulator's own menu is
  disabled or never opened.
- Per-game files in one easy place, e.g. `sdmc:/3ds/vckit/<TitleID>/` (settings + states), the same layout
  for SNES and GB. In-game saves stay where tablet sync finds them.
- Research first: how other 3DS projects do a shared overlay/menu, and what Snes9x 3DS and RetroArch's 3DS
  port need to hand the bottom screen over.
- Then: GB/GBC builds in the Android app (like SNES).

### Next: own Game Boy runner + Super Game Boy (decided 2026-12-18)

- Drop RetroArch for GB: our own small libretro host (`runner/`, **test 0.1.2: 0.1.1 ran but stuttered badly; 0.1.2 has the menu stubbed out (Roxy: dummy menu until finalised) and on-screen timings to find the cause; 0.1.3 adds a debug log at sdmc:/3ds/vckit/debug.txt that Roxy fetches with ftpd + an FTP app on the tablet and attaches in chat; 0.1.4 fixes what the first log showed: late frames no longer wait a whole extra refresh (RetroArch's way), saves and log written by a background thread. Roxy 2026-12-19: 0.1.4 is smooth 60 FPS, no stutter on o3ds (Sour Crystal). 0.1.5: picture filters to compare (L/R), default sharp bilinear 3x like mGBA 3DS, for the pixel wiggle from 1.67x nearest scaling. 0.1.7: sharp bilinear 2x dropped (3x stays default). 0.1.8: MBC7 tilt cartridge (Kirby Tilt 'n' Tumble) via runner/core-patches/mbc7.patch + 3DS accelerometer: Roxy confirmed it boots and tilting moves Kirby (2026-12-19). 0.1.9: audio pop fix (cc resampler high-pass wrapped past int16; core-patches/cc-resampler-clamp.patch). Still popped (Roxy). 0.1.10: records the last 20 s of core sound to sdmc:/3ds/vckit/sound-last20s.wav, counts jumps/clips, Y while paused switches cc/sinc resampler. 0.1.11: pops traced to Gambatte's high-pass filter being compiled out (huge DC offset); turned back on via core-patches/cc-resampler-highpass-on.patch. Kirby TnT is heavy on o3ds (core 17-24 ms, ~44 late frames/s). Pops fixed on cc (Roxy). 0.1.12: sinc default (sounds better, same speed) with SameBoy-style DC blocker; sound-work profiling to decide on moving sound to core 1 for Kirby's speed. 0.1.13: resampler runs on CPU core 1 (APT_SetAppCpuTimeLimit 45 like Snes9x), sinc x2 volume. Made it worse on o3ds (shared memory bus); 0.1.14 turns it off, adds L/R-while-paused filter switching. Kirby still ~48-52 FPS. 0.1.15: 16-tap blipper bank (generator checked against the 32-tap table first), halves sinc resampler work. It didn't (scan was the cost, still ~3 ms; emulation alone ~16 ms in Kirby gameplay). 0.2.0: one-pass stereo scan (core-patches/sound-sinc-stereo-scan.patch), PC-tested identical output. Kirby ~52 FPS avg with it (resampler ~2 ms). 0.2.1: log splits the emulator's ~16 ms (CPU+memory / picture chip / synthesis, core-patches/time-emulator.patch) to pick the next speed-up. Its picture-chip timer cost ~4 ms/frame itself (0.78 us clock reads x ~2700 LCD::update calls/frame). 0.2.2: timer removed, logs the busiest LCD::update callers (map addresses with runner/builds/vckit-gb-runner-test.elf). Result: ~2400 of the calls are VRAM writes (vramChange); the work is real drawing/CPU emulation, no safe cut found; Kirby stays ~51 FPS on o3ds. Roxy chose compiler-only speedups then stop: 0.2.3 link-time optimisation (CORE_LTO=1 default); 0.2.4 = profile recording build (builds/vckit-gb-runner-pgo-record.cia, writes sdmc:/3ds/vckit/pgo-profile.bin on quit); 0.2.5 = build with CORE_PGO=use from runner/pgo/pgo-profile.bin. 0.2.3 LTO: ~52.2 FPS. 0.2.5 = PGO without LTO (GCC 16.1 lto1 crashes on LTO+profile-use). 0.2.5 Kirby ~57 FPS (frames ~16.3-16.8 ms); PGO is the build default now. After that, Kirby speed is let go (Roxy). Then Super Game Boy. 0.1.6: swipe hitch fixed (screen.txt via background writer); core built with -O3 as a measured experiment (busy scenes were ~18.4 ms/frame = ~51 FPS on o3ds with -O2). If other games need it later: the core itself (~12.7 ms avg, 16-19 ms peaks on o3ds), e.g. -O3 or Snes9x's second-core trick**, see how-it-works.md section 8) that links the Gambatte
  core directly: video (top/bottom + slide), ndsp audio locked to the 3DS refresh (59.83 vs GB 59.73),
  input, saves in RetroArch's format (`<rom>.srm` + `<rom>.rtc`, same folder as now) so tablet sync works.
- GB colorization default: the game's GBC palette (`gambatte_gb_colorization = GBC`).
- Roxy wants **full SGB** (per-screen colours like Pokémon Red/Blue, borders). Gambatte has only static
  SGB palettes; mGBA/SameBoy do full SGB but are too slow on o3ds. Plan: port **GameYob's** SGB code
  (MIT, `platform/common/sgb.cpp`, ~410 lines, github.com/Drenn1/GameYob) onto Gambatte in the runner;
  GameYob is likely what she used before ("SGB Mode: Off / Prefer GBC / Prefer SGB", "SGB Borders").
  Needs a Gambatte change so the game detects an SGB (MLT_REQ / joypad), and raw shade indexes out.

### Networking (paused, she's sick of it)

- Her home router blocks tablet<->3DS traffic on and off (3dsDL's Receive failed too), so Link/QR
  over local Wi-Fi is unreliable. Workaround that works: QR codes to
  `https://raw.githubusercontent.com/pxpillon/VCkit-3DS/<commit sha>/<path>` (repo must be public),
  scanned with **3dsDL** (not FBI). Make a **new QR per build**, using the commit SHA (avoids cache).
- VCkit Wi-Fi (Android local-only hotspot, app 0.7.1+): 3DS sees and joins it (WPA2, 2.4 GHz), error
  003-2002 is just "no internet" (expected). Name/password change every start. Tablet couldn't reach
  the 3DS on it yet (she'd set a manual IP 10.106.148.50; should go back to Auto and retry). Link 0.2.2 +
  app 0.7.3 show diagnostics (network name, searches heard, plain-words errors) but weren't tested.
- Save sync (app 0.7.x) never tested on hardware.

## Build setup (scratchpad tools are gone in a new container; rebuild them)

- 3DS: Docker `devkitpro/devkitarm` (start `dockerd` if needed). bannertool and makerom built on the
  host (bannertool from source; makerom linux_x86_64 from 3DSGuy/Project_CTR releases).
- `companion/build.sh` (VCkit Link) needs `BANNERTOOL=` and `MAKEROM=`; copies the CIA into
  `app/assets/companion/`.
- App: Flutter + Android SDK/NDK; `flutter analyze`, `flutter test`, `flutter build apk --release`.
- Emulator tests: Azahar built from source, headless with Xvfb. Logic only: networking that works there
  can fail on hardware, and it has no DSP firmware (sound falls back to `csnd`).
- RetroArch logs: set `log_to_file = "true"` in `sdmc:/retroarch/vckit.cfg`.
