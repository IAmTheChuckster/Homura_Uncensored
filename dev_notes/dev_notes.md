# developer notes - HOMURA (Taito Type X) PC shim

Everything needed to rebuild the PC shim and the English test menu tool, why they are built this way, what was verified and what was not. Add to this file whenever the shim, the tool or a finding changes.

## Current state

| Item | State |
|---|---|
| PC shim `dsound.dll` | Working: boots, JVS handshake, input, saves, windowed/fullscreen, scanlines. Committed. |
| English test menu tool | Working, checked in game for the main menu. Committed. |
| Web patcher (`index.html`) | Working, the main way to patch: red effects in `game.exe`, recoloured blood sheets, bundles `dsound.dll`. Checked in the browser: its output equals the CLI tool's. |
| Red effects / blood | Done and approved by the user: blood, kill clouds and the boss mist are red, the boss's poison gas stays green. See "Red blood and mist". |
| Fullscreen | `Windowed=0` = a borderless window over the monitor (`Exclusive=1` instead gives the game's own exclusive fullscreen; the user tried it and the picture kept its 4:3 shape: `make_windowed` returns early, `ChangeDisplaySettingsA` is passed through, in-frame scanlines). Borderless, the picture at its own 4:3 shape (`backdrop_show` black window behind, which owns the game window so a click on a bar can't hide the game). |
| Rotation | `Rotation=0/90/180/270`, done in software on the finished frame (`rot_blit`), not by redirecting the game's render target. User-tested: 3D scene and aspect fine. |
| `patch.py` / MiSTer files | Still the template (not part of this work). |

Game: `game.exe` is a 32-bit PE (i386, GUI), "HOMURA Version 2.04JPN", build date 2005/06/28, from Skonec's SMPL engine (strings: `\Work\Skonec\Smpl\...`). It is a vertical (TATE) shooter drawn at 640x480, 16-bit, and the arcade shows it on a sideways monitor, which is why it draws on its side on a PC.

## Files

| File | Role |
|---|---|
| `src/shim.c` | The whole shim (one file). |
| `src/dsound.def` | Exports `DirectSoundCreate = DirectSoundCreate@12 @1`. |
| `src/build.sh` | Builds `release/dsound.dll` with `i686-w64-mingw32-gcc` (run in WSL: `sh src/build.sh`). Links `-lwinmm -lole32 -ldxguid -lm`. |
| `release/dsound.dll` | Build output and the distributed copy (tracked; there is no separate `build/` folder). Copy it next to `game.exe`. |
| `tools/translate_testmode.py` | Repaints the test menu textures in English (needs Pillow + Arial). |
| `index.html` | The web patcher. `PLAN` (between `PLAN_BEGIN`/`PLAN_END`) is generated from `tools/patch_red_effects.py`; the blood sheet recolour is JavaScript that matches `tools/red_blood.py` byte for byte. |
| `tools/patch_red_effects.py` | Command-line version of the `game.exe` patch (`--restore` puts the original back). |
| `tools/red_blood.py` | Recolours the three blood sheets (`--restore`, `--preview`). |
| `roms/Homura/` | The user's own game files. Git-ignored. Never commit anything from it. |
| `work/` | Scratch files, git-ignored (probe DLLs, logs, frames, disassembly). |

Rebuild and deploy: `sh src/build.sh` (writes `release/dsound.dll`), then copy it to `roms/Homura/` for testing. The DLL cannot be overwritten while `game.exe` is running (the file is in use), so close the game first.

The reference was the Giga Wing Generations shim (`D:\GitHub\Giga_Wing_Generations\shim_src`). Homura's shim started as a trimmed copy of it, then the scanline code was ported over later (its render-target rotation port was tried and replaced by a software one, see below).

## What the game needs (findings)

