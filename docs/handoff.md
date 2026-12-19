# Handoff (2026-12-19)

Read this first in a new session, then `docs/how-it-works.md` (what the code does and why; section 8 is
the Game Boy runner, with every test build and what its log showed).
Side branch `claude/ws-fast-v30`: own fast V30 core experiment (0.2.7+); main stays on 0.2.6.
Branch: `claude/confident-rubin-by4enc` (has all of `claude/dreamy-ritchie-nji41j` plus WS 0.1.6-0.2.6). App 0.7.3+14, VCkit Link 0.2.2,
GB runner 0.2.8 (Super Game Boy; seamless SGB / GBC / GB colour switch), WonderSwan runner 0.2.6 (`wsrunner/`).

## Who and how

- Roxy: new to coding but knows emulator terms. Galaxy Tab S7 (no PC), original 3DS (o3ds) with Luma.
- Use the real technical terms (aspect ratio, scaling, bilinear filter, resampler...). Don't dumb them down.
- Short, plain replies. No code blocks for prose. Say what's confirmed vs guessed.
- **Research first** (how it's normally done, a working example, better existing tools) before building,
  even for a single flag. "When u dont know, try to research n avoid guessing."
- Document every feature in `docs/how-it-works.md` in the same commit.
- "Hypothetical" = don't build it.
- Bundle fixes, one test per build, make screens self-explain.
- Never commit ROMs or secrets. Signing key is in GitHub secrets (see `docs/signing.md`).
- VCkit is free. Scope: VC games + plain ROM files only.
- **Repo is PUBLIC** so QR downloads work. Remind her to set it back to Private when she's done
  (Settings > Danger Zone > Change visibility; Claude can't change it).

## Direction (Roxy, 2026-12-19)

**One default emulator per console.** For each console: take the raw emulator core, run it in our own
small host (like `runner/` for Game Boy), smooth out its edges for the o3ds (speed, sound, frame pacing),
and ship that as VCkit's main emulator for that console. Test each one on her o3ds the way we did with
Gambatte: debug log -> find the real cause -> fix -> new QR build.

- Game Boy / Color: **Gambatte in `runner/`**: done enough to ship (see below).
- SNES: currently Snes9x 3DS (matbo87 fork) as its own app, not in our runner (see "SNES" below).
- **WonderSwan: Beetle Cygne in `wsrunner/`** (Roxy chose it, 2026-12-19). 0.1.0 built, waiting for her first
  log: 75 Hz paced exactly (hidden frames not drawn), vertical games turned from the header, SELECT turns,
  27 mono palettes on A while paused. Next: speed work from the log. NitroSwan = ideas only (no licence for its
  core; Roxy doesn't want to contact its author). See how-it-works.md section 9.
  0.1.0 tested: menus full speed; gameplay Kerorican (colour) ~75-80% speed, Klonoa (mono) ~93%, slow motion when
  behind (fixed in 0.1.1). 0.1.1: pacing by real refreshes, direct memory access, faster line renderer, sound
  timing. 0.1.2: game list for several test games (X while paused changes game), one log + WAV per game in
  `sdmc:/3ds/vckit/ws-logs/`. 0.1.2 logs: game speed right, picture choppy (28-50 new pictures a second in gameplay). 0.1.3 = measuring
  build (ARM11 hardware counters, emulator counts, time per layer): ~3 ms short per refresh; hidden frames
  cost 8 ms for only ~5,400 V30 instructions (unexplained). 0.1.4: drawing changes ~neutral; the V30 CPU is
  ~8 ms a frame. 0.1.5: V30 interpreter overhead cut (DoOP inlined, inline interrupt check / reads / RAM
  writes), -25% instructions on PC. 0.1.5 logs: Kerorican 43.7, Klonoa 46.6 new pictures/s (best yet, still ~2 ms short).
  0.1.6 (PGO record build + Y-to-save benchmark spot) recorded fine. **0.1.7 = PGO use build from that recording
  (`wsrunner/pgo/ws-pgo-profile.bin`), built, waiting for her test**: she saves a benchmark spot (Y) in each game,
  restarts, and sends the logs + `bench-results.txt`. 0.1.7 benchmarked: Kerorican 21.5 ms per refresh (drawing ~17 ms
  at her spot!), Klonoa 15.1 ms. 0.1.8 (same without PGO) measured: PGO gains only 1-2%, kept. 0.1.9 (drawing breakdown) tested: at Kerorican's spot, 10 of the 17 ms
  of drawing is NOT drawing code but cache thrashing between the line renderer and the V30 (line-by-line alternation).
  0.1.10 = catch-up rendering (`core-patches/w-catchup.patch`, PC-checked identical on 500 test ROMs): **slower on
  hardware** (Kerorican 23.1 ms per refresh vs 21.4). 0.1.11 (measuring) confirmed: Kerorican's V30 is ~9 ms slower in drawn
  frames (cache eviction, mostly I-cache); catch-up can't batch because the game writes tile data all frame. 0.1.12 (catch-up removed, drawing at -Os): worse, -Os to be dropped.
  **New explanation: Kerorican has a 2-frame rhythm and the benchmark's drawn frames always land on its heavy half**
  (how-it-works.md section 9 "0.1.12 results"). If confirmed, the real problem is V30 speed, not caches. 0.1.13 (two-pass benchmark) **confirmed it**: heavy frames 9,698 V30
  instructions, light 1,930. Kerorican real cost: V30 ~8.4 ms a frame + drawing 7.7 ms; ~17.4 of 16.72 ms per refresh.
  Next: V30 speed (how-it-works.md section 9 "0.1.13 results"). Lazy flags dropped (flags already stored lazily, ~3% at best).
  **0.1.14 (tested: Kerorican 17.38 -> 16.87 ms per refresh, V30 ~7% faster; Klonoa 15.06, unchanged):** heavy frames spend ~1/3 of their time waiting for instructions (16 KB I-cache vs a
  77 KB + 53 KB interpreter). New patch `v30-tight`: one copy, the 110 hottest opcodes (99% of her 0.1.6 recording, read back
  with gcov) in the loop, the rest in `DoOP_cold`; 0 of 500 PC ROMs differ. Interpreter now has no PGO (profile no longer
  matches); 0.1.15 = PGO record build (done, her new profile is in wsrunner/pgo/). 0.2.0 = use build from it: Kerorican 17.00 ms (worse than 0.1.14's 16.87; V30 loop grew 55 -> 70 KB from GCC's tracer), Klonoa 14.97. 0.2.1 = same + -fno-tracer for v30mz.c (61 KB): **Kerorican 16.45 ms, Klonoa 14.76 ms per refresh: both keep up. Speed fine-tuning stopped; 0.2.1 is the base. Judder research done (research.md "75 Hz WonderSwan"). 0.2.2 = 0.2.1 + top screen refresh-rate test (Up while paused): registers as expected, but no rate was applied (picker D-pad only). 0.2.3 = test fixed: **the o3ds top LCD runs at 65 / 70 / 75.4 Hz** (horizontal total 414 / 385 / 357, measured 65.02 / 69.80 / 75.33 Hz; how-it-works.md section 9 "0.2.3 result"). 0.2.4 = 75 Hz mode (Down while paused, per game refresh.txt). She reported big stutters in screen transitions (since several builds): V30 busy 4x more there, catch-up of up to 4 frames made it jump. **0.2.5 = catch-up capped at 2 frames per refresh + `sdmc:/3ds/vckit/send-to-claude.zip` written at every game close (logs + settings; she gets it via 3dsDL in the browser: ask for that file, not folders). Waiting for her test.** Result: transitions shorter hitches (loops 40-45 ms, was 67-80); zip works. 75 Hz mode not good yet (30-35% frames not drawn): needs drawn frames < ~12 ms. Next big item: V30 speed (dynarec or rewritten interpreter), her call. 0.2.6 = safety fix: HOME menu ran slow after 75 Hz (closing from HOME woke the app, ONRESTORE hook turned 75 Hz back on); timing now reset from constants on every revert, at start and at exit. NitroSwan on her o3ds: choppy, or full speed but not smooth with refresh change (likely frameskip). Then: drawing speed for Kerorican (~10% needed at 75 Hz). If yes: 75 Hz mode (needs every frame drawn: Kerorican needs ~10% more speed, Klonoa ~2%). If no: frame blending.** PC test tools:
  `wsrunner/pctest/run.sh`.
  **Screen idea, after the speed work (Roxy agreed to do speed first):** a 75 Hz game on the 60 Hz 3DS screen judders even at
  full speed (every 4th refresh skips a frame). Options: research whether the 3DS LCD timing can be set to 75 Hz (unconfirmed;
  TWiLight Menu++ ran the DSi screen at 75 Hz), or frame blending as the safe fallback. Later: lazy flags. Idea: give the GB runner the same per-game logs.
- Other consoles: not started. Research first which core is the usual best choice on o3ds.

**Super Game Boy (0.2.6, built, waiting for Roxy's test):** she cares about the **colours** (per-screen
palettes like Pokémon Red/Blue). **Borders are a separate thing**: their own option, **on by default**
(X while paused). Ported from gambatte-core's SGB (BizHawk's Gambatte, GPLv2), not GameYob: see
how-it-works.md section 8 "Super Game Boy" and research.md. No SGB sound. Only SGB games *without* a GBC
mode run as SGB by default. 0.2.7 tested OK on her o3ds (Pokémon Red, border, restarts). 0.2.8: A while
paused cycles colours SGB / GBC / GB instantly (SGB keeps running behind; only GBC-mode games going to/from
SGB restart), and the colouring is one faster pass. Roxy mainly cares that switching is seamless.

## Game Boy runner (`runner/`), current state

Our own libretro host with the Gambatte core (gambatte-libretro c29be25) linked in. No RetroArch.
Test build: `runner/builds/vckit-gb-runner-test.cia` (title ID 000400000F7C2100, "VCkit GB Test"); it plays
the first ROM in `sdmc:/vckit-test/` (she swaps files there to test other games).

On her o3ds (confirmed):
- Normal-speed GB/GBC games: smooth 60 FPS, no stutter (Pokémon / Sour Crystal).
- Kirby Tilt 'n' Tumble (double speed in every frame): ~57 FPS average, dips of ~5 frames; tilt works
  (MBC7 cartridge + accelerometer). Speed work is **finished** (Roxy: let it go). What was tried, kept or
  dropped is in how-it-works.md section 8.
- Sound: no pops (Gambatte's high-pass filter was compiled out; turned back on). Sinc resampler is the
  default (she prefers it), with a DC blocker and x2 volume.

Controls:
- Tap the bottom screen: pause / resume (the pause screen is a dummy for now; the real VCkit menu comes later).
- Swipe up/down: move the game between screens (slide animation).
- L/R: picture filter (sharp bilinear 3x default, nearest, bilinear, integer). In tilt games L/R set the
  tilt level while playing, and switch the filter while paused.
- Paused: Y = cc/sinc resampler, START+SELECT = quit.

Debug: `sdmc:/3ds/vckit/debug.txt` (and `debug-old.txt`), plus `sound-last20s.wav` on quit. Roxy fetches
them with ftpd + an FTP app on the tablet and uploads them in chat. The log has per-second frame timing
and an "emulator split per frame" line.

Build (`runner/build.sh`):
- Pins Gambatte, applies `runner/core-patches/*.patch` in name order: MBC7, cc high-pass on + clamp,
  sound profiling hooks, 16-tap sinc table, one-pass stereo scan, emulator timing.
- Builds the core with **-O3 and profile-guided optimisation**: `CORE_PGO=use` is the default and reads
  `runner/pgo/pgo-profile.bin`, a recording of ~4 min of Kirby on her o3ds. That took Kirby from ~52 to
  ~57 FPS.
- LTO + PGO together crashes devkitARM's GCC 16.1, so `use` turns LTO off.
- If Gambatte or the patches change, the profile no longer matches (GCC warns about a mismatch). Then
  make a new recording: `CORE_PGO=record` build, she plays and quits with START+SELECT, sends
  `sdmc:/3ds/vckit/pgo-profile.bin`, and it goes into `runner/pgo/`.
- Version comes from `VERSION` in build.sh (CIA micro version max 15). Next is 0.2.9.
- Release steps: build, copy `out/vckit-gb-runner-test.cia` (+ `build/vckit-runner.elf`) to `runner/builds/`,
  commit, push, check the raw download is byte-identical, make a QR to
  `https://raw.githubusercontent.com/pxpillon/VCkit-3DS/<commit sha>/runner/builds/vckit-gb-runner-test.cia`
  (she scans it with **3dsDL**, not FBI), send the QR image.

Still to do for GB:
- The real VCkit menu (replace the dummy pause screen): shared design in `docs/menu-design.md` and
  `docs/menu-settings.md` (aspect ratio, scaling, filter, overlays, combos, per-game settings).
- GB/GBC builds from the Android app (like SNES): proper per-game CIAs instead of the test build.
- Super Game Boy: test 0.2.8 on hardware (Pokémon Red/Blue: colours per screen, border, ~2.4 s fade,
  log line "Super Game Boy per frame"). Check Kirby's FPS didn't drop (a few core functions lost
  their PGO profile; if it did, record a new profile).
- Saves are in RetroArch's format and folder (`<rom>.srm`), so tablet sync finds them.

## SNES

Working on her 3DS: SNES VC CIAs (Snes9x 3DS, matbo87 fork + `proof/snes9x/vckit-autoboot.patch`),
per-game settings, RetroArch save import, VCkit Link listing games + icons. Under the new direction
it may later move into a runner like GB. Research first whether Snes9x's 3DS-specific speed work
(it uses the second core) can be kept that way.

## Older / paused

- `proof/gambatte/`: the earlier GB attempt through RetroArch 3DS (works, but replaced by `runner/`).
- Networking (paused, she's sick of it): her router blocks tablet<->3DS traffic on and off, so Link and
  QR over local Wi-Fi are unreliable. QR codes to raw.githubusercontent.com work (repo must be public).
  VCkit Wi-Fi hotspot and save sync were never fully tested on hardware. Details in how-it-works.md 3-5.

## Build setup (scratchpad tools are gone in a new container; rebuild them)

- 3DS: Docker `devkitpro/devkitarm` (start `dockerd` if it's not running). bannertool built from source
  (carstene1ns/3ds-bannertool, cmake), makerom built from source (3DSGuy/Project_CTR: `make -C makerom deps`
  then `make -C makerom`). Downloading prebuilt binaries got blocked by the session's safety check. Then
  `MAKEROM=... BANNERTOOL=... runner/build.sh`.
- `companion/build.sh` (VCkit Link) needs `BANNERTOOL=` and `MAKEROM=`; copies the CIA into
  `app/assets/companion/`.
- App: Flutter + Android SDK/NDK; `flutter analyze`, `flutter test`, `flutter build apk --release`.
- QR codes: `python3 -c "import qrcode; qrcode.make(URL).save(...)"`.
