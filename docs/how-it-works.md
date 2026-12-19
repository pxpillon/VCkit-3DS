# How VCkit works (code guide)

What each part of the code does, and why it was built that way. For what other tools do and the
sources behind each choice, see [research.md](research.md). For app signing, see [signing.md](signing.md).

## The big picture

```
 Tablet (VCkit app)                                   3DS
 ──────────────────                                   ───
 ROM + art + settings + save
        │  bannertool + makerom (run on the tablet)
        ▼
   game.cia  ── QR code / FBI push ──►  FBI or 3dsdl installs it
                                         │
                                         ▼
                                    HOME Menu icon → patched Snes9x
                                    boots the ROM packed inside the CIA

 My 3DS tab  ◄──── Wi-Fi (UDP + HTTP) ────  VCkit Link (companion app)
```

Three pieces:

1. **The game CIA.** A patched Snes9x 3DS emulator with one ROM packed inside it. It has its own
   icon, banner, name and title ID, and starts straight into the game, like Virtual Console.
2. **The VCkit app** (Android, Flutter). It scans your ROMs, builds the CIA on the tablet, and
   sends it to the 3DS.
3. **VCkit Link** (3DS, C). A small app that lets the tablet see what's on the 3DS.

## Repository map

| Folder | What's in it |
|---|---|
| `app/` | The VCkit Android app (Flutter/Dart). |
| `app/assets/templates/snes9x/` | The emulator "template": the patched Snes9x (`snes9x.elf`), its `app.rsf` and base romfs. The app adds a ROM and art to this for every game. |
| `app/assets/companion/` | A copy of VCkit Link's CIA and its version, so the app can send it by QR. |
| `app/android/app/src/main/jniLibs/arm64-v8a/` | makerom and bannertool compiled for Android, plus the C++ library they need. |
| `companion/` | VCkit Link source (`source/main.c`), build script and a prebuilt CIA. |
| `proof/snes9x/` | How the emulator template is built: `build.sh` (full build), `vckit-autoboot.patch` (all our emulator changes), `inject.sh` (a per-game build on a PC, the same steps the app runs). |
| `proof/android/` | `build-tools.sh`: cross-compiles makerom and bannertool for Android. |
| `wsrunner/` | The WonderSwan runner: our libretro host (`source/main.c`) with Beetle Cygne linked in (section 9). |
| `.github/workflows/android.yml` | Builds, tests and signs the APK on GitHub. |

## 1. The game CIA

### What's inside

| Part | Comes from | Why |
|---|---|---|
| Code (`.elf`) | matbo87's Snes9x 3DS fork + our patch | It's the fastest SNES emulator on an old 3DS. bubble2k16's original no longer compiles with current libctru. |
| `romfs:/vckit/<rom>.sfc` | Your ROM | The emulator reads it from inside the CIA, so the game needs no files on the SD card. |
| `romfs:/vckit/defaults.txt` | Starting video settings (optional) | See "Starting settings" below. |
| `romfs:/vckit/save.srm` + `save.txt` | An imported save (optional) | See "Save import" below. |
| Icon/name (SMDH), banner (BNR) | Made by the app with bannertool | What the HOME Menu shows. |
| Title ID `00040000` + unique ID | Picked by the app | Every game needs its own ID, or installs would replace each other. |

### The emulator patch (`proof/snes9x/vckit-autoboot.patch`)

All changes are in `source/3dsmain.cpp`. Snes9x otherwise runs unchanged.

- **`vckitDetect()`** runs once at startup:
  - It looks for a ROM in `romfs:/vckit/`. If there isn't one, this is a plain Snes9x and nothing below happens.
  - It reads `defaults.txt` and `save.txt` while romfs is open.
  - It finds this CIA's title ID (`APT_GetProgramID`) and makes the per-game folder
    `sdmc:/3ds/snes9x_3ds/vckit/<TitleID>/`.
  - It carries over settings from older VCkit versions (0.2/0.3 named the file after the ROM), and
    starts `game.cfg` from plain Snes9x's settings for that ROM, if any.
  - It decides whether starting settings need applying, and imports a packed save (see below).
- **Settings paths.** `settingsGetGlobalConfigPath` and `settingsGetGameConfigPath` point to the
  per-game folder in a VC build.
  - **Why:** plain Snes9x keeps one global `settings.cfg`. Every VC game would share it, so a
    screen change in Super Mario RPG changed Yoshi's Island too. That was the bug in VCkit 0.1.
- **`vckitApplyDefaults()`** writes the starting choices (screen, stretch, filter) into the settings.
  Then it records the stamp in `defaults.applied`.
- **`vckitAutoBoot()`** loads the packed ROM and goes straight to the game instead of the file menu.
  It also skips Snes9x's update check.
- **`vckitImportSave()`** puts an imported save in place (see below).

### Files a VC game uses on the SD card

| Path | What |
|---|---|
| `3ds/snes9x_3ds/vckit/<TitleID>/settings.cfg` | This game's "global" Snes9x settings. |
| `3ds/snes9x_3ds/vckit/<TitleID>/game.cfg` | This game's per-game Snes9x settings. |
| `3ds/snes9x_3ds/vckit/<TitleID>/defaults.applied` | Stamp of the last starting settings applied. |
| `3ds/snes9x_3ds/vckit/<TitleID>/save.applied` | Stamp of the last imported save. |
| `3ds/snes9x_3ds/saves/<rom name>.srm` | The game's save. This is the normal Snes9x save folder, shared with plain Snes9x. |
| `….srm.bak`, `savestates/<rom>.auto.frz.bak` | Backups made when a save is imported. |

### Stamps: why rebuilding doesn't undo your changes

Starting settings and imported saves both carry a `Stamp=` number: a checksum of their contents.
The 3DS applies them only when the stamp differs from the one it last applied.

- Rebuild with the **same** choices or save: the stamp is the same, so your in-game changes and
  progress are left alone.
- Pick **new** choices or a different save: the stamp changes, so they're applied once.

### Starting settings

- **Why a separate file:** Snes9x reads its `.cfg` files line by line in a fixed order (`fscanf`).
  The app can't write half a settings file, so it writes `defaults.txt` and the emulator merges it in.

### Save import

- **Format:** RetroArch's Snes9x core and Snes9x 3DS both store a save as a plain copy of the cartridge's
  save memory, of the same size. So the file moves over as-is. Snes9x also skips a 512-byte header if
  there is one.
- **How it lands, safely:**
  1. The save is first written to a temporary file.
  2. Only if that worked, the old `.srm` becomes `.srm.bak`.
  3. Any auto-resume state is also set aside as `.bak`. Loading it would put the old save back in memory.
  4. The temporary file is renamed into place.

  A failed copy never costs you the current save.

## 2. The VCkit app (`app/lib/`)

### Running makerom and bannertool on Android

- They are compiled for Android (`proof/android/build-tools.sh`) and shipped as `libmakerom.so` and
  `libbannertool.so`.
- **Why the `lib….so` names:** Android only lets apps run files from their native library folder, and
  it only unpacks files named like libraries there. `useLegacyPackaging` / `extractNativeLibs`
  make sure they're unpacked.
- `MainActivity.kt` tells Dart where that folder is (method channel `vckit/native`).
- `builder.dart` starts them as separate processes, with `LD_LIBRARY_PATH` set so they find `libc++_shared.so`.
  - **Why separate processes:** a crash or `exit()` inside makerom can't take the app down with it.

### Files

| File | What it does |
|---|---|
| `main.dart` | Starts the app; three tabs: Games, My CIAs, My 3DS. |
| `app_state.dart` | Shared state: settings (ROM folder, IPs), the game list, built CIAs, the web server. It also unpacks the bundled VCkit Link CIA. |
| `core/roms.dart` | Finds games: scans a folder, including inside `.zip` files. It reads zips as a stream, so big zips don't fill memory. It also turns file names into clean titles ("Super Mario RPG - Legend of the Seven Stars (USA)" → title + subtitle). |
| `core/art.dart` | Draws the 48×48 icon and 256×128 banner with Flutter's canvas. It makes a VC-style banner with a system/year plate, or uses your own picture. |
| `core/builder.dart` | Builds a CIA (steps below). It also picks title IDs and version numbers. |
| `core/start_settings.dart` | The starting video settings and their `defaults.txt` + stamp. |
| `core/saves.dart` | Finds RetroArch saves for a game, checks their size, and makes the save stamp. |
| `core/library.dart` | Built CIAs: `<id>.cia` + `<id>.json` (details) + `<id>.png` (icon), in the app's own folder. |
| `core/sender.dart` | The little web server FBI downloads from, and "push to FBI". |
| `core/link.dart` | Talks to VCkit Link: finds the 3DS, reads its game list, decodes icons, reads and writes saves. |
| `core/save_sync.dart` | Save sync: compares the two copies, remembers the last sync, keeps the history, copies. |
| `ui/*.dart` | The screens. |

### Building a CIA (`CiaBuilder.build`)

1. Copy the emulator template out of the app's assets (only when the template changed).
2. Read the ROM, take its checksum (CRC32), and pick a unique ID.
3. Make a romfs folder: template files + the ROM + `defaults.txt` / `save.srm` if chosen.
4. bannertool: icon + names → `icon.smdh`; banner picture + sound → `banner.bnr`.
5. makerom: elf + romfs + icon + banner → `.cia`, with the unique ID, a product code, and the version.
6. Save it in the library, and remove older builds of the same game.

### Title IDs (`pickUniqueId`)

- The ID is based on the ROM's checksum, in the range `0xC0000`–`0xEFFFF`, so the same game always
  gets the same ID and a rebuild installs over the old one.
- If two different games land on the same number, the second moves to the next free ID. The library
  remembers which ROM has which ID.
- Builds from before checksums were saved are matched by ROM file name, so they keep their ID.
- **Why that range:** it's away from the IDs homebrew usually uses. The hand-made test CIAs used
  `0xF7C0x`, and VCkit Link uses `0xF7C10`.

### Version numbers (`versionFor`)

- Each rebuild of a game gets the next version (1.0.0, 1.0.1, …).
- **Why:** installers and the HOME Menu treat a higher version as an update. It might also help refresh a
  cached icon, but that's unconfirmed.

### Sending to the 3DS

- **QR code:** the app runs a small web server (ports 8080–8089) that only serves `.cia` files from
  its own library folder. The QR code holds the download link, and FBI or 3dsdl scans it.
- **Push to FBI:** connects to FBI's "Receive URLs" screen (port 5000). It sends a 4-byte length plus the
  links, then waits for FBI's one-byte "done".
- **Note:** FBI deletes a game before reinstalling it, so its icon moves on the HOME Menu. 3dsdl updates
  in place.

### Finding saves (`findSaves`)

- It looks next to the ROM, in `RetroArch/saves` (and one level of core folders), and in RetroArch's
  `Android/data` folders. Android 11+ usually blocks other apps from reading those last ones, which is
  why "Pick a save file" exists.
- It matches both the ROM's name and the zip's name, because RetroArch names a save after the file it opened.

## 3. VCkit Link (`companion/source/main.c`)

### How the tablet finds the 3DS

1. The tablet sends `VCKIT?` by UDP broadcast to port 17501.
2. VCkit Link answers `VCKIT! 17500 <api version>` straight back to the tablet.
3. "Type address" is the fallback for networks that block broadcasts.

- **Why this way round:** receiving broadcasts on Android needs extra permissions, and some phones
  ignore them anyway. Sending a broadcast and getting a normal reply avoids that. devkitPro's 3dslink
  does the same.

### What it answers (HTTP on port 17500)

| Request | Answer |
|---|---|
| `GET /info` | `{"app":"VCkit Link","api":2,"time":…}`. Used to check it's really VCkit Link. |
| `GET /titles` | Every installed SD app: ID, version, product code, name, long name, publisher. |
| `GET /smdh/<16-hex title id>` | That title's raw SMDH (names + icons). The tablet decodes the 48×48 icon. |
| `GET /save/stat?name=N` | For `snes9x_3ds/saves/N.srm`: exists, size, date, CRC32. (API 2+) |
| `GET /save?name=N` | That save's bytes. |
| `PUT /save?name=N` | Replace it. Same safe swap as the save import: temp file, old save → `.bak`, auto-resume state → `.bak`, then rename. |