- **Imports:** KERNEL32, USER32, GDI32, ADVAPI32, `DSOUND.dll` (ordinal 1, `DirectSoundCreate`) and `d3d8.dll` (`Direct3DCreate8`). There is **no `dinput8`**, so the Giga Wing `dinput8.dll` proxy would never load. The shim is a `dsound.dll` proxy that loads the real one from the system directory and forwards `DirectSoundCreate`.
- **I/O:** the JVS I/O board on `COM2` (strings `COM2`, "JVS Libraly Version 1.3", "XIO Libraly Version 1.2"). It uses the comm API from KERNEL32 (`SetupComm`, `GetCommState`, `ClearCommError`, ...).
- **Save files:** `D:\HMR_RANK.dat`, `D:\HMR_SYS.dat`, `d:\income.log`, all in the root of drive D. The shim redirects files directly in the root of `D:` to `<game dir>\save\`. Verified: `save\HMR_SYS.dat` is created. The game folder itself may live on D:, so deeper paths are left alone.
- **Game data** is opened relatively (`Data//\...`). `Common\hmr_punit.tca` and `hmr_wing.tca` are looked up and fail on every start; the game carries on without them (they look like optional caches). They show as `FAILED` in the log, which is normal.
- **Display:** 640x480, 16-bit (R5G6B5) full screen. Windows 10 hides 16-bit modes, so the shim doubles the mode list (each real mode also listed as R5G6B5) and always creates the device in the desktop's 32-bit format.
- The game also imports `SetCursorPos`, `ShowCursor` and `ChangeDisplaySettingsA`, see "Lock-up" below.

## How the shim works

It patches `game.exe`'s import table (IAT) in memory when `dsound.dll` is loaded. `game.exe` on disk is not modified, and the DLL contains no game code or data (only the file names and the window title are Homura specific).

- **JVS board emulation** (`jvs_request`, `jvs_write`): the fake `COM2` handle answers the game's packets. Node 0 commands `04` and `05` get a bare report `01` (without it the game shows "I/O ERROR"). Address assignment, ID string, features (2 players, 13 buttons, 2 coin slots, 8 analog channels), switch inputs `20`, coins `21`, decrease/increase coins `30`/`31`, general-purpose output and retransmit `2F` are handled. In normal play the game polls `E0 01 09 20 02 02 32 01 00 21 02` (switches for 2 players x 2 bytes, GPO, coins) continuously.
  - Standard JVS bit layout, confirmed against the game: system byte bit 7 = **TEST**, player byte 0 bit 6 = **SERVICE**, bit 7 = start, bits 5-2 = up/down/left/right, bits 1-0 = push 1/2.
  - The reply for each poll is `01 | 01 | system byte | P1 byte0 byte1 | P2 byte0 byte1 | 01 | coin slot 1 (2 bytes) | coin slot 2 (2 bytes)`.
- **Inputs:** XInput pads, WinMM joysticks and the keyboard (player 1 only, only while the game window has focus). Defaults are in `DEFAULT_INI` in `shim.c`; `homura_shim.ini` is written next to `game.exe` on first run.
  - Inputs now: Up/Down/Left/Right, **Shot**, **Sword**, **Bomb**, Start, Coin, Service, Test. **Bomb** presses Shot and Sword together (it is not sent to the game as its own button). Button3/Button4 were removed.
  - Default keyboard: arrows, Z = Shot, X = Sword, A = Bomb, 1 = Start, 5 = Coin, F1 = Service, F2 = Test, Esc = Quit (terminates the process). Default pad: Y = Shot, X = Sword, A = Bomb, Start, LT = Coin, RS = Service, LS = Test.
  - **Player assignment:** the first connected XInput pad is player 1 whatever slot it is in, and the first WinMM joystick is player 1. The original code read slot 0 only; the user's pad was on slot 1 (log: `XInput slots P1=1`), so it was being read as player 2 and the game started a P2 game from coin slot 2. `SwapPlayers=1` swaps players.
