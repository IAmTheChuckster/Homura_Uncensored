# Homura Uncensored

**TeknoParrot are a bunch of scammers so don't support them!**<br>
A gameplay patch for Homura to play on the PC without TeknoParrot and uncensored Blood<br>
This repository holds only source, tools and notes. **No ROM data is included**; you patch your own legally owned dump.

## About

Why did I make this? Because it's fun and for my own personal research to see the capabilities of Claude.<br>
While Claude was used I put effort in making sure there are balanced gameplay.<br>
I did all the testing and planning.

## Change Notes

- English test menu tool (`tools/translate_testmode.py`)
- PC shim (`dsound.dll`) to play the Type X `game.exe` on Windows, see "Playing on a PC"
- Web patcher (`index.html`): the main way to patch the game. Turns the green kill effects, blood and boss mist red in `game.exe`, recolours the blood sheets and bundles the `dsound.dll` shim
- Red kill effects (`tools/patch_red_effects.py`): the same patch as a command-line tool
- Red blood textures (`tools/red_blood.py`): blood sprays, bursts and the player-hit blood
- All game-specific values are placeholders (`[game]`, `[romset]`, etc.) — replace them to start a new project
- The new-project checklist is in `dev_notes/dev_notes.md`; build history is in the commit log

## Patching the game (web patcher)

