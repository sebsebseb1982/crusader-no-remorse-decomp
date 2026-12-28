# Crusader: No Remorse — DECOMP

<img src="docs/images/cover.png" alt="Cover" width="300">

A C++20/SDL2 reimplementation of the *Crusader: No Remorse* (Origin, 1995) engine for Windows and Linux. The project is still a **work in progress**.

> **Sister project:** the sequel, *Crusader: No Regret*, is being ported on the same engine in [crusader-no-regret-decomp](https://github.com/sebsebseb1982/crusader-no-regret-decomp) (early work in progress).

![Gameplay screenshot with the 3D lighting: glowing green liquid and its steam, the red glow of a laser barrier, the Silencer's flashlight](docs/images/screenshot1.png)
![Gameplay screenshot with the 3D lighting: glowing green liquid and its steam, the red glow of a laser barrier, the Silencer's flashlight](docs/images/screenshot2.png)

The maintainer has played through the whole game with this port, from start to finish, and fixed every bug met along the way. Other playthroughs may still turn up some: please report them (see [Contribution](#contribution)).

This repository contains **no game files**: you need your own copy of the original game. The following versions are currently supported:

- The **French version 1.08** (dated 12 October 1995) — ISO SHA-256: `B370436F2BA380500E918262A83293FBB89600253CC3F4579895D45FDB63B802`
- The **US version 1.23** (dated 13 February 1996) — ISO SHA-256: `C27D77D215253B8C1EF3C5B16CC33AFF63E759A843BBCD177A42F6A64DC063C7`
- The **English version 1.01** (dated 14 September 1995), sold by GOG — ISO (`GAME.GOG`) SHA-256: `7C2FAA4140F5D7FDDD0F1E3191DED0D10FB3DCF8908BD8559866C253D7B6638B`
- The **German version 1.07** (dated 11 October 1995) — BIN/CUE image, `.bin` SHA-256: `5AC277B47E9859AACCB4609389D70ACA76927A1988EC983D7AF5F115FE296081`. Its executable is the French 1.08 one translated; the game itself is not cut (same scripts, sprites and damage tables as the French version), only its pictures, voices, movies and texts are German.

## Recent improvements

- **3D lighting** (Options, **+** (Enhancements), **Display**; off by default): the world is lit in true colour, with no new art. Lamps, screens, force fields and lasers light their surroundings in their own colour, the green liquids glow, explosions and shots flash, rockets carry a flickering light, and items cast shadows cut to their sprites' outlines. Explosions and shots leave volumetric smoke and the liquids steam. The Silencer carries a flashlight (**L**, or **LT** on the controller), and the ambient light sets how dark the scene gets where no lamp reaches. The lighting runs on the GPU (OpenGL 3.3 or ES 3.0), or on the processor without one; it only changes the picture, never how the game plays. See [enhancements.md](enhancements.md#7d-3d-lighting).

- **Level editor** (`crusader-no-remorse-editor`): edit the original maps or create new ones, with the game's own renderer: whole rooms to drag onto the map, generated on the fly or taken from the original levels, then resized and refurnished; scenery, globs (prefab rooms), NPCs, and the eggs and item links that drive the scripts. It saves to a mod folder that the game plays with `--mod` (the original data is never modified). Press **F5** in the editor to test the level. See [docs/EDITEUR.md](docs/EDITEUR.md).

- Added gamepad support with vibration.
- Added an **Enhancements** menu to the Options menu, with:
  - Gamepad remapping
  - A camera that follows the player
  - Directional movement: the controller's left stick walks the Silencer where it points, as an alternative to the original tank controls; while the right stick aims, it strafes relative to the aim
  - Directional aiming: the right stick puts the crosshair where it points
  - Native resolution: the view fills your screen (in whole-number pixel multiples, never stretched), showing more of the surroundings; the menus and cutscenes stay 640×480, centred
  - Zoom: choose the pixel size of the native view (Auto, or ×1, ×1.5, ×2 to ×4 — ×1.5 suits screens like 1360×768); ×1 gives the finest picture and the widest view
  - Smoothing: the picture is stretched to the window with bilinear filtering (soft pixels, like DOSBox's `output=opengl`) instead of sharp ones; it shows when the zoom is above ×1 or the 640×480 view fills a bigger window (`smoothscaling=true` in `CRUSADER.CFG`)
  - Frame rate: MAX, or 60 frames per second, one per tick of the game. With a G-SYNC or FreeSync screen, 60 makes the screen run at 60 Hz, so the game moves at a perfectly even pace (`framelimit=60` in `CRUSADER.CFG`)
  - Autosave: the game saves itself when you pick up a keycard, open a door with a keycard or a code, open a chest with a code, start a level, and after each cutscene of the mission (a floppy disk shows in the corner). It uses its own slot, separate from your saves; load it from the last row of the load screen or press **F6**
  - No Regret moves (front roll, crouched steps): offered when your copy of *Crusader: No Regret* is found (see [No Regret moves](#no-regret-moves-front-roll-crouched-steps))
  - Voxel Silencer (Game page) renders the Silencer as a 3D voxel model that turns smoothly. The game builds the model from your copy of the game the first time you switch the option on, in under a minute, with a progress bar. See [Voxel Silencer](docs/VOXEL_SILENCER.md).
  - Analogue Movement (Controls page) lets the Silencer move and aim at any angle. Use it with Voxel Silencer for continuous movement and turning. See [why analogue movement also needs wall sliding and spider-bomb input handling](docs/VOXEL_SILENCER.md#why-analogue-movement-changes-collision-and-spider-bomb-input).
  - Advanced AI (Game page, off by default): enemies spot you as soon as you are in their line of fire on screen, go and look where a shot came from, find their way to you, hunt you where they last saw you, take cover (at once when you are far), step aside and kneel behind crates between two bursts, fall back when wounded, and work as a group: they raise the alarm and come at you from several sides (`advancedai=true` in `CRUSADER.CFG`). See [enhancements.md](enhancements.md#9c-advanced-ai)
  - Instant quick save (Game page, off by default): F5 saves and F4 loads at once, without the question before nor the notice after (`instantquicksave=true` in `CRUSADER.CFG`). See [enhancements.md](enhancements.md#87-instant-quick-save)
  - Fire on the move (Game page, off by default): the Silencer fires while he walks, forwards, backwards or sideways, with every weapon, instead of only standing still. He does not fire running.
  - Smooth falls (Effects page, off by default): dropping to a lower floor, the Silencer no longer hangs in the air for a third of a second first, and moves at every frame instead of 15 times a second (`smoothfalls=true` in `CRUSADER.CFG`). See [enhancements.md](enhancements.md#7i-smooth-falls)
  - Realistic reach (Game page, off by default): the Silencer no longer uses switches and computers, searches chests or picks items up through walls, windows and closed doors (`realisticreach=true` in `CRUSADER.CFG`). See [enhancements.md](enhancements.md#9e-realistic-reach)
  - Keycard display (Game page, off by default): a box by the status bar shows the keycards you own, with the same icon as when you pick them up: right of the bar on a wide screen, above the inventory box otherwise (`keycarddisplay=true` in `CRUSADER.CFG`). See [enhancements.md](enhancements.md#7j-keycard-display)
- Fullscreen toggle: press **Alt+Enter** at any time to switch between windowed and fullscreen. The game starts the next time in the mode you left it in.

## No Regret moves (front roll, crouched steps)

*Crusader: No Regret* gives the Silencer two moves No Remorse lacks: the **front roll** (a dive forward) and the **crouched steps** (small steps while kneeling). The No Remorse data has neither their animations nor their pictures, and this repository ships no game data, so **you need your own copy of No Regret** (CD, GOG or Steam) to use them. The port only reads three of its files (`STATIC/ANIM.DAT`, `STATIC/WPNOVLAY.DAT` and the Silencer's pictures in `STATIC/SHAPES.FLX`); No Remorse's own pictures stay as they are.

1. Put your No Regret data where the port looks for it, either:
   - in a folder named `noregret` next to the executable: the No Regret install folder (the GOG folder, or the contents of the CD), or its CD image (`.iso`, `.bin`/`.cue`, `.img`, the GOG or Steam `GAME.GOG` / `GAME.BIN`);
   - or give its path in `CRUSADER.CFG`, for example `noregret=C:\Games\Crusader No Regret` (an install folder or a CD image).
2. Start the game: the **+** Enhancements menu (**Options**, **+**) now has a **No Regret** page. It only appears when the No Regret data is found.
3. Switch on **Front roll** and/or **Crouched steps** (`frontroll`, `crouchedsteps` in `CRUSADER.CFG`).

Keys (No Regret's):
- **Ctrl + Up**: front roll. It ends kneeling; while running, it cuts the run at once. The jump stays on keypad **/** and **Tab**.
- Kneeling, **Alt + Up / Down / Left / Right**: a crouched step forward, back, left or right (also the gray **Home**, **End**, **Del** and **PgDn**).
- Controller: the **Front roll** action can be given a button in the controller screen; the step-aside actions do the crouched steps while kneeling. When **Analogue Movement** and **Front roll** are enabled, the default RB binding opens the [directional roll controls](docs/VOXEL_SILENCER.md#optional-forward-roll).

With a pistol, no weapon shows in the Silencer's hands during these moves (No Regret's data draws none for it).

## Planned improvements

- Release the game on PortMaster.
- Support additional versions of *Crusader: No Remorse*, if there is interest.
- Level editor: script (usecode) disassembly and assembly, sprite import, NPC type editing.
- *Crusader: No Limit*, procedural levels: the generator (`crusader-no-remorse-editor data --generate SEED`) builds rooms, corridors, doors and an exit from the game's own pieces, with locks and their keys (card doors, keypads, panels, energy walls) lifts up to a second storey and guards; the main menu's *CRUSADER / NO LIMIT* button generates one and plays it. Cameras, alarms, traps and supplies are next. See [docs/GENERATEUR.md](docs/GENERATEUR.md).
- Have an idea? Let me know what you'd like to see!

Further improvements will come when my Claude subscription renews. If you'd like to help speed things up, feel free to leave a small tip (see [SPONSORING.md](SPONSORING.md)).

## Running the game

### 1. Download

Download the latest release from the [Releases](https://github.com/sebsebseb1982/crusader-no-remorse-decomp/releases) page:

- Windows: `crusader-no-remorse-X.Y.Z-windows-x64.zip` (SDL2 is built into the executable)
- Linux: `crusader-no-remorse-X.Y.Z-linux-x64.tar.gz` — requires SDL2: `sudo apt install libsdl2-2.0-0` (or your distribution's equivalent)
- aarch64 handhelds (PortMaster: muOS, Knulli, ROCKNIX, ArkOS…): `crusader-no-remorse-X.Y.Z-portmaster-aarch64.zip` — see [`tools/portmaster/README.md`](tools/portmaster/README.md)
- Android (arm64, Android 7.0+): `crusader-no-remorse-X.Y.Z-android-arm64.apk` — install it (allow installs from unknown sources), launch it once, then put the game data in `Android/data/org.crusader.noremorse/files/data/` on the device's storage

Checksums are in `SHA256SUMS`.

### 2. Provide the game data

The archive contains the executable and an empty `data` folder with a `PUT_GAME_DATA_HERE.txt` note. Add the game data from your copy of a supported version (French 1.08, US 1.23, English 1.01 or German 1.07) in one of these ways:

- **CD image:** Place the `.iso` file (or a `.bin` image with its `.cue` sheet) in `data/`, or pass its path to the game (for example, `./crusader-no-remorse game.iso`). The GOG release's `GAME.GOG` is such an image and works the same way, under its own name. On first launch, the game extracts the data to `data/` (about 550 MB; this takes a few seconds). You can delete the ISO afterward.
- **Installed game or CD files:** Copy the **entire contents** of the installation folder or CD into `data/`:

```
crusader-no-remorse(.exe)
data/
├── CRUSADER.CFG        settings
├── STATIC/             shapes, palettes, fonts, maps, tables  (SHAPES.FLX, FIXED.DAT, GLOB.FLX, TYPEFLAG.DAT, ANIM.DAT, GUMPS.FLX, FONTS.FLX, *.PAL, …)
├── USECODE/            game scripts  (EUSECODE.FLX, UNKCOFF.DAT, UNKDS.DAT)
├── SOUND/              sound effects and music  (SOUND.FLX, M01.AMF … M16C.AMF, MENU.AMF, CRED.AMF)
├── FLICS/              cutscenes  (*.AVI and their subtitles *.TXT)
└── SAVEGAME/           saved games (optional for a new game)
```

#### Digital versions (GOG, Steam, EA App / Origin)

The digital releases are not a separate version: they ship one of the supported versions, but not always as loose files.

- **GOG:** the installer unpacks the whole CD into the game folder, so the installed files work as they are, as does `GAME.GOG` (see above).
- **Steam and EA App / Origin:** the install is the same as the retail one and does **not** contain all the CD files (`DATA\STATIC\CRED.DAT`, the `FLICS` cutscenes, and others). Copying that folder into `data/` therefore fails with `Cannot open DATA\STATIC\CRED.DAT`. Use the CD image shipped inside the install instead, `Crusader No Remorse\data\Game\GAME.BIN`, which is reported to be identical to the GOG `GAME.GOG` (issues [#3](https://github.com/sebsebseb1982/crusader-no-remorse-decomp/issues/3) and [#11](https://github.com/sebsebseb1982/crusader-no-remorse-decomp/issues/11)). The game recognises CD images by their extension (`.iso`, `.gog`, `.bin` or `.cue`), so copy it into `data/` as it is and launch the game as described in the CD image option above.

The maintainer does not own the Steam or EA releases, so this has not been tested here. If it works (or fails) for you, please comment on those issues.

### 3. Launch

On Windows, run `run_no_remorse_in_dosbox.bat` from the repository root to start the original French 1.08 `CRUSADER.EXE` in DOSBox, with the matching CD image mounted as drive `E:`.

```sh
./crusader-no-remorse data --new-game        # Windows: crusader-no-remorse.exe data --new-game
./crusader-no-remorse data --save 1          # resumes SAVEGAME.1 from the data folder
./crusader-no-remorse --version
./crusader-no-remorse data --mod mods/my-level --map 3   # plays a level made with the editor
./crusader-no-remorse-editor data --mod mods/my-level    # the level editor
./crusader-no-remorse-editor data --generate 42 --levels 3   # Crusader: No Limit, three levels in mods/gen-42
./crusader-no-remorse-editor data --regenerate mods/shared   # the levels of a shared NOLIMIT.JSON
```

### 4. Language

The `languages` folder next to the executable holds one folder per language (`en`, `fr`, `de`...). Each one has the texts the port prints itself (`port.txt`: its menus, and the texts the original keeps in its executable), and may hold translated game data files (pictures, fonts, subtitles, terminal texts) that replace the data's. By default (AUTO) the game follows the data's language. Another one can be picked in the game: **Options**, **+** (Enhancements), **Game**, **Language**.

To translate the game, see [docs/TRANSLATING.md](docs/TRANSLATING.md).

## Building from source

Requirements: CMake 3.21 or later and a C++20 compiler (Visual Studio 2022, GCC 11+, or Clang 14+).

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release     # Windows: -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

If SDL2 is installed on your system, the build uses it (`libsdl2-dev` on Linux). Otherwise, SDL2 is downloaded and built automatically.

The tests in `tests/` do not require game data. The end-to-end tests in `e2e/` use the original game data and are registered only when it is found (`-DCRUSADER_DATA_DIR=…`; defaults to `data/`). Tests that load saved games read them from `-DCRUSADER_TEST_SAVES_DIR=…` and are skipped if that directory is absent. `us_data_tests` runs when US game data is found (`-DCRUSADER_US_DATA_DIR=…`; defaults to `data_us/`), `de_data_tests` when German game data is found (`-DCRUSADER_DE_DATA_DIR=…`; defaults to `data_de/`).

In addition to the game (`crusader-no-remorse`) and the level editor (`crusader-no-remorse-editor`), the build produces several tools: `shapeview` (shape viewer), `mapview` (map viewer), `ucsmoke` and `useprobe` (script execution), and `diffcheck` (comparison with the original).

## Versioning

Versions follow [SemVer](https://semver.org) and are calculated automatically from [Conventional Commits](https://www.conventionalcommits.org): `fix:` increments the patch version, `feat:` increments the minor version, and `BREAKING CHANGE` increments the major version (or the minor version before `1.0`). Every release is built and tested on Linux and Windows, and cross-compiled for PortMaster. See [`docs/RELEASING.md`](docs/RELEASING.md) for details.

## Contribution

Contributions are welcome; see [CONTRIBUTING.md](CONTRIBUTING.md) for the full guide. For substantial changes, please open an issue first to discuss the proposed approach. When reporting a bug, include the game version, operating system, screenshot, savegame, steps to reproduce it, and any relevant error messages or logs.

Pull requests should describe the change and its purpose, stay focused, and include tests where appropriate. Before submitting one, build the project and run the available tests:

```sh
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Tests that require the original game data will run only when the data is available and configured as described above.

## License and rights

The port's code and documentation are released under the [GNU GPL v3](LICENSE) or, at your option, any later version. You may use, study, modify, and redistribute them, provided that every redistributed version, modified or not, remains under the same license and includes its source code.

This license applies only to this repository. *Crusader: No Remorse* remains the property of its rights holders. This project does not distribute the game's code or data. You must own a copy of the game to play it.