- **Video** (`make_windowed`, `hCreateDevice`, `hReset`, `hPresent`):
  - Windowed by default (`Windowed=1`), window size follows the back buffer, `WindowScale`, `Monitor`.
  - **Frame limiter** (`FrameRate=60`, windowed and fullscreen): windowed Direct3D 8 has no vsync, so the game ran flat out (too fast, one core at 100%, machine unresponsive). `Present` is limited with QueryPerformanceCounter + Sleep(1) + SwitchToThread. CPU use is about 0.05 of a core. The limiter also applies in fullscreen because the game was too fast there (e.g. on a monitor above 60 Hz).
  - **Scanlines** (`Scanlines`, `ScanlineStrength`, `ScanlineSpacing`, `ScanlineThickness`, `ScanlineDirection`) are the Giga Wing code: thin dark alpha-blended strips drawn over the game's finished frame in `hPresent` (`draw_scanlines`), before `frame_limit()`. In fullscreen (`Windowed=0`) they are instead a click-through layered window over the picture (`scan_overlay`), drawn at the screen's resolution with the spacing and thickness scaled up (they are decimals in the ini, `ini_float`) and each pixel given the dark part that falls inside it, so fractional values are smooth: the monitor stretches the 640x480 frame by a fractional factor (2.25x on 1080p), which made lines drawn on the frame uneven. `Scanlines=0` really turns them off (until this fix the non-rotated path ignored the switch and drew them whenever the strength was above 0).
  - **Lock-up fix:** in windowed mode `SetCursorPos` and `ChangeDisplaySettingsA` are ignored and `ShowCursor` always shows the cursor. Without this the user could lose the mouse and the desktop when the game started. Esc quits immediately as a safety exit.
- **Latency:** `timeBeginPeriod(1)` is set (so `Sleep(1)` is 1 ms, not up to 15 ms), and the JVS `ReadFile` only sleeps when there is nothing to read. Measured: input is polled every few ms. What cannot be removed: the desktop compositor in windowed mode (about one frame), the game's own once-per-frame input handling and its frame pacing, and the driver's frame queue. An optional GPU-sync `LowLatency` setting was discussed and **deliberately not added** (user decision).
- **Debug options** (`[Debug]`): `Log=1` writes `homura_shim.log` (**off by default**: with `Log=0`, or no `Log` line, no log file is created); `LogJVS=1` (needs `Log=1`) also logs every JVS packet; `ForceTest=1` holds the test switch down (opens the test menu at start). When on, the log lists the monitors found, the chosen XInput/WinMM slots and failed file opens.

## English test menu

The test/service menu text is **not** strings in `game.exe`. Every line is a 24-pixel-high row painted into 32-bit TGA sheets in `data/testmode/` (`testtop`, `testinput`, `testsound`, `testSYSTEM`, `testETC`, `testcomm`; `.tr` files list the `.tga`; the `.bt` files are not the ones loaded). Row `i` is the cell `y = 24*i .. 24*i+23`. Text is white on transparent; the game colours it (yellow titles, green hints, red cursor row).

`tools/translate_testmode.py <game folder>` repaints each row in English, keeps the originals in `data/testmode/jp_original/` (always re-translates from those), and `--restore` puts the Japanese back. Things learned the hard way:

1. **The game clips every row to the width of the Japanese text it replaces**, so English wider than that is cut ("SCREEN TEST" showed as "SCREEN"). The tool fits each English line to its row's original width: it shrinks the font first, then squeezes horizontally. The width is measured from the middle rows only (y+4..y+18) because pixels from the neighbouring rows bleed into the first and last lines of a cell and inflated the measured width.
2. Narrow rows: the 2-character Japanese "戻る" is only about 30 px wide, so those rows say "BACK" instead of "RETURN" (system, sound and save-prompt sheets).
3. Sound sheet rows 8 and 9 (the 大/小 labels at the ends of the volume bars) are blanked on purpose: only their first character is shown, so "HIGH"/"LOW" were cut to "HI"/"LO".
4. **Original data bug:** `data/testmode/testSYSTEM.tr` has no trailing CRLF (every other `.tr` has one). The game reads one byte past the end and sometimes tries to open `testSYSTEM.tgat`, giving the intermittent error box "SIOMan.cpp(136) : file open error" when entering the test menu. The tool appends the CRLF to any `.tr` that lacks it.
5. Row translations are my wording in places ("LIVES" for プレイヤー数, `EXTEND` kept). Rows left as they are: digits, `[ ]`, `>`, `ON`/`OFF`, `+`.