Patch your own copy with the **[Web Patcher](https://iamthechuckster.github.io/Homura_Uncensored/)** . Everything runs in your browser; nothing is uploaded, and the page holds no game data.

1. Zip your whole game folder (the one with `game.exe` and `data`) and drop the zip on the page. A lone `game.exe` works too, but then the blood textures are not patched.
2. The page checks `game.exe` and the three blood sheets by SHA-256. Only the original, unpatched files are accepted, and anything else is refused or skipped with a note.
3. Download the result: a zip with the patched `game.exe`, the recoloured blood sheets in `data/Common`, and the `dsound.dll` shim.
4. Keep your original `game.exe` and `data/Common` sheets somewhere safe, then unzip the download over your game folder.

Nothing is uploaded and no game data is stored in the page: it only applies the edits to the files you supply. The patch turns the green kill glow, the kill clouds, the boss's blood mist, the blood sprays and the blood when you are hit red; the dark smoke, the boss's poison gas, the player's aura and the bullets are left alone, so the boss fight is a mix of red blood and green gas.

Command-line alternative for `game.exe` (backs the original up to `game.exe.orig`):

```
python tools/patch_red_effects.py path/to/game_folder
python tools/patch_red_effects.py path/to/game_folder --restore
```

If you rebuild the shim, update the page so its embedded `dsound.dll` matches `release/dsound.dll`.

### Red blood textures (command line)

The blood sprays, bursts and the blood when the player is hit are drawn from three texture sheets in `data/Common` (`hmr_efx00_m0.bin`, `hmr_efx01_m0.bin`, `hmr_efx04_m0.bin`). The web patcher recolours them for you; `tools/red_blood.py` does the same from the command line, with identical output.

```
python tools/red_blood.py path/to/game_folder
python tools/red_blood.py path/to/game_folder --restore
```

The originals are kept in `data/Common/green_original/`. The dark smoke on the same sheets is left as it is.

## Playing on a PC (shim)

The web patcher above already includes this DLL. To get the shim on its own: **[Download dsound.dll from the latest release](https://github.com/IAmTheChuckster/Homura_Uncensored/releases/latest).** It is a small proxy DLL that lets the Taito Type X `game.exe` run on a normal Windows PC. It contains no game code; it only patches `game.exe`'s imports in memory, and `game.exe` itself is not modified.

1. Download `dsound.dll` from the [Releases page](https://github.com/IAmTheChuckster/Homura_Uncensored/releases/latest) and copy it into the same folder as `game.exe` (the game imports `DSOUND.dll`, so Windows loads the shim instead).
2. Run `game.exe`. `homura_shim.ini` is created on first run so you can change the settings. Delete it to restore the defaults.
3. Press **5** (or LT on a pad) to insert a coin, then **1** (or Start) to play. Esc quits.

### What it does

- Emulates the JVS I/O board on COM2 (the arcade's input board), driven by XInput pads, generic USB pads and the keyboard. The first connected pad is player 1 whatever slot it is in; `SwapPlayers=1` swaps players.
- Redirects the `D:\HMR_RANK.dat`, `D:\HMR_SYS.dat` and `D:\income.log` saves into a `save\` folder next to `game.exe`.
- Runs in a window by default (`Windowed=0` for fullscreen: a borderless window over the monitor with the picture kept at its own 4:3 shape and black bars at the sides, whatever the monitor's shape); add `Exclusive=1` for the game's own exclusive fullscreen instead (the display is switched to 640x480 and scaled by the monitor or graphics driver; on a typical setup it keeps its 4:3 shape, but that depends on the scaling setting) and blocks the game's cursor and display-mode grabs while windowed.
- **Screen rotation** (`Rotation=90`): HOMURA is a vertical game that the arcade shows on a sideways monitor, so it draws on its side. `90` stands it upright on a normal landscape screen, `270` turns it the other way, `180` is upside down, `0` is off (the default). The window, or the borderless fullscreen picture, follows the turned shape. It is done in software on the finished frame (the game's own drawing is not touched), so it costs a little CPU, and it is not used with `Exclusive=1`.
- Limits the frame rate (`FrameRate=60`, windowed and fullscreen) because the game has no vsync in a window and otherwise runs too fast.
- Supports picking a monitor (`Monitor=`).
- **Scanlines** (`Scanlines=1`): dark lines over the picture, with `ScanlineStrength` (0-100), `ScanlineSpacing`, `ScanlineThickness` and `ScanlineDirection`. In a window they are drawn on the game's own picture; in fullscreen on a click-through overlay at the screen's own resolution, with a whole number of pixels between the lines, so they stay even on any monitor. `ScanlineSpacing` (1 or more) and `ScanlineThickness` (more than 0 and less than the spacing) are in pixels of the game's own 640x480 frame and accept decimals such as `2.5`; fullscreen draws them smoothly, a window rounds them to whole pixels. A too-big value is clamped and noted in the log, so raise the spacing for thicker lines; `ScanlineThickness=0` draws no lines. `Scanlines=0` (the default) turns them off.

### Default controls for the PC

| Input | Keyboard | Xbox pad |
|---|---|---|
| Move | Arrow keys | D-pad / left stick |
| Shot | Z | Y |
| Sword | X | X |
| Bomb (Shot + Sword together) | A | A |
| Start | 1 | Start |
| Coin | 5 | LT (left trigger) |
| Service / Test menu | F1 / F2 | RS / LS (stick clicks) |
| Quit | Esc | - |

Generic USB pads use button numbers set in the `[Joystick]` section. HOMURA is a vertical (TATE) game, so its picture is drawn sideways at 640x480: set `Rotation=90` in `homura_shim.ini` to stand it upright, or turn the monitor. Logging is off by default (no log file is written). Set `Log=1` under `[Debug]` to write `homura_shim.log`, and `LogJVS=1` as well to log the I/O traffic.

### English test menu

The test/service menu text is painted into texture sheets (`data/testmode/*.tga`), not stored as strings. `tools/translate_testmode.py` repaints those rows in English on your own copy:

```
python tools/translate_testmode.py <game folder>            # translate (needs Pillow and Arial)
python tools/translate_testmode.py <game folder> --restore  # put the Japanese back
```

The original files are kept in `data/testmode/jp_original/`. Open the menu with F2 (Test). The two screen-test pictures (`disp01.tga`, `disp02.tga`) are not changed. `ForceTest=1` under `[Debug]` in `homura_shim.ini` opens the menu at startup.

To rebuild: `sh src/build.sh` (needs `i686-w64-mingw32-gcc`, e.g. in WSL). Source is in `src/`.

## Credits

- [IAmTheChuckster](https://github.com/IAmTheChuckster) — project, testing
- [Claude](https://claude.ai) (Anthropic) — reverse engineering and web patcher code

## Disclaimer

This repository contains fan-made tools for research and technical analysis: a compatibility shim (`dsound.dll`) that lets your own copy of HOMURA's Taito Type X `game.exe` run on a PC, and a script that repaints the test menu text of your own copy in English. The shim contains no code or data from the game; it only replaces some Windows calls while the game runs, and `game.exe` is not modified. The repository does not intentionally distribute the original game ROM, executable, or game assets, and the translation script changes only the files in the copy you point it at, keeping a backup. Users must obtain their own copy of the original game. This project is unofficial and is not affiliated with, endorsed by, or authorized by **Skonec Entertainment**, **Taito Corporation**, or any other developer, publisher or rights holder of HOMURA or the Type X hardware. All rights to the original game and its associated intellectual property remain with their respective rights holders. No license to third-party copyrighted material is granted by this repository. Use it at your own risk and only with software you legally own.