`/info` also reports the 3DS clock (`time`), which has no time zone. The tablet compares it with its
own clock, rounded to 15 minutes, to show 3DS save dates in real time. Save names may only be plain
file names (no `/`, `\` or `..`), so the tablet can't reach other files.

### How it reads installed games

- `AM_GetTitleList` lists installed titles. Each one's SMDH is read through
  `ARCHIVE_SAVEDATA_AND_CONTENT`, the same way FBI's title list does it.
- **Why not FTP:** installed games on the SD card are encrypted per console. Over FTP you only see ID
  numbers as folder names, with no names or icons.

### The tablet decides which games are VCkit's

- Product code starting `CTR-P-V` + unique ID in VCkit's range.
- "Up to date" compares the 3DS version with the newest build in the app.

### What the screens show when something's wrong (Link 0.2.2, app 0.7.3)

Network problems were costing many rounds of "try this, tell me what you see". Now one photo of each
screen says where it breaks:

- **3DS (VCkit Link):** its address, the Wi-Fi network's name (`ACU_GetSSID`) and mask, how many
  "Find my 3DS" searches reached it and from which tablet address, and how many requests it answered
  and from where. "Searches heard: 0" means nothing from the tablet arrived.
- The address comes from the network service (`SOCU_GetNetworkOpt` / `NETOPT_IP_INFO`) instead of
  `gethostid()`, which kept showing the home Wi-Fi address after the 3DS joined VCkit Wi-Fi.
- **Tablet (My 3DS):** if Find my 3DS finds nothing, it lists the networks it searched on. If an
  address doesn't answer, it says why in plain words (Link not open / no route to that network / no
  reply) and whether that address is on any network the tablet is on.

### Lessons from real hardware (all fixed)

- **Close connections gently.** Closing a socket right after sending can drop data the 3DS hasn't sent
  yet. Azahar uses the PC's network and never showed this. Link now shuts down its side, waits for the
  tablet to hang up, then closes.
- **One request at a time.** Link answers requests in turn. The tablet used to ask for every icon at once
  and many were turned away. Icons now queue on the tablet with retries, and Link keeps a longer waiting line.
- **Version the download name.** A QR reinstall of Link once didn't update it. The bundled copy is now
  served as `vckit-link-<version>.cia`, so a new version is always a new download. My 3DS also says
  when Link on the 3DS is out of date.
- **`SO_REUSEADDR`:** lets Link reopen its port right after a restart.
- **Wi-Fi can change while Link is open.** Every 2 seconds Link checks the 3DS's address. If it
  appears or changes (joined Wi-Fi late, switched to VCkit Wi-Fi), Link reopens its sockets on the new
  network. With no network it shows "Waiting for Wi-Fi…" instead of an address of 0.0.0.0. (0.2.1)

## 4. Save sync (VCkit games ↔ RetroArch on the tablet)

**Why not just compare dates:** if you play on the tablet *and* on the 3DS, the tablet save is newer,
but copying it over would wipe the 3DS progress. So, like Syncthing and Dropbox, the app remembers the
save's checksum after every sync (the "base", in `save_sync/state.json`) and compares both sides with it:

| Compared with the last sync | Shown as |
|---|---|
| Both copies identical | **Same** |
| Only the tablet changed | Tablet **Newer**, 3DS **Older**; "Copy to 3DS" is highlighted |
| Only the 3DS changed | 3DS **Newer**, tablet **Older**; "Copy to tablet" is highlighted |
| Both changed, or both had saves before the first sync | **Both have progress** (red). Copying asks first and says what will be lost |

Safety rules:
- Nothing syncs by itself; every copy is a tap.
- Before any save is replaced, on either side, the old copy goes into the tablet's history
  (`save_sync/history/<unique id>/<date>__<3ds|tablet>.srm`, last 30 per game). "History" puts any of them back.
- The 3DS also keeps its own `.bak` of the save it replaces.
- After copying to the 3DS, the app checks the 3DS's CRC matches what it sent.

Where the tablet save is: the newest match from the save finder (see above). If there is none, the
app uses `RetroArch/saves/<the file RetroArch opens>.srm`. A game can't be running on the 3DS while
VCkit Link is open (the 3DS runs one app at a time), but RetroArch should be closed on the tablet.

## 5. VCkit Wi-Fi (when the home Wi-Fi blocks the tablet ↔ 3DS)

**The problem:** many routers (mesh systems, ISP boxes, guest networks) block devices on the same
Wi-Fi from talking to each other ("AP isolation"). Both devices get internet, but the tablet can't
reach the 3DS: the QR download sits at 0 bytes and Find my 3DS finds nothing. Apps can't switch that
off; only the router's settings can.

**The fix:** the tablet makes its own small Wi-Fi network and the 3DS joins it. Then nothing sits
between them.

- `MainActivity.kt` calls Android's `WifiManager.startLocalOnlyHotspot`. This is the official way for
  an app to make a hotspot. It needs no mobile data and gives no internet; it only links the two devices.
- Android picks the network name, password and band. Apps aren't allowed to choose them. The app shows
  them in big text to type into the 3DS (Internet Settings → Manual Setup → Search for an Access Point).
- The 3DS's connection test fails (no internet). That's expected; the 3DS still joins.
- `hotspot.dart` asks for the permission it needs: "Nearby Wi-Fi devices" on Android 13+, location on
  older versions (Android's rule, not ours).
- While VCkit Wi-Fi is on, the QR code and Find my 3DS use the hotspot's address
  (`CiaServer.localIp` prefers it).
- **Find my 3DS sends on every network** (`discover3ds`). A socket that isn't tied to one network goes
  out only on Android's main one (home Wi-Fi or mobile data), so the 3DS on VCkit Wi-Fi never heard it.
  Now there's one socket per tablet address, and on VCkit Wi-Fi it also asks every address .1–.254
  directly. (0.7.2, after the first real test: the 3DS joined, but Find my 3DS didn't see it.)
- Phones name the hotspot network differently (swlan0, ap0, wlan1...). The page lists all the
  tablet's networks in small text, to help if it still can't connect.

Seen on Roxy's Tab S7 + o3ds: the network ("AndroidShare_xxxx") is WPA2 and the 3DS sees and joins it,
so the 2.4 GHz and WPA3 worries didn't apply there. Other phones may differ:
- **Band.** The original 3DS only does 2.4 GHz. Apps can't pick the band.
- **WPA3.** The 3DS can't join WPA3-only networks. The page warns if Android chose that.
- **Same name each time?** The name and password may change every time it's started. If so, the 3DS
  needs the new one each time.

## 6. Game Boy / Color (RetroArch + Gambatte), in progress

**Why RetroArch Gambatte:** it's the emulator Roxy already uses on the tablet, so saves are the same
file on both sides (clock included, for Pokémon Gold/Silver/Crystal). mGBA was too slow on her o3ds.
Gambatte has no standalone 3DS app, so each game CIA is RetroArch with only the Gambatte core inside.

- `proof/gambatte/build.sh` builds the core as a static library, links RetroArch with it and packs a CIA.
- `proof/gambatte/vckit-autoboot.patch` (in RetroArch's `os/ctr/ctr_system.c`): when the CIA was started
  with no arguments, it looks in `romfs:/vckit/` for the ROM and passes it on as if it had been typed on
  a command line. RetroArch then skips its menu and starts the game.
- Test builds carry no ROM; they boot the first game in `sdmc:/vckit-test/` instead.
- **Own settings file** `sdmc:/retroarch/vckit.cfg` (`platform_ctr.c`). Without it, a RetroArch already on
  the SD card shares its settings, and RetroArch's own core list can launch *that* RetroArch instead.
  RetroArch's `-c` option can't do this on the 3DS: its default path is put back during start-up, so
  the patch changes the default itself.
- **Fixed settings on every start:** the patch writes `sdmc:/retroarch/vckit-fixed.cfg` and passes it with
  `--appendconfig`, which RetroArch reads after its own settings, so these always win:
  - `audio_driver = "dsp"`: the 3DS's real sound chip. The older `csnd` driver has more reported problems.
    RetroArch falls back to `csnd` by itself if `sdmc:/3ds/dspfirm.cdc` is missing (it is in Azahar).
  - `audio_resampler = "cc"`: RetroArch's default ("sinc") is the best quality but costs a lot of CPU on
    the old 3DS, and Gambatte's sound runs at 65 kHz, so it resamples a lot.
  - `audio_latency = "128"`: a bigger sound buffer for short slow-downs.
  - `config_save_on_exit = "false"`, `history_list_enable = "false"`: closing took very long on the o3ds.
    Best guess: RetroArch rewrote its whole 3,500-line settings file and its "recently played" lists to
    the slow SD card. VCkit sets what matters on every start anyway.
  - `global_core_options`, `core_options_path = "sdmc:/retroarch/vckit-core.opt"`: Gambatte's own
    settings live in VCkit's file, not in `config/Gambatte/` that a RetroArch already on the SD card uses.
  - `notification_show_autoconfig = "false"`: no "controller configured" popup; a real VC shows none.
  - **Sound (still being tuned on the o3ds).** RetroArch after the stable 1.22.2 has a rewritten sound
    system (building 1.22.2 itself fails with today's libctru). Its new threaded path is on by default
    wherever the driver supports it: the 3DS `dsp` driver does; the emulator falls back to `csnd`, so
    nothing showed there. A GBAtemp user saw Gambatte audio broken on a nightly and fine on stable.
    - Up to 1.0.7 (defaults): music off-beat and barely recognisable on Roxy's o3ds, ~59 FPS.
    - 1.0.7 also turned `audio_rate_control` on: no difference.
    - 1.0.8, thread off: frame rate much worse (the thread had moved sound work off the main core).
    - 1.0.9: `audio_threaded_pipeline = "true"`, `audio_sink_rate_estimation = "false"` (suspect: it
      measures how fast the 3DS plays sound and retunes to it; a wrong reading changes the tempo),
      `audio_fastpath_s16 = "true"` + `audio_format_negotiation = "0"` (16-bit end to end, as the 3DS
      sound chip works, no floating-point round trip).
  - `video_3ds_display_mode = "1"`: plain 2D. RetroArch's 3DS default is 3D mode, which with the slider
    up draws every frame twice (once per eye).
  - `fps_show = "true"`: test builds only, to read the speed off a photo.
  - Not changed on purpose: Gambatte's GBC colour correction. It costs some CPU, but it's a matter of
    taste (Roxy), so it stays at Gambatte's default.
  - o3ds result with these (1.0.5): 55–59 FPS, so just under full speed (~59.7).
- **The pop at the end of a sound** (Roxy, o3ds): Game Boy sound rests at a raised level (DC offset), so
  switching a channel off drops it suddenly; Pan Docs says this pops on real hardware too. Gambatte's
  "cc" mode already has a filter for it. Still to find out: does the tablet's RetroArch pop too (then it's
  the game) or only the 3DS (driver or resampler)?
- **Game on either screen (1.0.10, `gfx/drivers/ctr_gfx.c`).** RetroArch's 3DS port always draws the game
  on the top screen; its `video_3ds_lcd_bottom` only turns the bottom screen's light on or off. In a game
  CIA (`vckit_booting`) the patch:
  - skips RetroArch's bottom-screen touch menu (`ctr_bottom_menu_control`, `ctr_render_bottom_screen`).
    **Why:** tapping it crashed once on Roxy's o3ds, and VCkit will have its own menu. RetroArch's menu
    still opens with L + R + Start + Select (`input_menu_toggle_gamepad_combo = "3"`), for tests.
  - runs `vckit_bottom_control` instead: a tap on the bottom screen swaps the game between screens and
    writes `top` or `bottom` to `sdmc:/retroarch/vckit-screen.txt`, read again on the next start.
  - `vckit_draw_game_bottom` draws the game's picture into the bottom framebuffer, centred, as big as
    fits with square pixels (a GB screen is 160x144: about 1.67x, 266x240). With RetroArch's
    "Integer Scale" on it uses whole sizes only (1x for GB). The bottom screen is drawn and shown every
    frame (`refresh_bottom_menu`), which RetroArch otherwise does only when its touch menu changes.
  - `vckit_draw_hint` writes on the empty screen what a tap does, so the screen explains itself.
  - `video_3ds_lcd_bottom = "true"` keeps the bottom screen lit, for the game or the hint.
  - Later this choice moves into the VCkit menu (`docs/menu-settings.md`), per game.
- Saves go to `sdmc:/retroarch/cores/savefiles/Gambatte/<rom name>.srm`, the same format as the tablet.
- Tested in Azahar: boots straight in, full speed, the save survives a restart, `vckit.cfg` used.
- Real o3ds, first test: slow and crackling, but that run used her existing RetroArch's settings/core.

## 7. The VCkit menu (`menu/`), prototype

One in-game menu for every emulator VCkit ships. Plan and decisions: `docs/menu-design.md`;
settings list: `docs/menu-settings.md`. Not in any CIA yet.

- **Licence:** MIT (`menu/LICENSE`), our own code, so it can go into both the Snes9x build
  (non-commercial licence) and the RetroArch build (GPL). Built on **LVGL** 9.6.1 (MIT), fetched by
  `menu/get-lvgl.sh` (not committed). Settings for LVGL: `menu/lv_conf.h` (LVGL's template with
  content on, a 192 KB memory pool, Montserrat 12/14/18 fonts, examples off).
- **Shape (`vckit_menu.h`):** the menu draws into a 320x240 RGB565 picture in memory (`vkm_pixels`).
  It knows nothing about the emulator or the GPU. The adapter calls `vkm_frame` once a frame with
  the touch and buttons, shows the picture on the bottom screen, and does what the `vkm_host`
  callbacks ask (resume, save/load state, reset, quit, a setting changed, slot info).
  - **Why a picture in memory:** both emulators already show their own menus that way (Snes9x
    draws into the screen memory, RetroArch's RGUI into a texture), and it lets the same code run
    on a PC.
  - The picture buffer is aligned to 64 bytes: LVGL silently draws nothing into an unaligned one.
- **Pages:** main (Resume, Save state, Load state, Reset, Settings, Quit), save/load (five slots with
  the state's picture and date; empty slots can't be loaded), settings (rows of `< value >`, grouped,
  only the ones for this system), "are you sure" for Reset and Quit.
- **Input:** touch (tap, drag to scroll) and buttons (D-pad moves, A picks, B goes back; on the
  settings page Left/Right change the value). The back arrow in the top bar also goes back.
- **Settings file:** `menu.cfg`, `key=value` lines, value = index of the choice. Read at start,
  written on every change. The table `vkm_settings` lists each setting, its choices, its default
  and which systems show it.
- **Screen settings** every system shares: game screen, Aspect ratio (Original / 4:3 / Stretch),
  Scaling (Integer / Fit), Bilinear filter (off by default), Overlay (on/off; the image itself is
  picked in the app), Show speed.
- **Gestures while the game runs** (`vkm_gesture_update`): the adapter feeds it the touch every frame;
  when the touch ends it reports a tap (open the menu) or a swipe up/down (move the game) if the
  finger moved 50+ pixels up or down. Shared so both emulators behave the same.
- **PC preview:** `make preview` in `menu/`, then `build/preview <dir> gb|snes` saves each page as an
  image. Used to show Roxy the look before a 3DS build.
- **3DS check:** `make 3ds` (in the devkitARM Docker image) builds the menu as a static library.
  Builds cleanly; about 700 KB of code before unused parts are dropped at link time, plus 350 KB of
  memory (LVGL's pool and the picture).

## 8. The VCkit runner (`runner/`): Game Boy without RetroArch (test 0.2.8)

**Why:** RetroArch's overhead and generic timing left the GB builds at ~59 FPS with mild stutter on
the o3ds, and it can't do Super Game Boy. The runner is our own small libretro host: it links the
Gambatte core straight in and does only what VCkit needs. Licence: GPL (the core is GPL); the menu
inside stays MIT.

- **Build:** `runner/build.sh` (Docker devkitARM + host bannertool/makerom). It builds the Gambatte core
  (gambatte-libretro c29be25, static library), copies the core's own `libretro-common` helpers (file
  paths, file streams, strings: RetroArch normally provides these, so the static core leaves them
  out), builds the menu library (`menu/`, `make 3ds`), links `runner/source/main.c`, packs the CIA.
  Test build: unique ID 0xF7C21, title "VCkit GB Test", plays the first `.gb/.gbc` in `sdmc:/vckit-test/`.
- **libretro host (`environment`):** answers the core's questions: RGB565 pixels, save and system
  folders, its settings (`core_option`: GB colorization = the game's GBC palette, audio resampler
  `cc`, hardware Auto, no boot ROM), and tells it when a setting changed (`GET_VARIABLE_UPDATE`).
- **Picture:** each frame the core's 160x144 picture is copied into a linear buffer and moved by the
  GPU into a tiled 256x256 texture (`C3D_SyncDisplayTransfer`), then drawn with citro2d: nearest
  filter (bilinear off by default), scaled to fit the screen height or by whole steps.
  The transfer must not flip the rows (`GX_TRANSFER_FLIP_VERT(0)`): with the flip the picture was
  upside down on hardware (0.1.0).
- **Picture filter (0.1.5):** 144 Game Boy rows fill 240 screen rows at 1.67x; with sharp pixels
  (nearest) some rows are 2 pixels tall and some 1, so scrolling makes pixels wiggle (Roxy saw it in
  0.1.4). Default now **sharp bilinear 3x**: each frame the game is drawn 3x with nearest into a 512x512
  VRAM texture (`pre_tex`, a render target), and that is drawn to the screen with bilinear, so only the
  edges between pixels blend. This is mGBA's 3DS default ("Bilinear (ultrasharp)"; its 2x is
  "pixelated"; it leaves out nearest because "it always looks bad"); the render-to-texture setup
  (`C3D_TexInitVRAM`, `C3D_RenderTargetCreateFromTex` with a 16-bit depth buffer, the same subtexture
  layout as the game texture) follows TheXTech's 3DS port. Test modes, cycled with **L / R** while
  playing (the Game Boy has no L/R): sharp bilinear 3x, nearest, bilinear, integer 1x. 2x was dropped in 0.1.7
  (Roxy: barely different from 3x). Above 3x doesn't help: bilinear shrinking to under half size skips
  pixels (the wiggle comes back), and 4x needs a texture taller than the GPU's 1016-row viewport limit;
  a non-whole step (3.5x) makes the sharp first step uneven again. The name shows
  for 2 seconds; the choice is kept in `sdmc:/3ds/vckit/<TitleID>/filter.txt` (by name since 0.1.7).
- **Timing:** one game frame per screen refresh, like the real VC: the 3DS screen is ~59.83 Hz and a
  Game Boy ~59.73 Hz, so the game runs 0.17% fast.
  **Late frames (0.1.4):** Roxy's first debug log (Sour Crystal, o3ds) showed the emulator takes ~12.7 ms
  a frame on average but 16-19 ms in busy moments, just over one refresh (16.7 ms). Up to 0.1.3 we used
  citro2d's `C3D_FRAME_SYNCDRAW`, which (citro3d `renderqueue.c`, `C3D_FrameSync`) always waits for the
  *next* refresh after it is called: a frame 0.5 ms late waited a whole extra refresh (33 ms), so the
  game ran at half speed for that frame and the sound ran short. Busy stretches dropped to 30 FPS.
  Now `wait_vsync()` checks citro3d's refresh counter (`C3D_FrameCounter(0)`): if a refresh already went
  by while the emulator ran, it doesn't wait; the late frame shows one refresh later, and the quicker
  frames after it catch up. This is what RetroArch's 3DS driver does (`ctr_gfx.c`:
  `gspWaitForEvent(GSPGPU_EVENT_VBlank0, false)`, "just wait on the *current* VBlank0 event"), which is
  why RetroArch felt smoother. The log counts these as `late`; `missed` is now only a frame over 1.5
  refreshes.
- **Sound (ndsp):** each frame's sound goes into one DSP buffer. It is played at the core's rate x
  (59.83 / 59.73) to match, plus a small correction (at most 0.5%) that keeps ~4 buffers queued. If the
  queue runs dry, one frame of silence is queued first so it refills instead of crackling. No DSP
  firmware: the game runs silent and the top screen says to run DSP1.
- **Screens:** swipe down on the bottom screen moves the game there, swipe up moves it back
  (`vkm_gesture_update`); it slides across in 300 ms (`slide`, eased). The choice is kept in
  `sdmc:/3ds/vckit/<TitleID>/screen.txt`. The empty screen says what a swipe or tap does.
- **Menu: left out for now** (Roxy, after 0.1.1 stuttered: a dummy until the core runs smoothly). A tap
  pauses (game and sound), another tap carries on; START + SELECT while paused saves and quits.
  0.1.0/0.1.1 had the full VCkit menu inside (save states, settings); that code is in git history.
- **Measurements on the top screen (0.1.2):** once a second: frames drawn; `core` = time in the emulator
  per frame (average / worst), of which `gpu` = waiting for the GPU to take the picture
  (`C3D_SyncDisplayTransfer` waits behind the previous frame's drawing); `other` = the rest of the loop
  before waiting for the screen; `missed` = frames longer than 1.5 screen refreshes (each one a
  stutter); `sound dry` = times the sound queue ran empty; `queue` = sound buffers waiting.
  **Why:** 0.1.1 stuttered on the o3ds; RetroArch was already at ~59 FPS, so the core is near the
  o3ds limit and the numbers show which part pushes a frame over 16.7 ms. Fixed text is laid out
  once at start, the numbers once a second (laying out text every frame costs CPU).
- **Debug log (0.1.3):** `sdmc:/3ds/vckit/debug.txt` (the run before is kept as `debug-old.txt`).
  **Why:** Claude runs in the cloud and can't see the 3DS; a photo of the screen shows one second, the
  log shows the whole run. It holds: the runner version, old/New 3DS, the second core's time limit, the
  game, core name and picture/sound rates, whether sound started; then one line per second (`core`,
  `gpu`, `other` as on screen, plus `wait` = time in `draw_frame`, which includes waiting for the
  screen's refresh); one `stutter:` line per late frame with the previous frame's breakdown and what
  happened in it (log write, save write, touch, slide); the emulator's own messages (`core_log`);
  pause, resume, swipes, save writes with their time, errors, and how the game was closed.
  Lines collect in memory (32 KB) and go to the SD card every 5 seconds and on quit, because an SD
  write can take a few ms; writes longer than 2 ms are logged, and stutters right after one are marked,
  so the log can't hide its own cost. A crash loses at most the last 5 seconds.
  **Getting it to Claude without a PC:** install ftpd on the 3DS (Universal-Updater). It shows an
  address like `192.168.x.x:5000`. An FTP app on the tablet connects to it; copy `/3ds/vckit/debug.txt`
  and attach it in the chat. Rosalina's screenshots (L + Down + Select, then "Take screenshot") land in
  `/luma/screenshots/` the same way.
- **What other o3ds emulators do** (for the next step): Snes9x 3DS raises the app's share of the
  second CPU core (`APT_SetAppCpuTimeLimit(45)`) and runs its sound mixing in a thread there.
- **Background writer (0.1.4):** the same log showed every save write stalling the game ~130 ms (Pokémon
  changes its save memory often, so this hit every 10 seconds) and every log write 10-50 ms: the SD card
  is slow and the game waited for it. Now the game thread only copies the data (32 KB, well under
  1 ms) and hands it to a second thread (`io_main`), one priority step lower on the same CPU core, so
  it only runs while the game waits for the screen; the slow part happens inside the system's file
  service. If a write is still going when the next one is due, the next one waits its turn. On quit the
  thread is stopped (it finishes first) and the final save is written directly.
- **What the 0.1.4 log showed (6 minutes, Sour Crystal):** background writing works (saves took ~200 ms
  and logs up to 130 ms, none of it stalled the game). Left over: (1) every swipe stalled 35-45 ms,
  because `screen.txt` was still written on the game thread; 0.1.6 sends it, and `filter.txt`, through
  the writer too (`write_small_file`). (2) Busy scenes need ~18.4 ms of emulator time per frame, more
  than one refresh (16.7 ms), so they ran at ~51 FPS: no stutter, but slightly slow. (3) Two one-off
  spikes (115 ms and 53 ms) inside the emulator with nothing else going on; cause unknown, still logged.
- **Core optimisation (0.1.6, an experiment):** Gambatte's Makefile builds for the 3DS with `-O2`;
  `build.sh` now sets `CORE_OPT` (default `O3`) and the log says which was used, so the busy-scene
  frame time can be compared with the 0.1.4 log. `-O3` isn't always faster on the ARM11 (it makes more
  code, and the CPU's instruction cache is small), so this is measured, not assumed.
- **Audio pops (0.1.9):** Roxy heard pops in loud music (RetroArch's Gambatte too), but the log showed
  the sound queue almost never ran dry (2 times in 7 minutes), so the cause was in the sound itself.
  Gambatte's `cc` resampler (the cheap one used on the 3DS) ends with a high-pass filter that removes the
  Game Boy's DC offset; its result went straight into a 16-bit sample. Gambatte's mix reaches about
  +-30720 (4 channels x 15 x 512, `sound.cpp`), and on sharp edges the filter overshoots past +-32767,
  so the value wrapped round to the opposite extreme: a full-scale click. A PC test (a +-30000 square
  wave through `CC_renderaudio`) showed 104 wraps; with `runner/core-patches/cc-resampler-clamp.patch`
  the output saturates instead and the jumps stay within the waveform (+-20000 and below were never
  affected, which is why quiet parts sounded fine).
- **Finding the remaining pops (0.1.10):** still heard after 0.1.9. Two places they can come from: the
  emulator's sound itself, or the way out (DSP, buffers). The runner now keeps the last 20 seconds of
  exactly what the emulator produced (a ring buffer, ~5 MB) and saves it on quit as
  `sdmc:/3ds/vckit/sound-last20s.wav`: pops in the file mean the emulator, a clean file means the
  playback side. The log also counts sudden jumps between neighbouring samples (over 12000, how a click
  looks), clipped samples, and the sound queue's low point, per second. And while paused, **Y** switches
  Gambatte's resampler between `cc` (~65.5 kHz out, its 3DS default) and `sinc` (blipper, ~32.8 kHz): the
  3DS DSP mixes at 32728 Hz, so `cc` makes it shrink by just over 2:1, while Snes9x and RetroArch hand it
  ~32 kHz. The core supports switching at run time and reports the new rate
  (`RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO`), which the runner now follows.
- **The pops, found (0.1.11):** Roxy's recording (Kirby Tilt 'n' Tumble, 20 s) showed the emulator's
  output sitting around -22000 instead of 0 (silence parked at -23031): a huge DC offset. A real Game Boy
  removes it with a capacitor (a high-pass filter); without one, every time a sound channel switches on or
  off the level steps and stays, which is heard as a pop. Gambatte's `cc` resampler has that filter, but
  `Makefile.libretro` builds it with `-DCC_RESAMPLER_NO_HIGHPASS`, so it was off (and 0.1.9's clamp was in
  code that never ran). `runner/core-patches/cc-resampler-highpass-on.patch` turns it back on, with
  0.1.9's clamp (the filter's own overshoot bug, which may be why it was switched off). Running the same
  filter over the recording on the PC: mean -21902 -> -4, the silence goes to 0, 13 samples clamped in
  20 s. Also: when the sound queue runs dry, the filler now holds the last sample instead of jumping to 0.
  Note: the "sudden jumps" count in the log also counts normal square-wave edges; it isn't a pop counter.
- **Resampler and Kirby's speed (0.1.12):** Roxy found `sinc` (blipper, 32 kHz) sounds better than `cc`;
  the 0.1.11 log showed the same emulator time for both (19.1 ms a frame in Kirby), so `sinc` is now the
  default (Y while paused still switches). Gambatte's high-pass filter only exists in the `cc` path, so for
  `sinc` the runner now removes the DC offset itself, with SameBoy's "accurate" high-pass (`apu.c`: the
  charge kept per sample is 0.999958 ^ (4194304 / sample rate), ~28 Hz at 32 kHz).
  Kirby runs at ~52 FPS on the o3ds (19.1 ms a frame). `runner/core-patches/sound-profile-async.patch` times
  Gambatte's sound synthesis (`PSG::accumulateChannels`, four channels at ~2 MHz) and the resampler, and
  notes double-speed mode; the log shows them once a second. If sound work is a big share, it can move to
  the second CPU core (what Snes9x 3DS does).
- **Resampler on the second CPU core (0.1.13):** the 0.1.12 log (Kirby, double speed in every frame):
  sound synthesis 0.44 ms, the `sinc` resampler ~2.8 ms, of 17.9 ms a frame (16.7 is full speed). The same
  patch now lets the host run the resampler elsewhere: with the hooks `gambatte_async_start/wait` set,
  `retro_run` only copies each `runFor()` chunk of raw ~2 MHz samples (two buffers, one being filled, one
  being resampled), then hands the frame to `gambatte_resample_pending`, which makes the same resampler
  calls chunk by chunk as before (identical output); the next frame waits for it just before handing
  sound to the host, so sound arrives one frame (16.7 ms) later. The runner's `snd_main` thread runs it on
  core 1. Core 1 belongs to the system; an app gets the share it asks for with
  `APT_SetAppCpuTimeLimit`, and 45% is what Snes9x 3DS asks for there for its sound thread. The log shows
  the resampler time and how long core 0 waited for it.
  Also from that recording: `sinc` peaked at ~12800 where `cc` reached ~26000 (Roxy: "quieter"), so the
  DC blocker now doubles it (clamped); and the WAV header now has the real rate (it said 65536 for a
  32768 recording).
- **Second core: off again (0.1.14).** The 0.1.13 log (Kirby): on core 1 the resampler took ~9.5 ms at
  our 45% share, and everything on core 0 got slower: the emulator by ~3 ms a frame, the picture hand-off
  0.2 -> 0.6 ms, the rest of the loop 0.3 -> 1.4 ms. On the old 3DS both cores share the memory bus, so the
  gain was eaten (Kirby stayed at ~48-52 FPS). The code stays, switched off (`USE_CORE1_SOUND`), for the New
  3DS. Next idea: blipper already only works on sample *changes* (`blipper_push_samples` skips repeats);
  each change costs one multiply per filter tap (32), so a 16-tap filter bank would halve it; the bank is a
  baked table, to be regenerated with Themaister's original blipper generator (MIT) after checking it
  reproduces the 32-tap table exactly.
  Also: **L/R while paused** now switches the picture filter in every game (in tilt games L/R set the level
  while playing).
- **16-tap sinc filter (0.1.15).** Themaister's original blipper generator (`blipper_create_filter_bank`,
  double precision, MIT) was compiled on PC and rebuilt Gambatte's baked 32-tap table exactly (2048 of 2048
  numbers), so its output can be trusted. Run with 16 taps (same 64 phases, cutoff 0.85, Kaiser beta 6.5) it
  gives `blipper_filter_bank16.h`; each phase still sums to ~24570, so the volume is unchanged. 16 taps is
  what Blargg's blip_buf (the classic band-limited synthesis library) uses. `core-patches/sound-sinc-16tap.patch`
  adds the table and hands it to `blipper_new()` with `BLIP_TAPS` 16: half the multiply-adds per sound change
  (Kirby: ~2.8 ms -> ~1.4 ms expected per frame). Trade-off: a slightly wider roll-off near the top of the
  audible range.
  Result (Roxy's 0.1.15 Kirby log): sounds fine, but the resampler still took ~3 ms a frame. So the taps were
  not the cost: the scan was. Gambatte hands over ~35,000 raw samples a frame (~2 MHz) and blipper scanned them
  twice, once per channel, as 16-bit values.
- **One-pass stereo scan (0.2.0).** `core-patches/sound-sinc-stereo-scan.patch` adds
  `blipper_push_samples_stereo()`: it reads each raw sample once as one 32-bit word (left in the low half,
  right in the high half) and only does work when the word changes. A PC test fed both versions 40 frames
  of random stepped sound: the output was identical, sample for sample. In gameplay Kirby's emulator part is
  ~16 ms on its own, so this alone won't reach a steady 60 there; it removes most of the ~3 ms sound share.
  (Version jumps from 0.1.15 to 0.2.0 because makerom allows at most 15 for the last number.)
  Result (0.2.0 Kirby log): resampler ~3.1 -> ~2.0 ms, Kirby ~48 -> ~52 FPS on average; a gameplay frame is
  still ~18-19 ms, of which the emulator itself is ~16 ms.
- **Emulator time split (0.2.1).** To find where those ~16 ms go before changing anything,
  `core-patches/time-emulator.patch` adds two timers inside Gambatte: around `GB::runFor` (all the emulation:
  CPU, memory, picture chip, sound synthesis) and around `LCD::update` (the picture chip: every call into the
  PPU goes through it), plus a count of `LCD::update` calls. The runner also times the whole `retro_run`. Each
  second the log writes one line, `emulator split per frame`: whole frame = emulator [CPU+memory, picture chip,
  synthesis] + resampler + picture hand-off + rest. Every timed call costs two clock reads, so at start the log
  measures one clock read (`timer: one clock read costs ...`) and the split line estimates how much the
  picture-chip timer itself adds (`timers add ~`).
  Result (0.2.1 Kirby log): one clock read (`svcGetSystemTick`, a system call) costs 0.78 us, and in gameplay
  Gambatte calls `LCD::update` ~2700 times a frame (~155 in menus), so the picture-chip timer alone added ~4 ms
  a frame and Kirby fell to ~38 FPS. Taking that off, roughly: CPU+memory ~11 ms, picture chip ~4-6 ms,
  synthesis 0.5 ms.
- **Who calls the picture chip (0.2.2).** The picture-chip clock is gone (speed back to 0.2.0). Instead
  `LCD::update` counts calls in a 64-slot table keyed by `__builtin_return_address(0)` (the code that called
  it; a few cycles, no system call). Every 10 s the log writes `picture chip callers`: the 8 busiest addresses
  with calls per frame. `runner/builds/vckit-gb-runner-test.elf` is the matching program file; on PC,
  `arm-none-eabi-addr2line -f -C -e vckit-gb-runner-test.elf <address>` names the function. (Checked: the
  compiler splits `LCD::update` into a short check plus `.part.0`, reached by a plain branch, so the return
  address is still the real caller.)
  Result (0.2.2 Kirby log, ~51 FPS): of ~2700 `LCD::update` calls a frame, ~2400 come from
  `Memory::nontrivial_write` -> `LCD::vramChange`: every write to video memory first brings the picture chip up
  to that moment, ~130 from `Memory::event`, ~60 from register reads (`nontrivial_ff_read`). These calls are
  not wasted. `PPU::update` only does work once the picture chip reaches its next step (`p_.cycles >= 0`); in
  vblank it just adds up cycles and returns. When it does work, it draws the pixels the frame needs anyway.
  Skipping drawing doesn't help either: with no frame buffer Gambatte draws into a scratch line
  (`nullfbline`), so frameskip saves nothing. Conclusion: in Kirby on the o3ds the time is real emulation
  (CPU+memory ~11 ms, drawing ~4 ms), not overhead we can cut safely.
- **Compiler: link-time optimisation (0.2.3).** `build.sh CORE_LTO=1` (default): Gambatte is compiled with
  `-flto` (GCC keeps its intermediate form; archived with `gcc-ar`, since plain `ar` can't index it), and
  the runner's link step optimises the whole core as one program (`-flto=auto -O3` plus the core's own
  flags). Small functions across files get merged into their callers: `LCD::update` now no longer exists
  as its own function. The code is the same, so accuracy can't change. The log line `core: ... built with
  -O3 + link-time optimisation` confirms it. (With LTO the picture-chip caller addresses are less useful,
  since the calls are merged.)
- **Profile-guided optimisation (0.2.4 record, 0.2.5 use).** `build.sh CORE_PGO=record` builds the core with
  `-fprofile-generate -fprofile-info-section=gcov_info`: it counts how often every branch and loop runs (slower
  on purpose). The 3DS has no place for GCC's normal profile files, so the runner uses GCC's documented way for
  devices like this (GCC manual, "Profiling and Test Coverage in Freestanding Environments"). The linker gathers
  one pointer per source file into section `gcov_info` (33 files). On quit, `pgo_write()` turns each into a
  stream with `__gcov_info_to_gcda()` and saves them all in `sdmc:/3ds/vckit/pgo-profile.bin`. That file goes
  in `runner/pgo/`. `CORE_PGO=use` unpacks it with `gcov-tool merge-stream` (into the `.gcda` files next to the
  objects; the object names must match the record build, so both use the same Docker paths) and compiles with
  `-fprofile-use -fprofile-partial-training`. GCC then lays out and inlines code for the paths that really run;
  "partial training" keeps code the recording never reached optimised normally, so other games aren't slowed.
  The record -> unpack -> use round trip was tested on PC first (host GCC 13, same flags).
  The CIA version now comes from `build.sh VERSION` (`-DVCKIT_VERSION`).
  Results: 0.2.3 (LTO) took Kirby from ~51.1 to ~52.2 FPS (emulator ~15.3 -> ~14.8 ms). The 0.2.4 recording ran
  at ~16 FPS (counting slows it, as expected) for ~4 minutes of Kirby and saved 33 files (100,600 bytes), now in
  `runner/pgo/pgo-profile.bin`. Building with it and LTO together crashes devkitARM's GCC 16.1 (`lto1`
  segfault in `input_symtab` at the final link, with or without partial training). So 0.2.5 is PGO
  without LTO, and `build.sh` turns LTO off for `CORE_PGO=use` on its own. The profile still fits: GCC
  instruments each file before LTO, and the build gives no mismatch or missing-profile warnings
  (checked with `-Wmissing-profile`). Which of the two is faster (0.2.3 LTO or 0.2.5 PGO) is for the log to say.
  Result (0.2.5 Kirby log): ~57 FPS on average (up from ~52), a gameplay frame ~16.3-16.8 ms (limit 16.7), so
  PGO is now the default (`CORE_PGO=use`). Trying LTO + PGO together again: the crash happens for every object
  file that has real profile data (even the smallest), when the link step reads it back in. Tried and still
  crashing: linking the object files directly instead of the archive, `-flto-partition=one`, no partial training,
  `-fno-profile-values`, `-fno-ipa-profile`, `-fno-ipa-cp -fno-ipa-sra`. An older GCC can't read GCC 16's
  profile files, so working around it would need a new recording.
- **Super Game Boy (0.2.6).** `runner/core-patches/sgb.patch` adds `libgambatte/src/mem/sgb.cpp`, ported
  from gambatte-core (BizHawk's Gambatte, GPLv2; see research.md). How the SGB works: the game sends 16-byte
  packets by toggling two bits of the joypad register (0xFF00 P14/P15); the SNES colours the Game Boy's 4
  shades with one of 4 palettes per 8x8 cell (the "attribute map", 20x18 cells, colour 0 shared by all), and
  bigger data (512 palettes, attribute files, border tiles and map) is sent by showing it on screen as tile
  data, which the SNES reads a few frames later.
  - Which games: `auto` (the runner's setting): a game whose header says SGB (0x146 = 0x03, 0x14B = 0x33)
    and has no GBC mode runs as SGB (e.g. Pokémon Red/Blue, Donkey Kong '94, Kirby's Dream Land 2). Games
    with a GBC mode too (e.g. Pokémon Yellow) keep their GBC colours; `all` would run them as SGB too.
  - In the core: the frame is drawn with Gambatte's default grey palette, then `sgb_update_screen` (called from
    `retro_run` once the frame is done) reads each pixel's shade back from it and writes the SGB colour.
    The joypad hook sits in `Memory::updateInput` (every joypad write and read), which also gives the
    controller number for multiplayer (`MLT_REQ`: games ask for 2 controllers and watch the number change, which
    is how they detect an SGB). The SGB's start-up CPU registers are set in `setInitState`. No boot ROM: the
    header check it would do is done when the game loads. Not done: SGB sound, the SGB's built-in borders and
    menu palettes (Nintendo's data), save states.
  - **Keeping the speed profile (PGO):** GCC matches the recorded profile per function, by its start line and
    the shape of its code. A changed function just loses its profile (`-Wno-error=coverage-mismatch` now makes
    that a warning instead of a build error), but a moved line would make every function below it lose it too.
    So the hooks in `gambatte-memory.cpp` and `libretro.cpp` are written onto existing lines, and new code is in
    its own file or at the end of `libretro.cpp`. First try put the frame hook in `Memory::event` (the hot
    interrupt loop) and lost its profile; it moved to `retro_run`. Functions without profile now: `updateInput`,
    `retro_run` (a few calls a frame), and start-up code.
  - **Border (runner):** borders are their own option, on by default; **X while paused** switches them, kept in
    `sdmc:/3ds/vckit/<TitleID>/border.txt`. Once the game has sent a border, the picture becomes 256x224 (the
    SNES picture) with the Game Boy's 160x144 at (48,40); before that, and in SGB games without a border, the
    usual full-size picture. The border is its own texture, drawn behind the game; the core only redraws it when
    it changes (new border, its ~2.4 s fade, or colour 0, which shows through it): colour indexes are worked out
    once per new border, then only the palette is applied. Scaling: fit to height = 1.07x (274x240); sharp bilinear
    pre-scales 2x instead of 3x (3x would need a 768x672 texture; 512x448 fits the 512x512 one); integer = 1x.
  - **Colours, one seamless setting (0.2.8):** Roxy wants to flip between SGB / GBC / GB colours without
    restarts ("even if we can fake it"). **A while paused** cycles them, kept in `<TitleID>/colours.txt`
    (default: SGB for SGB games without a GBC mode, otherwise GBC). How each case stays instant:
    - A game only looks for an SGB when it starts, so Game Boy games made for the SGB now *always* run with
      the SGB going (`gambatte_sgb` = `auto`), even when GBC or GB colours are shown.
    - The core's DMG palette holds **markers** instead of colours: pixel value = palette * 4 + shade
      (background, sprites 0, sprites 1; libretro.cpp hands the real colours of the chosen palette to
      `sgb_set_alt_color`). The last pass in `sgb_update_screen` reads the shade (for the SGB, which keeps
      getting it) and paints either the SGB colour or the palette's colour; `gambatte_sgb_show` picks which.
      GB = Gambatte's grey palette (`gambatte_gb_colorization` = `disabled`), GBC = the GBC palette (`GBC`).
    - Game Boy games without SGB: GBC palette <-> greys through the same option, applied on the core's next frame.
    - GBC games: own colours <-> greys made by the runner from the picture (a 64K lookup table, RGB565 ->
      luma): a fake, since a real Game Boy can't run them.
    - Only a GBC game that also supports the SGB, going to or from SGB, needs a different console: that step
      saves and restarts the game (`gambatte_sgb` = `all` while SGB is chosen).
    The pause screen says what is shown ("Super Game Boy colours", "GBC palette (SGB running behind it)",
    "Game Boy Color (the ROM's own colours)"...) and what the header says. The border shows only with SGB colours.
    Not handled: Gambatte's "custom" palettes with the SGB on (they bypass the markers; the runner doesn't use them).
  - **Single pass (0.2.8):** the 0.2.7 log showed the colouring at ~2.75 ms a frame (two passes over the
    picture). Now one pass reads, keeps the shade and writes the colour, choosing the palette once per 8 pixels
    (as mGBA does). On PC, the same random frames give identical output, ~2x faster; the o3ds log will tell.
  - **Log:** "Super Game Boy game: ..." at start, "SGB: the game sent its border", and once a second
    "Super Game Boy per frame: colouring X ms, border to the GPU Y ms".
- **Tilt cartridges (MBC7) (0.1.8):** Kirby Tilt 'n' Tumble's cartridge has an accelerometer and a
  256-byte serial EEPROM for saves (the MBC7 chip). Gambatte refused these ("MBC7 ROM not supported").
  `runner/core-patches/mbc7.patch` adds it, applied by `build.sh` to the pinned Gambatte source:
  `mem/mbc7.h` (`Mbc7Chip`, ported from SameBoy's working `read_mbc7_ram`/`write_mbc7_ram`, MIT,
  Lior Halphon), an `Mbc7` bank controller in `cartridge.cpp` (ROM bank as written; RAM enables 0x0A
  and 0x40; the 0xA000 area always routed to the chip, the way Gambatte already routes the MBC3 clock
  and HuC3), the EEPROM as the save memory (`savedata_ptr`, so `.srm` is 256 bytes, laid out as SameBoy
  stores it), and `gambatte_set_tilt(x, y)` for the host. Not in save states yet. Checked on the PC with a
  small test of the EEPROM protocol (write enable, write a word, read it back) and the tilt latch.
  The runner sees cartridge type 0x22 in the ROM header, switches the 3DS accelerometer on, and each
  frame passes `0x81D0 - (reading - level) / 8` per axis. Reading the sensor (HID shared memory word
  0x48) and the `/ 8` scale are mGBA's 3DS port's, which plays this game. Level = how the 3DS is held
  shortly after the game starts (people hold it tilted towards them); **L or R** sets the current
  position as level again (in tilt games L/R don't switch the filter). The log shows the raw reading
  once a second, to check the axes on hardware.
- **Saves:** RetroArch's format and folder: `sdmc:/retroarch/cores/savefiles/Gambatte/<rom>.srm`, and
  `<rom>.rtc` for games with a clock (RetroArch keeps the clock in its own file too). Saves from the
  RetroArch test builds carry over; tablet sync stays the same. Written about every 10 seconds if the
  save changed, and on quit; always to a temporary file first, then renamed.
- **Stack:** 256 KB (`__stacksize__`); the default 32 KB is tight for the menu's drawing.
- Not yet: SGB sound, overlay images, aspect ratio choices, button combos, the FPS
  counter is always on in test builds.

## 9. The WonderSwan runner (`wsrunner/`): Beetle Cygne without RetroArch (test 0.1.5)

Roxy's next console after Game Boy (2026-12-19): WonderSwan ran badly in RetroArch on her o3ds. The core is
**Beetle Cygne** (libretro/beetle-wswan-libretro, Mednafen's WonderSwan, GPLv2, plain C), pinned at commit
4b01295. Why this core and not the others: docs/research.md, "WonderSwan".

- **Build:** `wsrunner/build.sh` (same tools as the GB runner). It builds the core with its own Makefile
  (`platform=ctr`), with -O3 instead of -O2 and link-time optimisation on (the V30MZ CPU core calls the memory
  and I/O functions in other files for every access; LTO lets GCC inline them). Our core patches
  (`wsrunner/core-patches/`, applied in name order) are described under "Speed work" below. Then it links
  `wsrunner/source/main.c` and packs the CIA.
- **Test build:** `wsrunner/builds/vckit-ws-runner-test.cia`, unique ID 0xF7C30 (title ID 000400000F7C3000),
  "VCkit WS Test". It plays the `.ws` / `.wsc` / `.pc2` files in `sdmc:/vckit-test/` (Game Boy files there are
  left for the GB runner, so both can sit in the same folder); with more than one, a game list comes first
  (see "Several test games" below).
- **The host** (`wsrunner/source/main.c`) is a copy of the GB runner's host with the Game Boy parts taken out
  (Super Game Boy, tilt, Gambatte's timing hooks, the resampler switch). Kept as it was: the picture path (copy,
  GPU transfer to a 256x256 texture), the sound queue with its small speed correction, the background writer for
  saves and the log, the debug log, swiping between screens, the vsync rule (a late frame doesn't wait a whole
  extra refresh), the sound recorder. A copy rather than shared code, so a WonderSwan change can't break the
  Game Boy runner; the parts can be shared again once the VCkit menu joins both.

### 75 Hz on a 60 Hz screen

The WonderSwan draws 3072000 / (159 x 256) = 75.47 frames a second; the 3DS screen refreshes 59.83 times.
- RetroArch's way is the core's "60Hz mode" (on by default there): 5 frames every 4 refreshes, the fifth not
  shown. The game then runs at 60.38 frames a second on a 59.83 Hz screen, 0.9% slow, and the sound is 0.9%
  lower.
- Ours: each screen refresh adds 75.47 / 59.83 = 1.26 frames owed, and every whole frame owed is run (usually
  1, every 4th refresh 2). Speed and pitch are exact; the motion looks the same as the 60Hz mode (one frame in
  five never shows).
- 0.1.1: frames owed follow the screen's real refresh count (`C3D_FrameCounter`), not the number of loops of our
  program. 0.1.0 counted loops, so whenever a loop took longer than a refresh the game went into slow motion and
  the sound ran dry. Now a slow stretch just hides more frames: game speed and sound stay right and the picture
  updates less often (the top screen shows how many were drawn). Past 4 frames in one loop the rest is dropped
  (the log counts it as "behind") and the game does slow down.
- **A frame that won't be shown isn't drawn.** The core skips drawing a frame when its frameskip is on and the
  host says the sound is about to run out (libretro's audio buffer status callback). We say exactly that
  before each hidden frame and never otherwise, so its frameskip only ever skips those. Checked on PC: 25
  hidden of 100 runs gave 25 empty frames.
- The sound is played at the core's own rate (44100 Hz), with no stretch, since the game runs at true speed.

### Turning the screen (vertical games)

- Some WonderSwan games are played with the console held upright. The ROM header says so (flags byte, bit 0;
  Mednafen turns the screen from it, Beetle has that line switched off). We read it and start the game turned
  (core option `wswan_rotate_display` = portrait), then switch the option to manual after the first frame, so
  **SELECT** turns the screen while playing (the core's own button; the WonderSwan has no SELECT).
- We say yes to the core's RETRO_ENVIRONMENT_SET_ROTATION, so it always hands us the plain 224x144 picture
  and tells us when to turn it (1 = 90 degrees counter-clockwise). We turn it while copying it (we copy every
  frame anyway), with the core's own software formula (pixel x, y goes to column y, row 223 - x), so it costs
  no extra pass. Checked on PC: a vertical header starts turned, SELECT turns it back.
- Picture size: as big as fits, aspect ratio kept. Horizontal: 373x240 on the top screen, 320x206 on the
  bottom (the width limits it there). Vertical: 154x240.

### Buttons

The WonderSwan has two 4-way pads (X and Y) and A, B, START. The core's "auto" key map follows the turn:
- Horizontal: X pad = D-pad / Circle Pad, Y pad = L (left), R (right), X (up), Y (down); A, B, START.
- Vertical: Y pad = D-pad / Circle Pad, X pad = Y (up), X (right), A (down), B (left); WonderSwan A = L,
  B = R.
- The old 3DS has no ZL/ZR, which the core uses for Y up/down, so 3DS X and Y send those too (the core reads
  them only in horizontal games, and the X/Y ids only in vertical ones, so nothing counts twice). ZL/ZR on a
  New 3DS also work.
- L and R are WonderSwan buttons here, so the **picture filter is on L / R while paused**.

### Palettes for black-and-white games

- **A while paused** cycles the core's 27 mono palettes (B goes back): greyscale, WonderSwan, WonderSwan Color,
  SwanCrystal, Game Boy DMG / Pocket / Light, and others. It changes at once, no restart: the core rebuilds its
  16 shades and reads them for every line it draws. Checked on PC.
- Kept per game in `palette.txt` (in the game's settings folder). Colour games have their own colours, so the
  pause screen says so instead.
- The pause screen shows what the ROM header says (colour or mono, vertical or horizontal, save type).

### Other details

- **Saves:** the cartridge's EEPROM or SRAM (whichever it has), as `<rom>.srm` in
  `sdmc:/retroarch/cores/savefiles/Beetle WonderSwan/` (RetroArch's folder for this core).
- **Owner name:** the WonderSwan stores its owner's name, and some games greet the player with it. We give
  the core the 3DS profile name (config block 0x000A0000); the core keeps only A-Z, a-z, 0-9 and spaces.
- **Picture filter:** sharp bilinear is 2x here (the GB runner's 3x of 224 pixels is 672, past the 512x512
  texture), then nearest, bilinear, integer.
- **Core options:** all are answered on purpose. An unanswered option falls back to the core's built-in value,
  which isn't always what RetroArch shows (the 60Hz mode is on in RetroArch's list but off in the code).
- **Log** (`sdmc:/3ds/vckit/ws-logs/<game>.txt` from 0.1.2, before that `sdmc:/3ds/vckit/debug.txt`): per second the refreshes, WonderSwan frames run (75 = full speed) and
  how many were hidden, and the time per WonderSwan frame, split into drawn and hidden ones. Full speed needs
  under 13.2 ms per frame on average (16.7 ms a refresh / 1.26 frames). The top screen shows the same.

### Several test games (0.1.2)

Roxy asked for this (2026-12-19) to test Kerorican and Klonoa without reinstalling or renaming files, with a
separate log for each.

- **Game list:** with more than one WonderSwan file in `sdmc:/vckit-test/`, the runner starts on a list
  (sorted by name, case ignored). Up / down (held: repeats), L / R a page, A plays, START + SELECT quits. The
  last game played is picked first (`last-game.txt` in the title's folder). One file: it starts straight away,
  as before. A game CIA (ROM in `romfs:/vckit/`) never shows the list.
- **Changing game:** while paused, X saves and closes the game and brings the list back. Only shown when there
  is more than one game.
- **How a game is closed and the next one opened:** the background writer is allowed to finish, the save is
  written, the sound recording goes to the game's WAV, then `retro_unload_game()`. The sound queue is emptied
  (`ndspChnWaveBufClear`; after that the DSP holds none of our buffers, so all are marked free) and the
  recorder restarts. The core is not shut down (`retro_init` / `retro_deinit` happen once): libretro allows
  `retro_load_game` again after `retro_unload_game`. Checked on PC before shipping: 197 random-code ROMs, each
  loaded right after a different one (other ROM size and save type), gave the same picture, sound, RAM and
  save size as loading it first in a fresh process (0 differences).
- **One log and one recording per game:** `sdmc:/3ds/vckit/ws-logs/<game>.txt` and `<game>.wav` (the last
  20 s). The run before is kept as `<game>-old.txt`. Lines from before a game is picked (version, title ID,
  games found) are held in memory and go into that game's log. The pause screen shows the log's path.
- **Settings per game:** palette and picture filter are kept in `sdmc:/3ds/vckit/<title ID>/<game>/` for
  test games (a game CIA keeps them in the title's folder, as before). Which screen the game is on stays one
  setting for the whole app.

### First tests on Roxy's o3ds (0.1.0)

| Game | Menus | Gameplay: frames a second (75 = full) | Drawn frame | Hidden frame |
|---|---|---|---|---|
| Rhyme Rider Kerorican (colour) | full speed, ~9 ms a frame | 53-62 | ~17-18 ms | ~10 ms |
| Klonoa: Moonlight Museum (mono) | full speed, ~5 ms | ~70 | ~15 ms | ~5.5 ms |

- Full speed needs under 13.2 ms a frame on average. A drawn frame minus a hidden one is the cost of drawing the
  picture: ~7.5 ms in Kerorican, ~9.7 ms in Klonoa (mono drawing was the heavier one). The rest is the CPU,
  sound and timers: ~10 ms in Kerorican, ~5.5 in Klonoa. Our side (GPU hand-off, drawing the screens) is under
  1 ms.
- Kerorican's sound ran dry 456 times in the slow parts (the slow-motion bug above); Klonoa's sound was clean.
- Palette switching, the owner name and saves worked.

### Speed work (0.1.1)

Found by reading the core, each checked on PC against the unpatched core before going on the 3DS:
- **`fast-memory.patch`:** every memory read and write of the emulated CPU, and every I/O port access, went
  through a function pointer (`cpu_readmem20` etc.), which the compiler can't inline, so each one was a real call.
  Normal cartridges now call the memory code directly (LTO can inline it), and reads of RAM (bank 0) and ROM
  (banks 2-15) are done right inside the CPU core from page pointers that the memory code updates on every bank
  switch (same sums as its own read function). SRAM (bank 1) and all writes still go through the full code, which
  has side effects (tile cache, palettes, sound). WonderWitch carts keep the old path. Check: the original and
  the patched core ran 299 ROMs filled with random code (random instructions, bank switches, reads and writes)
  for 30 frames each; pictures, sound and RAM were identical every time.
- **`render.patch`** (the line renderer, `wsScanline`):
  - The tile cache hands back a pointer to the decoded row instead of copying it for every tile.
  - Mono mode looked up each pixel's shade through two tables (`wsColors[wsMonoPal[palette][pixel]]`); now
    the 4 shades of a tile's palette are looked up once per tile.
  - Colour mode looked up each pixel's colour through two tables (`ColorMap[wsCols[palette][colour]]`); now a
    256-entry table holds the result, rebuilt only when a palette changes (checked every line, so mid-frame
    palette changes still work).
  - Tile rows that are all colour 0 and would draw nothing are skipped.
  - Check: 20,000 random screens (all four video modes, flips, windows, sprites, palette and tile changes
    mid-frame) gave the same pixels as the original. About 25-30% faster on PC; the 3DS log will tell.
- **`timing.patch`:** times the sound mixing per frame; the log splits each frame into drawing (drawn minus
  hidden), sound mixing, and CPU and the rest.
- Found along the way: the original core crashes when a game writes to the cartridge EEPROM port and the cart
  has no EEPROM (seen once with random code; real games shouldn't do that). Not changed.

### Tests of 0.1.2 on Roxy's o3ds

- **Game list and per-game logs work:** the Kerorican log shows "2 WonderSwan games found", the game picked
  at 3.3 s, and its own `.txt` / `.wav` in `ws-logs/`.
- **Pacing fix (0.1.1) works:** both games now run ~76 WonderSwan frames a second (75.47 is full speed) almost
  all the time, with the sound queue almost never running dry. Before, Kerorican fell to ~58 (slow motion).
- **But the picture is choppy in heavy scenes:** the speed is kept by hiding frames, so fewer new pictures
  reach the screen. Kerorican's later gameplay: ~28-40 new pictures a second (of 60); Klonoa: ~40-50.
  Per WonderSwan frame: drawn ~15-17 ms, hidden (CPU only) ~7-10 ms, so drawing the picture is ~6-8 ms and
  the CPU core ~7-10 ms. Smooth play needs everything under 13.2 ms, i.e. about 40% less work.
- **The 0.1.1 speed patches did little on the 3DS:** about the same times as 0.1.0 in similar scenes, though
  the PC benchmark showed 20-30% faster drawing. A PC benchmark doesn't predict the 3DS's ARM11 (small caches,
  slow memory), so the next speed work has to be measured on the 3DS itself (profile-guided optimisation, a
  sampling profiler).
- **Spikes:** a few times a minute the core takes ~22 ms per frame for a second or so (the 4-frame cap is hit,
  "behind" goes up, sound runs dry 1-5 times). These look like heavy moments in the game itself; not yet
  traced.

### Measuring build (0.1.3)

Why: the 0.1.1 speed patches made drawing 20-30% faster on PC but barely changed the 3DS times. The o3ds's
ARM11 has 16 KB of data cache and no L2 cache, while the core's tables are big (the tile cache is 4 x 32 KB,
plus a 1 MB table `tiles[256][256][2][8]` for decoding black-and-white tiles), so memory may be the real
cost. That is a guess until measured, so this build only measures; the game runs the same (checked on PC:
299 random-code ROMs, same picture, sound and RAM as the original core).

- **Hardware counters:** the ARM11's performance monitor (two event counters and a cycle counter), read
  through the kernel with `svcControlPerformanceCounter` (SVC 0x3E; `build.sh` adds it to the CIA's allowed
  system calls). Read before and after every WonderSwan frame; the log gives the average per drawn and per
  hidden frame. Each second measures one pair of events, rotating through 4 pairs: data cache read / write
  misses, instruction cache misses / ARM instructions, cycles waiting for instructions / for data,
  mispredicted branches / main TLB misses. At the start the log says how fast the cycle counter runs, or
  that the counters aren't available.
- **Emulator counts** (`core-patches/zz-measure.patch`, applied last): V30 instructions and halted cycles
  per frame (a game that waits a lot costs less), tile rows decoded into the tile cache, and per drawn frame
  how many lines had a background, a foreground and sprites, and how many sprites were looked at.
- **Time per layer:** in one drawn frame of 8, `wsScanline` reads the clock between its parts: background,
  foreground, sprites, colour pass. Sampling keeps the clock calls from slowing the game down.

### What 0.1.3 measured (Roxy's logs, 2026-12-19)

Gameplay seconds (drawn frames over 12 ms): Kerorican 139 s, Klonoa 75 s. Per WonderSwan frame:

| | Kerorican (colour) | Klonoa (mono) |
|---|---|---|
| Drawn frame / hidden frame | 15.8 / 8.1 ms | 16.7 / 8.0 ms |
| ARM cycles, drawn / hidden | 4.22 M / 2.16 M | 4.45 M / 2.15 M |
| ARM instructions, drawn / hidden | 2.04 M / 0.85 M | 2.24 M / 0.79 M |
| Cycles waiting for instructions / data (drawn) | 0.73 M / 1.04 M | 0.69 M / 1.06 M |
| Data cache read / write misses (drawn) | 8,850 / 5,850 | 7,110 / 4,930 |
| V30 instructions; CPU cycles halted (of 40,704) | 5,340; 25,250 | 5,560; 28,500 |
| Drawing: background, foreground, sprites, colour pass | 2.5, 1.9, 1.3, 1.3 ms | 3.1, 3.6, 1.2, 0.9 ms |

What it says:
- The cycle counter runs at the CPU clock (268 MHz: 4.22 M cycles in 15.8 ms). (Its start-up calibration in
  the log is wrong: it was measured during a sleep, when the CPU stops and the counter with it.)
- **Memory is a cost but not the main one.** About a third of the cycles are waits (for instructions from the
  16 KB instruction cache, and for data), the rest is executing instructions. So cutting instructions matters
  as much as cutting cache misses.
- **The CPU side is the odd part:** a hidden frame (no drawing) runs only ~5,400 V30 instructions, the V30 is
  halted for 60-70% of its time, and still costs 8 ms and ~0.8 M ARM instructions, about 150 ARM
  instructions per V30 instruction. Something around the CPU costs far more than the instructions. Sound
  was checked on PC with a test program playing all 4 channels: under 4 us a frame, so not that.
- **The real target:** each screen refresh needs one drawn frame plus about 0.26 hidden ones (1.26
  WonderSwan frames a refresh). With ~1 ms for the rest of the loop, a new picture every refresh needs drawn
  + 0.26 x hidden under ~15.5 ms. Now it is 15.8-16.7 + 2.1, about 18-19 ms, so about 3 ms short.
- The log's "sprites looked at" was wrong in 0.1.3 (its counter landed in the foreground code). Fixed in
  0.1.4 as "sprite rows drawn".

### Faster drawing and CPU-side measuring (0.1.4)

- **Whole tile rows** (`render.patch`): a tile row is 8 bytes in the tile cache, read as two 32-bit words.
  A row with no see-through pixel (checked with the zero-byte bit trick on both words) is copied whole
  (8-byte copy, palette byte set for all 8); a row that is all see-through is skipped; only mixed rows go pixel
  by pixel. Foreground rows get the foreground mark (0x10) by OR-ing both words. The window test is only done
  when a foreground window is on.
- **Sprites:** the tests that are the same for the whole sprite (see-through colour 0, in front of the
  foreground, inside or outside the sprite window) are worked out once per sprite instead of per pixel, and
  sprites off the line or off the screen are dropped before their tile is fetched.
- **Colour pass:** two pixels per 32-bit store (the picture's rows are 4-byte aligned).
- **Checked:** the 20,000 random-screen test gives 0 differences against the original renderer, with and
  without the measuring patch; the full-core test (299 random-code ROMs, picture, sound and RAM) and the
  game-switch test (197 ROMs) give 0 differences too. On PC this cuts 5-20% of the drawing instructions
  (most in black-and-white modes); the 3DS log decides.
- **CPU-side measuring** (`zz-measure.patch`): in one hidden frame of 8, the time inside `v30mz_execute`
  and inside the sound updates, and the rest of the frame; every second, the memory writes, slow memory
  reads (bank 1 / not the fast path), port writes and reads, sound updates and sound steps per frame.

### What 0.1.4 measured, and a faster V30 CPU (0.1.5)

0.1.4 logs (gameplay seconds; Roxy also switched games with X, which worked):

| | Kerorican | Klonoa |
|---|---|---|
| Drawn / hidden frame | 17.1 / 9.4 ms | 16.9 / 8.6 ms |
| Drawing (drawn - hidden): 0.1.3 -> 0.1.4 | 7.7 -> 7.7 ms | 8.7 -> 8.3 ms |
| Layers: background, foreground, sprites, colour pass | 3.3, 1.8, 1.1, 1.3 ms | 2.7, 3.7, 1.0, 1.0 ms |
| Hidden frame, sampled: inside the V30 CPU / the rest | 9.5 / 1.0 ms | 8.3 / 1.4 ms |
| Sound updates (inside the CPU part) | 0.7 ms | 0.5 ms |
| V30 instructions; memory writes per frame | 5,620; 3,250 | 5,620; 2,340 |

- **The 0.1.4 drawing changes were about neutral** on the 3DS (sprites ~0.2 ms faster, the rest within scene
  differences; mispredicted branches went up in Kerorican). Kept, since they're exact and not slower.
- **The V30 CPU interpreter is the biggest single cost:** ~8 ms of a hidden frame, and a drawn frame is a
  hidden frame plus drawing. (The sampled times include ~1 ms of clock reads.) A PC test with a small V30
  loop (load, add, store, inc, dec, jnz) gives the same ratio as the 3DS: ~110-140 host instructions per V30
  instruction. callgrind showed where: a function call into the opcode switch for every instruction (it
  couldn't be inlined because prefix bytes call it recursively), the interrupt check as a call into
  interrupt.c, a bank check for every byte fetched, and three function calls for every memory write.

**0.1.5 (`core-patches/v30-speed.patch`):**
- `DoOP` (the opcode switch) is inlined into the main loop. Prefix bytes (segment, LOCK, REP) hand the next
  instruction to `DoOP_prefixed`, a normal function with its own copy, so the inlining isn't recursive.
- The interrupt check before each instruction is inline (it reads `IOn_Cache` / `IVector_Cache`, made
  visible from interrupt.c) instead of a call.
- Memory reads are one table lookup for every bank (`vckit_rom_page[0]` = internal RAM, `[1]` = NULL for
  cartridge SRAM, which still goes through the normal function, `[2-15]` = ROM).
- Writes to internal RAM are done inline (`vckit_ram_write`): the same steps in the same order as
  `WriteMemCore` (sound catches up if the write hits its wave table, the byte, the tile cache entry marked
  stale, the colour palette RAM).
- Checked: 299 random-code ROMs, same picture, sound and RAM as the original core; the game-switch test
  (197 ROMs) the same. On PC the V30 loop test needs 25% fewer instructions (3.37 M -> 2.52 M a frame).
- What's left per instruction is mostly the flag work: every add/inc stores six flag values (carry,
  overflow, aux, sign, zero, parity). Changing that (lazy flags) would be a much bigger rewrite.

### What 0.1.5 measured (Roxy's logs, 2026-12-19)

| Game | Drawn frame | Hidden frame | New pictures/s | V30 CPU (sampled) |
|---|---|---|---|---|
| Kerorican (colour) | 15.79 ms | 7.93 ms | 43.7 | 8.16 ms |
| Klonoa (mono) | 15.68 ms | 7.09 ms | 46.6 | 6.9 ms |

Better than 0.1.4 (Kerorican 35.1, Klonoa 38.6 pictures/s) and a little better than 0.1.3 (42.2 / 41.6).
Still about 2-2.4 ms short of a new picture on every refresh (drawn + 0.26 x hidden must be under ~15.5 ms).
Runs where she played different scenes are noisy to compare, so the next build adds a fixed benchmark.

### 0.1.6: PGO record build + benchmark spot (tested 2026-12-19)

**Profile recording (PGO), the same way as the GB runner.** `build.sh` has `CORE_PGO=off|record|use`;
0.1.6 is `record` (the default for now). The core is compiled with `-fprofile-generate
-fprofile-info-section=gcov_info -fprofile-update=single`, so it counts how often every branch and loop runs,
and the runner links GCC's profile runtime (`Makefile`, `LDFLAGS += -fprofile-generate`). The 3DS has no
normal profile files, so `pgo_write()` in `main.c` uses GCC's method for freestanding devices: the linker
collects one pointer per source file in section `gcov_info` (14 files in the core), `__gcov_info_to_gcda()`
turns each into a `.gcda` stream, and all of them go into one file, `sdmc:/3ds/vckit/ws-pgo-profile.bin`.
The counts keep adding up for the whole run, so the file is rewritten every time a game stops (quit, change
game with X, or closed from HOME) and always holds everything played so far. A record build runs slower than
normal because of the counting, so its speed and benchmark numbers aren't comparable with other builds.
For 0.1.7 the file goes into `wsrunner/pgo/`, and `CORE_PGO=use` unpacks it with `gcov-tool merge-stream`
and builds with `-fprofile-use -fprofile-partial-training`. LTO is turned off for `use` because LTO + PGO
crashes devkitARM's GCC 16.1 (we hit that with the GB runner).

**Benchmark spot.** Normal play can't compare builds fairly, because every run covers different scenes. Now:
- Y while paused saves the exact moment (a save state, the core's `retro_serialize`) as `bench.state` in the
  game's settings folder (`sdmc:/3ds/vckit/<title ID>/<game>/`). It shows "Benchmark spot saved" for 3 s.
- From then on, whenever that game starts, the runner first loads the state and runs 600 frames from it with
  no buttons pressed and the sound thrown away (`bench_on` in `audio_batch`). Every other frame is hidden
  and the rest are drawn, close to the mix in real play (43-47 of 75 frames drawn). It uses alternating
  frames, not 300 hidden in a row, because the core forces a drawn frame after 30 skipped ones
  (`FRAMESKIP_MAX`). Only the emulator's own time (`retro_run`) is measured. The screen updates every 60
  frames, and that drawing isn't timed. B skips it.
- Results: average and worst ms for a drawn and a hidden frame, plus an estimate per screen refresh
  (drawn + 0.26 x hidden, against the 16.7 ms a refresh lasts). They go into the game's log and are added as
  one line, with the version and the build kind, to `bench-results.txt` next to the state. The screen shows
  them until A is pressed.
- Then the game is unloaded and loaded fresh, and only then is her save read. The state (which also
  holds save memory) never reaches her save file.
- To stop the benchmark, delete `bench.state` (FTP), or press Y somewhere else to replace it.

Plan: she saves a spot in a busy part of Kerorican and Klonoa (one each), plays a few minutes of each so the
profile covers real gameplay, quits with START + SELECT, and sends `ws-pgo-profile.bin`. 0.1.7 = PGO use,
compared with 0.1.6 and later builds on `bench-results.txt`. Later: lazy flags in the V30 core (big rewrite).

**0.1.6 on her o3ds:** the recording worked. About 100 s of Klonoa and 95 s of Kerorican went into one
profile (14 source files, 53,658 bytes). As expected, the counting made it very slow (60-90 ms frames in busy
parts). She didn't save a benchmark spot in this build, and its numbers wouldn't be comparable anyway.

### 0.1.7: PGO use build (benchmarked 2026-12-19)

- `wsrunner/pgo/ws-pgo-profile.bin` is her 0.1.6 recording. `build.sh` now defaults to `CORE_PGO=use`: it
  unpacks the recording into `.gcda` files next to the core's sources (`gcov-tool merge-stream`) and compiles
  with `-O3 -fprofile-use -fprofile-partial-training`, LTO off.
- Checked: no profile-mismatch warnings (the core and its patches are the same as in 0.1.6), and the V30 CPU
  file (`v30mz.o`) now has its code in `.text.hot`, which GCC only does when it has a profile.
- Test: save a benchmark spot (Y) in a busy part of each game, restart it, and send the logs plus
  `bench-results.txt`. A comparison needs the same `bench.state` on a build without PGO, so a non-PGO build
  (`CORE_PGO=off`, LTO on, the same settings as 0.1.5) may follow, made just for comparing. The real-play
  numbers in the log ("new pictures a second") can also be compared with 0.1.5 (Kerorican 43.7, Klonoa 46.6).
- If the core or its patches change, the profile no longer matches. Changed functions get no profile (GCC
  warns), so make a new recording (`CORE_PGO=record`).

**0.1.7 benchmark on her o3ds** (her spots: Kerorican mid-song, Klonoa in a level):

| Game | Drawn frame | Hidden frame | Per refresh (budget 16.72 ms) |
|---|---|---|---|
| Kerorican | 20.61 ms (max 28.13) | 3.52 ms | ~21.5 ms: behind |
| Klonoa | 13.80 ms (max 14.31) | 4.82 ms | ~15.1 ms: keeps up |

At Kerorican's spot the CPU side is light (hidden 3.5 ms), but drawing costs ~17 ms (drawn - hidden).
There, the picture is the bottleneck, not the V30. She only ran the benchmarks, so there's no real-play
comparison with 0.1.5.

### 0.1.8: comparison build without PGO (tested 2026-12-19)

`VERSION=0.1.8 CORE_PGO=off build.sh`: -O3 + LTO, the same settings as 0.1.5, plus the 0.1.6 benchmark. It
is saved as `builds/vckit-ws-runner-test-0.1.8-nopgo.cia` (`build.sh`'s default stays `use`). Same title ID,
so it finds the same `bench.state` files and adds its line to the same `bench-results.txt`. After that she
reinstalls whichever build is faster.

**0.1.7 vs 0.1.8 on the same spots** (the benchmark repeats to within a few hundredths of a ms):

| Game | 0.1.7 PGO: drawn / hidden / per refresh | 0.1.8 no PGO | Gain |
|---|---|---|---|
| Kerorican | 20.61 / 3.52 / 21.53 ms | 20.82 / 3.48 / 21.73 ms | ~1% |
| Klonoa | 13.80 / 4.82 / 15.06 ms | 14.09 / 5.07 / 15.41 ms | ~2% |

PGO is kept (it's free), but the gain is small, nothing like Gambatte's. Kerorican's spot is limited by drawing
(~17 ms), not by the V30.

### 0.1.9: drawing breakdown in the benchmark (tested 2026-12-19)

PGO build (as 0.1.7), core unchanged (so the profile still matches); only the runner's benchmark logs more:
- One drawn frame in 4 is "sampled": the core times its layers there (`vckit_lay_on`, zz-measure.patch:
  background, foreground, sprites, colour pass, 5 clock reads per line). Those frames are left out of the main
  drawn average, and how much slower they are is shown as the clock cost, so the layer times can be corrected.
- `video_refresh` (the copy into the texture buffer + the GPU transfer) is timed separately.
- "The rest" = drawn - hidden - (layers - clock cost) - hand-off: whatever drawing does outside those parts.
- Per drawn frame: lines with background / foreground / sprites, sprite rows drawn, and tile rows decoded
  (drawn vs hidden frames).
- The ARM11 hardware counters (cycles, cache misses, stalls, mispredicted branches) for drawn and hidden frames,
  one pair of events per quarter of the run.
- The main numbers now leave out the sampled frames and read the hardware counters around each frame
  (~0.01 ms), so they are comparable with 0.1.7 to within noise.

**0.1.9 results** (same spots; main numbers match 0.1.7 within noise):

| | Kerorican | Klonoa |
|---|---|---|
| drawn - hidden | 17.01 ms | 8.97 ms |
| layers, clock cost removed (bg / fg / sprites / colour pass) | ~5.8 ms (3.16 / 1.76 / 1.37 / 1.30, minus 1.77 clock) | ~7.8 ms (2.95 / 3.82 / 1.04 / 0.91, minus 0.95) |
| picture hand-off | 0.87 ms | 0.87 ms |
| **the rest** | **10.32 ms** | 0.33 ms |
| tile rows decoded per drawn frame | 50.5 | 19.4 |
| extra ARM instructions in a drawn frame | +2.10 M | +1.48 M |
| extra cycles waiting for instructions (I-cache) | +1.31 M (~4.9 ms) | +0.08 M |
| extra cycles waiting for data (D-cache) | +1.00 M (~3.7 ms) | +0.72 M |

In the core, a drawn frame differs from a hidden one only in `wsScanline` (fully covered by the layer timers)
and `video_refresh` (timed). So Kerorican's 10 ms "rest" isn't drawing code. It is the rest of the emulator
(V30 CPU, sound, timers) running slower in drawn frames. The hardware counters point to the caches: the
o3ds ARM11 has 16 KB of instruction cache and 16 KB of data cache, and no L2. The core alternates every line:
draw one line (`wsScanline`, colour pass, tile caches, ColorMap), then run 128 V30 cycles
(`v30mz_execute_inner`, 77 KB of code). Each switch pushes the other's code and data out of the caches, 144
times a frame. Kerorican's V30 is busy (about 5,000 instructions a frame, versus Klonoa's mostly halted
CPU), so it pays for that on every line. Even the clock reads cost almost twice as much in Kerorican
(1.77 vs 0.95 ms for the same 720 reads). This is the explanation the counters support best, but not yet a
direct measurement.

**Next idea: catch-up ("partial update") rendering**, the method MAME uses (`screen_device::update_partial`):
don't draw each line straight away. Draw the lines owed only when something that changes the picture is
about to be written (video ports, the palettes, tile data or maps in RAM), and at the end of the visible
frame. The picture comes out identical, because every line is drawn with the state it would have had. In
most frames it means one batch of 144 lines instead of 144 switches. Games that change a register on every
line just fall back to line-by-line, as now. To be checked against the original core on PC
(random-code ROMs, picture/sound/RAM) before it goes on the 3DS.

### 0.1.10: catch-up rendering (tested 2026-12-19: no gain)

`core-patches/w-catchup.patch` (applied after v30-speed, before zz-measure):
- `wsExecuteLine` no longer draws the line at the start of its scanline. It marks it as owed
  (`vckit_pend_n`, `vckit_pend_first`).
- `vckit_gfx_catchup()` draws all owed lines, each with its own line number (`wsLine` is set to it while drawing,
  then put back). It's called:
  - before a write to a port `wsScanline` reads (`VCKIT_VIDEO_PORT`: 0x00-0x01, 0x07-0x13, 0x1C-0x3F, 0x60;
    not the line counter / line compare / sprite table registers 0x02-0x06, which are only read when the sprite
    table is copied at line 142, and not the LCD ports 0x14-0x16),
  - before a RAM write to a page the picture reads (`vckit_vid_page[256]`: tile data 0x2000-0xBFFF in every
    mode, the two 2 KB tile maps at the bases in port 0x07, colour palettes 0xFE00-0xFFFF). Both RAM write
    paths check it (`vckit_ram_write` in v30mz.c, `WriteMemCore` for DMA and the slow path),
  - at line 144, before the sprite table flips (end of the visible frame),
  - when a state is saved (normally nothing is owed then). Loading a state or a reset drops anything owed.
- The page table is rebuilt when port 0x07 (map bases) changes, on reset and on state load.

Checked on PC (`wsrunner/pctest/run.sh`): 300 generated ROMs that hammer video ports, video RAM, palettes,
maps and DMA at random moments (about 5.6 lines drawn per catch-up, so a lot of mid-frame changes), plus
200 random-code ROMs, 300 frames each with random buttons and about a third of the frames hidden. Every
frame was identical to the core without the patch: picture, sound and the full save state (CPU, RAM, video
registers). One random ROM (r084) crashes before its first frame in both builds, and in the untouched upstream
core too, so that's an old upstream bug with garbage code.
In real games with no mid-frame changes, the 144 lines come in one batch.

PGO: the profile is from 0.1.6. Functions whose shape changed (`wsExecuteLine`, the GFX write functions,
`WriteMemCore`, `vckit_ram_write`) now get no profile (GCC warns); the rest keeps it. A new recording can
follow if the speed-up holds.

**0.1.10 on her o3ds: slower, not faster.**

| | 0.1.9 | 0.1.10 |
|---|---|---|
| Kerorican bench: drawn / hidden / per refresh | 20.50 / 3.49 / 21.41 ms | 22.07 / 3.91 / 23.09 ms |
| Kerorican "the rest" | 10.32 ms | 11.43 ms |
| Kerorican extra I-cache misses in a drawn frame | +33 k | +40 k |
| Klonoa bench: per refresh | 15.24 ms | 15.43 ms |
| Real play, new pictures/s | (0.1.5: Kerorican 43.7, Klonoa 46.6) | Kerorican 37.2, Klonoa 48.2 (different scenes) |

Hidden frames got ~0.4 ms slower in both games: the check in every RAM write, plus `vckit_ram_write` losing its
PGO profile. If Kerorican's lines had come in big batches, the I-cache misses would have dropped. They rose, so
either Kerorican changes something the picture depends on during most lines (catch-up then draws line by line,
plus the extra calls), or the cache-thrashing explanation is wrong. Not known yet: the log doesn't count
catch-ups or say what caused them, and the V30 is only timed in hidden frames.

### 0.1.11: measuring build for the 0.1.10 question (tested 2026-12-19)

Same core as 0.1.10 (catch-up on). The benchmark now also logs:
- **Catch-ups:** how many per drawn frame, how many lines each, and the 8 most common causes per drawn frame
  (a port number, a RAM page, end of frame, palette RAM). zz-measure.patch sets `vckit_cu_cause` at each call
  site and `vckit_gfx_catchup` counts it.
- **The V30 timed in drawn frames as well as hidden ones:** in one drawn and one hidden frame of 4
  (`vckit_cpu_on`, 3 clock reads per line). Drawing done inside the V30's time by a catch-up is timed separately
  (`vckit_cu_ticks`) and subtracted. These frames are also left out of the main averages.

What it decides: if the V30 takes ~10 ms more in drawn frames, the cache explanation holds, and the causes
show what stops the lines from batching. If the V30 takes the same time in both, the 10 ms is somewhere else.

**0.1.11 results:**

| | Kerorican | Klonoa |
|---|---|---|
| V30 time, drawn frames (catch-up drawing left out) | **13.18 ms** | 4.78 ms |
| V30 time, hidden frames | 4.19 ms | 5.26 ms |
| catch-ups per drawn frame / lines each | **69.7 / 2.1** | 5.0 / 28.8 |
| main causes | RAM writes to pages 0x41-0x4D (tile data, 0x4000-0x4DFF), ~3.3 each per frame | port 0x10 (BG X scroll, 4 a frame: a split screen), end of frame |
| extra I-cache misses / stall cycles in a drawn frame | +44 k / +1.74 M (~6.5 ms) | +2.5 k / +0.04 M |
| extra D-cache read misses / stall cycles | +8.3 k / +1.05 M (~3.9 ms) | +4.5 k / +0.72 M |

- **Confirmed:** in Kerorican the V30 runs ~9 ms slower in drawn frames than in hidden ones, for the same work.
  Drawing is pushing the CPU emulator's code (mostly) and data out of the caches. Klonoa's V30 doesn't slow down.
- **Why catch-up didn't help Kerorican:** the game writes tile data all through the visible frame (pages
  0x41-0x4D, ~70 times a frame), so the lines come in batches of ~2 and drawing still takes turns with the CPU.
  In Klonoa catch-up batches fine (29 lines), but Klonoa never had the problem.
- Code sizes (0.1.10 build): `wsScanline` 10.4 KB, `wsGetTile` 2 KB, sound 3 KB, `v30mz_execute_inner` 75 KB
  (its hot part for one game is much smaller). The I-cache is 16 KB.

Options considered next: drop catch-up (no gain, ~0.4 ms cost per frame); make the renderer's code smaller
(gfx.c / tcache.c at -Os) so both fit better in the I-cache; or draw on the second CPU core (the o3ds
syscore), which has its own L1 caches and would also run the drawing in parallel. That needs research first:
the time limit on app threads on core 1, and how other 3DS emulators use it.

### 0.1.12: catch-up removed, drawing code built for size (tested 2026-12-19: worse)

- `core-patches/w-catchup.patch` removed (no gain on hardware, ~0.4 ms per frame cost); zz-measure.patch is back to
  its 0.1.9 form. With the core the same as 0.1.9 again, the 0.1.6 PGO profile fully matches (no warnings).
- `GFX_OPT=Os` (build.sh): gfx.c (the line renderer) and tcache.c (tile decoding) are compiled with `-Os
  -fno-unroll-loops`. build.sh appends a target-specific `CFLAGS +=` to the core's Makefile, which comes last on
  the command line and so beats `-O3 -funroll-loops`. `wsScanline` shrinks from 10.4 KB to 3.0 KB, `wsGetTile`
  from 2.0 to 1.8 KB. The idea: the renderer evicts less of the V30 from the 16 KB I-cache. The drawing itself
  may get a little slower.
- The benchmark keeps the 0.1.11 V30 timing (drawn vs hidden frames), and the build line in the log and
  `bench-results.txt` says "(drawing code -Os)".

**0.1.12 results:**

| | 0.1.9 | 0.1.12 (-Os drawing) |
|---|---|---|
| Kerorican per refresh | 21.41 ms | 22.52 ms |
| Kerorican V30 drawn / hidden frames | (0.1.11: 13.18 / 4.19) | 13.59 / 3.86 ms |
| Kerorican extra I-cache misses in a drawn frame | +33 k | +33 k |
| Klonoa per refresh | 15.24 ms | 18.64 ms (drawing 8.97 -> 12.48 ms) |

Shrinking the renderer from 10.4 KB to 3 KB left Kerorican's I-cache misses and its V30 gap exactly where they
were, and made Klonoa's drawing much slower. So -Os is dropped, and the renderer's code size isn't what slows
the V30.

**A better explanation: Kerorican works in a 2-frame rhythm.** The benchmark alternates hidden, drawn, hidden,
drawn from the same saved moment, so the drawn frames are always the same frames of the game's own cycle. If
the game does its heavy work (logic, decompressing graphics into tile RAM: the ~70 tile writes seen in 0.1.11)
every other frame, all that work lands in the "drawn" frames. The numbers fit:
- The V30's average over both kinds of frame, (13.6 + 3.9) / 2 = 8.7 ms, matches the V30 time measured in real
  play in 0.1.5 (8.16 ms, sampled in hidden frames, which fall on both halves of the cycle).
- Drawn frames run ~2.2 M more ARM instructions, far more than drawing needs (Klonoa: ~1.5 M for more drawing work).
- Klonoa (no such rhythm) shows no V30 gap.
If that's right, "drawn - hidden" was never the cost of drawing in Kerorican. Its real cost is the V30 (~8.7 ms a
frame on average, ~11 ms per refresh) plus ~6-7 ms of drawing per refresh. The fix would be CPU speed (lazy flags,
an assembly V30 core), and the cache work (catch-up, -Os, the second-core plan) was aimed at the wrong thing for
this game. To be confirmed by the next build (two benchmark passes with opposite order, V30 instructions counted
per frame).

### 0.1.13: two-pass benchmark (tested 2026-12-19)

- Drawing code back to the core's normal level (`GFX_OPT` empty).
- The benchmark runs two passes of 600 frames from the same `bench.state`. Pass 1 draws the odd frames, pass 2
  (the state loaded again) the even ones. The main numbers average both passes, so a game's own 2-frame rhythm
  cancels out, and drawn - hidden is the real cost of drawing. That holds for every game from now on, not only
  Kerorican.
- Per pass, the log gives drawn / hidden ms and **V30 instructions per frame** (zz-measure's `vckit_cnt_insn`).
  If Kerorican's drawn frames run far more V30 instructions in pass 1 and fewer in pass 2, the 2-frame rhythm
  explanation is confirmed.
- `bench-results.txt` lines now say "2 passes:". Older single-pass lines for Kerorican are biased (drawn = the
  heavy half of the cycle); "per refresh" isn't comparable across that change.

**0.1.13 results: the 2-frame rhythm is confirmed.**

| Kerorican | drawn | hidden | V30 instructions drawn / hidden |
|---|---|---|---|
| pass 1 (drawn = odd frames) | 19.97 ms | 3.49 ms | 9,698 / 1,930 |
| pass 2 (drawn = even frames) | 10.78 ms | 11.82 ms | 1,930 / 9,698 |
| both passes | 15.37 ms | 7.66 ms | |

- Kerorican alternates a heavy frame (~9,700 V30 instructions) and a light one (~1,900). The single-pass benchmark
  always put the heavy frame on the drawn side.
- Real cost of drawing in Kerorican: **7.72 ms** (layers 5.9 ms after removing the clock cost, hand-off 0.87,
  the rest 0.96). V30: 8.61 / 8.28 ms per frame on average in drawn / hidden frames, so no cache slowdown worth
  mentioning. The 0.1.9-0.1.12 explanation (drawing evicts the V30) was wrong; catch-up, -Os and the second-core
  plan aimed at a problem Kerorican doesn't have.
- **Per refresh: Kerorican ~17.4 ms of 16.72** (about 0.7 ms short on average; the heavy half of the cycle is
  worse), Klonoa 14.99 ms (keeps up).
- The heavy frame's extra ~7,800 V30 instructions cost ~8.3 ms, ~1.07 us (~290 ARM cycles) each. That's the
  target: the V30 interpreter (flag work, lazy flags) and whatever the heavy frame does a lot of (block moves?
  memory writes into tile RAM).

### 0.1.14: one copy of the V30 code, hot instructions first (tested 2026-12-19)

Why not lazy flags (the 0.1.13 plan): the core already stores flags MAME-style, as raw values that are only turned
into flag bits when something reads them (`SetSZPF_Byte` is one store; `ZF` is `ZeroVal==0`). Full lazy flags
would save a handful of ARM instructions per maths instruction, maybe 3%, not the ~290 cycles per V30
instruction we see.

What the 0.1.13 hardware counters show instead: in Kerorican's heavy frames about a third of the time
(~1.1 M of ~3.2 M cycles) is the CPU **waiting for instructions** to load. The o3ds ARM11 has a 16 KB
instruction cache. The V30 interpreter loop was 77 KB, plus a 53 KB second copy (`DoOP_prefixed`) that 0.1.5
added so prefixed instructions (segment override `ES:`/`SS:`/`CS:`/`DS:`, `LOCK`, `REP`) could keep the
main loop inlined. In Roxy's 0.1.6 recording, ~7% of all instructions had a segment prefix, so both copies were hot.

Opcode counts: the 0.1.6 PGO recording (`wsrunner/pgo/ws-pgo-profile.bin`) read back with `gcov` (notes files from
the 0.1.6 sources compiled with `-ftest-coverage`, same paths as the record build). 48.4 M instructions, 175
different opcodes; the top 110 make up 99%. Top: `mov r16,rm` 8.1%, `mov r8,rm` 6.0%, `jz` 5.7%, group `83`
5.0%, `test` 4.4%, `mov rm,r16` 4.0%, `jnz` 3.9%, `ES:` 3.7%.

New core patch **`v30-tight.patch`** (applies after `v30-speed`):
- The instruction handlers moved unchanged to a new file, `mednafen/wswan/v30mz-ops.inc`, included twice.
- `DoOP` (inlined in the main loop) keeps only the hot set: those 110 opcodes plus every prefix byte
  (`v30_hot[]` bitmask). For any other opcode the `OP()` macro becomes `goto cold`, so the compiler drops that
  handler's code from the loop.
- `DoOP_cold` is a normal function with every handler; the main loop calls it for the other 1% of instructions.
- Prefix bytes no longer call a second copy: they fetch the next byte and jump back to the top of the same
  switch (`NEXT_PREFIXED`). `seg_prefix` is cleared once the instruction is done, as the prefix handlers did
  after their call. No interrupt check between a prefix and its instruction, as before.
- Result on the 3DS build: main loop 77 KB + 53 KB copy -> **55 KB, no copy** (`DoOP_cold` 50 KB, rarely run).
- PC check (`wsrunner/pctest/run.sh`, 500 generated ROMs, picture + sound + full save state every frame):
  **0 of 500 differ** from the 0.1.13 core.
- Cost: the interpreter loop changed shape, so the 0.1.6 profile no longer matches it (GCC quietly builds it
  without profile; the rest of the core keeps theirs). If 0.1.14 is faster, a new recording (record build) can
  get that ~1-2% back.

What to look for in the 0.1.14 benchmark (same bench spots): Kerorican per refresh under 16.72 ms; in the
hardware lines, fewer instruction cache misses and fewer "cycles waiting for instructions". Klonoa should
also be a bit faster.

**0.1.14 results (Roxy's o3ds, same bench spots):**

| | 0.1.13 | 0.1.14 |
|---|---|---|
| Kerorican per refresh | 17.38 ms | **16.87 ms** (budget 16.72) |
| Kerorican V30, drawn / hidden frames | 8.61 / 8.28 ms | 8.03 / 7.68 ms |
| Kerorican heavy frame: cycles waiting for instructions | 1.115 M | 0.878 M |
| Kerorican instruction cache misses (heavy drawn frame) | 39,918 | 32,199 |
| Klonoa per refresh | 14.99 ms | 15.06 ms |

- Kerorican's V30 got ~7% faster (~0.6 ms a frame) even without its PGO profile; it's now ~0.15 ms per
  refresh short of full speed on average.
- Klonoa unchanged (+0.07 ms, noise or the lost profile); its V30 (4.7 ms) was never limited by code loading.
- Next: a new PGO recording so the interpreter gets its profile back (0.1.7 vs 0.1.8 showed 1-2%).

### 0.1.15: new PGO record build (built 2026-12-19)

- Same code as 0.1.14, built with `CORE_PGO=record build.sh` (the committed `build.sh` still defaults to `use`).
  The core counts every branch while played, so it runs much slower than normal; that's expected.
- When a game stops (quit or change game), `pgo_write()` saves `sdmc:/3ds/vckit/ws-pgo-profile.bin`,
  replacing the 0.1.6 recording. Play Kerorican and Klonoa for a few minutes each (normal play; B skips the
  benchmark at start, it isn't needed here).
- Her file then goes to `wsrunner/pgo/ws-pgo-profile.bin`, and the next build is a normal `use` build. That
  build is **0.2.0**, not 0.1.16: the CIA's micro version can't go above 15.

### 0.2.0: PGO use build from the new recording (tested 2026-12-19)

- Roxy's 0.1.15 recording (`wsrunner/pgo/ws-pgo-profile.bin`, 51,426 bytes): ~58 s of Kerorican then ~32 s of
  Klonoa in one session. The counts add up while the app stays open (switching games with X keeps them), so
  the file saved when she quit Klonoa holds both games.
- Same code as 0.1.14; the V30 loop now has a matching profile again.
- With the profile, GCC grew the V30 main loop from 55 KB to 70 KB (more inlining on hot paths). `DoOP_cold` went
  from 50 KB to 44 KB. PGO also puts hot code paths next to each other, so whether the net effect on the
  instruction cache is better or worse is what this benchmark shows.
- Compare with 0.1.14 (16.87 ms per refresh for Kerorican, 15.06 for Klonoa).
- Version 0.2.0 because the CIA micro version can't go above 15.

**0.2.0 results:** Kerorican **17.00 ms** per refresh (0.1.14: 16.87), Klonoa **14.97** (0.1.14: 15.06).
Kerorican's V30 8.12 / 7.91 ms (0.1.14: 8.03 / 7.68); heavy frame waiting for instructions 0.99 M cycles
(0.1.14: 0.88 M), instruction cache misses 34,313 (32,199). So for Kerorican the bigger loop cost more than the
profile gained; Klonoa gained a little.

### 0.2.1: profile kept, V30 loop not grown (tested 2026-12-19)

- What grew the loop: GCC's **tracer** (`-ftracer`, turned on by `-fprofile-use`). It makes copies of hot code
  paths (tail duplication) so each copy can be optimised for one path. Size test with the profile: as built
  70 KB; `-fno-tracer` 61 KB; no unrolling or -O2 didn't help (69-70 KB); loop peeling/unswitching no change.
- `build.sh` adds `mednafen/wswan/v30mz.o: CFLAGS += -fno-tracer` to the core Makefile (`V30_FLAGS`, empty to
  turn off). Everything else as 0.2.0, same profile.
- V30 loop: 61 KB with profile (0.1.14: 55 KB without; 0.2.0: 70 KB with). To beat: 0.1.14's 16.87 ms for
  Kerorican, 0.2.0's 14.97 for Klonoa.

**0.2.1 results (bench-results.txt): best so far for both games.**

| per refresh (budget 16.72 ms) | 0.1.13 | 0.1.14 | 0.2.0 | 0.2.1 |
|---|---|---|---|---|
| Kerorican | 17.38 | 16.87 | 17.00 | **16.45** |
| Klonoa | 14.99 | 15.06 | 14.97 | **14.76** |

- Kerorican now keeps up on average (0.27 ms to spare); its heavy frames are still over budget on their own,
  the light ones make up for it. Klonoa has ~2 ms to spare.
- The fine-tuning stops here (Roxy and I agreed, 2026-12-19): 0.2.1 is the base. Next is the 75 Hz judder,
  which needs drawing every frame, so it also needs more speed (see the judder research in research.md).

### 0.2.2: top screen refresh-rate test (built 2026-12-19)

Emulator unchanged from 0.2.1. New: **Up while paused** opens a screen test (`screen_test()` in main.c), to find
out whether the o3ds top LCD accepts a faster refresh, ahead of a 75 Hz mode (research.md "75 Hz WonderSwan").

- On entry it reads the top screen's display controller registers (PDC0, GSP `0x400400`-`0x400464`, with
  `GSPGPU_ReadHWRegs`) and logs them. If the horizontal ones aren't the known values (450, 209, 449, 449, 0, 207,
  209, 453/449 and 449/209 at 0x60, from fastboot3DS), the test refuses to change anything.
- Rates offered (Left / Right, A to try): normal 59.83 Hz (horizontal total 450), 65 Hz (414), 70 Hz (385),
  75.4 Hz (357; the WonderSwan is 75.47). Vertical timing (413 lines) is never touched. Shorter lines: the
  horizontal total and every horizontal position register move down by the same amount (`st_shift`), so the
  240 visible pixels, the front porch and the sync stay the same length and only the blank part before the
  picture gets shorter. Positions are written before the total when shrinking, the total first when growing.
- Safety: a new rate switches back by itself after 10 s unless A is pressed again; B, leaving the test, HOME,
  closing the lid and exiting the app always switch back (`aptHook` on suspend / sleep / exit). Only the top
  screen is touched, so the bottom screen (controls, measured rate) stays readable whatever the top shows.
- Measured rate: refreshes counted with `C3D_FrameCounter(0)` (top screen VBlank) against the system tick,
  every second, on screen and in the log ("screen test: ... measured N refreshes per second").
- Top screen pattern: a bar moving 4 pixels per refresh (smooth = every refresh shown), a square that swaps
  red / green every refresh, and blue marks on the left and right edges (a shifted or cut picture shows there).

**0.2.2 result:** the registers read back exactly as expected (`1c2 d1 1c1 1c1 0 cf d1 1c501c1 ...`, 0x60
`1c100d1`; vertical total `19d` = 413), so the o3ds top screen uses the fastboot3DS values. Measured 59.81-59.87
the whole time, but the log has no "switched to" line: no faster rate was ever applied. Most likely the rate
picker didn't react (D-pad only). Nothing about the LCD learned yet.

### 0.2.3: screen test fixes (tested 2026-12-19)

- The rate picker takes the D-pad, the circle pad, or L / R, and shows `< rate >`.
- Every key press in the test is logged; on each switch the log gets the `GSPGPU_WriteHWRegs` result and the
  registers read back (0x00, 0x04, 0x14, 0x1C, 0x60), so a write the system refuses shows up.

**0.2.3 result: the o3ds top LCD runs faster.** Every write returned 0 and read back as intended (75.4 Hz:
0x00 `165` = 357, 0x04 `74`, 0x14 `72`, 0x1C `1680164`, 0x60 `1640074`; 65 Hz: 0x00 `19e` = 414). Average of the
per-second counts (each second alternates by one refresh, e.g. 74.8 / 75.8):

| mode | horizontal total | expected | measured |
|---|---|---|---|
| normal | 450 | 59.83 | 59.83 |
| 65 Hz | 414 | 65.03 | 65.02 |
| 70 Hz | 385 | 69.93 | 69.80 |
| 75.4 Hz | 357 | 75.42 | 75.33 |

- Refresh follows pixel clock / (H x 413) as predicted (pixel clock ~11.12 MHz). 357 gives ~75.4 Hz, 0.1-0.2%
  under the WonderSwan's 75.47: small enough for the sound to absorb with a tiny resample.
- Roxy: the red / green square "flickered more orange" at the faster rates (red and green swapping every
  refresh blend to yellow-orange; faster swaps blend more). She reported no other problem; whether the bar,
  edges and picture looked right is still to confirm. Kept for ~10 s at 75.4 Hz, switched back cleanly every time.
- So a real 75 Hz mode is possible on her o3ds. It needs every WonderSwan frame drawn in 13.25 ms.

### 0.2.4: 75 Hz mode (built 2026-12-19)

The top screen can run at ~75.4 Hz (0.2.3 result), so each WonderSwan frame gets its own refresh. main.c:

- **Setting:** per game in `refresh.txt` (`75` or `60`, default 60); **Down while paused** switches it right away
  (`hz75_toggle`). The pause screen shows "Down: 75 Hz screen (now 60 Hz)" or the other way round.
- **Turning it on** (`hz75_set`): reads the normal timing (`st_read_check`, refuses if it isn't the known one),
  then writes the screen test's 75.4 Hz mode (horizontal total 357, `st_apply(3)`), and sets
  `screen_hz = 59.8261 x 450 / 357` (75.41).
- **Pacing:** `SCREEN_HZ` is now the variable `screen_hz`. `run_frames` already counts refreshes and adds
  `core_fps / screen_hz` frames per refresh, so at 75 Hz it runs one frame per refresh (drawn), and two (the first
  not drawn) when it falls behind or the 0.1% difference adds up. Game speed stays right either way; a frame not
  drawn is a picture shown twice. The sound's rate control (+-0.5%, `audio_push`) absorbs the small rate difference.
  The stutter check (1.5 refreshes) and the benchmark's budget (13.26 ms per refresh) follow `screen_hz`; the
  benchmark at game start uses the game's setting.
- **When it's on:** from game start (after the benchmark) until the game closes. Off on HOME, closing the lid and
  exit (`hz75_hook`, an `aptHook`), back on when the game returns. The screen test turns it off while it runs.
- **Log:** "refresh: 75 Hz mode" at start; at close, "75 Hz mode: N frames, M not drawn (x%)": each not-drawn frame
  is one repeated picture, so x% says how often it hitched.
- Only the top screen changes; a game swiped to the bottom screen runs at the top screen's pace but shows on the
  60 Hz bottom screen (judders there, as before).

### 0.2.5: screen-transition stutter, send-to-claude.zip (tested 2026-12-19)

**Transitions (from the 0.2.1-0.2.3 Kerorican logs).** In normal play the game's V30 runs ~2,200 instructions a
frame and is halted ~85% of the time. In screen transitions it runs 8,000-11,000 and is halted about half the
time (decompressing the next screen, probably), so a frame costs 9-11 ms of V30 alone. `run_frames` then ran up
to 4 frames per refresh to keep the game's speed: single loops of 50-80 ms, ~14 pictures a second in jumps, and
200-280 "sudden jumps" a second in the sound.
- Change: at most **2 frames per refresh** (one not drawn); frames beyond that are dropped (`frames_due` reset),
  so the game slows down a little in transitions instead of jumping. Sound can run short there (the existing
  "sound dry" handling). Normal play is unaffected (it never needs more than 2).
- The real fix is a faster V30 (~1 us, ~270 ARM cycles per instruction now).

**send-to-claude.zip** (`write_send_zip`, after the log is closed in `game_stop`): `sdmc:/3ds/vckit/send-to-claude.zip`
with the `.txt` files of `ws-logs/` (not the `.wav`), the `.txt` files of the title folder and each game folder
(`game-folders/...`: bench-results, filter, palette, refresh, screen; not saves or bench.state), and
`ws-pgo-profile.bin` if present. Plain "stored" zip (no compression), CRC-32, written by hand (local headers +
central directory); checked on PC with `unzip -t`. Roxy downloads it through 3dsDL in her tablet's browser.

**0.2.5 results (first send-to-claude.zip: it works, 15 files).**
- Transitions: the longest loops dropped from 67-80 ms (0.2.4, up to 4 frames) to 40-45 ms (2 frames); in those
  seconds the game runs at ~63-67 frames a second instead of 75 (slows a little) with 45-49 pictures shown.
- 75 Hz mode, as logged at game close: **Kerorican 35% of frames not drawn, Klonoa 30-33%**. Klonoa's drawn frame
  (13.58 ms) plus the rest of the loop (~1 ms) is just over the 13.26 ms budget, so it falls behind almost every
  refresh and alternates drawn / not drawn: roughly 50 new pictures a second, unevenly. Klonoa also averaged
  ~67 frames a second (game slower). So the 75 Hz mode needs more speed before it's better than 60 Hz:
  drawn frames under ~12 ms (Klonoa ~12% faster, Kerorican more).
- Benchmark 0.2.5 at 60 Hz: Kerorican 16.63 of 16.72 ms per refresh (0.2.1: 16.45; the catch-up cap doesn't
  touch the benchmark: noise or the log/zip code), Klonoa 13.59 ms drawn.

Not yet: more speed work from the 0.1.1 log (the CPU core itself, profile-guided optimisation like the GB runner),
save states, sound filter choice, the VCkit menu.

## Building everything

| What | How |
|---|---|
| Emulator template | `proof/snes9x/build.sh` (Docker `devkitpro/devkitarm`). Then copy the built `.elf` (stripped) to `app/assets/templates/snes9x/snes9x.elf` and raise `templateVersion` in `builder.dart`, so phones refresh their copy. |
| makerom / bannertool for Android | `NDK=… proof/android/build-tools.sh`, then copy to `jniLibs/arm64-v8a/lib*.so`. |
| VCkit Link | `companion/build.sh`. The version comes from `companion/VERSION`. It also updates the copy in `app/assets/companion/`. |
| APK | `flutter build apk --release` in `app/`, or GitHub Actions (signed with the key in repo secrets; see signing.md). |

## Testing

- `app/test/roms_test.dart`: name cleanup, ID picking and collisions, versions, settings and save stamps,
  save size checks, VCkit game detection.
- **Azahar** (3DS emulator, built from source in the dev container): used to test file logic
  (settings folders, stamps, save import) and VCkit Link's replies.
  - It draws this Snes9x garbled, which is a known issue.
  - Its networking behaves like a PC, so a pass there isn't proof for a real 3DS.
- **Real 3DS (o3ds, Luma):** what we test on before calling anything done.

### 0.2.6: top screen timing safety reset (built 2026-12-19)
Problem: after using the 75 Hz mode, Roxy's HOME menu ran very slow until a full power-off. The top screen
was left at ~75 Hz, and the HOME menu times itself to the screen.

Cause (confirmed in libctru's `apt.c`, `aptWaitForWakeUp`): when the app is closed from the HOME menu,
the system first wakes it with `APTCMD_WAKEUP_EXIT`, and that runs the ONRESTORE hook. Our `hz75_hook`
took that as "back from HOME" and turned 75 Hz on again just before the app closed. Also, the ONEXIT
hook runs inside `aptExit`, after `gfxExit` has closed the GPU service, so a reset there can't write.

Fix:
- `st_force_default()` writes the known normal timing from constants (horizontal total 450 first,
  then the positions, then 0x60), reads it back, and tries up to 3 times. It no longer uses a copy
  read earlier, which could itself be wrong.
- Every switch back to normal uses it, even if the "75 Hz on" flag already says off.
- The ONRESTORE/ONWAKEUP hook doesn't re-apply 75 Hz when `aptShouldClose()` is true (the app is closing).
- At app exit it unhooks and resets the timing before `C3D_Fini`/`gfxExit`.
- At app start it checks the timing and resets it if a crash left it changed. This is logged at the
  next game start as "screen timing: ... wasn't at its normal timing when the app started".

### 0.2.7 (side branch `claude/ws-fast-v30`): is code size what limits the V30? (built 2026-12-19)
Why: NitroSwan (hand-written ARM assembly V30) runs WonderSwan games at full 75 fps on the DS-mode CPU
of Roxy's 3DS, a much slower chip, while our C core barely keeps up on the 268 MHz ARM11. The o3ds's ARM11
has a 16 KB instruction cache and no L2 cache. Our main V30 loop was ~61 KB, so the CPU likely keeps
reloading the interpreter's own code from slow FCRAM. That's a guess this build tests.

What changed (`zzz-small.patch`, and `V30_FLAGS` in build.sh):
- A memory read is only the page-table lookup now. Before, every read site also had the "fast memory
  on?" test and two fallback calls written out in full. The rare cases (cartridge SRAM, WonderWitch carts)
  go through one out-of-line function, `vckit_read_slow`. For WonderWitch, `vckit_update_pages` leaves the
  whole table NULL, so every read takes the old path.
- A memory write is one call. `cpu_writemem20` isn't inlined any more, so the tile-cache and palette
  bookkeeping isn't copied into every instruction.
- v30mz.c is compiled with -O2 and no loop unrolling (the rest stays -O3 + PGO).
- Main loop: 60.8 KB -> 38.6 KB. PC check: 0 of 500 ROMs differ.

How to read the result: if Kerorican's per-refresh time drops clearly below 0.2.1's 16.45 ms, code size
matters, and the next step is a compact rewrite of the instruction handlers (shared operand-decode and
flag code, so the loop fits in 16 KB). If it's the same or slower, size isn't the limit.

**0.2.7 result (tested 2026-12-19, benchmark vs 0.2.5): code size matters.**

| | 0.2.5 | 0.2.7 |
|---|---|---|
| Kerorican, per refresh (60 Hz) | 16.63 ms | **15.50 ms** |
| Kerorican, V30 time per frame (drawn / hidden) | 7.75 / 7.52 ms | **6.98 / 6.72 ms** |
| Kerorican, instruction cache misses per hidden frame | 5987 | **4118** |
| Klonoa, hidden frame | 4.78 ms | **4.37 ms** |
| Klonoa, V30 time per frame | 4.47 / 4.55 ms | **4.13 / 4.18 ms** |
| Klonoa, drawn frame | 13.58 ms | 13.89 ms |

- The V30 got about 10% faster and the instruction cache misses fell by about 30%, with the same V30
  work. So the 16 KB cache really is a limit, and a smaller loop is worth going further with.
- Klonoa's drawn frames got 2% slower. Its drawing code had more cache misses (11960 -> 14148), probably
  because the code moved around in memory and now collides with something else in the cache. Not
  confirmed; to watch.
- Kerorican's frame is about half V30 and half drawing (drawn 13.9 ms = V30 7.0 + drawing 7.8). At
  75 Hz (13.26 ms budget), the V30 needs to drop to about 5.5 ms.

### Code check (2026-12-19, side branch): silly-code review of the runner
Roxy asked for a check for silly code before the V30 rewrite. I read all of `main.c` (sound, saves, log,
background writer, drawing, pacing, benchmark, 75 Hz, zip) and the core's `retro_run`.

Fixed (goes into the next build):
- **Cache flush too big:** every drawn frame flushed the whole 128 KB picture buffer, though only the
  rows the frame wrote (144, or 224 for a vertical game) change. It now flushes only those, about 72 KB.
  This is part of the "picture hand-off" time (0.87 ms per drawn frame in the Kerorican benchmark).
- **Failed background save not retried:** the save's checksum was marked "written" when the save was
  handed to the background writer, so if the SD write failed it was only tried again after the game
  changed the save. Now a failure clears the checksum, and the next save check (every 10 s) writes it
  again.
- **Misleading log line:** "cycle counter 3.0 million a second". The counters only count while our
  threads run, and the check sleeps, so it reads low. The wording now says so (nothing was wrong with
  the counts).

Checked and fine: sound queue and rate control, the zip writer, game list, save paths, APT hooks (they
all run on the main thread: `aptHandleSleep` and the HOME paths are called from `aptMainLoop`), the core
options (the core's own 60 Hz mode is off, frame skip is driven by us), and sound mixing (0.18 ms per frame).

Known, left as is:
- The measuring counters in the core (`zz-measure`: one count per V30 instruction and per write) cost
  a few percent. They feed the benchmark's numbers, which we still need.
- The texture upload (`C3D_SyncDisplayTransfer`) waits for the GPU and copies the full 256x256. Making
  it not wait could save part of the 0.87 ms, but it needs care with the texture layout: a later step.
- The benchmark's "per refresh about X of Y ms" uses the game's own refresh setting (Klonoa at 75 Hz,
  Kerorican at 60 Hz). Only compare a game with itself.

### 0.2.8 (side branch): leaner code from the second review (built 2026-12-19)
Roxy asked for a second pass looking for code that could be simpler or faster. All of it is in
`zzz-small.patch` plus the runner fixes above. PC check: 0 of 500 ROMs differ.

Drawing (about half of every drawn frame):
- **Tile lookups inlined.** `wsGetTile` was a call into another file for every tile of every line
  (29 tiles x 2 layers x 144 lines, about 8,400 calls per drawn frame). The usual case, a tile row
  that's already in the cache, is now handled inline in `gfx.c` (`vckit_tile`). Only a row that has
  to be rebuilt still calls `wsGetTile`.
- **Mono shades worked out once per line.** Black-and-white games (Klonoa) looked up 4 shades per
  tile per layer, about 230 lookups a line. Now the table for all 16 palettes is built once at the
  start of the line, which is 64 lookups.
- **1 MB table removed.** Mono tile rows were decoded through `tiles[256][256][2][8]`, a 1 MB table
  built at start-up. Each lookup landed somewhere random in it and pushed useful data out of the
  data cache. The bits are now worked out directly with shifts. Same values, 1 MB less memory.

V30 memory access:
- **16-bit reads:** one page-table lookup for both bytes, unless the word crosses a 64 KB page edge.
  Before, it was two separate lookups.
- **16-bit writes:** one call instead of two. The same two byte writes happen, low byte first.

Sizes: the main V30 loop is 39.9 KB (38.6 in 0.2.7; the inline 16-bit read costs a little space but
saves a lookup each time). The tile-cache module's memory went from about 1.1 MB to 132 KB.

**0.2.8 result (tested 2026-12-19, benchmark vs 0.2.7):**

| | 0.2.7 | 0.2.8 |
|---|---|---|
| Klonoa, drawn frame | 13.89 ms | **12.41 ms** |
| Klonoa, drawing part | 9.52 ms | **7.84 ms** |
| Klonoa, per refresh at 75 Hz (13.26 budget) | 13.90 | **12.42: fits** |
| Kerorican, drawing part | 7.79 ms | **7.50 ms** |
| V30 time (Kerorican / Klonoa) | 6.98 / 4.13 ms | 7.48 / 4.37 ms (worse) |
| Kerorican, per refresh | 15.50 ms | 15.74 ms |

- The drawing changes worked: 18% less drawing time in Klonoa, 4% in Kerorican. In the benchmark,
  Klonoa now fits the 75 Hz budget.
- The V30 got about 6-7% slower, with more instruction cache misses (Kerorican hidden frames 4118 ->
  5217). The likely cause is the inline 16-bit read, which made the loop 1.2 KB bigger. That's the
  same lesson as 0.2.7: the loop's size matters more than saving a lookup.
- Also in the log: HOME was pressed while the game was loading, so the 75 Hz switch ran while the app
  was going to the background. The write failed with `d8202a06` (the GPU belongs to the HOME menu
  then), the mode was still marked on, and the check afterwards couldn't read the screen and said
  "NO". Nothing was actually changed on the screen.

### 0.2.9 (side branch, built 2026-12-19)
- **16-bit read back to two plain reads** (the 0.2.6 code). The 16-bit write stays one call. Loop:
  39.2 KB. If the V30 time goes back to 0.2.7's, the read was the cause.
- **75 Hz safety:** `hz75_set` doesn't switch while the app is closing or in the background
  (`aptShouldClose()` / `!aptIsActive()`). If the screen doesn't take the write, it stays at 60 Hz and
  isn't marked on. `st_state()` tells "couldn't read" (no GPU access) apart from "not normal", so
  the log doesn't report a false "NO".
- PC check: 0 of 500.

**0.2.9 result (tested 2026-12-19):**
- V30 time is still 7.47 ms in Kerorican (0.2.8: 7.48, 0.2.7: 6.98). So the inline 16-bit read
  wasn't the cause. What's left is the one-call 16-bit write, or the code simply sitting at different
  addresses (the instruction cache is 4-way set associative, so where code lands can make pieces evict
  each other).
- Klonoa at 75 Hz in real play: still 31% of frames not drawn. Drawn frames take 16-21 ms in play,
  against 12.6 ms in the benchmark. The saved benchmark spot is a calm moment, much lighter than
  normal play, so "fits 75 Hz in the benchmark" doesn't mean it fits in play.
- The 75 Hz switching worked cleanly (on, then back to normal, checked: yes).

### 0.2.10 (side branch, built 2026-12-19)
- The V30 code is exactly 0.2.7's again (the 16-bit write is two calls, as before). Loop: 38,636
  bytes, the same as 0.2.7. The 0.2.8 drawing changes stay. If the V30 time goes back to ~6.98 ms,
  the 16-bit write was the cause. If it stays at ~7.47, it's where the code lands in memory.
- PC check: 0 of 500.

**0.2.10 result (tested 2026-12-19), with a new game: Judgement Silversword Rebirth Edition (colour, vertical shmup):**

| | Kerorican | Klonoa (new, busier spot) | Silversword |
|---|---|---|---|
| drawn / hidden frame | 13.65 / 6.26 ms | 14.06 / 5.17 ms | **33.85 / 18.47 ms** |
| V30 per frame | 7.16 ms | 5.1 ms | **~19 ms** |
| V30 instructions per frame | 1.9-9.7K | 5.2-5.4K | **18.5K, every frame** |
| instruction cache misses, hidden frame | 4,018 | 7,317 | **42,045** |
| picture hand-off, drawn frame | 0.87 ms | 0.86 ms | **7.21 ms** |

- Kerorican's V30 time went from 7.47 back down to 7.16 ms (0.2.7: 6.98). So the one-call 16-bit write
  was most of the 0.2.8 slowdown; the remaining ~2.5% is probably where code lands in memory.
  Kerorican is now at its best yet: 15.29 ms per refresh.
- **Silversword runs at about half speed** in play (38 of 75 frames a second). Its V30 never rests:
  18.5K instructions every frame, about 2x Kerorican's heaviest frames. It also uses many more
  different instructions, so the 39 KB V30 loop misses the instruction cache about 2.3 times per V30
  instruction. A third of its cycles are spent waiting for instructions. This is the strongest case
  yet for the compact V30 rewrite.
- **Vertical games paid ~6 ms per drawn frame for turning the picture.** `video_refresh` turned it
  pixel by pixel while copying it into the texture, with each write 512 bytes from the last, so nearly
  every write missed the data cache (35K write misses per drawn frame against Kerorican's 5K).

### 0.2.11 (side branch, built 2026-12-19): the GPU turns vertical games
- The rows are copied into the texture as they come (the same fast copy as horizontal games). `draw_game`
  draws the picture turned 90 degrees counter-clockwise with `C2D_DrawImageAtRotated`. citro2d's angle
  turns clockwise on screen (its y points down; worked out from `C2Di_CalcQuad`), so the angle is
  -90 degrees. That's the same turn the old pixel copy did: the picture's top row becomes its left
  column. This works the same with every filter (the sharp bilinear pre-scale is done unturned).
- **To confirm on the console:** a vertical game must look the right way up and not mirrored.

**0.2.11 result (tested 2026-12-19):** Silversword's picture hand-off went from 7.21 to 0.86 ms, and
its drawn frame from 33.85 to 27.17 ms. Kerorican was at 15.17 ms per refresh (its best). Silversword
is still at about half speed: its V30 alone takes ~19 ms a frame.

### 0.2.12 (side branch, built 2026-12-19): first step of the compact V30 loop
- `zzzz-alu.patch`: the 48 arithmetic/logic instructions (ADD, OR, ADC, SBB, AND, SUB, XOR, CMP, each in
  6 operand forms) are one block of code instead of 48 copies. Bits 3-5 of the opcode pick the
  operation and bits 0-2 the operand form. Each piece is the original macro, in the original order.
  PC check: 0 of 500.
- The main loop only went from 38.6 to 36.7 KB, less than expected. Measuring the loop's machine code
  per opcode (from the jump table in `.text.hot`) showed why: each handler is only 120-300 bytes, but
  memory access is spread everywhere. There are about 230 inline read sites (each a page-table lookup
  plus a fallback call) and about 190 write calls. That repeated memory code, not the handlers, is
  most of the loop, so it's the next thing to shrink.
- A caution from 0.2.8-0.2.10: changes that should make no difference (one write call instead of two)
  moved the V30 time by ~5%. Where code lands in the instruction cache matters as much as its size,
  so every step has to be measured on the console.

**0.2.12 result (tested 2026-12-19):** slower. Kerorican went from 15.17 to 15.74 ms per refresh (V30
7.16 -> 7.60 ms), Klonoa's V30 5.1 -> 5.2 ms. Silversword's hidden frame improved a bit (18.47 ->
17.68 ms) but it still needs the V30 about twice as fast. Conclusion: tuning the C code moves things by
about 5% either way; a 2x gain needs a different kind of CPU core. Dropped in 0.2.13.

### 0.2.13 (side branch, built 2026-12-19): VCkit's own assembly V30 core
Roxy said go for it (2026-12-19). This is a new CPU core for the common instructions, hand-written in
ARM assembly for the old 3DS, in `wsrunner/core-asm/v30fast.S`. It's VCkit's own code. The ideas come
from how fast GBA/DS-era emulators work, NitroSwan's ARMV30MZ among them; we read how it works but
took no code from it (it has no license).

**Why the C core is slow on the o3ds:** for every byte of every instruction it works out
segment * 16 + offset, looks the 64 KB bank up in the page table and stores the new PC back to
memory. Every instruction goes through a `switch` with a bounds check. The V30 registers live in
memory, and each memory operand calls a function through a pointer table (`GetEA`).

**What the assembly core does differently:**
- **Fast PC.** The program counter is kept as a direct pointer into the ROM (or RAM) the code is in.
  Fetching a byte is one ARM load (`ldrb r0, [PCP], #1`).
- **Threaded dispatch.** Each instruction ends by loading the next opcode and jumping straight to its
  handler through a 256-entry table. There is no loop and no switch.
- **Pinned registers.** The pointer to the CPU state, the PC pointer, the cycle counter, the opcode
  table and the PC limit stay in ARM registers for the whole run.
- **Memory access** is a few small subroutines: a page-table read, and a write that stores straight
  into internal RAM below 0x2000. Anything else goes to the same C code as before: tiles, maps and
  the palette, the sound's wave table, SRAM and other banks.
- **Memory operands** (ModRM) are decoded by one routine with a jump table over the 8 address forms.

**How it stays exactly like the C core:**
- **Shared registers.** Both cores use the same register block (`vckit_v30` in `v30fast.h`;
  Mednafen's `I`, plus `EA`, `EO` and `prefix_base`, are now fields of it). Handing an instruction
  over costs only storing the PC and the cycle counter.
- **Hand-off.** An opcode without an assembly handler goes to the C handler (`vckit_v30_fallback`),
  then the assembly core reads everything back. This covers ports, interrupts, STI/CLI, POPF/IRET,
  string instructions, multiply/divide, shifts, far jumps and segment loads. C may have switched a
  bank or taken an interrupt in the meantime.
- **Cycles** are counted where the C handler counts them. The sound reads the clock during some RAM
  writes, so it has to see the same time. The timestamp is never stored while running: timestamp +
  cycles left stays constant, so it's worked out only when C needs it.
- **The code window.** The fast PC is only used while the whole next instruction lies in the same
  64 KB bank and the same 64 KB segment. Near an edge, or for code that isn't in fast memory
  (cartridge SRAM), C runs that one instruction.
- **The interrupt check is skipped between assembly instructions.** C checks before every
  instruction, but only C code can make an interrupt pending or set IF: port writes, STI, POPF, IRET
  and interrupts are all done in C, and C checks right after each instruction it runs. Between
  assembly instructions the check would always find nothing.
- **Segment prefixes** (e.g. `CS:`) switch the operand base for one instruction. The next opcode goes
  through a second table, which sends opcodes without a handler to C with the prefix set. A third
  table puts the bases back before the instruction after that.
- WonderWitch carts keep the C loop: their flash has its own memory handlers.

**First set of instructions in assembly:** the 48 ALU forms (ADD/OR/ADC/SBB/AND/SUB/XOR/CMP), group
80-83, TEST, INC/DEC and PUSH/POP of word registers, MOV (all register/memory/immediate forms and
A0-A3), LEA, XCHG with AW, NOP, CBW, CWD, the conditional jumps except JP/JNP, JMP short and near,
CALL near, RET, LOOP and the four segment prefixes. Flags are kept in Mednafen's own form (the same
values, same fields), so the C handlers read them unchanged. ARM-native flags could come later.

**A bug found on the way, in VCkit's own v30-tight.patch (0.1.13):** a taken conditional jump left
`DoOP` with `return`, which skipped `seg_prefix = false`. After a segment prefix in front of a taken
jump (rare), the prefix stayed on for the next instruction. The original Mednafen code cleared it.
Fixed in the C core too (`JMP_DONE`).

**Testing:**
- `wsrunner/pctest/cpu/` (new) is a lockstep test bench. It runs random V30 programs (mostly
  well-formed instructions, mixed with random bytes) through both cores and compares the whole
  machine after every short run: registers, flags, cycle counters, timestamp, RAM, SRAM and a log of
  every port access, slow memory access, sound catch-up and palette write. It's built for ARM Linux
  and run with qemu-arm. `STEP=1` runs one instruction at a time to find the first one that differs.
  - It found three real mismatches. Mednafen's `EA` and `EO` are reused across instructions by
    LES/LDS, far jumps with a register operand and LEA with a register operand, so they had to become
    shared. `prefix_base` ends up in save states, so it was shared too.
  - Result: 0 differences over 300 programs (22 million V30 cycles).
- `wsrunner/pctest/run.sh` gained `ARM=1` (build both cores for ARM, run them with qemu) and `AX`/`BX`
  (extra flags per side). The 500-ROM frame test compares the C core (`AX=-DVCKIT_NO_ASM`) with the
  assembly core.
- The log's instruction counts now count only the instructions run in C (the ones the assembly core
  hands over), so they show how much still falls back.
- Final frame test with all patches: 0 of 500 ROMs differ between the C core and the assembly core.

**A Mednafen bug found by the frame test (fix-eeprom.patch, new):** on carts with no internal-cart
EEPROM save, `eeprom_size` is 0, and Mednafen masks the EEPROM address with `eeprom_size - 1`, which
is then 0xFFFFFFFF. A game that touches ports C4/C5 anyway reads and writes far outside the EEPROM
buffer and corrupts whatever memory sits there. Which memory gets hit depends on how the build lays
memory out, so it showed up as one ROM (out of 500) acting differently between two builds. The
patch masks with 0 instead when there is no EEPROM, so those accesses stay at byte 0.
