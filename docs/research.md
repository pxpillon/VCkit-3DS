# Research notes (2026-12-18)

What already exists, and how each VCkit piece is normally done.

## Prior art

| Tool | What it does | Runs on | Notes |
|---|---|---|---|
| NSUI (New Super Ultimate Injector), Asdolo | NES/SNES/GB/GBC/GBA/MD/GG/PCE → CIA | Windows only | Last update beta 28 (2020-08-20). Folded in the older "Ultimate … Injector/Forwarder Maker" tools. |
| Ultimate SNES / GEN-MD Forwarder Maker, Asdolo | Packs a ROM into a RetroArch fork's RomFS | Windows | Same idea as VCkit: emulator reads the ROM from RomFS instead of the SD card. Uses RetroArch cores. |
| PS1 Forwarder Creator, Sakitoshi | RetroArch PCSX-ReARMed forwarders | Windows | N3DS-leaning. |
| Forwarder3-DS, RocketRobz | DS forwarders, built on the 3DS | 3DS | Last update 2021-10-11. Relevant for the DS forwarder phase. |
| cia3ds-android | Decrypts .cia/.3ds on Android | Android | Not an injector, but proves makerom builds and runs on Android. MIT. |
| SocketPunch | Send/install CIAs to FBI | Desktop + Android alpha | Transfer only. |
| qr-lan-share, RetroNAS QR scripts | Serve CIAs on LAN + QR for FBI | PC | Same send method as VCkit. One QR per file. |

**No Android injector/forwarder builder was found.** VCkit fills a real gap.

## Decisions checked against prior art