Not translated: `disp01.tga` / `disp02.tga` (screen-test pictures), `j0110`/`j0120`, and the opening/ending art.

## Verified vs not verified

Verified (run on the dev machine, Windows 10, RTX 2080, 3440x1440 primary):
- Boots, passes the I/O check, attract mode runs; JVS log shows no unknown commands.
- Windowed mode, frame limiter (CPU ~0.05 core), scanlines (on and off checked in game), save redirect, `ForceTest` opens the English test menu, Test switch = test menu, Service bit = "SERVICE SWITCH ERROR" when held at boot (so the standard bit layout is right).
- First-connected-pad = player 1, user confirmed Start works.

Not verified: fullscreen speed, vertical/thick scanlines, every test-menu sheet in game (the SYSTEM, sound, game-settings and input sheets were checked on the repainted images, and "RETURN"/"BACK" and the sound bar labels were fixed from user screenshots), actual end-to-end input latency (not measured), 2-player input, USB (WinMM) pad buttons, `SwapPlayers`.

## Red blood and mist (game.exe patch)

Goal: make the green blood red. Textures alone were not enough, because many effects are tinted at draw time. Results:

- **Textures** (`hmr_efx00_m0`, `hmr_efx01_m0`, `hmr_efx04_m0`): green sprites recoloured (efx00 only inside the rectangle (92,80)-(164,104), the player-hit blood).
- **Colour constants in `game.exe`** (all edits check the original bytes first): 18 floats of the kill glow, and 36 floats of the boss/big mist, with red and green swapped. The mist is a particle system (create method `0x4296C0`, update `0x429840`, splat `0x429990`, draw `0x429CA0`) on a grid of RGBA float cells. Its particle colours are `mov [0x5627xx], imm32` stores in `0x432BF4-0x433012`, and the colour the grid **starts** from is a local vector (0, 0.5, 0, 0) built by the three callers of the effect constructor `0x438C50` (at `0x4487D7`, `0x453F80`, `0x451A41`). Patching only the particles left green cells showing through ("a mixture"); patching the starting colour as well made the death mist fully red.
- **Colour-pack hook:** every sprite colour goes through `0x4115F0`. A 115-byte check in the unused tail of `.text` (VA `0x531D10`) swaps red and green for exactly the tints (0, 0.5, 0) and (0.1, 1, 0.1).
- **Left alone on purpose:** the dark smoke (0, 0.1, 0), the player's aura, the sword ring, the tutorial swirl, green enemy bullets and the boss's poison gas (pure (0, 1, 0) tint on `hmr_efx04_m0`). The user decided the boss fight stays a mix of red blood and green gas.
- **Web patcher:** now also adds the English test menu sheets (`tools/embed_testmenu.py` embeds them in `index.html`, each original sheet checked by SHA-256) and appends the missing CRLF to `testSYSTEM.tr`. Checked in the browser against a zip of the original sheets.
- **EXIT(RESET):** the game posts WM_CLOSE to its own window and exits; the shim hooks `PostMessageA`/`ExitProcess` and restarts `game.exe` (back to the boot menu).

How it was found (reusable): a dev-only copy of the shim logged every draw (texture hash, vertex colour, blend state, per second), the particle-create arguments (via an int3 vectored handler) and the caller chain of chosen draws; a script played the game by itself (`Autoplay`, never committed). Match a draw to a `.bin` by comparing the dumped texture with the DDS data after its 128-byte header.

## Mode select (UNCENSORED ARCADE / ARRANGE)

