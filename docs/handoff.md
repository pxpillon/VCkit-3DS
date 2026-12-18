# Handoff (2026-12-18)

Read this first in a new session, then `docs/how-it-works.md` (what the code does and why).
Branch: `claude/admiring-mayer-hhxkhd`. App 0.7.3+14, VCkit Link 0.2.2.

## Who and how

- Roxy: new to the technical side, Galaxy Tab S7 (no PC), original 3DS (o3ds) with Luma.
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
- Open: closing is very slow (save-on-exit/history turned off in 1.0.5+; she never reported if it helped).
  Tapping the bottom screen crashed once (RetroArch's 3DS bottom-screen touch menu). Startup slow.
- Colour correction: leave at Gambatte default (her call, it's taste).

### What she wants next

Each VCkit emulator gets its own stripped menu with QoL (save states, video settings, etc.), with
settings in easy-to-find per-game folders. Agreed direction so far (not built):
- Can't reuse Snes9x 3DS's menu in RetroArch: Snes9x license is non-commercial, RetroArch is GPL; and
  the menu code is tied to Snes9x.
- Instead: restyle RetroArch's own 3DS bottom-screen menu (bottom_assets, picture files) to look like the
  SNES VC games with our own art; fix its crash; trim RetroArch's menu with the `menu_show_*`,
  `quick_menu_show_*`, `settings_show_*` keys to Resume / Save State / Load State / Restart / Close +
  Video, Audio, Controls, Gambatte options. Per-game folder like `sdmc:/3ds/vckit/<TitleID>/`
  (settings + states); in-game saves stay shared for sync. She hadn't confirmed this plan yet.
- Then: GB/GBC builds in the Android app (like SNES).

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