- **Standalone Snes9x 3DS instead of a RetroArch fork:** the existing forwarder makers use RetroArch.
  Snes9x 3DS (bubble2k16 / matbo87 fork) is the faster o3ds option and is what most people recommend there.
  SuperFX games (e.g. Yoshi's Island) are slow on o3ds with both. Keep standalone.
- **makerom on Android:** cia3ds-android links makerom *into* its JNI library and calls `makerom_main`.
  VCkit instead runs makerom as its own process from the app's native library folder.
  Both are valid. Ours keeps a makerom crash or `exit()` from taking down the app. Keep, verify on device.
- **Sending:** FBI "Receive URLs over the network" listens on port 5000 (confirmed by pyFBI, PC FBI Server).
  QR tools make one code per file, so batch sends should use Receive URLs.

## HOME Menu icon cache (open)

- HOME Menu caches icons in its SD extdata (`Cache.dat` index + `CacheD.dat` bitmaps, ~360 slots).
  It locks them while running.
- **No source confirms that a version bump refreshes a cached icon.** VCkit 0.3+ bumps the version anyway.
  It is harmless, but treat it as a guess until tested.
- Known working fix: the **Cthulhu** homebrew app, "Update HOME Menu icon cache" (replaces outdated entries) or clear + reboot.
  Clearing can remove sdiconhax (old menuhax). Not relevant on modern Luma.
- Options for VCkit: tell users to run Cthulhu after updating an icon, or have the 3DS companion app do the same thing.

## Per-CIA settings (implemented 2026-12-18)

- Prior art: Asdolo's forwarder makers bake a `retroarch.cfg` into each CIA's RomFS and keep saves in
  `sdmc:/retroarch/forwarders/<Title ID>/`. Official VC seems to pick 1:1 mode per launch (hold Start/Select),
  not save it.
- VCkit now does the same: settings live in `sdmc:/3ds/snes9x_3ds/vckit/<Title ID>/` (`settings.cfg`, `game.cfg`).
  Starting choices from the app go in `romfs:/vckit/defaults.txt` with a `Stamp=` line. They are applied on
  first launch and again only when the stamp changes, so in-game tweaks survive same-choice rebuilds.
- Snes9x reads its config files strictly in order, so the app can't write a partial `settings.cfg` itself.
  Hence the separate `defaults.txt`.
- Saves stay in Snes9x's normal `saves/` folder (shared with the plain Snes9x app).
- Tested in Azahar (built from source): separate folders per title ID, starting choices applied, tweak kept on
  relaunch, new choices re-applied after rebuild. Azahar draws this Snes9x garbled (known, see matbo87 README).

## Save import (implemented 2026-12-18)

- Format: RetroArch's Snes9x core saves `RETRO_MEMORY_SAVE_RAM` as a raw `.srm`, sized
  `(1 << (SRAMSize + 3)) * 128` (libretro/snes9x `retro_get_memory_size`). Snes9x 3DS
  `CMemory::LoadSRAM` uses the same size and also skips a 512-byte header. So the file moves as-is.
  Other RetroArch cores go through the same frontend save path (likely fine, not checked one by one).
- Snes9x 3DS reads `<RootDir>/saves/<ROM name>.srm`. RetroArch names saves after the opened
  file (the zip's name for zipped games), so the app looks for both names.
- Where the app looks: next to the ROM, `RetroArch/saves` (+ one level of core folders), and
  `Android/data/com.retroarch*/files/saves` (usually unreadable on Android 11+). Manual pick always works.
- How it lands: `romfs:/vckit/save.srm` + `save.txt` (`Stamp=` CRC). On start, if the stamp is
  new, the save is written to a temp file, the old `.srm` and any `.auto.frz` (auto-resume state,
  which would restore the old SRAM) are renamed `.bak`, then the temp file is moved in.
  `vckit/<TitleID>/save.applied` records the stamp, so rebuilds with the same save never overwrite progress.
- Azahar tests: import with backup of old save + auto state; relaunch keeps progress; rebuild with a
  different save imports it and backs up the progress. All passed.
- Not used: SaveSync / RetroSync (need a self-hosted server; no snes9x_3ds support). FTP push to ftpd
  is a possible later two-way option.

## 3DS companion: VCkit Link (step 1, 2026-12-18)

- Over FTP only title IDs are visible: installed titles under `Nintendo 3DS/<ID0>/<ID1>/title` are
  encrypted per console (3dbrew SD Filesystem). A 3DS app can list titles (`AM_GetTitleList`) and read
  each one's SMDH through `ARCHIVE_SAVEDATA_AND_CONTENT` (same as FBI's title list), so it shows names and icons.
- Discovery like 3dslink: the phone broadcasts, the 3DS answers by unicast (no multicast lock needed on Android).
- Tested in Azahar: discovery, `/titles`, SMDH icon decode (48x48 RGB565, 8x8 tiles in Z-order) all work.

## App signing (Android)

- Android refuses updates signed with a different key ("App not installed").
- Standard practice: one long-lived keystore (25+ years), backed up offline, given to CI through
  encrypted secrets (base64 keystore + passwords), never committed in plain form.
- VCkit now does this: GitHub Actions signs release APKs with the key from repo secrets (see signing.md).
  It's the same key the first APKs used, so updates install over them.

## Super Game Boy in Gambatte (implemented 2026-12-18, runner 0.2.6)

- **Already done better elsewhere:** `pokemon-speedrunning/gambatte-core` (the Gambatte BizHawk uses, GPLv2
  like ours) has a complete SGB in `libgambatte/src/mem/sgb.cpp`: packets, PAL01-PAL12, PAL_SET/PAL_TRN,
  ATTR_BLK/LIN/DIV/CHR/SET/TRN, MASK_EN, MLT_REQ, CHR_TRN/PCT_TRN borders with the fade, SGB sound through
  a SNES SPC emulator. We ported that instead of GameYob's `sgb.cpp` (the earlier plan): same design, but
  gambatte-core's is written for Gambatte already and is newer.
- **What it needs that we don't have:** gambatte-core runs the real SGB boot ROM, which sends the
  cartridge header to the SNES (command 0xF1); the SNES ignores games whose header lacks the SGB flag.
  We have no boot ROM (copyrighted), so the port reads the two header bytes itself. The start-up CPU
  registers for an SGB are from Pan Docs ("Power Up Sequence": C=0x14, E=0x00, F=0x00, H=0xC0, L=0x60).
- **Left out:** SGB sound (needs the SPC700 + DSP emulated; costly on an o3ds, few games), the SGB's own
  built-in borders and 32 menu palettes (Nintendo's SNES-side data), border tiles drawn over the Game Boy
  area (rare), save states.
- **How other emulators colour the SGB picture (checked in their source, 2026-12-19):**
  - gambatte-core and SameBoy (`Core/sgb.c`, `GB_sgb_render`): the picture chip writes a shade (0-3) per
    pixel into a buffer; at the end of the frame one pass turns shades into colours with the attribute map.
    This is what our port does (0.2.7 log: ~2.75 ms a frame on an o3ds, in two passes).
  - mGBA (`src/gb/renderers/software.c`): no extra pass. Its renderer already looks up a palette for every
    pixel when it writes a line out; in SGB mode it just picks the palette from the attribute map once per 8
    pixels, so the colouring is almost free.
  - Switching: mGBA turns borders on/off at once (`enableSGBBorder`), but its model (GB / SGB / GBC) is read
    when the game starts: changing it restarts the game, like ours. mGBA also has a "Super Game Boy Color"
    model (`GB_MODEL_SCGB`: a Game Boy Color with the SGB border around it; no real console did this).
  - For us: mGBA's way would mean editing Gambatte's picture chip code, the hottest code in the core (it
    would lose the Kirby PGO profile until a new recording, and both background and sprite pixels need it).
    The safer step is a single, faster pass in sgb.cpp.
- **Confirmed vs guessed:** the SGB logic was tested on PC with made-up packets (palettes, attribute
  blocks, mask, multiplayer ID, tile/border transfers, header check). Not yet tested with a real game.

## WonderSwan (next console, research 2026-12-19; Beetle Cygne chosen, wsrunner 0.1.0)

Roxy wants WonderSwan next: it ran badly on her o3ds (most likely RetroArch's Beetle Cygne).

- **Beetle Cygne** (Mednafen WonderSwan, libretro, GPLv2, plain C in today's version): GameTechWiki lists it at ~30-50 fps on an o3ds,
  ~58 on a New 3DS. In our own runner it would lose RetroArch's overhead and get PGO like Gambatte did
  (+10% there), but 30-50 -> 60 is a bigger gap than that.
- **NitroSwan** (FluBBa / Fredrik Ahlström, github.com/FluBBaOfWard/NitroSwan, V0.7.8, updated 2026-12):
  WonderSwan / Color / Crystal emulator for the DS. Its CPU (ARMV30MZ) and video/sound (Sphinx) are hand-written
  ARM assembly, made for a 67 MHz DS; the o3ds's ARM11 runs ARM code like that and is ~4x faster. Its graphics
  are drawn by the DS's 2D tile hardware, which the 3DS doesn't have, so a 3DS port needs a new picture
  renderer (the CPU core can stay). It has a B&W palette option for mono games.
  - **Licence: not clear.** Only the shared GUI library (`source/Shared`) has an MIT licence. The CPU, video and
    cartridge parts have no licence file, and their headers say "All rights reserved". Using them in VCkit
    needs the author's permission (or a licence added). Ask FluBBa before building anything on it.
  - It can already be tried on a 3DS through DS mode (TWiLight Menu++): that shows how fast its core is
    without any porting.
- **Chosen (Roxy, 2026-12-19): Beetle Cygne**, in our own host (`wsrunner/`, how-it-works.md section 9). Clear
  licence, already builds for the 3DS (`platform=ctr` in its Makefile). NitroSwan stays an idea source only
  (no code copied or translated), and Roxy doesn't want to contact its author for now.
- **What Beetle's source showed (commit 4b01295), used in the host:** frame rate 3072000 / (159 x 256) = 75.47 Hz;
  picture 224x144, RGB565 when the host accepts it; rotation through RETRO_ENVIRONMENT_SET_ROTATION, or turned in
  software if the host says no; the ROM header's vertical flag is read by Mednafen upstream but switched off in
  Beetle; the 60Hz mode (5 frames in 4 refreshes) is RetroArch's default but off in the code; frameskip follows the
  host's audio buffer status callback; save memory is the cartridge EEPROM or SRAM; mono palettes are applied per
  line from a 16-entry table, so they change at once.
- **Other options seen:** SwanGBA (FluBBa's GBA version), DualSwan / WonDerS (old DS emulator).
- **Other bases looked at as "translate and shrink" candidates** (GameTechWiki's table; licences there are partly
  garbled): ares (ISC, cycle-accurate, heavy C++), Mesen2 (GPLv3, accurate, heavy C++), StoicGoose (MIT, C#,
  Windows), Cygne / Oswan (2002-era, Cygne GPL; Beetle Cygne is its descendant). The accurate ones are built for
  PCs and would need far more speed work than Beetle; StoicGoose would be a full rewrite from C#.
  Plan: Beetle Cygne in the runner first (a libretro core, like Gambatte: days, not weeks), profile on the
  o3ds, then speed up the slow parts with our own code, using ideas learned from NitroSwan.

## Sources

- NSUI: https://www.gamebrew.org/wiki/New_Super_Ultimate_Injector_3DS
- Forwarder makers: https://gbatemp.net/threads/release-ultimate-gen-md-forwarder-maker-for-3ds.454972/ , https://gamebrew.org/wiki/Ultimate_SNES_Forwarder_Maker_3DS , https://gamebrew.org/wiki/PS1_Forwarder_Creator_3DS
- Forwarder3-DS: https://www.gamebrew.org/wiki/Forwarder3-DS
- cia3ds-android: https://github.com/Hinoaaaaaf212/cia3ds-android
- SocketPunch / injector list: https://www.gamebrew.org/wiki/List_of_3DS_PC_utilities
- FBI network install: https://gamebrew.org/wiki/PC_FBI_Server_3DS , https://github.com/XIAZY/pyFBI/
- QR tools: https://github.com/retronas/retronas/wiki/3DS-QR-codes , https://awesome.ecosyste.ms/projects/github.com%2Ffoofootheguy%2Fqr-lan-share
- Snes9x 3DS on o3ds: https://gamebrew.org/wiki/SNES9x_3DS , https://github.com/matbo87/snes9x_3ds
- Icon cache: https://3dbrew.org/wiki/Special:MobileDiff/8040 , https://gamebrew.org/wiki/Cthulhu_3DS , https://gbatemp.net/threads/tutorial-clear-3ds-icon-cache-useful-for-universal-inject-generator-users.427993/
- App signing: https://developer.android.com/studio/publish/app-signing , https://bitrise.io/guides/android-keystore , https://dev.to/supersuman/build-and-sign-android-apps-using-github-actions-54j
- SGB: https://github.com/pokemon-speedrunning/gambatte-core (libgambatte/src/mem/sgb.cpp, initstate.cpp) , https://gbdev.io/pandocs/SGB_Functions.html , https://gbdev.io/pandocs/Power_Up_Sequence.html , https://github.com/mgba-emu/mgba (src/gb/renderers/software.c, src/gb/core.c) , https://github.com/LIJI32/SameBoy (Core/sgb.c)
- WonderSwan: https://github.com/FluBBaOfWard/NitroSwan , https://gamebrew.org/wiki/NitroSwan_DS , https://emulation.gametechwiki.com/index.php/WonderSwan , https://docs.libretro.com/library/beetle_cygne/

## GBA in AGB_FIRM: can VCkit add a menu? (2026-12-19, research only)

- GBA Virtual Console games run in **AGB_FIRM**: the 3DS boots a different firmware and the game runs on
  the built-in GBA hardware (the ARM7), not in an emulator. The normal 3DS system isn't running, which is why
  there is no HOME menu in those games.
- **open_agb_firm** (profi200, GitHub) is an open-source replacement that runs as a FIRM with full hardware
  access. Its settings are a `config.ini` (scaler, colour correction profiles, gamma, contrast, brightness,
  saturation, button remapping, border for 1:1, save-type override menu at start). It has no in-game menu.
  Its README lists hardware limits: **no save states** ("very difficult to implement because no direct
  hardware access"), sound aliasing (a hardware bug), sleep mode not fully done.
- So a VCkit menu *inside* official AGB_FIRM games: not realistic (we can't run our code there).
  A menu in open_agb_firm: maybe, since its 3DS-side code (ARM11) draws the GBA picture and reads the
  buttons, so it could draw an overlay and change picture/colour/button settings live. Not checked: whether
  the GBA side can be paused while a menu is open. Save states stay out either way.
- The other road is an emulator (mGBA in a runner, like GB / WS) where a full menu and save states work,
  but GBA emulation is heavy on an o3ds.

## Old 3DS second core (syscore) for the WonderSwan runner (2026-12-19)

The question: can drawing move to the o3ds's second CPU core, so it stops pushing the V30 emulator out of
core 0's caches (WS 0.1.11: Kerorican's V30 is ~9 ms slower in drawn frames) and runs in parallel?

Confirmed from source code:
- **matbo87's Snes9x 3DS** (our SNES base) calls `APT_SetAppCpuTimeLimit(45)` on the o3ds and runs threads on core 1
  (`device3DS.secondaryCore`): sound mixing, MSU streaming, save writing (`source/3dsutils.cpp`, `3dssound.cpp`). On the
  New 3DS it uses core 2 with no limit.
- **bubble2k16's emus3ds** (PicoDrive / TemperPCE / VirtuaNES 3DS) calls `APT_SetAppCpuTimeLimit(30)` and runs the sound
  mixing thread on core 1 (`src/3ds/3dssound.cpp`). PicoDrive's release notes: the second core emulates the YM2612 FM
  chip, and the screen is drawn on the main core.
- None of the emulators checked draws on core 1.

From forums and wikis (not verified):
- Core 1 on the o3ds is capped at ~30% for apps (some say up to 80% works for .3dsx, others report hard locks above 30);
  the kernel preempts an app thread on core 1 once it uses up its share.
- Azahar (emulator) doesn't enforce the core-1 limit, so timings must be checked on hardware.

What that means for a design:
- Fine-grained hand-offs between the cores (catch-up style, waiting for core 1 mid-frame) are risky: core 1 can be
  preempted for a while, and core 0 would sit waiting.
- The usual safe pattern is a **render thread fed by a log** (as in Dolphin's GPU thread, PCSX2's MTGS, DuckStation's GPU
  thread). Core 0 emulates and records every video write (port or video RAM) with its line number. Core 1 keeps its own
  copy of the video state and RAM and replays the log line by line while drawing, so each line is exact. Core 0 never
  waits. If core 1 falls behind, a frame isn't drawn, but the game doesn't slow down.
- Budget: Kerorican's drawing is ~6 ms a frame; at a 30-45% cap, core 1 can draw roughly 50-75 frames a second at best.

## 75 Hz WonderSwan on the 60 Hz 3DS screen (judder), researched 2026-12-19

The WonderSwan runs at ~75.47 Hz and the 3DS top screen at 59.83 Hz, so at full speed 4 frames have to fit into
~3.2 refreshes: some frames are never shown and motion judders. Options:

1. **Run the top LCD at ~75 Hz.** The display controller (PDC0, GSP registers `0x400400`+) sets the timing.
   fastboot3DS (derrekr, `source/arm11/hardware/gfx.c`, `setupDislayController`) programs the top screen with
   horizontal total **450** (reg 0x00; active pixels 209-449 = 240) and vertical total **413** (reg 0x24; 400
   active lines). Refresh = pixel clock / (450 x 413), so the pixel clock is ~11.12 MHz.
   exsilium/3ds-d2 issue #84 (closed Nov 2026) changed the vertical total to 494 with `GSPGPU_WriteHWRegs` and got a
   measured 50.01 Hz top screen on a New 3DS. That's the only retiming example found, and it only went slower.
   Nothing found has tried a rate above 60 Hz, or tried an old 3DS.
   For 75.47 Hz: vertical total can't drop below the 400 active lines (it would need ~327), so the line must get
   shorter: horizontal total ~357 instead of 450 (blanking 117 clocks instead of 210, sync/porch registers moved
   to match). Whether the panel accepts a ~26% faster line rate is unknown. Out-of-spec timing on an LCD usually
   gives a garbled or blank picture, not damage, but that can't be promised. A test would need an automatic
   switch back (like a PC monitor mode change) and a measured refresh rate (VBlank count per second).
   Azahar ignores this register, so it can only be tested on hardware.
2. **Frame blending at 60 Hz:** mix the two WonderSwan frames that fall into each refresh. The 3DS GPU can mix
   two textures almost for free, but the core must draw every frame. Looks smoother, with some ghosting.
3. **Leave it:** what most emulators do on a mismatched screen (there's no WonderSwan-specific fix found in
   Mednafen/ares docs; the MinUI WonderSwan audio-stutter report blames 75 Hz but is only an anecdote).

Speed: options 1 and 2 both need every frame drawn. At 75 Hz the budget is 13.25 ms per frame. 0.2.1 drawn
frames: Kerorican 14.65 ms on average (needs ~10% faster; its heavy frames ~19 ms), Klonoa 13.53 ms (~2% faster).
So the screen test can be done now, but smooth 75 Hz for Kerorican also needs more speed (drawing code, or the
second core).

Sources: github.com/exsilium/3ds-d2/issues/84; github.com/derrekr/fastboot3DS (gfx.c). 3dbrew.org (GPU external
registers) wasn't reachable from the build session.

## Faster V30: what exists (researched 2026-12-19)

**NitroSwan** (Fredrik "FluBBa" Ahlström, github.com/FluBBaOfWard/NitroSwan, v0.7.8 Dec 2026): a WonderSwan /
Color emulator for the Nintendo DS(i)/3DS (runs in DS mode, e.g. from TWiLight Menu++). Written mostly in ARM
assembly, on the DS's ARM9 (67 MHz on DS, 133 MHz in DSi/3DS TWL mode): 2-4x slower clock than the o3ds ARM11
(268 MHz). Its todo list names only a handful of games as slow (60-68 fps of 75: Mingle Magnet, Nazo Ou Pocket,
Puyo Puyo Tsuu, Side Pocket, Time Bokan); Klonoa is listed only in another section. It has "Allow Refresh Change"
(sets the DS screen to the WonderSwan's rate) and optional CPU speed hacks (idle-loop skipping, SpeedHacks.s).
- Its CPU core **ARMV30MZ** (github.com/FluBBaOfWard/ARMV30MZ, v0.8.12): a NEC V30MZ interpreter in ARM32 assembly
  (~145 KB source), "all opcodes should behave pretty much like the real deal", cycle timing close to hardware;
  needs memory/IO hooks (`cpuReadMem20`, `v30ReadPort`...). Also used by SwanGBA (GBA, 16.8 MHz ARM7).
- **No licence file** in either repo, and none found in the sources: by default that means all rights reserved.
  Using its code in VCkit would need the author's permission (contacts in its README). Reading it for ideas
  is a different matter from copying.
- What it shows: a WonderSwan can run at full speed on far weaker ARM chips. Our C interpreter at ~270 cycles per
  instruction is the outlier, not the 3DS.

**DOSBox dynrec on ARM (8086 family):** the GP2X ARM backend was ~45-55% faster than its simple interpreter
(vogons / pyra-handheld threads, ~2009); other platforms got 4-6x. A dynarec also needs executable memory: on the
3DS that's `svcControlProcessMemory` with MEMOP_PROT (as ScummVM's 3DS plugin loader does), which works under
Luma for homebrew with the right access.

Options, least to most work: try NitroSwan itself in DS mode (no work, loses VCkit's per-game CIAs); ask the author
for permission to use ARMV30MZ in the runner (glue to Beetle's memory/IO, check on PC under qemu-arm); write our
own faster interpreter using the same known techniques (threaded dispatch, registers kept in ARM registers, flags
from the ARM's own flags); a dynarec (biggest).