- The title screen's "PRESS START BUTTON / TO START !" is not a texture: it is text printed by the credit overlay at `0x493500` in a monospaced font. The shim patches the two print sites in memory at load (`menu_init`, after checking the original bytes): coin play `0x4936A0` (25 bytes) and free play `0x493650` (47 bytes) become `push esi; call menu_hook_*; add esp,4; nop...`. The hook prints the two choices through the game's font object (vtable +0x40 = set colour r,g,b,a, thiscall; +0x48 = print, cdecl with the object as first argument), the picked one gold (1, 0.78, 0.12) with `> <`, a blank line between, then resets the colour to white.
- Overlay state `[0x56F1E0]`: 6 = boot, 3 = attract/no credit text, 0 = credit in (text shown), 1 = Start pressed and the credit taken (about a second), then 3 again. `[0x56F1C4]`/`[0x56F1D8]` = credits, `[0x64BDE4]` = 0 free play / 1 coin play.
- Input: `mode_poll` runs on every JVS switch poll; a fresh Up/Down/Left/Right press from either player toggles the choice while the state is 0. The 0 -> 1 transition is the start of a game: `g_mode` = the choice and `apply_mode` applies (ARRANGE) or takes back (ORIGINAL) the entries of `ARR_PATCHES`. That table is empty so far: no arrange mods exist yet. Each entry checks the original bytes before it writes.
- Verified in game (dev build with scripted coin/direction/Start): the text shows both choices, a direction press moves the `> <` marker, Start starts the game (tutorial screen). Not verified: P2 pad, free-play mode, the second Start-with-Arrange path doing anything (nothing to apply yet).
- The red blood patch is in `game.exe` on disk, so UNCENSORED ARCADE does not turn it off.
- `src/build.sh` has CRLF line endings after a Windows checkout and fails under WSL (`set: Illegal option -`); run the `i686-w64-mingw32-gcc` line by hand or strip the CRs.

## Mistakes and dead ends (do not repeat)

- Keyboard Service/Test defaults were swapped on request and then swapped back. Do **not** flip the JVS bits: an attempt to send TEST on the service bit made the game report "SERVICE SWITCH ERROR". The shim's bits are right; F1 = Service, F2 = Test.
- Key presses injected from a script (`keybd_event`) never reached the shim (`GetAsyncKeyState` + focus check), so input could not be tested that way. `ForceTest` was added to open the test menu without keys.
- A `d3d8d.dll` string exists in the exe but is not needed.
- **Rotation, second attempt.** The Giga Wing port (game drawn into an off-screen texture via a hooked `GetBackBuffer`, then drawn turned onto the real back buffer) made Homura's 3D ground and buildings look wrong (flat ground, see-through rectangles). The depth buffer was honoured (D24S8) and a `GetDepthStencilSurface` hook changed nothing measurable, so the cause was never found; a controlled frame comparison was not possible because two runs never show the same moment. So rotation was rebuilt without touching the game's drawing: in `hPresent` the back buffer is copied to a system-memory surface (`CopyRects`), turned and scaled with bilinear sampling into a bitmap the size of the window (`rot_blit`, scanlines applied there too) and drawn with `SetDIBitsToDevice`; the real `Present` is skipped while it works (and used as a fallback if the copy fails). A bug found on the way: the window size was worked out from a 0/1 flag instead of the angle, which squeezed the turned picture into 640x480.
- Do not swap colours in the shim per draw (extra lag), and do not recolour a shared texture blindly (the same sprite is used with other tints); change the colour constants instead.
- Single-stepping the game to trace colour writes breaks its serial I/O and file loading (error dialogs); use breakpoints on one function instead.
- The Giga Wing English-menu patch (hard-coded addresses and string table) was deliberately not ported; its test menu is string based, Homura's is texture based.

## Keeping these notes updated

Add an entry here whenever the shim, the tool or a finding changes: what changed, why, and whether it was verified in game. Rebuild with `sh src/build.sh` (writes `release/dsound.dll`) and copy it to `roms/Homura/` for testing.

## Commit history (this work)

- `576d3fa` Add Windows PC shim (dsound.dll)
- `3638c9b` English test menu tool, ForceTest, input fixes
- `3a70a5c` Restore keyboard defaults: F1 = Service, F2 = Test
- `91116a5` Screen rotation and scanline overlay (rotation replaced later by a software version)
- `e15bb6c` Remove Button3/Button4, Bomb under Sword, drop Bomb comment
- `4474066` 1 ms timer, no sleep on JVS reads that have data
- Web patcher and red effects/blood tools (see `git log`)
