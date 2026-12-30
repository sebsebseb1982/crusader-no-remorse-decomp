# Enhancements and changes from the original game

This document lists everything this C++20/SDL2 port adds to or changes from *Crusader: No Remorse* (Origin, 1995, DOS executable). For each item it gives the rules as the code implements them.

The rest of the engine reproduces the original. Each function carries an `@orig <segment:offset>` tag that points to the routine it rewrites in `CRUSADER.EXE` (French 1.08). Port-only code is tagged `@orig none` or commented "Port addition". This document is built from those markers, the configuration (`src/core/game_config.hpp`), the project documentation and the git history.

The changes fall into four groups:

- **New options**, all in the Enhancements screen and all off by default unless stated otherwise (sections 1 to 10); a fresh install starts with a recommended set of them switched on (section 16).
- **Quality-of-life and platform changes** that are always on (sections 11 to 16).
- **Robustness**: places where the original would crash or misbehave and the port does not (section 17).
- **Known deviations**: what the port does differently or does not reproduce yet (section 18).

---

## Contents

1. [Enhancements screen](#1-enhancements-screen)
2. [Gamepad support](#2-gamepad-support)
   - [2b. Keyboard and mouse bindings](#2b-keyboard-and-mouse-bindings)
3. [Directional movement (left stick)](#3-directional-movement-left-stick)
4. [Directional aiming (right stick)](#4-directional-aiming-right-stick)
   - [4b. Precise aim](#4b-precise-aim)
5. [Camera follows the player](#5-camera-follows-the-player)
6. [Native resolution](#6-native-resolution)
7. [Zoom](#7-zoom)
   - [7b. Impact marks](#7b-impact-marks)
   - [7c. Casings](#7c-casings)
   - [7d. 3D lighting](#7d-3d-lighting)
   - [7e. Leaking barrels](#7e-leaking-barrels)
   - [7f. Glass debris](#7f-glass-debris)
   - [7g. Laser sight](#7g-laser-sight)
   - [7h. Scenery debris](#7h-scenery-debris)
   - [7i. Smooth falls](#7i-smooth-falls)
   - [7j. Keycard display](#7j-keycard-display)
8. [Autosave](#8-autosave)
   - [8b. Language](#8b-language)
9. [Toggle run](#9-toggle-run)
   - [9b. Original game bug fixes](#9b-original-game-bug-fixes)
   - [9c. Advanced AI](#9c-advanced-ai)
   - [9d. Fire on the move](#9d-fire-on-the-move)
   - [9e. Realistic reach](#9e-realistic-reach)
10. [Keypad navigation with arrows or gamepad](#10-keypad-navigation-with-arrows-or-gamepad)
   - [10b. Loot from remains (cheat)](#10b-loot-from-remains-cheat)
   - [10c. MG-6 minigun](#10c-mg-6-minigun)
   - [10d. RG-1 rail gun](#10d-rg-1-rail-gun)
11. [Window, fullscreen, mouse and picture](#11-window-fullscreen-mouse-and-picture)
12. [Version lines on the main menu](#12-version-lines-on-the-main-menu)
   - [12b. Christmas hat and Christmas rockets](#12b-christmas-hat-and-christmas-rockets)
   - [12c. Update notice and news](#12c-update-notice-and-news)
13. [Game versions: French 1.08, US 1.23 and German 1.07](#13-game-versions-french-108-us-123-and-german-107)
14. [Installing from a CD image, no CD needed](#14-installing-from-a-cd-image-no-cd-needed)
15. [Start-up, command line and tools](#15-start-up-command-line-and-tools)
16. [`CRUSADER.CFG` handling](#16-crusadercfg-handling)
17. [Robustness and bug fixes](#17-robustness-and-bug-fixes)
18. [Known deviations from the original](#18-known-deviations-from-the-original)
19. [Platforms, technical base and distribution](#19-platforms-technical-base-and-distribution)
20. [Level editor](#20-level-editor)
   - [20b. Crusader: No Limit (procedural levels)](#20b-crusader-no-limit-procedural-levels)

---

## 1. Enhancements screen

**Files:** `src/engine/ui/enhancements_screen.*`, `src/engine/ui/options_screen.*`

The original has nothing like it. This screen gathers every option the port adds.

**Opening it**
- The Options screen has a text button, **ENHANCEMENTS** (French: **AMELIORATIONS**), with a "+" icon. It sits on row 9, left of "Quit", in the Quit button's colours.
- Left from "Quit", or right from the button, moves between the two. Enter opens it.
- If the fonts are not loaded, the button is not shown.

**Look**
- The screen is cleared. A double red frame (colour `0x57`, corners cut over 3 pixels like the original buttons) starts at (100,34), 439 px wide; it ends 22 px below the last row (at y 465 at most).
- The title is green (`0x0C`), with the "+" icon: ENHANCEMENTS (French: AMELIORATIONS) on the first page, the page's name on the others.
- Rows 26 px apart, 9 at most on a page, BACK / RETOUR last. The focused row is bright green (`0x0C`); the others are dark green (`0x75`).
- An on/off option shows its name on the left and its value on the right: ON / OFF (French: MARCHE / ARRET).

**Pages.** The first page has one row per page: CONTROLS / CONTROLES, DISPLAY / AFFICHAGE, EFFECTS / EFFETS, GAME / JEU, BONUS / BONUS, then BACK / RETOUR, which closes the window; when the data of *Crusader: No Regret* is found, NO REGRET / NO REGRET is listed between BONUS and BACK (*NO REGRET* below).

*CONTROLS / CONTROLES*

| Row (EN / FR) | Effect | CFG key |
|---|---|---|
| KEYBOARD AND MOUSE / CLAVIER ET SOURIS | Opens the keyboard and mouse screen (section 2b) | `keymap` |
| CONTROLLER / MANETTE | Opens the controller screen | — |
| DIRECTIONAL MOVE / MODE DIRECTIONNEL | Toggles directional movement | `directionalmove` |
| DIRECTIONAL AIM / VISEE AU STICK | Toggles directional aiming | `directionalaim` |
| DRAW ON AIM / DEGAINE EN VISANT | Draws the weapon when the aim stick is pushed | `drawonaim` |
| PRECISE AIM / VISEE PRECISE | Shots only lock on a target they can reach | `preciseaim` |
| TOGGLE RUN / COURSE CONTINUE | Toggles toggle-run mode | `togglerun` |
| VIBRATION / VIBRATIONS | Controller rumble | `vibration` |
| INTENSITY / INTENSITE | Rumble strength, 0 to 100 % by 10 (left / right) | `vibrationintensity` |

*DISPLAY / AFFICHAGE*

| Row (EN / FR) | Effect | CFG key |
|---|---|---|
| NATIVE RESOLUTION / RESOLUTION NATIVE | Toggles native resolution | `nativeresolution` |
| ZOOM | Cycles AUTO → x1 → x1.5 → x2 → … → xN → AUTO | `viewzoom` |
| SMOOTHING / LISSAGE | Bilinear filtering of the picture | `smoothscaling` |
| FRAME RATE / IMAGES PAR SECONDE | MAX (by default: as many frames as the screen refreshes) or 60: one frame per tick of the game, which runs at 60 ticks a second. Meant for G-SYNC / FreeSync screens: the screen then runs at 60 Hz and every step of the game stays on screen as long; on a fixed-rate screen of 144 or 165 Hz each step still stays 2 or 3 refreshes, the limit then only saves work. On a 60 Hz screen it does nothing (the vertical sync already holds the game to 60) | `framelimit` |
| CAMERA FOLLOW / SUIVI CAMERA | Toggles camera follow | `followplayer` |
| 3D LIGHTING / ECLAIRAGE 3D | Lights the world in 3D, with shadows (section 7d) | `lighting` |
| LIGHTING QUALITY / QUALITE LUMIERE | With the 3D lighting: LOW (old GPUs: shadows found at half resolution, coarser smoke), MEDIUM, HIGH (smoother soft shadows, the lamps' shadows soft too, finer smoke and steam); Enter cycles, left / right step; MEDIUM by default (section 7d) | `lightingquality` |
| VOLUMETRIC SMOKE / FUMEE 3D | With the 3D lighting: smoke of explosions and shots, steam of liquids (section 7d); on by default | `volumetricsmoke` |
| FLASHLIGHT / LAMPE TORCHE | With the 3D lighting: the Silencer's lamp lights in front of him (section 7d); on by default, L or the controller's FLASHLIGHT action (Select) switches it in play | `flashlight` |
| CEILING LIGHTS / PLAFONNIERS | With the 3D lighting: lamps under the rooms' ceilings light them, placed by hand room by room (section 7d); on by default | `ceilinglights` |
| AMBIENT LIGHT / LUMIERE AMBIANTE | With the 3D lighting: how bright the scene stays where no lamp reaches, 0 to 100 % by 5 (left / right); 85 % by default | `ambientlight` |

*EFFECTS / EFFETS*

| Row (EN / FR) | Effect | CFG key |
|---|---|---|
| IMPACT MARKS / IMPACTS | Shots leave marks on the scenery | `impactmarks` |
| BLOOD / SANG | Cycles OFF → ON (the wounded bleed on the scenery) → GORE (much more blood) | `bloodmarks`, `goremode` |
| CASINGS / DOUILLES | Firearms eject casings that stay on the floor (section 7c) | `casings` |
| LEAKING BARRELS / FUITES DES BARILS | Explosive barrels take more bullets; each pierces them, their fuel makes a pool that catches fire when they blow up and burns whoever stands in it; a barrel left in the fire blows up (section 7e) | `barrelleaks` |
| DEBRIS / DEBRIS | What breaks bursts into pieces that fly, bounce and scatter on the floor, and blasts blow them about: a glass wall's pieces fly the way the shot went (section 7f), the rest of the scenery bursts into pieces of what it was made of and held: cans from the drinks machines, electronics from the crates and computers, papers from the desks... (section 7h) | `debris` |
| SMOOTH FALLS / CHUTES FLUIDES | The Silencer falls at once instead of hanging in the air first, and moves at every frame (section 7i) | `smoothfalls` |
| LASER SIGHT / VISEUR LASER | In the aiming mode, a beam from the muzzle shows where the next shot goes and locks on its target; faint in clear air, it shines in the smoke; it replaces the crosshair (section 7g) | `lasersight` |
| LASER COLOUR / COULEUR LASER | RED / ROUGE, GREEN / VERT or BLUE / BLEU (left / right too); greyed without the laser sight | `lasercolor` |

*GAME / JEU*

| Row (EN / FR) | Effect | CFG key |
|---|---|---|
| AUTOSAVE / SAUVEGARDE AUTO | Toggles the autosave | `autosave` |
| INSTANT QUICK SAVE / SAUVEG. DIRECTE | F5 saves and F4 / F6 load at once, without the question before nor the notice after (section 8.7); off by default | `instantquicksave` |
| ADVANCED AI / IA AVANCEE | Enemies spot the player at once, look for where a shot came from, find their way to him, hunt him where they last saw him, take cover, step aside and kneel between two bursts, fall back when wounded and work as a group (section 9c); off by default | `advancedai` |
| FIRE ON THE MOVE / TIR EN MOUVEMENT | The Silencer fires while he walks: advancing, retreating, stepping aside; not running (section 9d); off by default | `fireonmove` |
| REALISTIC REACH / PORTEE REALISTE | Nothing is used, searched or picked up through a wall, a window or a closed door (section 9e); off by default | `realisticreach` |
| KEYCARD DISPLAY / VOIR LES PASSES | A box of the keycards owned, by the status bar (section 7j); off by default | `keycarddisplay` |
| ORIGINAL BUG FIXES / CORRECTIFS BUGS | Corrects bugs of the original game that can block a mission | `fixoriginalbugs` |
| LANGUAGE / LANGUE | Cycles the language: AUTO → each folder of `languages` → AUTO; a language's game files need a restart (section 8b) | `language` |
| UPDATES / MISES A JOUR | The main menu's notice of a newer version of the port (section 12c) | `checkupdates` |
| NEWS / NOUVEAUTES | The main menu's news of the port (section 12c) | `checknews` |
| VOXEL SILENCER / SILENCER VOXEL | The Silencer drawn from a voxel model, generated from the game data on first use | `voxelsilencer` |

*BONUS / BONUS*

| Row (EN / FR) | Effect | CFG key |
|---|---|---|
| MINIGUN / MINIGUN | The MG-6 minigun, sold by Weasel and given by F10 (section 10c); on by default | `minigun` |
| RAIL GUN / RAIL GUN | The RG-1 rail gun, sold by Weasel and given by F10 (section 10d); on by default | `railgun` |
| CHRISTMAS MODE / MODE NOEL | Shown only from 24 to 31 December (or with `--christmas`): the menu's Christmas hat, the rockets as baubles bursting into fireworks, the energy shots as candy canes, little Christmas trees on the desks, snow falling and settling on the levels, "Silent Night" by Necros as the missions' music (section 12b); OFF: those days are like any other | `christmas` |

| LOOT FROM REMAINS / BUTIN DES CENDRES | An enemy burnt, blown apart or vaporised drops its loot beside its remains (section 10b) | `remainsloot` |

*NO REGRET / NO REGRET*

GitHub issue #25 (`src/core/no_regret.hpp`, `src/engine/world/no_regret_moves.hpp`). No Remorse's data has neither the animations nor the frames of No Regret's moves, so they are taken from the player's copy of No Regret, recognised by its content (its `STATIC/ANIM.DAT` gives shape 1 action 5), never by a file name: an install folder, a folder holding one (one level down, names in any case), or a CD image (`.iso`, `.bin`/`.cue`, `.img`, `GAME.GOG`), read in place. It is looked for at the `noregret` path of `CRUSADER.CFG`, then in the `noregret` folder next to the executable, then in the current folder, then the `isos` folders likewise. The page is offered only once the moves are installed.

Only `STATIC/ANIM.DAT`, `STATIC/WPNOVLAY.DAT` and entry 1 of `STATIC/SHAPES.FLX` are read. Shape 1 has 3960 frames in both games, but 543 of No Regret's were redrawn: the 232 the moves show that differ from No Remorse's are added after No Remorse's last frame, and the actions are copied into ANIM.DAT with their frames renumbered, with their weapon overlays (the overlay shapes are the same in both games; No Regret's overlay draws no weapon of classes 0 and 1, the pistols, during the moves). The actions keep No Regret's numbers: 5 (front roll), 0x34, 0x33, 0x35, 0x1B (crouched steps forward, back, left, right). No Remorse's shape 1 has no 5, 0x1B, 0x35; its own 0x33 and 0x34 (idle actions nothing plays) come back when the crouched steps are off. As in No Regret, the moves are kneeling actions (the roll ends kneeling), turns for the aiming mode and tested at start; 0x35 and 0x1B are rolls (tried from places ahead and behind).

| Row (EN / FR) | Effect | CFG key |
|---|---|---|
| FRONT ROLL / ROULADE AVANT | Ctrl + Up (Ctrl with an absolute keypad key): the front roll (action 5); running straight on, it replaces the run at once, and it can be turned while it plays. Ctrl + Up no longer jumps (keypad / and Tab still do) | `frontroll` |
| CROUCHED STEPS / PAS ACCROUPIS | Kneeling: Alt + Up / Down / Left / Right (gray Home, End, Del, PgDn; keypad 7 and 9 with Num Lock on) step forward, back, left, right (0x34, 0x33, 0x35, 0x1B) | `crouchedsteps` |

Under the panel, two lines recall the keys: CTRL + UP: FRONT ROLL / CTRL + HAUT : ROULADE AVANT, then KNEELING, ALT + ARROWS: STEPS / ACCROUPI, ALT + FLECHES : PAS. The controller screen has a FRONT ROLL / ROULADE AVANT action (Ctrl + Up), unassigned by default.

`noregret` (a path, kept as written, case and spaces included) is never written by the port.

**Controls**
- Up or `8`, down or `2`: moves between rows. The focus stops at the first and last row; it does not wrap.
- Enter activates the row: opens a page, toggles an option. A page opens on its first row.
- Escape, or BACK / RETOUR, goes back from a page to the first page, with that page's row focused; on the first page it closes the window.
- Mouse: clicking a row focuses and activates it.
- While the controller or the keyboard screen is open, it receives every event until it closes.
- Changes apply to the in-memory configuration at once. They are written to `CRUSADER.CFG` when the Options screen closes, like the original options.

---

## 2. Gamepad support

**Files:** `src/core/pad_config.hpp`, `src/platform/sdl_gamepad.*`, `src/engine/ui/gamepad_screen.*`

The original only supports the PC game-port joystick or Gravis GamePad, which the port does not read; the **GRAVIS GAMEPAD** preset of the controller screen gives a controller that pad's layout (section 2.4b). The port supports any controller that `SDL_GameController` recognises (Xbox and compatibles), with hot-plugging.
The Enhancements window lets players enable or disable controller rumble and set its intensity in 10% steps with the left/right keys (or by clicking the row). The controller briefly rumbles to preview each selected level. Explosions scale with their size. Each shot of the player's weapon gives its own pulse: light for the energy weapons and the BA-40, medium for the BA-41, AC-88, AR-7, RP-22 and RP-32 (the RP-22 and RP-32 are machine guns, not rocket launchers: they fire bullets), strong for the SG-A1 and the GL-303. The controlled character also rumbles when actually losing hit points, but not when a shield fully absorbs the hit.

### 2.1 How it works
Each controller input is **translated into a key, or a key combination, of the original controls**. The engine receives ordinary keyboard or mouse events and has no controller-specific logic.
- For a combination, the modifier (Ctrl, Alt, Shift) is pressed **first** and released **last**.
- The key released is **always the one sent on press**, even if a menu opened in between. This prevents stuck keys.

### 2.2 Actions

| Action (EN / FR) | Original key sent |
|---|---|
| NONE / AUCUNE | nothing |
| FIRE / TIR | Space |
| RUN / COURIR | Shift + ↑ |
| ROLL LEFT / RIGHT | Ctrl + ← / → |
| STEP LEFT / RIGHT | Alt + ← / → |
| CROUCH OR STAND / SE BAISSER OU LEVER | Ctrl + ↓ |
| SHIFT / MAJ | Shift alone |
| PREVIOUS / NEXT WEAPON | `q` / `w` |
| PREVIOUS / NEXT ITEM | `i` / `o` |
| USE ITEM / UTILISER OBJET | `u` |
| MEDICAL KIT / TROUSSE | `m` |
| JUMP / SAUT | Tab |
| MENU | Escape |
| ENTER / VALIDER | Enter |
| SELECT / SELECTIONNER | `s` (selection mode, then next item) |
| FORWARD / BACKWARD / TURN LEFT / TURN RIGHT | ↑ / ↓ / ← / → |
| FLASHLIGHT / LAMPE TORCHE | `l` (port key: the Silencer's lamp, section 7d) |
| DETONATE BOMB / FAIRE EXPLOSER | `b` (sets off the detpacs; issue #44) |
| CTRL | Ctrl alone, held (issue #60) |
| ALT | Alt alone, held (issue #60) |
| DROP WEAPON | Ctrl + `d`, down and up at once |

### 2.3 Configurable inputs (24)
- 12 buttons: A, B, X, Y, LB, RB, LT, RT, left stick click (L3), right stick click (R3), Start, Select.
- The 4 directions of the left stick, the right stick and the d-pad.

### 2.4 Default bindings

| Input | Action |
|---|---|
| A | Select |
| B | Jump |
| X | Enter |
| Y | Next weapon |
| LB / RB | Roll left / right |
| LT | Detonate bomb |
| RT | Fire |
| L3 | Run |
| R3 | Crouch / stand |
| Start | Menu |
| Select | Flashlight |
| Left stick ↑ / ↓ | Forward / backward |
| Left stick ← / → | Step left / right |
| Right stick ← / → | Turn left / right |
| Right stick ↑ / ↓ | Default role: aim (mouse movement) |
| D-pad ↑ / ↓ / ← / → | Use item / medkit / previous item / next item |
| Select + d-pad ↓ | Drop weapon |

> The table in `tools/portmaster/README.md` describes an older mapping. The code (`PadSettings::default_buttons`) is authoritative.

### 2.4b Gravis GamePad preset (issue #60)
The original's joystick driver (US `SEG130`, `JoystickProcess`, its table `DS:6435`) has a **Gravis GamePad** mode: the d-pad gives the arrows, and the four buttons fire, or hold a modifier that the arrows pressed meanwhile carry (the key daemon repeats a held arrow with the modifiers held now, so a modifier pressed while walking counts too):

| Gravis button | Original | Preset input |
|---|---|---|
| 1 | Fire (Space) | A |
| 2 | Ctrl held: with ← / → a roll, with ↓ kneel or stand | B (CTRL) |
| 3 | Alt held: with ← / → a step aside | X (ALT) |
| 4 | Shift held: with ↑ the run | Y (SHIFT) |
| 1 + 2 | `u` (use item) | RB |
| 2 + 3 | `s` (select) | LB |
| 1 + 3 with ← / → / ↑ / ↓ | `q` / `w` / `i` / `o` (weapons, items) | RT next weapon, LT next item |

The two-button chords are not reproduced: their keys go on the shoulders and triggers, which a GamePad Pro has. **GRAVIS GAMEPAD**, on the last line of the controller screen, sets these bindings (`PadSettings::gravis_buttons`): the d-pad back to the arrows, the medical kit on Select, the detonation on L3, the flashlight on R3, Start for the menu, the drop of the weapon on its default combination; the sticks keep their default actions, and the stick speed and dead zone stay as they are. Holding Shift only runs while held with **TOGGLE RUN** off; on, Y switches running on and off.

Two inputs may hold the same modifier (ALT and a step aside on the left stick, CTRL and a roll): it goes down with the first and up with the last.

### 2.5 Binding rules
- **An action can be on one input only**, or on one combination. Binding it to a new input removes it from the old one.
- **Combinations** (`PadSettings::combos`): on the controller screen, hold a button and press another input. The held one is a button or a trigger, the other any input; Select + Start cannot be used, it quits. A button pressed and let go alone is bound alone.
  - The order counts: the held button first. Both inputs keep the actions they have alone, which are not sent with the combination.
  - For that, a button that starts a combination sends its own action when it is **released**, if that action is sent once (flashlight, medkit, next weapon...). An action that is held (fire, Shift, a move) or the jump goes down at once, and stays down during the combination.
  - Combinations are off in menus. The action lasts as long as the second input is held.
- The previous action of the chosen input becomes unbound.
- An unbound input:
  - a **button** does nothing (NONE);
  - a **direction** returns to its **default role**: arrow key for the left stick and the d-pad, mouse movement for the right stick.
- A right-stick direction bound to an action **no longer moves the mouse** that way.

### 2.6 Thresholds and stick response
- **Digital directions** (sticks and triggers): on above **16000** / 32767, off below **10000** (hysteresis against bouncing).
- **Fire on a trigger, with the MG-6 minigun** (section 10c): past that threshold the barrels turn; pressed to the end (above **30000**, let up below **26000**) it fires. With the **RG-1 rail gun** (section 10d), it charges and keeps its charge until then.
- **Right stick as mouse**:
  - dead zone, 5 levels: 3000, 5000, 7000, 10000, 13000 (default: level 2 = 7000);
  - speed, 5 levels: 300, 450, 700, 950, 1250 px/s at full tilt (default: level 3 = 700);
  - **quadratic** response: precise near the centre, full speed at the edge;
  - fractions of a pixel carry over from frame to frame, and reset when the stick returns to the centre.

### 2.7 In menus
In menus, message boxes and screens, some inputs are **fixed**, whatever the bindings, so a bad configuration can never lock the player out:
- **A** = Enter, **B** = Escape, **Start** = Escape.
- Directions keep their role (arrows, mouse) and do not send the action bound to them.
- In **Weasel's shop**, A puts the item in the cart, down and up go to the ammunition and back to the weapons, B leaves the list; at "Are you sure you want to buy this?" and "Do you want anything else?", **A** answers yes and **B** no.

### 2.8 Quitting
Holding **Select + Start** or **M + Start** (the guide button) together quits the game. It is the only way out on handhelds (PortMaster), where `gptokeyb` is not used.

### 2.8b Save names without a keyboard (PortMaster)
Handhelds have no keyboard to type a save's name, and the original refuses to save under an empty one. With **`--auto-save-names`**, which only the PortMaster launcher (`Crusader No Remorse.sh`) passes:
- choosing a slot on the Save screen (F9 or the menu's "save game") proposes the **local date and time** as its name, in place of the slot's: `12/11/2026 14:32` (French: day first), `11/12/2026 14:32` (US: month first), `12.11.2026 14:32` (German);
- **A** saves under it, **B** leaves the slot as it was; a keyboard plugged in can still edit the name;
- a console whose clock is not set (before 2020) gets `SAUVEGARDE` / `SAVED GAME` instead.

Files: `src/engine/ui/load_screen.*` (`set_auto_name`, `dated_name`), `src/game/game.cpp` (`auto_save_name_function`), `src/game/main.cpp`.

### 2.9 Controller screen
- Opened from the second row (CONTROLLER / MANETTE) of the Enhancements screen's CONTROLS / CONTROLES page.
- Two columns, rows 14 px apart:
  - on the left, the 27 actions, then "aim speed" and "dead zone";
  - on the right, the bound input ("A", "LB", … or "NONE"), or `< n / 5 >` for the two stick settings;
  - on the last line, three buttons side by side: "defaults", "gravis gamepad" and "back". Left/right go from one to the next, up leaves the line.
- **Binding**: clicking an action, or pressing Enter on it, makes the screen wait (PRESS A BUTTON).
  - The next controller input is captured and bound. It does not send a key to the game.
  - Escape, a click or **10 seconds** without input cancel the wait.
- **Delete** unbinds the focused action.
- Left/right (or `4`/`6`), or a click on the left/right half of the value, adjusts speed and dead zone.
- "Defaults" restores the whole configuration; "Gravis gamepad" sets the Gravis layout (section 2.4b).
- Outside the wait, the controller drives the screen with the arrows, A (Enter) and B (Escape).
- The focused row is kept between two openings.

### 2.10 Diagnostics
The environment variable `CRUSADER_PAD_DEBUG=1` prints the detected controller (name, GUID, SDL mapping) and each raw and translated input. It helps diagnose a wrong mapping on handhelds.

A wrong mapping is fixed with SDL's own `SDL_GAMECONTROLLERCONFIG` variable (or `SDL_GAMECONTROLLERCONFIG_FILE`, a `gamecontrollerdb.txt`), which takes precedence over everything else. The port also corrects the SDL mappings it knows to be wrong (`kGamepadMappingFixes` in `sdl_gamepad.cpp`): the 8BitDo Ultimate 2 Wireless over Bluetooth on Linux, whose right stick SDL took for the triggers (issue #23).

---

## 2b. Keyboard and mouse bindings

**Files:** `src/core/key_config.*`, `src/platform/key_remap.*`, `src/engine/ui/keyboard_screen.*` (GitHub issue #34)

The original's keys are fixed. The port lets the player move each action of play to another key or to a mouse button.

### 2b.1 Actions
The screen lists 28 actions, each with one input (a key, a mouse button or a turn of the mouse wheel):
- the moves: forward, backward, turn left, turn right;
- fire;
- the original's three modifiers: SHIFT / MAJ (run), CTRL (roll, kneel), ALT (step aside, walk while aiming);
- the combinations: run (Shift + up), roll left / right (Ctrl + left / right), step left / right (Alt + left / right), kneel or stand (Ctrl + down), front roll (Ctrl + up);
- jump, previous / next weapon, previous / next item, use item, medical kit, select object, enter, flashlight, detonate bomb;
- drop weapon: Ctrl + D, the active weapon dropped at the player's feet (GitHub issue #57). Its row shows CTRL + D while D is on no action; with D on a direction (WASD) the combination is lost, so bind the action to a key of its own;
- original game: switches between the original game and the enhanced one (section 11), on F3 by default.

### 2b.2 Defaults and unbound inputs
- By default each action is on its original key, and the combinations are on nothing: they work with the keys of their parts, as in the original. Their row shows those keys ("CTRL + LEFT ARROW"), following the modifier and the arrow wherever they are bound.
- An input bound to nothing keeps its original role: its own key, or the mouse button's walk (right) and fire (left). Binding W to "forward" leaves the up arrow walking too.
- A combination bound to a key presses the modifier first and releases it last, like the controller.

### 2b.3 In play only
- The bindings apply only in play. In the menus, the screens, the message boxes and the terminals, every key and button keeps its role, so save names are typed and the menus clicked as usual.
- A release always undoes what its press did, even if a menu opened in between.
- The Shift, Ctrl and Alt bits of the key events follow the keys sent: a modifier key bound to another action no longer acts as a modifier; a key bound to a modifier acts as one. Num Lock and Caps Lock come from the keyboard.
- Two inputs held on the same key send it once (the game counts a key once).
- The controller is not affected: it sends the original keys.

### 2b.4 Keyboard and mouse screen
- Opened from the first row (KEYBOARD AND MOUSE / CLAVIER ET SOURIS) of the Enhancements screen's CONTROLS / CONTROLES page.
- One row per action, 14 px apart: the action on the left, its input on the right, then "defaults" and "back". The keys that type a character are named after the player's keyboard layout (an AZERTY keyboard shows A where a QWERTY one shows Q); the others by name (SPACE / ESPACE, LEFT ARROW / FLECHE GAUCHE...).
- **Binding**: clicking an action's value, or pressing Enter on it, makes the screen wait (PRESS A KEY...).
  - The next key, mouse button (left, right, middle, side buttons) or turn of the mouse wheel (up or down) is bound. A bound wheel presses and releases the action's key at each notch in play (previous / next weapon, previous / next item...); unbound, it does nothing. It does not reach the game.
  - The action the input was on loses it (an input does one thing).
  - Escape or **10 seconds** without input cancel the wait, so Escape cannot be bound. F11 and Alt+Enter keep their roles (performance overlay, fullscreen).
- **Delete** unbinds the focused action.
- "Defaults" restores the original keys.
- The focused row is kept while the Enhancements window stays open.

---

## 3. Directional movement (left stick)

**Option:** DIRECTIONAL MOVE (`directionalmove`, off by default, on for a fresh install)

The original uses tank controls: up walks forward, left/right turn. With this option, the Silencer **walks in the direction the left stick points**.

**Rules**
- **In play only**: not in a menu, not while the controller screen is capturing an input.
- The stick angle is split into **8 sectors of 45°** (counter-clockwise from east). Each sector sends the matching **numeric keypad** key:
  - 6 → east, 9 (PgUp) → north-east, 8 → north, 7 (Home) → north-west;
  - 4 → west, 1 (End) → south-west, 2 → south, 3 (PgDn) → south-east.
- These are the absolute "screen direction" moves the original already offers on the numeric keypad.
- **Angular hysteresis**: the current sector is kept while the stick stays within **30°** of its axis.
- **Sector change**: the new key is pressed **before** the old one is released, so the avatar turns without stopping.
- **Keypad diagonals held**: at a release, the keypad diagonals (7, 9, 1, 3) count as movement keys still down. The original counts only the gray Home / PgUp / End / PgDn, so a turn from a straight sector to a diagonal one stopped the run (action `0x27`, `0x19` armed) before the key's repeat started it again.
- **Both axes together**: the stick is read once per frame, after all its events: SDL sends X and Y separately, and a released stick read in between paired its new X with its old Y (a ghost direction).
- **Release and rebound**: a released stick springs back past the centre. A turn of more than **120°** between two frames is either that rebound or a quick turn back: the held key stays down for **80 ms**, then, if the stick is still pushed firmly the other way, the new key is pressed before the old one is released (the run turns back without stopping, as in the original when the opposite keypad key goes down before the old one is let go); otherwise the key is released. A push that way within **80 ms** of a release is ignored (pressed after that if still held); a weak push (below the press threshold) never changes the sector of a held key.
- The **RUN** action becomes **Shift alone**, held with the movement key, instead of Shift + ↑.
- When the mode changes, everything the previous mode held down is released.
- **Strafing while aiming**: while the right stick aims (directional aiming) and the controlled NPC has its weapon out (draw actions 7 / 0xC, holstered by 0xB / 0x10), the stick strafes instead of giving the absolute keypad directions. The stick's direction is taken relative to the aim, in 4 sectors of 90° (kept up to 60° from their axis), and gives the original's Alt moves, which keep the aiming mode:
  - towards the aim: `Alt + up`, slow forward (action `0x24`, `0x2C` with a weapon that does not keep the actions);
  - away from it: `Alt + down`, slow backward (action `2`, or `0x2D`);
  - to its left / right: **side steps**, `Alt + left / right` (actions `0x1C` / `0x1D`).
- Without aiming, the stick keeps the absolute directions, weapon out or not.
- Changing between the absolute directions and the strafes releases the old key and Alt **before** pressing the new one, so no key is sent with the wrong modifier.

---

## 4. Directional aiming (right stick)

**Option:** DIRECTIONAL AIM (`directionalaim`, off by default, on for a fresh install)
**Option:** DRAW ON AIM (`drawonaim`, on by default, used with directional aiming)
**Files:** `src/platform/sdl_gamepad.cpp`, `src/engine/world/aim_mode.cpp` (`aim_at_angle`)

The right stick puts the crosshair directly in the direction it points.

**Rules**
- In play only. In this mode the right stick **no longer turns** the avatar and **no longer moves the mouse**.
- On above 16000, off below 10000 (hysteresis).
- With **DRAW ON AIM** on, pushing the stick while the weapon is holstered **draws it at once** (action `7`, remapped by the weapon), exactly as the fire key does, and the aim mode follows. The trigger no longer has to be pressed first. If the avatar is busy (walking, rolling...) the draw waits until it is free while the stick stays pushed. Switched off, the stick does nothing until the trigger has drawn the weapon, as before.
- Angle conversion (`world_angle_of_screen`): the crosshair goes **where the stick points on screen**, at the muzzle's height. The isometric view shows a step `(x, y)` on the ground as `(x − y, (x + y) / 2)` (y down), so the conversion inverts that projection: screen east is 315° in the world, south 45°, but the world's axes show 26.6° off the screen's horizontal, not 45°. (A mere rotation, `315° − screen angle`, was up to 18.4° off along the world's axes, the corridors' directions: a target there fell in the next 16-way direction.)
- On each update, `aim_at_angle` applies when all of these hold:
  - aiming (combat) mode is active, or the weapon is holstered, **DRAW ON AIM** is on and the avatar is free (it is then drawn);
  - standing up is not forbidden and no turn-around is in progress;
  - no modal window or cutscene is open;
  - the player is not in stasis and controls the Silencer (NPC 1).
- The crosshair is placed again on every update (it follows the avatar when it strafes).
- With **PRECISE AIM**, the stick also picks a target on screen (see [4b](#4b-precise-aim)): the crosshair then points at it on the ground.
- If the avatar does not face the crosshair (16-way direction measured from its centre; that of the target picked by the stick) and is not busy, it turns with its guard animation: `0x2E` kneeling, `4` standing.
- If target designation is active, the target search runs again after the turn, or at once when the stick picks another target in the same direction.
- **Turret of a surveillance monitor** (BASEGUN `0x4C8`, or any NPC whose shape has no action 1): the original never puts it in aiming mode (`DS:2864`), so it has no crosshair and shoots straight ahead in one of its 16 directions, or at the target found that way; the arrow keys turn it one direction at a time. The stick turns it at once to the direction nearest where it points on screen (with **PRECISE AIM**, towards the target it picks there, which its shots then take first), with the same guard animation. Without this, a controller only had the 8 directions of the left stick.
- **Leaving the aiming mode**: releasing the stick does not leave it, as in the original. Walking with the left stick (not aiming) leaves it at once; a **side step** or a **roll** leaves it for the duration of the animation. To put the weapon away, double-click the **right mouse button**; on the controller, the **jump** action (B by default) holsters a drawn weapon first, then jumps.

---

## 4b. Precise aim

**Option:** PRECISE AIM / VISEE PRECISE (`preciseaim`, off by default)
**Files:** `src/engine/world/projectile.cpp` (`find_target`), `src/engine/world/aim_mode.cpp` (`designate`, `stick_pick`)

In the original, a shot of the player locks on the **nearest** target in the 16-way direction it is fired in (`TRACKER_1128_0158`), wherever it is in height and whether or not it can be reached. In levels with several floors, the nearest enemy is often one floor up or down, behind the slab: the shot flies to it and ends in the floor or the ceiling, while the enemy in sight on the player's floor is left alone. A nearer enemy behind a wall does the same.

**Rules**
- For the controlled NPC only (the player, or a robot taken over). Enemy shots are unchanged.
- A candidate the shooter has **no line of fire** to is passed over: the same test the original makes before showing the target marker and before an enemy fires (`Item::I_fireDistance`: a sweep from the muzzle points of the shot animation, in that direction, to the target's aim point). The next candidate, by the original rules (NPCs first, then markable shapes, then the nearest), takes the shot.
- No reachable target: the shot flies to the crosshair, as the original does without a target.
- A shooter whose shot animation has no firing frame is not filtered (the test cannot be made).
- The target marker (target designation, **R**) uses the same search, so it **always shows the target the shot goes to**. The original quirk where a new target in an unchanged direction stayed unmarked is left out with the option.
- Unchanged: the 16 (or 8) directions, the 0x400 range, the spread of the shots.

**With the right stick (directional aiming)**

The search above works on the ground, in 16-way directions. A target on another floor does not show where its place on the ground is: one floor below (96 units) it shows 96 pixels lower, and pointing the stick at it gave another direction. With the option, the stick picks its target **as the screen shows it**:
- The candidates are those the search could take (tracked, in the combat zone, within 0x400) that the avatar has a line of fire to, each in its own direction.
- Each is seen from the crosshair's centre (the avatar's centre, at the muzzle's height) to its aim point, projected with its height. The one nearest in angle to the stick, **within 20°**, is taken; the one already taken stays unless another is more than 5° nearer.
- The avatar faces it (in the 16-way direction the search sees it in), the crosshair points at it on the ground, and as long as it stays in that direction the shots take it **first** (`GameState::Aim::stick_target`), as does the marker.
- No such target: the crosshair goes where the stick points, as without the option.
- The stick target is dropped when the aiming mode is left.
- Test: `test_stick_aim_floor_below` (save `visee-etage-inferieur.sav`: the Silencer on a catwalk, a soldier on the floor below; a camera in the next direction stays out of reach behind a pillar).

---

## 5. Camera follows the player

**Option:** CAMERA FOLLOW (`followplayer`, off by default, on for a fresh install)
**Files:** `src/engine/world/world.cpp` (`track_camera_target`, `shift_camera`, `update_follow_camera`)

**Original**: the view only moves when the controlled character gets near an edge: within 100 px left or right, 140 px at the top or 70 px at the bottom. It then **jumps** to put the character at x=520, x=120 or the centre.

**With the option**
- The controlled character is kept at the **centre of the view** (horizontal centre, vertical centre + 40 px) at every step.
- **Smooth glide**: each frame, the camera covers about **1/10 of the gap**, at least 1 px.
- If the gap exceeds **200 px horizontally or 150 px vertically** (teleport, map change), the camera jumps straight there.
- Follow only applies when the camera target is the controlled character. It is suspended while a modal window is open.
- **Anti-jitter**: the screen-to-world conversion truncates halves and quarters separately, so the wanted position can land one or two pixels off. The port tries the neighbouring camera positions (±3 units on each axis) and keeps the one whose view is closest to the wanted view. If none beats the current view, the camera does not move.
- The option is read every frame: changing it takes effect at once.

---

## 6. Native resolution

**Option:** NATIVE RESOLUTION (`nativeresolution`, **on by default**)
**Files:** `src/game/main.cpp` (`fit_screen`), `src/game/game.cpp` (`render`, `draw_window`), `src/engine/world/world.cpp` (`set_view_size`)

**Original**: 640×480. **With the option**: the game view fills the whole window and shows more of the surroundings.

**Rules**
- Scale factor = the largest whole number for which `window / factor` is still at least 640×480. Pixels stay square and sharp.
- Logical view size = `max(640, width / factor)` × `max(480, height / factor)`.
- The camera keeps its place relative to the centre: origin at `w/2` from the left and `300 + (h − 480)/2` from the top. The extra pixels are spread around the scene.
- The fast area grows with the view. This is the area where the "glob" scenery is unfolded, monster eggs create their NPCs and items run. The original sets it to ±5 cells in `s = cx + cy` and ±3 in `d = cx − cy` around the camera cell, which goes beyond the 640×480 screen. The port adds one cell of `d` per 256 extra pixels on each side, and one of `s` per 128 extra pixels above and below. The world is always complete in the view, and everything still wakes up out of sight. At 640×480 the area is the original one.
- **The combat zone stays the original's**: the 640×480 screen the original would show (`World::combat_rect`). It is centred on the camera like the original screen when the camera is placed. Then it scrolls by the original rules as the Silencer moves: when he gets within 100 pixels of its left or right edge, 140 of its top or 70 of its bottom, it jumps to put him back (`track_camera_target`). This happens whether the larger view scrolls on its own edges or follows him, and the zone always stays whole inside the view. So the Silencer never leaves it, even when he walks far from the centre of a wide view.
  - With the advanced AI (section 9c), the combat zone of the NPCs and of the player's shots is the whole view.
  - An NPC only spots the player, keeps him as a target, fires or is woken by a shot inside this zone. The player's shots only pick their target there.
  - An enemy in the side bands is visible, patrols and comes closer, but behaves like an off-screen enemy in the original.
  - Security cameras (CAMERACO, CAMERANS, CAMERAEW) and wall guns (WALLGUN) sweep as soon as they are in the view (`Item::I_isPartlyOnScreen`, 0x007, tests the whole view). They only spot the player from the combat zone: `Item::I_getRangeIfVisible` (0x044) for the cameras, `Item::I_fireDistance` (0x116) for the guns. A camera in a band therefore sweeps over the Silencer without raising the alarm, as the original never let it see that far.
  - Purely visual tests keep the whole view: animation frame skipping, sound volume, and effect scripts (bubbles, flames, steam).
- **These stay 640×480, centred**: menus, screens (options, load, keypad, computers…), cutscenes, status bar, message boxes, cursor and autosave icon. The rest of the screen is black behind menus and cutscenes.
- Mouse coordinates are mapped to this centred 640×480 block.
- With the option off, or with `--classic` on the command line: the original 640×480 view, stretched to the window.
- The window opens maximised, except with `--classic` or in fullscreen (`--fullscreen`, or left in fullscreen last time).
- Windows: the process declares per-monitor DPI awareness (`permonitorv2`), so the system does not re-stretch the window at 125% or 150%.

---

## 7. Zoom

**Option:** ZOOM (`viewzoom`, default `0` = AUTO, x2 for a fresh install)

Zoom sets the **maximum size of a game pixel** in native resolution.

**Rules**
- `AUTO` (0): the largest **whole** factor the window allows (see section 6).
- `x1`, `x1.5`, `x2`, `x3`, `x4`: the chosen factor if the window allows it (window size ÷ 640×480, fractions included), otherwise the largest whole factor. `x1` gives the finest picture and the widest field of view.
- `x1.5` is for windows that are not a whole multiple of 640×480, e.g. 1360×768 (limit 1.6, so only x1 and x1.5 are offered). The view is drawn at window ÷ 1.5 and stretched, so some game pixels are one screen pixel wider than others.
- In the Enhancements screen, the value cycles AUTO → x1 → x1.5 → x2 → x3 → x4 → AUTO, stopping at the largest the current window allows (recomputed when the window changes).
- The value is stored as `1`, `1.5` (`1,5` is read too), `2`… and clamped to 1..4 (0 = AUTO).

---

## 7b. Impact marks

**Options:** IMPACT MARKS / IMPACTS (`impactmarks`) and BLOOD / SANG (`bloodmarks`), both off by default (on for a fresh install) and independent: either can be on without the other. Switching one off forgets its own marks only.
**Files:** `src/engine/world/damage_marks.*`, `src/engine/world/projectile.cpp`, `src/engine/world/item_damage.cpp`, `src/game/game.cpp`

The original leaves no trace of a shot. With this option the scenery keeps one where a shot ends.

**Marks**
- **Bullets** (fire types 1, 2, 0xB, 0xD): a hole of about 2 × 2 black pixels with a dark rim and a few chips.
- **Explosions** (any fire type that splashes: rockets, grenades…): a scorch with a ragged edge, black in the middle. Its radius is 3 × the splash radius, 10 to 32 pixels. It covers the item hit and the scenery around it: a floor gets a scorch squashed to the ground, centred under the blast; a wall face gets it centred across from the blast. The further the face, the smaller the scorch (a quarter of a pixel less per unit). At most 24 items per explosion.
- **Energy weapons** (every other fire type: lasers, plasma, electric…): a small burn, 3 pixels in radius.
- A shot that hits nothing marks the floor right under where it ends, if there is one within 16 units below.

**Rules**
- The mark belongs to the item it lands on and is drawn just after it, inside its opaque pixels, by darkening them through the game palette. Whatever stands in front of the item covers the mark too.
- Only scenery takes marks: not NPCs, shots, translucent shapes (windows, force fields) or editor markers. A face the camera does not see (the back of a wall) takes none.
- A mark goes away when its item moves, changes frame or shape, flips or is destroyed. It also goes on a map change, a load, or when the option is switched off. Past 1024 marks the oldest go first.
- Marks are not saved: a loaded game starts clean.
- Marks only read the world and use their own numbers, never the game's random generators, so the game plays the same with or without them.
- Palette colours 1..14 (cycled or translucent) are never changed or used.

**Blood** (option BLOOD / SANG, `bloodmarks`, `goremode`, off by default; ON or GORE)
- Who bleeds: an NPC that loses hit points to a shot or a blast, if bullets hurt it fully (the living, not the robots). Energy weapons do not draw blood: they burn, freeze or melt. Blood is drawn in the game palette's reds, mixed with the colour underneath.
- **A bullet** (or a blast that does not kill): a spray on the first wall behind the victim, along the shot, at chest height, with drips running down: within 48 + 2 × the hit points lost (up to 150 units), always when the hit kills, 75 % of the time otherwise. Drops, stretched the way they flew, land on the floor behind: 2, plus 1 per 10 points lost, plus 2 for a kill (7 at most). A kill leaves a pool under the body.
- **Killed by a blast**: a bigger pool under the body; 18 to 26 pieces and drops thrown up to 150 units away, in a fan of ±80° away from the blast; sprays on the walls met by seven rays across that fan.
- **GORE**: every bullet sprays the wall behind, within 80 + 3 × the points lost (up to 200 units), bigger; 4 drops plus 1 per 6 points lost, plus 4 for a kill (14 at most), thrown further. A bullet kill adds two sprays 25° to the sides, a bigger pool and 6 to 10 pieces thrown behind. A blast kill: 32 to 44 pieces up to 200 units away in a fan of ±100°, sprays along thirteen rays, a pool up to 20 pixels.
- **The MG-6 minigun** (section 10c): its bullets bleed far more, and more with each one the victim takes in a row (a volley: no more than half a second between two hits, counted up to 24). Every bullet sprays the wall behind, bigger and further along the volley (5 + 1 per 3 bullets pixels, within 70 + 5 per bullet units; in GORE 7 + 1 per 2, within 100 + 6 per bullet), then more sprays fanned around it (one per 3 bullets, 5 at most; GORE one per 2, 8 at most); drops and sprays are thrown on the floor behind in a fan that widens and reaches further (2 + 1 per 2 bullets of them, 14 at most; GORE 4 + 1 per bullet, 26 at most). The kill ending a volley tears the victim apart: a pool, pieces thrown in a wide fan (6 + 1 per bullet, 30 at most; GORE 12 + 2 per bullet, 50 at most) and sprays on the walls around, the more of them the longer the volley. The body keeps taking the bullets: each one throws its drops round it and the pool under it grows. A body hit by any other weapon does not bleed.
- A wall face the camera does not see takes no spray. Blood marks follow the impact marks' rules: on scenery only, gone when it changes, not saved. At most 4096 marks are kept, the oldest go first.

## 7c. Casings

**Option:** CASINGS / DOUILLES (`casings`), off by default, on for a fresh install, independent of the impact marks and the blood.
**Files:** `src/engine/world/casings.*`, `src/engine/world/damage_marks.*`, `src/engine/audio/casing_sounds.*`, `src/game/game.cpp`

The original ejects nothing. With this option every shot of a firearm throws out a casing that stays on the floor.

**Which weapons**
- The weapons that fire bullets (fire types 1, 2, 0xB, 0xD, the same as the bullet holes of section 7b). BA-40, BA-41 (type 0xB), RP-22 and RP-32 (type 1) eject a brass casing. SG-A1 (type 2) and AC-88 (type 0xD) fire several pellets and eject a red shell with a brass head.
- Energy weapons and explosives (PA-21, EM-4, PL-1, PA-31, UV-9, AR-7, GL-303) eject nothing.
- Whoever fires ejects: the player, an NPC or a robot. The pump of the SG-A1 is not shown: its shell flies out with the shot.

**Flight**
- One casing per firing frame of the animation (one per shot, one shell per shotgun blast).
- It starts at the muzzle, pulled back towards the shooter, and flies out to the shooter's right (a quarter turn clockwise from its facing), a little back, and up: 1.2 to 2.2 units a tick sideways, -0.2 to 0.7 back, 2.2 to 3.4 up, with a gravity of 0.32 units a tick per tick. It spins a quarter turn every two ticks.
- It falls to the height of the shooter's feet at the time of the shot, bounces once (30 % of its speed down, half its speed along the ground), then lands. A flight never lasts more than 120 ticks.
- It moves one step per game tick (60 a second), so it freezes when the game does (menus, pause).
- In flight it is drawn right after its shooter (after the player's weapon overlay), so whatever stands in front of the shooter covers it. A casing whose shooter is not drawn is not seen. At most 64 fly at once; past that the oldest goes.

**On the floor**
- A landed casing becomes a mark on the floor right under it (at most 16 units below; down a ledge there is none, and it is lost). A casing is two pixels (bright brass and dark brass), a shell three (dark red, red, brass), each with one pixel of shadow, lying one of four ways.
- It sounds as it lands: one of eleven shell casing drops (the port's own samples, `assets/sounds/casings`, compiled in as `casing_sounds_data.cpp`), picked at random, as loud as the shooter's own sounds (quieter off screen), and at most one every 4 ticks, so the minigun's 20 a second do not turn into a rattle. A casing lost down a ledge or into a liquid sounds nothing. F3 (the original's view) leaves the silence of the original alone.
- Unlike the other marks, it replaces the colour underneath with the palette's nearest brass or red, instead of darkening it.
- It follows the impact marks' rules: drawn inside the floor's opaque pixels, covered by what stands in front, gone on a map change, a load, or when the option is switched off; not saved. At most 512 casings lie on a map; past that the oldest goes, and the other marks stay.
- Casings only read the world and use their own numbers, never the game's random generators, so the game plays the same with or without them.

**Blown by blasts**
- A blast (a fire type that splashes, or an explosion without splash, as in section 7h) takes the casings within its reach (at most 64 units above or below) off the floor and throws them up and away from it, as the scenery debris (section 7h): they bounce and roll a little, and stay where they stop, drawn as the debris' little casings and shells (no longer marks on the floor). Another blast throws them again. As the debris, they are forgotten on a load or a map change.

---

## 7d. 3D lighting

**Option:** 3D LIGHTING / ECLAIRAGE 3D (`lighting`), DISPLAY page, off by default, on for a fresh install. `--lighting` switches it on for one run.
**Option:** VOLUMETRIC SMOKE / FUMEE 3D (`volumetricsmoke`, written only when off), DISPLAY page, on by default: the smoke and the liquids' steam below. Without the 3D lighting it does nothing.
**Option:** CEILING LIGHTS / PLAFONNIERS (`ceilinglights`, written only when off), DISPLAY page, on by default: the ceiling lights below. Without the 3D lighting it does nothing.
**Files:** `src/engine/world/lighting.*`, `src/engine/world/ceiling_lights.*`, `src/core/json.*`, `ceiling_lights/`, `src/platform/gl_lighting.*`, `src/game/game.cpp`, `src/platform/sdl_presenter.*`; the `lightview` tool and docs/LIGHTVIEW.md; the light plans in `tools/lights/`

The original draws flat sprites under a fixed light. With this option the world is lit in 3D in true colour.

**Geometry**
- Each pixel of the scene gets a 3D point and a normal, from the box of the item that shows there (TYPEFLAG.DAT footpads): the top, +x or +y face the view ray enters. Characters (the NPC table, ids 1..255, and NPC shapes) are billboards, rounded from their silhouette. The sprite's own shading adds small bumps.

**Lights**
- Items with colour-cycled pixels (palette entries 1..14: lamps, screens, force fields, lasers) light the scene around them in their colour.
- Lamps give light (wall and ceiling lamps, floodlights, red wall lamps and lanterns, strip lights, desk lamps; monitors and wall screens a dimmer one), stronger the brighter the ambient light so that they still show at 85 %, and glow in the air round the bulb (the floodlights the strongest, with a tight halo): a soft halo over what is behind the lamp, cut by what stands in front. A lamp shot goes out. Vending machines and drinks fridges, lit from inside, cast a cool light out of their glass onto the floor in front of them (not on the wall behind) and glow softly over it, a vending machine's light flickering with its neon; shot, they go dark. The alarm lights and ALERT signs light only during an alert, pulsing red.
- The flame traps' jets (FLAMEBOX, out of a pipe) light the room round them in a flickering orange, stronger and further than a small fire (3.6, 900 units), from the middle of the jet at the top of its box, without a halo; the flames are drawn as they are, not shaded by their own light.
- People in flames light what is round them in a flickering orange: the game's burning man (shape 0x576) lights the scene as much as the flames of the frame shown (the pixels of the palette's fire ramp, 98 to 110): strongest while he runs, dying with them as the body chars. The light is in the middle of the flames, 850 units wide and, as the lamps, stronger the brighter the ambient light; the flames are drawn as they are, not shaded. Someone set alight by burning fuel (section 7e) carries the same light, 750 units wide, as strong as their flames.
- Flashes, explosions and shots (sprites) light the surface under them.
- Firearms flash at the muzzle: each shot of the BA-40, BA-41, RP-22, RP-32, SG-A1, AC-88 and GL-303, the player's or an enemy's, lights a warm flash at the end of the gun for a fifteenth of a second, which lights the shooter and the walls around; the MG-6 minigun's (section 10c) lights a bigger, longer one (a tenth of a second). The shooter, the player or an enemy, casts its shadow behind it, on the floor and the walls. Where a bullet lands, the spark gives only a small light. Energy weapons and rockets need no flash: their shot glows by itself from the muzzle on.
- The Silencer carries a lamp (FLASHLIGHT / LAMPE TORCHE option, on by default): a beam from his chest the way he faces, tipped down, that lights the floor and what stands in front of him (a cone of 40 degrees, full within 23). He never shadows it himself.
- **L** switches the lamp on or off in play, the same setting as the option (saved); Ctrl+L stays the cheat. On the controller, the FLASHLIGHT action sends L; it is on **Select** by default (LT sets off the detpacs). Without the 3D lighting, L does nothing, as in the original.
- Ceiling lights (CEILING LIGHTS / PLAFONNIERS option, on by default): the original draws no ceiling, and its rooms have only the light painted in their sprites. Lamps placed by hand under each room's ceiling, a plan per mission (editable JSON next to the executable: `ceiling_lights/mapNNN.json` for the lamps, `ceiling_lights/kinds.json` for their kinds' colour, strength, reach and how much they lower the ambient light; read at start-up, a mod's own `ceiling_lights/` first; tools/lights/README.md), few and strong (some 1150 units apart, far reaching), light the floor in wide pools and the walls near them, and make crates, desks, machines and people cast long, dark shadows; round them the ambient light is much lower, so that the room is lit by its lamps. They are not drawn: the ceiling is not. Warm white in offices and quarters, cold white tubes in labs, corridors and machine rooms, orange sodium in stores and docks. Closets and recesses, the outside and the rooms that a radioactive pool already lights get none. So far: missions 1 to 15, their variant maps included.
- The rest of the scene keeps most of its light (AMBIENT LIGHT / LUMIERE AMBIANTE option, 85 % of its light by default), so the game stays readable. Lower, the lamps stand out more; 100 does not darken the scene at all.

**Quality and performance** (LIGHTING QUALITY / QUALITE ECLAIRAGE option, No Remorse issue #35)
- MEDIUM is the lighting as described here. LOW is for old GPUs: the shadows are found once for each 2 x 2 block of pixels, then spread over the pixels of the same surface (the lighting itself stays per pixel, bumps included), the soft shadows with 4 points of the source instead of 12, the smoke sampled at 4 points along each view ray instead of 8 with two octaves of noise instead of three. HIGH spends more: 24 points for the soft shadows (smoother penumbrae, no grain), the lamps get a small round source so that their shadows soften with distance too, the smoke is sampled at 16 points with a fourth octave of finer detail, and the steam is lit at each point instead of at its centre.
- On the acid lake of mission 7 at 640 x 480 (RTX 4080), the GPU shades a frame in about 0.7 ms at LOW, 1.8 ms at MEDIUM, 2.7 ms at HIGH. On the processor (no OpenGL 3.3), LOW and HIGH change the points and the smoke, not the resolution of the shadows.
- **F11** in play (or `--perf` at start) shows where a frame's time goes, in the top left corner, averaged over half a second: frames per second and the worst frame; the game's update (GAME), the world drawn (DRAW), the lighting (LIGHT) and the picture shown (SHOW, which includes the wait for the screen's refresh when vsync is on); then the lighting step by step: the world's pixels recorded (CAPTURE), the lights, occluders and smoke found (GATHER), the frame and its tiles' lists built for the GPU (PREPARE) or the shading on the processor (PROCESSOR), the GPU's part (SEND the data, SHADE, READ the picture back; with the overlapped lighting, SHADE is the wait for the frame before, near 0 when the GPU keeps up), what it had to light (LIGHTS, BOXES, PUFFS, TILE: the most lights a 32 x 32 tile has), the view's size, the quality and the GPU. A screenshot of it says what to make faster.

**Shadows**
- Item boxes cast shadows, cut by their sprites: railings, grids and bodies cast their outline; the liquids' glow, spread over their surface, casts soft ones. A light is never shadowed by the item that gives it, except a muzzle flash, whose shooter casts its shadow; lasers, electrified floors and flat items (floors, grates, mats) cast none.

**Smoke** (VOLUMETRIC SMOKE option)
- Explosions leave a dark cloud: six puffs of noise that glow orange for the first second (lit from inside by the explosion), then rise, grow and thin out over five or six seconds. It stays see-through, as much for a big blast as for a small one (the bigger, the thinner), so that what happens in it can be followed.
- A firearm's barrel (BA-40, BA-41, SG-A1, RP-22, RP-32, AR-7, AC-88) heats up as it fires and cools down: after a long burst (some 11 shots of a machine gun or of the shotgun, 14 of a pistol), once the Silencer stops firing, a thread of smoke as thin and faint as a cigarette's rises from the muzzle of his weapon as drawn, swaying, for some seven seconds as it cools. Never while firing, never after a short burst, never with the weapon put away; energy weapons and the grenade launcher never smoke. The NPCs' weapons do not: drawn as part of their frames, their muzzle is known only as they fire. Where a shot hits a wall, a floor or an item, a little dust; a shot that ends in the air (out of range) leaves none. Rockets in flight carry a flickering orange light (their exhaust) and leave a trail; other bright shots a trail.
- The light of a shot or an impact is where it is; only explosions and flashes, which the game draws over the scene, light the surface under them.
- Broken machines smoulder for good, a thin wisp rising from them: screens and computers, consoles, fans and vents, chargers, generators and transformers, vending machines and drinks fridges, security cameras; a fan, a thicker dark smoke from its motor, in the middle of its face. Lamps do not: they have no electronics.
- Pierced pipes leak small white puffs of steam out of their hole, except where the game blows its own jet of steam (the valves' STEAM1, STEAM2): there the jet's sprite is the steam, and a shut valve lets nothing out, as in the game. Nor where a flame trap (FLAMEBOX) throws its flames out of the hole, while they burn: its valve shut, the flames are gone and the pipe leaks again. The flame traps' jets give off no smoke of their own (low and flat out of a pipe, their smoke rose from the top of their box, over the pipe, away from the flames); the other fires keep theirs.
- The smoke is a volume: in front of a wall it hides it, behind it it is hidden, and the scene's lights colour it.
- It follows the game's clock: it stops with the game (menus, pause), goes on a map change. It only reads the world and uses its own numbers, never the game's random generators.

**Liquids**
- The green liquids (the pools, their strips and edges, ripples and bubbles: shapes 0x150, 0x59E, 0x227, 0x228, 0x5A2, 0x55A, 0x56D, 0x56E, 0x1D6, 0x539, 0x54C, 0x580; no TYPEFLAG bit marks them) glow a radioactive green, in slow patches that drift and breathe.
- They light what stands around them (walls, rims, floors, machines, pillars, people at the edge) in green, with one light for each 1024 x 1024 cell of liquid, high over it so that it falls on the floors past the rims and reaches 1600 units; it does not light the liquid itself. Its shadows are soft: the glow comes from the whole surface, so a point is lit by the share of the liquid it sees (twelve points of it, four first and the others only in the penumbra); a walkway over the acid darkens the floor under it softly instead of throwing a hard shadow far away.
- Around them the ambient light is lower (down to 10 % of it over most of that reach, the strongest liquid near counting, not their sum), so that a room with a pool or a canal is lit by its green glow rather than by the general light. The liquid itself and the lit points away from it keep the ambient light chosen.
- The pools give off a thin steam: wisps that rise from the surface, drift and fade out over seven to eleven seconds, faintly green. They need no memory (each comes back from the game's clock and the pool's place), so they are there as soon as a pool is in view; they go with the smoke (VOLUMETRIC SMOKE option).

**What is not lit**
- Everything drawn over the world: the status bar, the aiming sprites, the cursor, menus, screens and cutscenes, shown in their palette colours. Palette fades and colour cycling still apply.
- Lighting only changes the picture: the game plays the same with or without it.

**Cost**
- On the GPU (OpenGL 3.3, or OpenGL ES 3.0) when there is one: the processor finds which item shows at each pixel and gathers the lights, occluders and smoke; a fragment shader does the rest, in a hidden window of its own, and the picture is read back for the usual presentation. The context is made the first time the option is on.
- The GPU lights a frame while the processor makes the next one: each frame is shown once the next is drawn (one frame later on the screen), the laser sight, the snow and the fireworks drawn over it as they were. A frame then takes the longer of the two, not their sum (in `lightview`, 6.5 ms a frame instead of 8.7 at 1720 x 720 in high quality: the GPU's 2 ms hidden). `--sync-lighting` waits for each frame instead.
- Otherwise on the processor, on all its cores, by 16 x 16 tiles: the same picture, slower. `--cpu-lighting` forces it.
- Measured with `lightview` (16 lights, shadows, smoke), a frame takes about 3 ms at 640 x 480, 6 ms at 1280 x 720 and 10 ms at 1920 x 1080 with the GPU, against 7, 14 and 26 ms on the processor.
- The liquids add about 5.5 ms at 1920 x 1080 over two large pools with the GPU, 14 ms on the processor (their steam is marched in half the steps of smoke and lit as at its centre).

## 7e. Leaking barrels

**Option:** LEAKING BARRELS / FUITES DES BARILS (`barrelleaks`), EFFECTS page, off by default, on for a fresh install.
**Files:** `src/engine/world/barrel_leaks.*`, `src/engine/world/projectile.cpp` (the barrels' damage), `src/engine/world/item_damage.cpp` (a barrel blowing up), `src/engine/world/lighting.*` (the fire's smoke and glow), `src/game/game.cpp`

The explosive barrels (BARRELUP 0xAA upright, BARRELS to BARRELSE 0x151..0x155 lying) take several bullets before they blow up: their class adds up the damage of each hit and explodes at 100 (150 in *No Regret*). In the original the bullets before the last leave no trace. With this option each of them pierces the barrel, and its fuel runs out.

**Tougher barrels**
- A bullet does a barrel 3/5 of its damage (at least 1), after the game's own changes (difficulty, a third for bullets on the lifeless): it takes about 1.7 times as many bullets to blow one up, and so leaks more. Blasts do their full damage, so barrels still blow each other up.

**Holes**
- Only bullets pierce: the fire types that leave a bullet hole (section 7b) or eject a casing (section 7c). Eight holes at most per barrel.
- The hole is where the bullet hit: on the round side of an upright barrel, on the face hit of a lying one. A hole in the top lets nothing out.
- A barrel starts 90 % full. A hole below the fuel's level leaks 1/10 s after the hit; the bullet that blows the barrel up leaks nothing.

**Leak**
- The fuel's speed out of a hole grows with the square root of the fuel's height above it (Torricelli): a jet out of the side, which falls to the floor, then, as the level drops, a weaker one, at last drops running down the side. It stops once the level is down to the hole. Every hole lowers the level.
- A jet is a thin brown stream with light flecks running along it, two pixels wide near a strong hole, with a little splash where it lands. Under each hole the side stays wet down to the floor. A hole on a side the camera does not see leaks without its jet being drawn.

**Pool**
- The fuel makes one pool per barrel: a patch where each jet first landed, one at the foot of the barrel under the hole, and three fingers running on from where the jet landed, mostly the way it flowed; all grow with what ran out of that hole and flow together. A barrel emptied by a low hole makes a pool up to about nine times its width.
- Its edge is no circle: pushed in and out by broad noise (up to 26 units, less for a small pool), then ragged on a finer scale.
- It lies on the floor under the barrel (the highest floor at most 16 below it) and on the floors at that level around, as far as it runs from where it started: not down a ledge, not under what stands on the floor (walls, crates), nor past a wall onto the floor on its other side (a drop splashing against a wall does not streak through it).
- Dark brown, a little see-through at its edge, with a slow sheen.

**Trail**
- The rolling barrels (ROLLB_NS 0x586, ROLLB_EW 0x58B: lying barrels that a shot sets rolling, 8 units a tick, until they meet something and blow up, by their own class) leak too: a bullet pierces them as it does the others (their damage stays the game's own).
- A leaking barrel that moves leaves its pool where it was: a rolling barrel, or a barrel thrown by a blast (20 to 50 units a step, a quarter as far at each step after, so 30 to 70 units in all). On its way each hole that leaks drops the fuel every 6 units: an upright barrel slides, and only its holes below the level leak, at the foot of the side under them; a lying barrel rolls every hole under the fuel, and they all leak under it, where the hole lies along its length.
- The trail is uneven: it wanders from side to side (up to 14 units, over some 120: the barrel wobbles), its drops are wider or narrower (some 10 to 20 units wide, the wider the stronger the leak), and a lying barrel brings each hole round under itself about once a turn: a splash there, a broken dribble while the hole is up.
- The trail goes on in the pool it starts from, then, past 64 drops, in new pools that touch one another; it lies on the floors at that level (none while the barrel falls), and a barrel that ends up at another level starts a new pool there. Once the barrel has been still for 16 ticks, its jets make a pool where it lies. While a lying barrel rolls, its holes and jets are not drawn (they turn round with it).
- When the barrel blows up, its pool catches fire where it stood, and the fire runs back along the trail (2.5 units a tick) to where it started, from one pool to the next (a burning pool lights a pool it touches once its fire has come where they touch); pools of its trail at other levels catch at once, from their end nearest the barrel. A trail burns lower than a pool (its flames down to 45 % of the height, the more of the pool is trail).

**Reflections**
- The pool mirrors what stands behind it: walls, doors, crates, people, the barrel itself, the fire. In this view a mirror in the floor shows, above each of its pixels, the scene mirrored about the line where the floor behind it ends; so each pool pixel takes the pixel as far above that line as it is below it.
- Darkened and browned (more for what is far behind, over 45 pixels), and a little wavy. The rim and the sheen do not mirror; a burning or burnt pool does not.
- It is done on the finished picture, column by column, from what was drawn: a pool mirrors what is on screen up to 120 pixels above it.

**Explosion**
- Every barrel that blows up, shot or not (its last bullet, a blast, another barrel going off), throws what was left in it. Most of it (45 %) burns in the blast. A fifth runs out where it stood: a pool of fire, the bigger the fuller the barrel was, with four fingers, that spreads out in 12 ticks, fast then slower, from a quarter of its size (it no longer lies there at its full size at once). The rest (35 %) flies all round in 12 to 32 burning drops, shared out round the barrel (all directions, give or take), 1.2 to 5.6 units a tick, up to 6 units a tick upwards: they land a few metres off (up to some 250 units), each carrying a share of that fuel by its size. Several barrels going off throw as many sprays.
- A drop flies as a burning blob with a tail along the way it came, drawn over the scene. Where it meets:
  - a floor or the top of something: a pool there catches fire; elsewhere what it carries splashes there, burning 2 to 5 seconds: a blot (5 to 34 units, from the fuel it carries as a pool would), drawn out ahead of it along its way the faster it flew (one to three smaller blots), with three droplets round it thrown forwards;
  - a wall the camera sees: the fuel burns on it 2.5 to 5 seconds, flames rising up the wall, and leaves a sooty stain, black in its middle, of a radius of 13 to 22 units, that stays. It is drawn on whatever shows that point of the wall (a door or a panel drawn over it);
  - someone: they catch fire (see below), for two seconds.
- A drop that meets nothing for 2.5 seconds goes out.

**Fire**
- A blast within reach of a pool, an energy shot (laser, plasma, fire...) that ends on it, a burning drop or a burning pool that touches it sets a pool alight too.
- The fire spreads from where it caught at about 2.5 units a tick, unevenly: faster one way than another (from 0.75 to 1.25 times as far). It is drawn pixel by pixel: every point of the floor it has reached burns, more strongly where the pool is deep, and flames rise off it up to 64 pixels, losing heat as they go up. Noise rising faster than the flames, in streaks taller than wide and swaying a little, breaks them into tongues that lick up and part from the fire. The hotter a pixel, the whiter: white, yellow, orange, deep orange, then red, a see-through dark red and a wisp of smoke at the tips. The flames rise from the near parts of the pool over the far ones; where two meet, the hotter shows. The pool under the fire glows a dark orange.
- The pool burns by patches of 32 x 32 units, each drawn in the game's order as a box of its own (the box of its fuel, kept out of what stands on the floor), so what stands in front of the fire covers it and the fire covers what is behind: a fire just behind a wall the camera sees, drawn black, stays hidden by it.
- It burns 4 to 15 seconds (longer the bigger the pool), dies down for its last 40 %, from the edge in, and leaves a burnt stain that stays.
- With the 3D lighting (section 7d), the fire gives a flickering orange light, its pixels glow as they are, and, with the volumetric smoke, a dark smoke rises off it, lit from below at first: a puff every 7 ticks off a barrel's pool, every 21 off a drop's little one, every 39 off a fire on a wall (each puff costs the lighting all the pixels it covers).
- Cost (`game_tests data --barrel-bench`, lighting on the processor, a barrel's pool burning with five fires on walls): about 4.5 ms more to draw at 640 x 480, 8 ms at 1920 x 1080.

**Burning people**
- Whoever stands in a burning part of a pool (their feet, or 6 units around them, where it burns at a quarter of its strength or more, up to 16 above the floor) catches fire, the Silencer as much as the others.
- Someone on fire takes 5 damage of fire type 0xC, the game's own fire, at once then every quarter of a second, changed by the difficulty as any hit. A human it kills burns and runs, as in the game. It goes on for a second after they leave the fire.
- They are drawn in flames: patches of fire over their body, rising off it, weaker once out of the fire; with the 3D lighting they carry an orange light.
- Only pools, people and fuel barrels catch from a fire: the rest of the scenery does not burn.

**Barrels in the fire**
- A fuel barrel (BARRELUP, BARRELS to BARRELSE; not the rolling ones) standing in a burning part of a pool (the floor at its sides or corners, a few units out, where it burns at a quarter of its strength or more, up to 16 above the floor) heats up: whole or pierced, whether the pool is its own or not.
- After 1 to 2 seconds in the fire (60 to 120 ticks, its own number, kept if it cools off and heats up again: short of what the fire of a splash lasts by it), it blows up: the game deals it 250 damage of fire type 0xC, enough for its class to explode, which then throws its fuel as any barrel blowing up (above) and may light, or blow up, the barrels around it. Out of the fire, it cools off at a fifth of the pace it heated up.
- From a third of the way there, flames climb its sides, higher and stronger as it nears blowing up; with the 3D lighting it glows orange.

**Rules**
- Leaks use their own numbers, never the game's random generators. Only the barrels' damage, the burns and the barrels blowing up in a fire change the game.
- They follow the game's clock (they stop with it) and are not saved: a load or a map change forgets them, and so does switching the option off. At most 32 barrels, 96 pools, 160 drops in flight and 96 fires on walls are followed; past that the oldest go.

## 7f. Glass debris

**Option:** DEBRIS / DEBRIS (`debris`, which also gives the scenery debris of section 7h; `glassdebris` in a file written before), EFFECTS page, off by default, on for a fresh install.
**Files:** `src/engine/world/glass_debris.*`, `src/engine/world/render.*` (sprites drawn among the items), `src/engine/world/projectile.cpp` (the shot's way), `src/engine/world/item_damage.cpp` (the blasts), `src/game/game.cpp`

The glass walls and dividers (classes GLASS_EW 0x27B, GLASS_NS 0x2F3, GLDIV_EW 0x541, GLDIV_NS 0x542, in every mission) break at their first hit: their class plays the pane crumbling, lays a pile of broken glass (0x27A, 0x349) on each side where one fits and leaves the wall's foot. In the original the piles never move: blasts only throw what has a weight, and theirs is 0. With this option a pile is shown as the pieces of glass it is made of, and they follow the shots and the blasts.

**Pieces**
- Each pile's sprite is cut into some fifty irregular pieces of about 7 x 5 pixels (pixels go to the nearest of seeds strewn one to a cell), each drawn with the pile's own pixels. While its pieces are shown, the pile itself is not drawn.
- The pieces are drawn and ordered among the items, each with a small box of its own, so walls, people and scenery in front of them hide them as they hide items.

**A wall that breaks**
- The pieces of its piles burst out of the pane, from all along it and from the floor up to 56 units high (low rather than high), the way the shot went: the projectile's own way, from where it was fired to where it hit (the game gives an item it hits a random direction). They go 0.5 to 3.9 units a tick along it, the smaller ones faster, spread to either side, and up to 2 units a tick upwards.
- An explosive shot that hits the wall (rockets, grenades) throws them twice as hard. A blast that breaks it from beside throws them away from itself, 1.2 to 2.1 times as hard, the nearer the harder.
- With a bullet most land in a heap at the foot of the wall, on the side the shot went, and a trail of smaller pieces runs on beyond (some 80 units).

**In flight and on the floor**
- A piece flies under gravity (0.34 units a tick per tick), turning over as it goes (drawn mirrored every 3 to 8 ticks). On the floor it bounces once or twice (a third of its fall back up, its speed along the floor 0.6 times), then slides, slowing down (0.88 of its speed kept each tick, less 0.16), and stops.
- It bounces back off what is solid (0.3 of its speed), and falls off the edge of a floor onto the one below.
- A blast (any fire type that splashes: 3, 4, 0xA, 0xE, 0xF; or an explosion that does not splash, 64 units round it, 32 more for each size up) throws the pieces within its reach (at least 96 units) up and away from it, up to 9 units a tick right beside it, less further off, and the lighter further. It also turns into pieces the piles it reaches that were still whole (those already there in a saved game, or broken without the option).
- A shot of another kind that hits a pile kicks the pieces within 28 units of where it hit the way it went.

**Rules**
- The piles stay the game's own items: once a pile's pieces have all come to rest, the pile moves to their middle, and that is what a saved game keeps. The pieces are not saved: after a load or a map change, or with the option switched off, the piles show again where they stand.
- At most 4000 pieces; past that the piles at rest longest show as piles again.
- Only the piles' moves change the world. The pieces use their own numbers, never the game's random generators, and follow the game's clock.

---

## 7g. Laser sight

**Option:** LASER SIGHT / VISEUR LASER (`lasersight`), EFFECTS page, off by default; LASER COLOUR / COULEUR LASER (`lasercolor`, `red`, `green` or `blue`, red by default)
**Files:** `src/engine/world/laser_sight.*`, `src/game/game.cpp` (`render_laser`)

The original shows only the crosshair and, with target designation, a marker. With this option a laser beam leaves the weapon and shows where the next shot goes. Nothing changes in the game: the shots go where they went.

**Where it points**
- In the aiming mode only, for the controlled NPC (a robot taken over too), from the muzzle of its shot (the first firing frame of its shot action in its direction, as `Item::I_fireDistance` takes it). A side step with the right stick held leaves the aiming mode until it ends, but the stick keeps the crosshair shown: the beam stays too (issue #61: it went out and the crosshair came back for the whole step).
- On the target the shot would take (`find_target` in the NPC's direction, 16 directions when its last action has them, as `Item::I_fireWeapon`; with **PRECISE AIM**, only one it can reach), at the point the shot aims at on it (`aim_point`).
- Without a target, towards the crosshair at the muzzle's height, as the shot then flies, up to the first thing in the way within 0x400 (a sweep with the shot's shape); a dot shows there. Nothing in the way: the beam fades out.
- It follows the gun as it is drawn (`LaserSight::leave_from`, `laser_aim`'s heading): it leaves the tip of the barrel (the shot's own muzzle is rounded to 16 units, some 10 pixels off), turns in the same frame as the gun, and does not show while he draws it. While the aim is more than two directions away from where the gun points (the stick turned during a step: the crosshair is there at once, he turns at the step's end), it goes straight on from the gun; it used to go out of his back for up to half a second.

**Look**
- Its end follows a spring: turning, it slides; when a target comes into the shot's direction it swings onto it with a little overshoot (the lock) and a flash along the beam, its dot on the target. No ring round the target: it read as a second crosshair. All of it is kept faint.
- Clear air: only a faint line, about an eighth of its full strength, as through a little haze.
- Volumetric smoke (3D lighting with VOLUMETRIC SMOKE): along the beam, the smoke's density is taken as the lighting draws it (each puff's shape times its noise); the beam shines there as much as the smoke is thick (1 − e^(−400 σ)), its core white-hot, its glow wider, and it dyes the smoke round it its colour. Motes twinkle in it.
- The dot on what it meets; with the 3D lighting it lights round it.
- Colour (RED, GREEN or BLUE, `lasercolor`): the same, the beam, its dot and the light it casts taking that colour.
- It is drawn in true colour over the scene (lit or not), under the status bar, the windows and the cursor; scenery in front of the beam does not hide it.
- It replaces the crosshair and the target designation marker (the red circle on the target): they are not drawn while the beam shows (issue #46). They stay placed: a shot without a target still flies towards the crosshair.
- Command line, with `--png`: `--laser` switches it on, `--laser-red` / `--laser-green` / `--laser-blue` pick its colour, `--turn N` holds an arrow for the last |N| frames, `--load FILE` loads a saved game file.

---

## 7h. Scenery debris

**Option:** DEBRIS / DEBRIS (`debris`, which also gives the glass debris of section 7f; `scenerydebris` in a file written before), EFFECTS page, off by default, on for a fresh install.
**Files:** `src/engine/world/scenery_debris.*` (the catalogue, the little sprites), `src/engine/world/debris_physics.*` (the flight, shared with the glass debris), `src/engine/world/item_damage.cpp` (the break, the explosions without splash), `src/game/game.cpp`

In the original, the scenery breaks by its DAMAGE.FLX record: it takes another frame or shape, blows up, or goes, and nothing flies off it. With this option, when it breaks it bursts into pieces of what it was made of and of what it held.

Some scenery has no DAMAGE.FLX record: its own usecode breaks it (the luggage LUGGAGE 0x8F becomes a damaged one, DAMNLUGG 0x59F, 0x509, 0x4ED, or goes; the metal crates MCRATE 0x432 go). Hit, such an item is watched for 1.5 seconds: if it goes, it bursts as what goes; if it becomes another shape (where it stood, the same item or a new one), as what blows up and stays. Either way as it was when hit, the way that hit went.

**What it breaks into**
- Chunks of its own sprite, as it was before it broke, big enough to tell what they were (a drinks machine's front with its buttons, a crate's corner): its frame broken into 3 to 9 chunks of about 320 pixels, along ragged lines that wander (noise). Along each break a pixel in three is gone and the others are darkened to 45 % (the next row in, often, to 72 %); the outline of the sprite stays as it was. Chunks of fewer than 24 pixels are left out. Each is thrown from where it shows on the item (the front of its box seen along the view).
- How many: all the chunks of what goes; two thirds of them (3 at least) of what blows up and stays as another shape; 3 to 5 smaller bits (6 to 24 to the sprite) of what only breaks (another frame); a robot that dies, 3 to 5 bits; one that blows up, all its chunks.
- What it was made of or held, little sprites drawn for the purpose in the game's palette (the colours of the palette nearest to theirs): half the counts below, rounded, at least one of each:

| Scenery (shapes) | Pieces |
|---|---|
| Drinks machines (PEPSIEW 0x94, PEPSINS 0x9A) | 16 cans (red or blue, upright, lying or crushed), 6 bits of its glass front, 3 metal plates, a circuit board |
| Drinks fridges (0x40A, 0x40B) | 8 bottles, 6 cans, 10 bits of glass, 2 plates |
| Wooden crates (0x1FD, 0x1FE) | 16 splinters, and the electronics they held: 3 circuit boards, 3 chips, 3 wires |
| Computers, cabinets, servers, machines (0x3BF, 0x3C0, 0x3C2, 0x3C3, 0x131, 0x13A, 0x182...) | 6 circuit boards, 6 chips, 5 wires, 3 bolts |
| Consoles and keyboards (BIGCOMNS 0x257, BIGCOMEW 0x258, 0x1B0..0x1B3, 0x19D, 0x19E...) | 8 keys, 4 circuit boards, 4 chips, 4 wires |
| Monitors, televisions, screens (0x3E4, 0x3E5, 0x370, 0x130, 0x1A3...) | 10 bits of screen glass, 3 circuit boards, 3 chips, 3 wires |
| Wall panels, dials, indicators (LAZERNS 0x19B, LAZEREW 0x19C, 0x34C, 0x39D...) | 4 wires, 3 chips, 3 bits of glass, 2 bolts |
| Generators (GENERATR 0x3C1) | 8 wires, 4 bolts, 4 plates, 2 circuit boards |
| Desks (MDESKEW 0x1D4, MDESKNS 0x1DC, 0x20E, 0x20F) | 12 papers, 3 plates, 2 bolts |
| Boards, papers, books, pictures (0x3DB, 0x3DC, 0x47E, 0x47F, 0x480, 0x2A6, 0x2A8...) | papers; a picture's frame splinters and its glass too |
| Potted plants (0x32B, 0x372) | 12 leaves, 10 clods of soil, 6 shards of pot |
| Seats, couches, beds (0x2FE, 0x2FF, 0x22E, 0x22F, 0x29D, 0x2E9...) | 12 tufts of stuffing, 2 plates |
| Toilets (JOHN 0x1AD) | 12 shards of porcelain |
| Statues, pillars (0x2AC, 0x295) | 12 bits of stone |
| Glassware, jars, bulbs, display cases (0x275, 0x29A, 0x270, 0x3B8, 0x21C...) | 12 bits of glass |
| Lamps (0x405, 0x406, 0x414, 0x2A0, 0x407, 0x1DA) | 6 bits of glass, 2 wires, a bolt |
| Bin (BIGCAN 0x313) | 8 papers, 5 cans, 2 plates |
| Luggage (LUGGAGE 0x8F, DAMNLUGG 0x59F, 0x509, 0x4ED) | 10 tufts of stuffing (the clothes), 6 papers, 3 plates, 2 circuit boards |
| Metal crates (MCRATE 0x432) | 8 plates, 5 bolts, 4 circuit boards, 4 wires |
| Fans (RFANEW 0x5E, RFANNS 0xBD, MFAN_NS 0x1FF, MFAN_EW 0x200) | 8 plates (the blades), 4 bolts, 2 wires |
| Vents (WVENTNS 0x3E7, WVENTEW 0x3E8) | 6 plates, 3 bolts |
| Tables, benches, wooden panels and screens (SMALLTAB 0x2D, STABLE 0x2DC, 0x345, 0x34A...) | 10 splinters |
| Railings, girders, pipes, tanks, cages, missiles, fighters... | 4 bolts, 3 plates (a cage's machine: circuit boards and wires too) |
| Any other shape with a DAMAGE.FLX record | pieces of its sprite only |
| Robots that die without bleeding (the NPCs the bullets do not wound fully) | bits of their sprite (all its chunks when it blows up), 6 bolts, 5 plates, 4 wires, 3 circuit boards; once per robot within 10 s, whether it blows up or falls |
| Grenades, mines and what is not scenery (GRENADE 0x343, MINELET 0x29E...) | nothing |

**How they fly**
- They fly out of the item away from its middle (0.4 to 1.9 units a tick), up to 2.4 units a tick upwards, and the way the shot that broke it went (0.3 to 2.9 units a tick along it): the projectile's own way, as for the glass (section 7f). An explosive shot throws them twice as hard; a blast that breaks it throws them away from itself, 1.2 to 2.1 times as hard, the nearer the harder. An item that blows up throws them 2 to 2.8 times as hard, by the size of its explosion.
- Each kind flies its own way: papers, leaves and stuffing sway down slowly and stop where they land; cans and bottles bounce higher and roll on; soil, stone and shards hardly bounce and stop at once; splinters, plates and electronics as the glass. The small pieces of the sprite fly further than the big ones. They turn over as they fly (drawn mirrored every 2 to 8 ticks).
- They leave the item's box freely, then bounce back off what is solid, land on the floor or on the scenery under them (a desk, a crate) and fall off its edge onto the floor below.
- Into a liquid (the acid pools, their strips and edges, the green puddles), as the slabs of a walkway that falls in: they do not bounce, they sink (0.3 units a tick, drifting a little) and are gone 40 units under its surface, about 2 seconds later; a burning piece goes out at once. The glass pieces (section 7f) too, and a casing that falls in leaves no mark on it.
- They are drawn and ordered among the items, each with a small box of its own, as the glass pieces (a chunk's box about its size). A chunk at rest lies flat: drawn half as high (its rows two by two); thrown again, it stands up to fly.

**Fire**
- What breaks in a blast burns: an item that blows up (its DAMAGE.FLX record, or the usecode blowing it up), or that a blast or an explosive shot breaks. Its chunks catch fire 65 times in 100, its splinters, papers, stuffing and leaves 60, its wires and circuit boards 30, the rest (cans, glass, metal...) never.
- A chunk burns 2.5 to 12 seconds, a small piece 1.5 to 6 (each its own time): flames over its pixels, here and there, rising off them (up to 4 + 8 pixels, more for a big chunk), white at their heart, yellow, orange, red, then a see-through dark red and a wisp of smoke at their tips, as the barrels' fires (section 7e). They catch at once and die down over the last third of the time. They burn on as the piece flies, and a blast does not put them out.
- Gone out, it is charred: patches of it as they were, scorched brown and blackened (blacker at its edge), so that it still shows what it was.
- With the 3D lighting (section 7d): the flames glow; the 10 brightest burning pieces light what is round them (orange, flickering, 160 to 260 units); with the volumetric smoke, dark smoke rises off the flames (a puff every 26 ticks), then, gone out, a thin grey wisp every 34 ticks for 2 to 5 seconds more, then nothing.

**Blasts**
- Every blast throws the pieces within its reach again, up and away from it, up to 9 units a tick right beside it, less further off, the lighter further: a fire type that splashes (as for the glass) and an explosion that does not splash (64 units round it, 32 more for each size up; the glass pieces too).
- But not the pieces of a break the same tick, which that break threw already: an item's own explosion does not throw its pieces twice, and the pieces of a crate a blast breaks fly away from that blast.
- A shot of another kind that lands among the pieces kicks those within 20 units of where it landed.

**Rules**
- The pieces are not items and are not saved: a load or a map change forgets them, and switching the option off clears them. At most 1500; past that the oldest at rest go.
- They only read the world, and use their own numbers, never the game's random generators: the game plays as the original.
- With the 3D lighting (section 7d), they are lit as what lies on the floor, but give no light, do not glow and do not smoulder as what they come from (their own flames apart, above): the pieces of a lamp are not lamps (they lit a room white long after a fight), those of a robot are not lit as an actor.
- F3 (the original game) hides them; they keep running unseen.

---

## 7i. Smooth falls

**Option:** SMOOTH FALLS / CHUTES FLUIDES (`smoothfalls`), EFFECTS page, off by default.
**Files:** `src/engine/world/gravity.*`

In the original, whoever goes over an edge first hangs in the air for 20 ticks (a third of a second: 1040:12A6 puts the new gravity process to sleep), then falls in steps, one every 4 ticks: 15 a second, of 20 pixels and more, with a single sprite. With CAMERA FOLLOW, which scrolls 60 times a second, the Silencer also slides back on the screen between two steps.

**Rules**
- The fall starts on the next tick, at the speed the jump or the walk gave.
- The steps stay the original's (`GravityProcess::step`): the same places every 4 ticks, the same collisions, the same landing. Between two of them he is shown on the way, at every tick, no further than what will stop him.
- On a slow frame (2 ticks or more), the steps due are played one by one, instead of one step 2 to 4 times as far.
- Only what the player controls. The jump itself, its frames and its distance do not change.

---

## 7j. Keycard display

**Option:** KEYCARD DISPLAY / VOIR LES PASSES (`keycarddisplay`), GAME page, off by default (issue #73).
**Files:** `src/engine/ui/status_bar.*`

The original never shows which keycards the player owns. With the option, a box like those of the status bar holds one icon per card owned, that of the "picked up" strip, in the card's colour (orange, red, blue or green).

- On a screen wide enough (854 x 480 and up), it is a sixth box, right of the energy box; else it sits above the inventory box.
- It shows with the status bar, while the player controls the Silencer, once he owns a card. Many cards overlap a little.
- A saved game keeps the numbers of the cards, not their colours: after a load, each card takes the colour of the card of its number in the current map.

---

## 8. Autosave

**Option:** AUTOSAVE (`autosave`, **on by default**)
**Files:** `src/game/game.cpp` (`autosave`, `request_autosave`, `draw_autosave_icon`), `src/engine/world/inventory.cpp`, `src/engine/usecode/npc_intrinsics.cpp`, `src/engine/world/teleport.cpp`, `src/engine/ui/load_screen.*`, `src/engine/ui/floppy_icon.hpp`

### 8.1 Slot
- A dedicated file, **`SAVEGAME.12`**, separate from the player's 11 slots and from the quick save (`SAVEGAME.13`).
- Save name: AUTOSAVE (French: SAUVEGARDE AUTO).

### 8.2 Triggers

| Event | When the save happens |
|---|---|
| Picking up a **keycard** (shape `0x111`) | At once |
| A door opened with a keycard: a script calls `I_hasKeycard` and the player has the card | At once |
| A **keypad** accepts the right code (door or chest) | At once, when the keypad closes |
| **Mission start**: teleport to the start egg `0x1E` | Deferred |
| **End of a mission cutscene** | Deferred |

The end of a cutscene does **not** trigger a save for Weasel's shop cutscenes, the intro movies under the start-up menu, or the end credits.

### 8.3 Deferred save
- A deferred request waits **1 second** (60 kernel ticks) so the scripts can settle.
- It then waits until the player **can act**: not in stasis, alive, controlling the Silencer, no modal window.

### 8.4 When no save is written
No save (immediate or deferred) is written if any of these is true:
- the option is off;
- a menu, a modal screen or a cutscene is open;
- no world is loaded;
- the player (NPC 1) does not exist or is dead;
- the player controls another NPC, for example a robot taken over from a monitor.

A write error is logged to stderr and does not stop the game.

### 8.5 Indicator
- A **floppy disk** shows for **2.5 s**, at double size, 8 px from the corner.
- The RGBA source image is converted on the fly to the nearest colour of the current palette.

### 8.6 Loading
- **Load screen**: the autosave is a **12th row** (y = 406). The Save screen keeps the original 11 slots, so the autosave cannot be overwritten by hand.
- **F6** in play: offers to load the autosave ("LOAD AUTOSAVE?"), in the same window as F4 (quick load) and with the same notice ("GAME LOADED") after. The key is ignored if the file does not exist, in stasis, or when another NPC is controlled.

### 8.7 Instant quick save
**Option:** INSTANT QUICK SAVE (`instantquicksave`, off by default; issue #65)

In the original, the quick save (F5) and the quick load (F4) each ask a question, then show a notice to close. With this option they act at once:

- **F5** saves, and the autosave's floppy disk shows for a moment instead of the notice. A write error is still reported in a message box.
- **F4** loads the quick save and **F6** the autosave. Without the file, nothing happens.
- A key held acts once, and the keys are refused in the same cases as without the option.
- **Alt+X** (quit) still asks.

---

## 8b. Language

**Option:** LANGUAGE (`language`, AUTO by default)
**Files:** `src/core/language.*`, `src/core/translation.*`, `src/core/data_files.*`, `languages/<id>/port.txt`, `scripts/update_languages.py`; the process: [docs/TRANSLATING.md](docs/TRANSLATING.md)

The port prints some texts itself: its own screens (Enhancements, controller), and the texts the original keeps in its executable (item names, Weasel's shop, a few messages, the version lines). The code writes them in English (`tr("BACK")`). The `languages` folder next to the executable (else in the current folder) holds one folder per language: `port.txt` translates those texts, and any other file replaces the data folder's file with the same path (pictures, fonts, scripts, subtitles...). The repository ships `en/port.txt` (generated, the reference) and `fr/port.txt` (the French `CRUSADER.EXE` 1.08's texts, and the port's own).

- **AUTO**: the texts of the data's language, `fr`, `en` or `de` (as the original, which has the texts of its language only), and no replacement data files.
- **The folders**, by id: the row shows each `port.txt`'s `@name` (ENGLISH, FRANCAIS...). A text `port.txt` does not translate stays in English.
- The texts change at once; `port.txt` is read again after each pick, so a translator sees the changes. The data files are read at start-up: when the language picked has other data files than the ones read, the GAME page says "RESTART TO LOAD ITS GAME FILES". `CRUSADER.CFG` keeps the id in lower case (`language=pt-br`); an unknown id gives AUTO. Without the folder, the texts are in English.
- A data file is looked up in the language folder, then in the mod folder (level editor), then in the data folder. The data's version is still detected from the data folder: a language's files must be translations of that version's. A translated script (`EUSECODE.FLX`) may not load games saved with another language's.

**`port.txt` format** (UTF-8; `src/core/translation.hpp`, docs/TRANSLATING.md)
- `#` comments, blank lines, `@name = <name>`, then `<English text> = <translation>` lines. `\n` is a line break, `\\` a backslash; an empty translation keeps the English text.
- The translations are converted to code page 850, the fonts' code page. The fonts must have the letters used (the menus of the port use capitals without accents; a language folder can bring its own `STATIC/FONTS.FLX`).
- A translation must keep the `%` conversions of its English text, in the same order, or it is ignored (with a message on the error output).
- `scripts/update_languages.py` writes `en/port.txt` from the sources and brings the other `port.txt` files in line; a test (`language_files`) fails when one is out of date or `fr/port.txt` misses a text.

---

## 9. Toggle run

**Option:** TOGGLE RUN (`togglerun`, off by default, on for a fresh install)

**Original**: the Silencer runs while Shift is held.

**With the option**
- Each **press** of Shift (left or right) **flips** running on or off. Key auto-repeats are ignored.
- The Shift press itself is not passed to the game.
- The movement controller sees Shift held **exactly while running is on**, whatever the physical state of the key.
- Turning the option off resets running to "off".

---

## 9b. Original game bug fixes

**Option:** ORIGINAL BUG FIXES / CORRECTIFS ORIGINAL (`fixoriginalbugs`, off by default, on for a fresh install)

Some bugs are in the original game itself, in its scripts (usecode) or its level data, and the port plays them as they are. This option corrects those that can block a mission. Off, the game behaves exactly as the original. The crashes and misbehaviours of the original executable are a different matter: the port always avoids them (section 17).

**Keycards lost with an NPC that leaves no body**
**Files:** `src/engine/usecode/item_intrinsics.cpp` (`Container::I_destroyContents`)
- **Original**: many keycards are not placed in a level but handed out when an NPC dies. A keycard egg (shape `0x4E7`) belongs to a group of NPCs. The death script (`NPCDEATH`) creates the card in the inventory of the **first NPC of the group to die**, then moves that inventory into the body. Some NPCs leave no body: the courier robot (`0x45D`) and the shapes `0x385` and `0x4E6`. For them, the script destroys the inventory, card included.
- **Example**: mission 10. Behind the teleporter to the chemist's room, the courier, the chemist and two guards share the group of the green keycard 9, which opens the lift further on. If the courier dies first, the card is gone. Checked in the original under DOSBox. The mission can still be finished with a second green card, hidden on a shelf of a nearby lab.
- **With the option**: when the inventory of an NPC is destroyed this way, its keycards (`0x111`) are put down on the floor where it stood instead.
- Origin fixed it the same way in *No Regret*: its `NPCDEATH` puts the card on the floor where the NPC stood when the NPC is a robot that leaves no body (`NPC` function 42: shapes `0x2CB`, `0x45D`, `0x338`, `0x385`, `0x4E6`, `0x383`, `0x30C`, `0x319`, `0x5E2`), before emptying it. The No Regret port therefore needs no option for it.
- Groups with such an NPC were also found on maps 13, 17 and 29.
- Test: `game_tests --courier-keycard`.

---

## 9c. Advanced AI

**Files:** `src/engine/world/hunt.*`, `src/engine/world/attack.cpp`, `src/engine/world/enemy_moves.*`

**Original**: an enemy in combat always knows where the player is, even out of sight. It walks straight at him, follows the walls it meets (`pathfind.hpp`) and often gets stuck behind them.

An idle enemy looks for the player once a second at most, some only wait for a shot, and all of them only see from the 640×480 combat zone (section 6). A shot of the player tells those in the zone exactly where he is, and nobody else hears it.

**With the option** (off by default, also on a fresh install), before the fight:
- **It spots the player at once.** Every tenth of a second, each idle armed enemy of the view looks in front of it (45 degrees on each side, as the original, and aside when it turns its head). The player in its line of fire is attacked. One with its back turned sees nothing, and nobody attacks at the rebel base. This goes for the whole view in native resolution: the combat zone is then the view (`World::combat_rect`), for the player's shots too. Security cameras and wall guns still see from the original screen only.
- **It looks for where a shot came from.** Each shot of the player puts on the alert the armed enemies of the view, and those within 768 units out of it (`hear_shot`). They turn to the noise, listen for a third of a second to a second, go to the place he fired from, and search around if he is gone. A new shot gives them a new place.

The pursuit:
- **It finds its way.** The route is searched (A*) with the engine's own test walks, half a stride at a time, so it takes the stairs and gaps a real walk can take. When something comes to stand in the way, it searches again. The search is spread over several frames.
- **It avoids the base's dangers.** Deadly pools, pits and electric floors are never walked on; shock traps, laser barriers, mines, flames and steam only when there is no other way.
- **It only knows what it saw.** Out of sight, it still guesses the player's place for 2.5 seconds, then goes where it last saw him, or where a hit or a shot told it he was.
- **It searches, then gives up.** It looks at 5 places around, the first ones rather the way the player was going, then goes back to where the fight started and keeps watch, seeing only in front of it. Seeing the player, being hit or hearing a shot starts the hunt again.
- **It steps back for a shot** when it sees the player but he is too far above or below to be shot at.

The fight, for humans only (robots press on):
- **It takes cover.** After a burst or a hit, it may run to a near place the player has no line of fire to, wait there for about a second and come out where it can shoot, not always at the same place. The chance grows with the difficulty (20 to 50 % after a burst, 35 % more after a hit). It always fires between two covers, and fights where it stands when there is nowhere to hide. Being hit on the way does not make it give up.
- **Far from the player, it fights from cover.** Farther than 320 units, it goes under cover as soon as it sees him, before firing, then comes out to fire at least two bursts and hides again (60 % after each burst from the second one).
- **It kneels.** Behind something low (a crate, a desk) where that takes it out of the player's line of fire, it kneels between two bursts for half a second to a little over a second, then stands up to shoot. It looks for such places too when it goes under cover. In the open, more than 160 units away, it may kneel for a moment under a shot aimed at it standing. A kneeling enemy is as low as the kneeling Silencer (48 units instead of 80), for the shots as for the line of fire; a hit makes it stand up.
- **It steps aside**, facing the player with its weapon aimed, so that it can shoot at once. When half a stride or a whole one takes it out of the line of fire (the edge of a door, a pillar), it waits there for about a second and steps back to where it can shoot from; in the open it just changes places. It never steps into a pool, a trap or off a ledge.
- Both come after a burst, a hit, or a shot of the player fired its way. When it can hide on the spot, it does 45 % of the time, and mostly goes on shooting from there otherwise instead of leaving for cover. In the open, by difficulty: 18 to 42 % after a burst, 20 % more after a hit, 15 % more under fire, and at least a second apart.
- **It falls back when wounded.** Once, at a third of its hit points, it goes to a cover farther away and waits 3 to 5 seconds for whoever follows.
- The original's data holds 13 unused tactics (`COMBAT.DAT`: "StepOutShootNE", "EggHopper1"...). They are not played: they step in fixed compass directions or run between markers (shape `0x6AC`) that no level has.

Several enemies after the player fight as a group:
- **They raise the alarm.** An enemy that has had the player in sight for two thirds of a second tells the others nearby where he is, and calls the idle armed guards around, even if the player never fired. Killing it before then keeps the others quiet. Guards held by the level's script stay where they are.
- **They come from several sides.** Each looks for a way off those the others take, when the detour is worth it.
- **They go round the player.** While one fires at him, another standing on the same side may go to a place at 70 degrees or more from it, one at a time (35 to 65 % after a burst, by difficulty; humans only).
- **They never all hide**, once the fight is on. One goes under cover only when enough others fight on.
- **They share the search.** Each looks where the others did not.

**The pictures of these moves** (`enemy_moves.*`): the game has none for the enemies, so the port makes them at start from the player's own data, for the seven armed human shapes (`0x2FD`, `0x4D1`, `0x371`, `0x384`, `0x1B4`, `0x2DF`, `0x3AC`); nothing is shipped.
- The side step is the bust of the combat stance (action 4, 16 directions) on the legs of the combat walk (`0x24`) facing a quarter turn away, over the ground the walk covers.
- Shapes `0x319` and `0x528`, two enemies that only kneel, are the guard `0x2FD` and the soldier `0x4D1`: their pictures are used, set on the ground (the game draws them up to 16 pixels above it). `0x371` and `0x3AC` kneel during their deaths. The three others get their own bust on the knees of `0x528`, in the colours of their own legs.
- The actions are numbered `0xE0` to `0xE6`, which no shape of `ANIM.DAT` uses, and the pictures come after the last frame of each shape: nothing of the original plays them. A save shows an enemy caught in one of these moves in its combat stance, so that it still opens in the original.

Unchanged: the line of fire an enemy needs to see the player, how it shoots, the guards told to stay put (activities 9 and 11), the timed fights (12), the turrets, and everything when the option is off. Like the original's, the hunt stays in the active area around the view.

---

## 9d. Fire on the move

**Option:** FIRE ON THE MOVE (`fireonmove`, off by default)
**Files:** `src/engine/world/moving_fire.*`, `src/engine/world/combat_control.cpp`, `src/engine/world/avatar_mover.cpp`, `src/engine/world/world_mouse.cpp`

In the original a shot is an animation of its own: the Silencer fires standing or kneeling still, and the fire key does nothing while he moves. Held during a walk, it even breaks the walk up (he draws, walks, draws...). With this option the shot goes off without that animation, and his stride goes on.

- **He fires** during the armed advance, the retreat, the side steps and the crouched steps of No Regret. With the keyboard, the mouse and the controller, every weapon, the minigun and the rail gun included.
- **Walking with the gun put away**, the fire key takes it out at once: the walk becomes the game's armed advance (action `0x24`), which is about half as fast. A second after the key was last down, he puts the gun away and walks on.
- **Standing and firing**, a move starts as soon as the shot has gone, instead of at the end of its animation.
- **Running, he does not fire**, nor rolling, jumping or falling. The minigun and the rail gun, which fire by themselves once started, wait too until he stops running.
- The rate of fire, the bursts, the rounds, the accuracy, the shotgun's pump and the reloads are those he has standing: the shot's, pump's or reload's animation does not play, but its time goes by.
- The target is chosen as for any shot. During a side step, which keeps the aiming mode off as in the original, a shot without a target goes where the right stick aims, or straight on.

---

## 9e. Realistic reach

**Option:** REALISTIC REACH (`realisticreach`, off by default; issue #64)
**Files:** `src/engine/world/reach.*`, `src/engine/world/reach_places.inc`, `src/engine/world/item_selection.cpp`

In the original, the select and pick-up keys (`S`, `G`) only look at the distance: a lever, a computer or a chest on the other side of a wall or a window can be used, which sometimes avoids a dangerous way round. With this option the Silencer also needs a clear way to it.

- **The way is clear** when a straight line from him, at the height of his hands or of his eyes, meets the item before a wall, a window, a closed door, a force field or a floor.
- **What is lower than his eyes** (a desk, a railing, a crate) does not stop him, nor do people. A stack of crates or a barrel as high as he is does.
- **Some items stay usable through a wall**, so that the option never stops a mission: the game's maps put a few door switches on the hidden side of the wall nearest to the camera, panels between two walls or medikits under a floor. An item with no place around it to reach it from keeps the original's rule, and so do 65 controls and keycards whose clear side the player does not get to, listed from a survey of every map.

---

## 10. Keypad navigation with arrows or gamepad

**Files:** `src/engine/ui/keypad_gump.*`

The original keypad (door and chest codes) only works with the mouse or the number keys. The port adds an arrow-key selection, useful with a controller.

**Rules**
- The arrows move a selection over the **3 columns × 4 rows** grid: 1–9, clear, 0, enter. The selection stops at the edges; it does not wrap.
- The selection is **inactive until an arrow is pressed**. Until then Enter keeps its original role: validate the typed code, if it has at least one digit.
- With the selection active, Enter **presses the selected button**, with sound `0x3A` for clear and `0x3B` for the others.
- Typing a digit, clearing or clicking turns the selection off.
- Everything else is as in the original: 8 digits at most, cheat code `74697689`, comparison with the code modulo 10000, sounds `0x32`/`0x31`.

---

## 10b. Loot from remains (cheat)

**Option:** LOOT FROM REMAINS / BUTIN DES CENDRES, on the BONUS / BONUS page (`remainsloot`, off by default, on for a fresh install). Asked for in [No Regret's issue #2](https://github.com/sebsebseb1982/crusader-no-regret-decomp/issues/2), for both games.
**Files:** `src/engine/world/death_loot.*`, `src/engine/world/projectile.cpp`, `src/engine/usecode/item_intrinsics.cpp`

**Original**: an enemy burnt, melted or electrocuted by an energy weapon, or set on fire by a blast, leaves no body to search. The death usecode (NPCDEATH) destroys what the enemy carried and makes its remains (ashes, a skeleton…) without the loot a body gets. Killing enemies with plasma therefore costs ammunition and gives nothing back.

**With the option**, the loot a body would have held drops on the floor beside the remains: the weapons the enemy carried (NPCDEATH's function `0x21` moves them into a body), and what NPCDEATH's function `0x22` adds, drawn for the shape the enemy had alive.

**Deaths concerned** (the shapes NPCDEATH leaves without a body): burnt `0x58F`, electrocuted `0x59C`, burning `0x576`, melted `0x596`. The player's own death drops nothing.

**Rules**
- The loot drops when the original would destroy it, as NPCDEATH starts: at the death animation's event (the end of the fall, or of the run for a burning enemy), or when the remains enter the fast area. A death whose animations call no event (the electrocuted `0x59C`) drops it at once.
- Each item takes a free spot around the remains, 32 units away in the 8 directions, then 64; when none is free, the remains' own spot. It then falls if nothing holds it.
- The loot is drawn with the game's random numbers, as for a body: switching the option on changes the following random draws.
- A game saved during a death animation loses that enemy's loot.

---

## 10c. MG-6 minigun

**Option:** MINIGUN / MINIGUN, on the BONUS / BONUS page (`minigun`, on by default; written in `CRUSADER.CFG` only when off)
**Files:** `src/engine/world/minigun.*`, `src/engine/audio/minigun_sounds*` (made from `assets/sounds/minigun/*.wav` by `scripts/gen_minigun_sounds.py`), `src/core/dtable.*`, `src/core/weapon_overlay.cpp`, `src/engine/world/inventory.cpp`, `src/engine/world/cheats.cpp`, `src/engine/ui/weasel_gump.*`, `src/game/game.cpp`; tests `test_minigun_*` in `e2e/game_tests.cpp` (`game_tests data --minigun`; `game_tests data --minigun-poses <folder>` writes him holding it in the 16 directions, standing and kneeling, next to the AC-88)

The original has no such weapon. The port adds one: the **MG-6 MINIGUN**. Its barrels take a moment to wind up, then it pours out bullets.

**The weapon**
- Shape `0x5F0`, its belts `0x5F1`: two numbers that `SHAPES.FLX` leaves empty in every version. The port draws them from a small 3D model in the game's palette, lit from the top left. The weapon is short and stocky, in dark steels: six short barrels round a spindle, held by a clamp and the double clamp of the muzzles; a thick receiver with two polished bands, the motor's drum across its top, a carrying handle over the drum and a leather pouch behind it; a green battery strapped to its right side; a belt of bright brass rounds hanging in a U under the whole gun, from the feed at the front to the rear housing (lower in his hands, where the world's projection halves what hangs down, so that it still shows); the rear housing and its tall spade grip. The belts come in an olive drab can. It also draws their icons, added after the last frames of `GUMPS.FLX` shapes 3 (weapons) and 5 (ammunition). Their typeflags are the AC-88's (`0x38B`) and the RP-22 clips' (`0x33F`).
- Weapon record 14, the first the original leaves empty: fire type 1 (the RP rifles' bullets: 18 to 25 damage, a third on robots; their casings, impact marks and muzzle flash), ammunition type 6, the rifles' reload sound. The Silencer holds it as the big guns (overlay class 3, the AC-88's: `WPNOVLAY.DAT`'s offsets).
- **In his hands**: one steady carry -- the same pose in every action and frame, so the gun does not shake with the firing. It is carried under the arm, as a heavy gun: his hand at its carrying handle, the gun under the forearm at his hip, not held out by its grip as a pistol. The barrels point the way the Silencer faces -- the game's own sixteen directions (direction 1 is 26.6 degrees off the axis, not 22.5), a little down -- and are drawn with the world's projection in true proportions (`project_x = (x - y) >> 2`, `project_y = ((x + y) >> 3) - z`, a z unit as long as 4 across), so they show along the line the shots take. The hand's place, per direction, is the one of the big guns' frames (`0x36E` in `WPNOVLAY.DAT`) in the combat stance (action 4, which a big gun plays as `0x25`): a little ahead of the big gun's rear end, which is also all they show of it on his far side, at his hip; kneeling, the one of the kneeling stance (`0x2E`, played as `0x2F`), lower. The drum under the handle is at that place, so that the gun's body comes level with his hands, as the big gun's. Until December 2026 the standing places were the average of all his actions (the overlay knows the stance only by `0x25`), too high on his far side, where his body hid the gun (facing up on the screen) or left it beside him; and held by the handle's bar, the gun hung lower, down to his knees kneeling. With the voxel Silencer, the direction turns smoothly with the heading (in steps of 2.5 degrees) and the hand's place slides between directions. On his far side (facing up or left on the screen), his body hides it, except where the big gun showed. The big gun's muzzle flash is left out (the minigun's shot frame fires nothing), and no burst is drawn at its muzzle: with the 3D lighting, its shots light a bigger, longer flash than the rifles' (section 7d). Each direction of each glow step and of each step of the barrels' turn is drawn the first time it shows (about a millisecond), not when the game starts.
- **Belts** of 200 rounds, 20 at most. A belt takes an ammunition slot as the clips do. When the five are taken (one per clip of the game), it goes in slot 26 of the player's equipment, which the game leaves empty.

**Firing**
- The firing frames of the shot action fire nothing: the first one starts the barrels turning. They need **0.74 s** with the fire key held to reach their speed.
- From then on, while the key is held, **20 bullets a second** leave the muzzle of that frame in the Silencer's direction. Each bullet takes a round and gets the same aiming and spread as the other guns. The shot action keeps playing.
- **His arm does not move before the first bullet**: while the barrels turn without firing (winding up, a trigger part of the way, no round left), the shot action's frames only turn them, so the Silencer is shown in his combat stance, standing or kneeling, rather than in the shot's recoil; the shot action shows from the first bullet on.
- Released, the barrels slow down over **1.5 s**. Held again meanwhile, they pick up from the speed they still have.
- With no round left, the barrels keep turning while the key is held. The shot action reloads a belt, as with any gun.
- **On a controller's trigger** (the fire on RT or LT, an analogue input): pressed **part of the way**, past its threshold (section 2.6), the barrels only turn -- up to their speed, and they keep it, without a shot; pressed **to the end** (above **30000** / 32767, let up below **26000**), they fire. Let up part of the way, the fire stops and the barrels go on turning. A trigger that is only a button (some controllers) is pressed to the end at once. The other weapons fire as soon as the trigger is past its threshold.
- Changing weapons, dying, a menu or a window stops the barrels at once.
- **The barrels turn** in his hands as they do in the sounds: drawn in 4 steps of the 60 degrees after which the six barrels look the same, a step a tick at full speed, slower as they wind up or down; they stop where they are.
- **The gun kicks** as each bullet goes out: one or two pixels back along the barrels and up to one to the side, a little different for each bullet, for two ticks out of the three between bullets, so that it shakes while it fires and is still again once it stops.
- **Heat**: the barrels heat up while they fire and cool down otherwise, even with the minigun put away. After about **4 s** of continuous fire, their front starts to glow (the muzzles' bores and the front clamp too, the rotor's end stays cooler), from a dull red to a bright orange at its hottest, after **11.1 s** of fire, in 6 steps. They are cold again **10.8 s** after the fire stops. Each step of each direction is drawn the first time it shows.
- **Sounds**: those of an M134, from "M134 Minigun - Sound Effects" by Code Renard (`assets/sounds/minigun/SOURCE.txt`; no licence is stated for them), made 8-bit mono at 22050 Hz with the same gain, the gunshots 1.6 times louder (with a soft knee rather than clipping). The barrels winding up; the first shots, then the fire's loop while firing; the barrels turning without firing (no round left, reloading, a trigger part of the way); released, the shutdown (the last shots, then the barrels winding down) after firing, else just the winding down. Released while still winding up, the winding down fades out with the barrels.
- The controller vibrates with each bullet.

**Getting it**
- **Weasel** sells it from level 8 of `STUFF.DAT`, for 6000 credits, after the weapons of the level (beyond its 20 items if need be). The belts are listed with the ammunition from that level, at 400 credits each. When cheating, the minigun is free with the rest, and the belts keep their price, as the ammunition does.
- **F10** (cheats) gives the minigun first, loaded, so that it gets a weapon slot, then the weapons of its table. It also gives 20 belts.
- Off (or in F3's original game), the shop does not sell it and F10 does not give it. A minigun already carried stays, and still fires.

---

## 10d. RG-1 rail gun

**Option:** RAIL GUN / RAIL GUN, on the BONUS / BONUS page (`railgun`, on by default; written in `CRUSADER.CFG` only when off)
**Files:** `src/engine/world/railgun.*` (the weapon, its charge, its shot, its sounds), `src/engine/world/rail_beam.*` (the beam), `src/engine/world/gun_model.*` and `held_gun.*` (shared with the minigun), `src/core/dtable.*`, `src/engine/world/combat_control.cpp`, `src/game/game.cpp`; tests `test_railgun_*` in `e2e/game_tests.cpp` (`game_tests data --railgun`, which writes pictures and the sounds in the folder `RAILGUN_SHOTS` names; `game_tests data --railgun-poses <folder>`)

The original has no such weapon. The port adds one: the **RG-1 RAIL GUN**. It fires the energy of the Silencer's shield, after a charge, and its shot goes through everything up to a wall.

**The weapon**
- Shape `0x5F2`, a number that `SHAPES.FLX` leaves empty in every version, weapon record 15. Drawn by the port as the minigun is: two long sand-coloured rails one over the other with a gap between, a dark breech, a sand-coloured receiver, a dark stock with a thumb hole. Held as the minigun, in one steady carry per direction.
- **No ammunition**: a shot takes **500** of the energy that the shield and the energy weapons use (a full battery holds 2500, 5000 or 10000). Below 500, it clicks and does not charge.

**Firing**
- The fire key held in the combat stance **charges** it for **2 s**: capacitors whine higher and higher, the rails turn blue, a glow grows at the muzzle and draws sparks in. Charged, it fires by itself. With the key still held, it charges again 0.7 s later.
- Released before the end, the charge is lost: the whine falls back, nothing is fired and no energy is spent. Changing weapons, dying, leaving the combat stance, a menu or a window end it too.
- **On a controller's trigger** (section 2.6): pressed part of the way, it charges and keeps its charge; pressed to the end, it fires.
- The shot is aimed as the game aims any other (the target in the direction faced, else the crosshair), without spread. It travels level when that hits the target, so that what stands behind is in line too.

**The shot**
- At once, in a straight line from the muzzle to a wall or out of the screen.
- **Every NPC in line dies**, whatever its hit points. Fire type `0xF`, the EM-4's: humans turn white and fall to dust (the original's death shape `0x59C`) and leave no body and no blood. Their loot is lost, unless LOOT FROM REMAINS (section 10b) is on.
- **Every item in line** takes 250 damage of the grenade launcher's fire type (4): barrels explode, glass, consoles and doors that can break do, and the shot goes on. What cannot break is gone through when it is not fixed (crates) or lower than 48 units. A wall, a pillar or an armoured door stops it, with an impact and a scorch.
- It is the player's own shot: hostages and scientists in line die as well.

**The beam** is drawn in true colour over the scene, under the status bar, as the laser sight is: a white-hot core in a blue glow for a third of a second, and round it two strands of energy in a helix, in the world's proportions. They unwind from the muzzle, turn, widen and come apart in 1.35 s. A flash shows at the muzzle, at whatever the shot went through, and on the wall. With the 3D lighting, the beam and the charge light the scene in blue.

**The picture bends round it** (`RailBeams::kDistortionLife`, 1 s; `kDistortionReach`, 80 pixels from the beam): a shock wave leaves the beam and pushes the scene outwards as it passes, the hot air shimmers along the beam, and before the shot the charge draws in what is round the muzzle, in a swirl. The status bar, the windows and the cursor do not move.

**Sounds**: made by the port at start-up (`RailgunSounds`), no sample: the charge, the hum of a charge kept, the shot, the discharge.

**Getting it**
- **Weasel** sells it from level 10 of `STUFF.DAT`, for 8000 credits.
- **F10** (cheats) gives it after the minigun, before the weapons of its table.
- Off (or in F3's original game), the shop does not sell it and F10 does not give it. A rail gun already carried stays, and still fires.

---

## 11. Window, fullscreen, mouse and picture

- **Alt+Enter**, at any time: switches between window and desktop fullscreen. The key is not passed to the game.
- **F3**, at any time: switches between the original game and the enhanced one, a before / after. The original game plays with every enhancement of the Enhancements screen off, whatever their settings: the controls (directional move and aim, draw on aim, precise aim, toggle run, the Silencer's free movement), the view (640 x 480 instead of the native resolution, no zoom, no widescreen, sharp pixels), the camera (no follow), the effects (no 3D lighting, no laser sight: the crosshair and the target marker are back, no impact and blood marks, casings, glass and scenery debris, no smooth falls, the explosive barrels as the original's), the game (no autosave, the original's bugs as they are), the cheats (no loot from remains), the MG-6 minigun and the RG-1 rail gun (neither sold nor given), No Regret's moves and the Christmas mode. The settings are not changed (the Enhancements screen shows and edits them, `CRUSADER.CFG` keeps them): F3 again plays with them. The picture's enhancements keep running unseen (lighting, marks, casings, debris, the voxel Silencer): F3 again shows the marks and casings left meanwhile; the leaking barrels' pools and fires are gone. What the original has too (volumes, subtitles...) and what is not part of the game (bindings, controller, language, window, news) stay as they are, and so do the always-on changes of sections 11 to 17. "ORIGINAL GAME" / "JEU ORIGINAL" or "ENHANCED GAME" / "JEU AMELIORE" shows 2 s in the top left corner. Not saved: the game always starts enhanced (`--original` starts with the original game). The key is not passed to the game. It can be moved on the keyboard and mouse screen (section 2b): like every binding, the new input works in play only, and F3 keeps switching unless given to another action. It was F12 at first, Steam's screenshot key (GitHub issue #51); it only switched the picture's enhancements until December 2026.
- The choice is remembered: Alt+Enter writes `fullscreen=true` in `CRUSADER.CFG` (and removes it when back in a window), and the next start opens the same way.
- `--fullscreen` starts in fullscreen, without changing the remembered choice.
- The window is resizable. Title: "Crusader: No Remorse — DECOMP". The game has its own icon (`src/game/res/crusader.ico`, a Windows resource).
- The system cursor is hidden, because the game draws its own.
- In play, SDL relative mouse mode replaces the original's re-centring of the pointer at (320, 200): same movement, without moving the system pointer. When a menu opens, the system pointer is put back on the game's cursor.
- `--gamma <x>` brightens (> 1) or darkens (< 1) the picture. 1 is the original palette.
- Fatal errors are shown in a message box (`SDL_ShowSimpleMessageBox`) instead of a DOS text screen.

---

## 12. Version lines on the main menu

Two small lines are centred at the bottom of the main menu, in the dimmed colour of the option buttons:
1. `PORT V<version>` (French: `PORTAGE V<version>`). A leading `v` in the build version is dropped. The line is hidden if the version is empty.
2. `GAME DATA V<x.yy> <FR|US>` (French: `DONNEES DU JEU …`). The version is read from `CRUSADER.EXE` (the string "CRUSADER: No Remorse Vx.yy"). If it is not found, the line shows UNKNOWN or UNKNOWN LANGUAGE.

### 12b. Christmas hat and Christmas rockets

**Option:** CHRISTMAS MODE / MODE NOEL (`christmas`), BONUS page, shown only from 24 to 31 December (or with `--christmas`), on by default; written in `CRUSADER.CFG` only when off
**Files:** `src/engine/ui/christmas_hat.*`, `src/engine/world/christmas_rockets.*`, `src/engine/world/christmas_trees.*`, `src/engine/world/christmas_snow.*`, `src/engine/audio/xmas_bells*` (made from `assets/sounds/xmas-bells.mp3` by `scripts/gen_xmas_bells.py`), `src/core/it_module.*`, `src/engine/audio/it_player.*`, `src/engine/audio/xmas_music*` (made from `assets/musics/silent-night.it` by `scripts/gen_xmas_music.py`), `src/engine/audio/music.*`

The original No Remorse has no Christmas mode; No Regret plays Christmas music from 24 to 31 December. The port borrows those dates:
- From **24 to 31 December** (the computer's local date at launch), the Silencer of the main menu wears a red Christmas hat with white fur. It is drawn over the menu's background, in its palette and with its scanlines.
- In the game, every rocket in flight (rocket launchers, guided missiles: fire types 3, 9 and 10) is a Christmas bauble, red, gold, blue or green, shaded in the game's palette. Sleigh bells ring while baubles fly, as loud as the nearest one, and stop when the last one lands. The 3D lighting gives a bauble neither the rocket's exhaust light nor its smoke trail.
- Every shot of an energy weapon in flight (PA-21 and PA-31 lasers, PL-1 plasma, UV-9, EM-4: fire types 5, 6, 0xE and 0xF, the player's and the enemies') is a red and white candy cane that spins as it flies, shaded in the game's palette. The 3D lighting gives a candy cane neither the shot's glow nor its trail. Where it lands, the original impact stays.
- Where a rocket lands, a firework bursts over its explosion: a shell of sparks of one or two colours that fly out, slow down, fall, twinkle and burn out, with the characteristic crackle: each pop you hear shows as a glittering flash among the sparks. The sparks are drawn in true colour over the scene, lit or not, and with the 3D lighting the burst lights the room in its colours.
- Little **Christmas trees** stand here and there on the desks and the furniture (desks, tables, metal cabinets): one piece in two, chosen by its place in the map, so the same desks have theirs at every visit and every load. Each stands at a free spot of the top, clear of what is already there (monitors, keyboards, lamps, papers, weapons); a top with no room left has none. A tree has three tiers of branches, a star, a garland, baubles and strings of lights that twinkle, in a pot, in four colour schemes, drawn in the game's palette. With the 3D lighting, the lights and the star glow and each tree lights what is round it, softly. A desk that breaks loses its tree.
- **It snows** on the levels, inside as outside (the bases are almost all indoors). Flakes of several sizes drift down over the scene, each onto the top of what is drawn where it lands (a floor, a desk, a crate, the top of a wall), where it settles and melts; they are drawn in true colour over the scene, lit or not, dimmer where it is dark, never over the status bar or a window, and none fall out of the black of the rooms not entered yet. The snow **settles**: from the arrival on a map (a new map, a load) it covers more and more of the tops of the fixed things (floors, furniture, crates, machines, the tops of the walls and railings) in drifts, about a sixth after half a minute and up to 60 % after a few minutes. It is painted in the game's palette as each thing is drawn, so what stands in front hides it and the 3D lighting lights it. The Silencer and the NPCs leave **tracks** in it as they walk, which fill up again within a minute. No snow on the actors, the bodies, what can be picked up (keycards, weapons, ammunition stay in sight), the liquids, the glass, or the black floors over the rooms not entered yet.
- The missions play **"Silent Night" by Necros** (Andrew Sega, the composer of the game's music, `assets/musics/composer.nfo`) in place of their music: an Impulse Tracker module compiled into the program and played by a small IT player of the port, every channel of it, mixed mono at the music volume where the game's AMF modules play. The menu and the credits keep their music. The change comes with the next track a mission asks for (a new mission, a load); a saved game keeps the mission's own track.
- Nothing changes in the game: the rockets and the energy shots fly, hit and blow up as before, with the same explosion, damage and sound; the trees and the snow are only drawn, nothing can touch or pick them up.
- **Ctrl+M** (next music track) turns the Christmas mode off until the game is quit: the hat is gone the next time the menu opens, rockets are rockets again, energy shots energy shots, and the next track is the game's own.
- **CHRISTMAS MODE / MODE NOEL** (BONUS page of the enhancements window) turns it off for good: those days are then like any other. Turned off in the menu, the hat goes at once; in a mission, the baubles are rockets again, the candy canes energy shots, the trees and the snow go, and the bells stop.
- `--christmas` on the command line makes it Christmas whatever the date (the option still applies).
- Outside these dates the menu, the rockets, the desks and the floors are the original's.

### 12b2. Original or enhanced game, at the first launch

**Files:** `src/engine/ui/news_screen.*` (EditionQuestion), `src/engine/ui/main_menu.*`, `src/game/game.cpp` (choose_edition), `src/core/game_config.*` (fresh_install)

The first time the main menu opens (a `CRUSADER.CFG` without any key of the Enhancements screen: a fresh install, or the original game's file), before the online question, a window asks which game to play: CHOOSE YOUR GAME / CHOISISSEZ VOTRE JEU, "ORIGINAL: NO ENHANCEMENTS" / "THEY CAN BE CHANGED IN OPTIONS", then ORIGINAL / ORIGINAL and ENHANCED / AMELIORE (focused).
- **ORIGINAL**: every enhancement off, as F3 shows the game (the same list), saved as the settings; the keyboard and controller bindings, the language and the online answers are kept.
- **ENHANCED**: the fresh install's settings (section 16) stay.
- Left / right move between the two, Enter answers, a click answers too; Escape does nothing. The choice is written at once, so the window does not come back; each enhancement can then be changed in Options, +.

### 12c. Update notice and news

**Files:** `src/core/news.*`, `src/platform/http_get.*`, `src/engine/ui/news_screen.*`, `src/engine/ui/main_menu.*`, `news.json` (GitHub issue #36)

The original has nothing like it. The port can look online for a newer version of itself and for news its authors publish.

**Asking first**
- The first time the main menu opens, a small window asks: ONLINE UPDATES / MISES A JOUR, "CHECK ONLINE FOR NEW VERSIONS AND NEWS OF THE PORT?", YES / NO (French: OUI / NON). Left/right move between the two, Enter answers, Escape or N answers no, Y (O, J) yes; a click answers too.
- The answer is kept in `CRUSADER.CFG` for both (`checkupdates`, `checknews`); each can be changed on its own on the GAME page of the enhancements window: UPDATES / MISES A JOUR for the notice of a newer version, NEWS / NOUVEAUTES for the news. Only what is on is fetched. A file written before `checknews` has the one answer for both.
- Until the player says yes, the game never goes online.

**What is fetched.** Once agreed, at each start, on a thread of its own (the game never waits for it):
- the latest release of the port, from the GitHub API (`releases/latest`);
- `news.json`, at the root of the repository (branch `master`).
Windows uses WinHTTP (part of the system, its proxy settings); Linux and the PortMaster handhelds load `libcurl` at run time if it is installed, and do nothing otherwise. No network, a timeout (8 s) or an error: nothing is shown; on these systems, the log (`log.txt` on a handheld) says why.

**Update notice.** When the latest release is newer than the running version, a green line above the version lines: UPDATE TO x.y.z (French: METTRE A JOUR VERS x.y.z). Builds that are not releases (`0.0.0-dev`) never show it. Clicking it:

- on Windows and Linux (x86-64), from the menu of a launch (no game running), opens a window: INSTALL / WEB PAGE / LATER (French: INSTALLER / PAGE WEB / PLUS TARD). INSTALL downloads the release's archive with a percentage and a CANCEL button, checks its SHA-256 against the release's `SHA256SUMS`, swaps the files in and restarts the game by itself. A failure says why (download, corrupted download, installation) and nothing is changed.
- otherwise (a game is running, the folder cannot be written to, Android), opens the release's page in the browser, as before.

What is installed: the executables and the files beside them, `languages/` and `ceiling_lights/`. Never `data/`: the game files, the saved games and `CRUSADER.CFG` are left alone. Only addresses under the repository's release downloads are used. The checksum comes from the same release as the archive, so it protects against a broken download, not against a tampered release.

The files an update replaces are kept next to the new ones as `<name>.old` and listed in `.update-backup.txt`; the new version deletes them once it runs. If it did not start, rename them back. Any failure while swapping puts everything back at once.

**Files:** `src/core/self_update.*` (the steps, the choice of files, the rollback), `src/core/archive.*` (DEFLATE, gzip, zip, tar), `src/core/sha256.*`, `src/platform/http_get.*` (`http_download`), `src/platform/process.*` (restart), `src/engine/ui/news_screen.*` (`UpdateDialog`); tests `tests/update_tests.cpp`, `test_self_update_menu` in `e2e/game_tests.cpp`.

**News**
- When there are news, a NEWS button (French: NOUVEAUTES) in the black band above the menu's background, on the right. Up from OPTIONS reaches it, down goes back; Enter or a click opens it.
- A red disc with the count of the news not read yet (9+ above nine) sits on its top right corner.
- The news screen lists them newest first: the day (DD.MM.YYYY) with a red NEW / NOUVEAU when not read yet, the title in green, the text in dark green, wrapped. Up/down scroll a line, left/right a page (the arrows shown when the text does not fit scroll a page too); Enter, Escape or BACK close it. Closing it marks them read: their ids (from the optional `id` of a news in `news.json`, else a hash of its date and English title) are kept in `CRUSADER.CFG` (`newsseen`), so a second news published the same day as a read one is still new.
- The texts are shown in capitals without accents, like the port's other screens.

**Writing news** (`news.json`, UTF-8):

```json
{ "format": 1,
  "news": [ { "date": "2026-11-25T18:00:00Z",
              "expires": "2027-01-31",
              "min_version": "1.78.0",
              "max_version": "1.79.9",
              "title": { "en": "...", "fr": "...", "de": "..." },
              "body":  { "en": "...", "fr": "...", "de": "..." } } ] }
```

- `date` (UTC, `YYYY-MM-DD` with an optional time): the news shows from then, so a news can be prepared in advance. It disappears after **30 days**, or at `expires` when given.
- `min_version` / `max_version` (optional, both included): the versions of the port it is shown to, e.g. `max_version` for "update to get this", `min_version` for "new in your version".
- `title` / `body`: by language (the port's language, else `en`, else the first), or a plain string; `\n` separates paragraphs.
- No release is needed: a commit of `news.json` on `master` is enough (GitHub's raw files may take a few minutes to refresh).

---

## 13. Game versions: French 1.08, US 1.23 and German 1.07

**Files:** `src/core/language.*`, `src/core/data_info.*`, `src/engine/usecode/intrinsic_numbering.cpp`, UI screens

An original executable handles one language. The port accepts the **French 1.08** and **US 1.23** data and adapts to the data it finds. The engine is the French 1.08 one; the US differences that matter have been ported routine by routine.

**Rules**
- The language is detected when the data loads. French is the default.
- The texts stored in `CRUSADER.EXE` (item names, messages, Weasel's shop) are written in English in the port, the French ones in `languages/fr/port.txt`, chosen by language. The US data also names grenades 2 to 4 (CONCUSSION, NERVE GAS, EMP), left "INVALID" in French (the port shows the English names). The port's own screens follow the same language (`tr()`, section 8b).
- The US scripts call the native routines (intrinsics) under **their own numbering**. The port translates it.
- Some US screens place their buttons for the English images: the port uses the US positions with US data (F4/F5/Alt+X questions, help, main menu, options, difficulty).
- Save names: the US version refuses `<`, `:` and `;`.
- NPC slot recycling when the table is full follows each version: French recycles only an NPC with status bit `0x0002`, US any NPC outside the active area.
- **No `CRUSADER.CFG`** (US data copied without the installer): the installer's defaults apply, i.e. **dubbed videos** (`bigvideo`) and **subtitles** on.
- Music files (`M01.AMF`…) are looked up **case-insensitively**, for Linux file systems.
- Saves from one version do not load with the other (different usecode).

**German 1.07** (`data_info.hpp`)
- Its `CRUSADER.EXE` is the French 1.08 one translated: same code and tables, same intrinsic table (`UNKCOFF.DAT`, `UNKDS.DAT`, `OVERLOAD.DAT` byte for byte), so the port runs it with the French numbering. It is told by its banner (`V1.07`) and its start-up message.
- Its texts are in `languages/de/port.txt` (item names, Weasel's shop, messages, `<MEHR>`), the port's own screens translated too (AE, OE, UE for the umlauts the menu fonts lack).
- Its executable moves some buttons for the German pictures; the port does the same: main menu ("options", "credits", "quit"), options screen (the "off" buttons, the video line, "quit", the labels of the volumes, the focus frames), help screen, F4/F5 questions (the Alt+X one stays French), difficulty screen (one centred picture, as in the US version).
- Save names: the German executable maps a US keyboard to a German one (Y and Z swapped, the umlaut keys give Ä, Ö, Ü) and takes neither `<`, `:`, `;` nor quotes; the port takes the umlauts from the player's keyboard layout. The dates proposed by `--auto-save-names` are `18.11.2026 14:32`.
- Nothing is cut from the game itself: the usecode is the French one with German texts (and two signs' frames), and the shapes, the damage table and the animations are the French ones. Only pictures, voices, movies and subtitles differ.
- Not reproduced: the joystick's repeat delay of the German executable (20 ticks instead of 30); the port has its own controller support.

---

## 14. Installing from a CD image, no CD needed

**Files:** `src/core/iso_image.*`

The original reads much of its data from the CD and needs it in the drive. The port reads everything from `data/` and never needs a CD.

**Rules**
- A `.iso` file (or `.gog`, or a `.bin` image with its `.cue` sheet) can be passed on the command line, or dropped into `data/`. The first image found is used; a `.cue` sheet opens the file of its `FILE` line.
- If `data/` does not exist, it is created with a `PUT_GAME_DATA_HERE.txt` note.
- If `data/STATIC/` already exists, the ISO is ignored: the data is considered installed.
- Otherwise the ISO (ISO 9660, 2048-byte sectors or raw 2352-byte images) is extracted into `data/`, about 550 MB, with progress printed to stderr.
  - The `CATALOG/` folder (a demo browser unrelated to the game) is skipped.
  - The `;1` version suffix of file names is dropped.
- The ISO can be deleted afterwards.
- If no data is found, a message says to copy an installation (French 1.08, US 1.23, English 1.01 or German 1.07) or the CD image.
- The US-only CD features are not needed and their CFG keys are ignored: CD transfer icon (`cdicon`), game path (`crupath`), music file per track (`tune1`–`tune16`).

---

## 15. Start-up, command line and tools

- **Normal launch**, without `--save` or `--new-game`: movies T01 and T02, then the start-up menu with no game in progress, as in the original (`Game_start`). In this menu, "Back" and "Save" do nothing. Palette colour cycling stays paused under this menu, to avoid flicker.
- `--new-game`: starts the first mission directly.
- `--save N`: resumes `SAVEGAME.N` directly.
- `--version`: prints the version.
- `--classic`: original 640×480 view (see section 6).
- `--fullscreen`, `--gamma <x>`: see section 11.
- Test and tooling options, without a window:
  - `--frames N --png out.png [--wav out.wav]`: runs N frames and writes the last image (and the sound);
  - `--size WxH`, `--scroll DX DY`, `--walk`, `--fire` (a shot every 40 frames), `--fire-hold N` (the fire key held for the first N frames, then released), `--use ID`; with `--lighting`, each frame is lit as in play;
  - `--menu`, `--menu-load`, `--menu-credits`, `--menu-options`, `--menu-gamepad`, `--menu-new`, `--movie NAME`, `--movie-overlay NAME`;
  - `--debug-title`: diagnostics in the window title (FPS, processes, missing intrinsics…).
  - `--perf`: the performance overlay from the start (F11 in play; section 7d).
  - `--original`: the original game from the start (F3 in play; section 11), also for `--png` pictures.
  - `--offline`: no update notice nor news for this run; `--check-online`: fetches them, prints what the menu would show and exits; `--online-from DIR` (with `--online-ask`, `--menu-news`): reads `DIR/release.json` and `DIR/news.json` instead of the network (section 12c). `--port-version V`: the program believes it is version V (to test the update notice and the install with `--online-from`, whose DIR then also holds the release's archive and `SHA256SUMS`, found by name); `--install-update DIR`: installs the latest release from the network into the folder DIR, prints the steps and exits.
- Bundled tools: `shapeview`, `mapview` (shape and map viewers), `shapedump`, `sortcheck`, `ucsmoke` (runs the scripts of every map and reports missing intrinsics), `useprobe`, `diffcheck` (runs the original routines in an emulator and compares them with the port).

---

## 16. `CRUSADER.CFG` handling

**Files:** `src/core/game_config.*`

**Original**: the whole file is rewritten from the global variables, with `\n\r` line endings.

**Port**
- Only the lines of known keys are replaced. Other lines (sound card, CD drive, mouse buttons…) are **kept, in their order**.
- `\r\n` line endings, as the installer writes them.
- Missing or unreadable file: the defaults of the original data segment (or the US installer defaults, see section 13).
- **Fresh install**: a file without any key of the Enhancements screen (the original game's file, or none) starts with the settings the port's author plays with: `followplayer`, `directionalmove`, `directionalaim`, `smoothscaling`, `togglerun`, `impactmarks`, `bloodmarks`, `casings`, `barrelleaks`, `debris`, `lighting`, `remainsloot`, `fixoriginalbugs` switched on, `flashlight` off and `viewzoom` x2. The language stays AUTO and the main menu still asks before going online, after asking whether to play the original or the enhanced game (section 12b2). These keys are then always written (`false` included), so a file the port wrote keeps what the player switched off; in a file written before (when they were written only when set) a missing key still means off.

**Added keys** (written only when they differ from the default, so the file stays compatible with the original; the fresh install's ones always):

| Key | Default | Written when |
|---|---|---|
| `followplayer` | false; a fresh install: true | always |
| `directionalmove` | false; a fresh install: true | always |
| `directionalaim` | false; a fresh install: true | always |
| `drawonaim` | true | `false` |
| `togglerun` | false; a fresh install: true | always |
| `impactmarks` | false; a fresh install: true | always |
| `bloodmarks` | false; a fresh install: true | always |
| `goremode` | false | `true` |
| `casings` | false; a fresh install: true | always |
| `remainsloot` | false; a fresh install: true | always |
| `nativeresolution` | true | `false` |
| `autosave` | true | `false` |
| `lighting` | false; a fresh install: true | always |
| `smoothscaling` | false; a fresh install: true | always |
| `framelimit` | 0 (no limit); below 30, no limit | ≠ 0 |
| `barrelleaks` | false; a fresh install: true | always |
| `debris` | false; a fresh install: true; in a file written before it, true when `glassdebris` or `scenerydebris` was (both are then removed) | always |
| `smoothfalls` | false | `true` |
| `fixoriginalbugs` | false; a fresh install: true | always |
| `volumetricsmoke` | true | `false` |
| `flashlight` | true; a fresh install: false | always |
| `ambientlight` | 85, clamped to 0..100 | ≠ 85 |
| `lightingquality` | `medium` (`low`, `medium`, `high`; anything else medium) | ≠ medium |
| `language` | empty (AUTO) | a language folder is picked: its id (`fr`, `en`, `pt-br`...) |
| `checkupdates` | none (the main menu asks) | answered: `true` or `false` (section 12c) |
| `checknews` | none (the main menu asks); `checkupdates`' answer in a file written before it | answered: `true` or `false` (section 12c) |
| `newsseen` | empty | the ids of the news read (hex, comma separated, the last 64) |
| `newsread` | 0 | old way, no longer written: the news dated before it are read (UTC seconds) |
| `viewzoom` | 0 (auto), 1..4 with decimals (`1.5`); a fresh install: x2 | always |
| `padmap` | see section 2.4 | controller config ≠ default. 24 comma-separated action numbers; `-1` = default role; values clamped |
| `padcombos` | `28:11+21` (Select + d-pad ↓ drops the weapon) | same. Comma-separated `action:held+pressed`, or `none`; absent: the default; invalid items skipped |
| `padaim` | 3, clamped to 1..5 | same |
| `paddeadzone` | 2, clamped to 0..4 | same |
| `keymap` | the original keys (section 2b) | keyboard and mouse bindings ≠ default. 28 comma-separated inputs, in the screen's order: a key's set 1 scancode (+ 128 for an E0 key), 256 + n for mouse button n (6 wheel up, 7 wheel down), 0 for none; other values give 0 |

The old `padbuttons` key, from an earlier format, is removed on write.

---

## 17. Robustness and bug fixes

The original stops on a fatal assertion, divides by zero or reads past a table in some rare cases. The port keeps the original behaviour whenever it is safe, and degrades gracefully otherwise.

**Bug of the original fixed**
- **F4 / F5 questions** (quick load / quick save): in the French 1.08 executable, their "yes" / "no" buttons used the positions of the Alt+X (quit) question. The port places them where the images are (x 49 / 121; the US executable uses 55 / 135 for all three).

**Crashes avoided**
- **Item table full**: the original stops on an assertion; the port keeps creating items beyond the table. Those extra items cannot be saved.
- **NPC creation without a free slot** (`Actor_I_createActorCru`): the US executable stops on an assertion (`ITEM.C`, line 3279). The port keeps the French behaviour (the alert lights switch back) in both versions.
- **Divisions by zero** in the gravity and throw code (zero speed, 16-bit overflow): the port returns no velocity instead.
- **Out-of-range reads**: credits text without its `#` terminator, music period table, fonts with missing frames, unknown item numbers in the item tables (`DTABLE`), status-bar items missing from `DTABLE.FLX`: the port bounds-checks.
- **Pick-up list**: an item of an unknown kind ends on a fatal assertion in the original (`DISPLAY.C`); the port does not list it.
- **Item searches** (usecode `loop` scripts): a stack overflow or underflow in the search expression is a fatal assertion in the original; the port treats the item as not matching.
- **`fadeToGivenColor`** with a colour component outside 0..63: the original stops on an assertion; the port masks the value.
- **Broken map records**: about 0.7% of the original map records reference shapes or frames that do not exist. The port loads them as they are and skips what it cannot draw.
- **Missing `TRIG.DAT`**: the trigonometry tables are computed.
- **Save write failure**: reported, and the game goes on (the original ends).

---

## 18. Known deviations from the original

These differences are deliberate or not yet resolved. They are documented in the code.

**Saves**
- The port writes only the data it manages, in the original order: entries 9, 90, 91, the item table and its lists (0, 1), NPCs (10), player block (20), tracked items (50–52), usecode globals (60), music (70, 71).
- Screen sprites (30–33), the `YAMM` memory (40, 41) and the kernel processes (100+) are not written. **Port saves therefore cannot be loaded by the original executable yet.** The port does load original saves.
- When loading, saved kernel processes are not read back: the active area is rebuilt, which restarts the "enter" events instead of resuming the running scripts. What a lost script was finishing is finished at the load: a jet of steam or of flames being shut becomes the shut trap that its valve opens again (it looped for good, and no valve could shut or light it), a flame lighting up burns, and the jets that burn can hurt again (their lock of the damage script is released).
- The save name is printed as is. The original passes it to `printf` as a format string, so a `%` in the name caused trouble.
- The cursor is not hidden while typing a save name.

**Input**
- **AZERTY**: the French original converted QWERTY to AZERTY, because its BIOS returned QWERTY codes. The port's key codes already follow the player's layout, so no conversion is done.
- **PC joystick**: not reproduced (replaced by the gamepad, section 2).
- **Ctrl+M** (next music track): not ported.
- In menus: the left button has no double-click delay; the right button is ignored.
- Keypad internals not reproduced: the `0x10` event type, and the keyboard flush the game does on close.

**Display**
- The **frame-skip** option (`frameskip`) is kept in the Options screen and the CFG, but has no effect: frames are never skipped.
- **Projectiles** are drawn as world items instead of sprites, with the same look.
- **Screen sprites** (aiming mode) are drawn opaque; the `0x10` item state blitter is not reproduced.
- **Draw order**: the sorting rules come from ScummVM's reconstruction (the original routine is not located yet), checked against the game.
- The status bar and the pick-up list are redrawn entirely each frame (the original only redraws what changed; same result).
- Blocking fades (fade to black on Alt+X, some transitions) are not reproduced.
- **Colour cycling** is recreated with each game; the original keeps it, with its modified palette, from one game to the next.

**Game logic**
- The two random generators of the executable are reproduced (`random_next` from `SYSTEM.C`, Borland's `rand()`), but their state is not carried from one game to the next within a session.
- A reused item slot does not keep its old coordinates.
- During a cutscene, the timed processes are frozen, and the sound plays as one buffer.
- US data: the reset of the player and inventory between missions that the US executable does is not reproduced.
- Cheats: the typed code, `-laurie`, F10, Ctrl+F10, `~`, T, f, Ctrl+Q, Ctrl+L, Ctrl+M, the "hack mover" (H: drag items and characters with the left button) and Weasel's free level work as in the original; its debugging displays (bounding boxes of f, F7, Alt+F7, Ctrl+F7) and the memory status (Ctrl+V) are not reproduced (`src/engine/world/cheats.hpp`). With a native-resolution view, the hack mover's cursor stays in the 640 x 480 window at the centre of the screen, and the mover no longer clears the player's second ammunition slot when it takes an item (a leftover of Ultima 8 in the original, `src/engine/world/world_mouse.hpp`).

---

## 19. Platforms, technical base and distribution

**From DOS hardware to SDL2**

| Area | Original | Port |
|---|---|---|
| Video | VESA `int 10h`, banked VRAM, asm blitters copied to RAM | 8-bit framebuffer in memory, presented through an `SDL_Texture` |
| Palette | VGA DAC ports, 6-bit components | 256-entry RGB table applied at the 8 → 32-bit conversion |
| Keyboard | keyboard ISR, PC scancodes, BIOS shift state | SDL events translated back to PC scancodes |
| Mouse | `int 33h` driver with callback | SDL mouse events, relative mode in play; the game's own cursor is kept |
| Timer | PIT and PIC interrupts, 60 Hz | `SDL_GetTicks64`; the kernel still ticks at 60 Hz |
| Sound | Asylum Sound System (`ASYLUM.DLL`), DMA and IRQ | software mixer and AMF music player rewritten from `ASYLUM.DLL` (12 sound voices, 8 music voices), 16-bit mono at 22,050 Hz to an SDL audio device |
| Files | DOS `int 21h`, CD loading | `std::filesystem`, everything read from `data/` |
| Memory | Phar Lap 286 extender, selectors, `huge` pointers | **removed**: flat 32/64-bit memory |

**Platforms**
- Windows x64 (SDL2 built into the executable), Linux x64, and **Linux aarch64 handhelds through PortMaster** (muOS, Knulli, ROCKNIX, ArkOS…). The cross-build uses Zig (`tools/portmaster/build.py`).

**PortMaster**
- `Crusader No Remorse.sh` launcher, which checks the data and logs to `log.txt`.
- `port.json` and `gameinfo.xml` metadata.
- The game reads the controller itself, **without `gptokeyb`**, whose default keys doubled every input.
- Select + Start or M + Start quits the game.
- An update script over MTP for the RG40XX-H.

**Releases and tests**
- Versions follow SemVer, computed from Conventional Commits. Each release is built and tested on Linux and Windows (see `docs/RELEASING.md`).
- Unit tests run without game data. End-to-end tests (`e2e/`) run on the real data and on bug-reproduction saves (`e2e/saves`). Several enhancements have their own tests: autosave, keypad, scripted camera, configuration, controller settings.
- `diffcheck` runs routines of the original executable in an emulator (Unicorn) and compares them with the port on random inputs (directions, throw paths, random generators: no difference over 20,000 to 50,000 inputs each).

## 20. Level editor

**Files:** `src/editor/`, `src/game/game.*` (`game_file`, `set_start`), `docs/EDITEUR.md`

The original ships no editor. `crusader-no-remorse-editor` (Dear ImGui on SDL2, rendered by the port's engine) opens the maps of `FIXED.DAT` and the globs of `GLOB.FLX`, decodes the egg parameters (triggers, teleports, monsters, globs, markers) and the low-quality links, and saves to a mod folder without touching the data. The game reads that folder with `--mod` and starts on a given map with `--map`. Full user guide: `docs/EDITEUR.md`.

**Rules**
- Unmodified maps and globs are rewritten byte for byte (`editor_data_tests`); container contents keep their raw depth (map 244 contains records that are not objects).
- A file in the mod replaces the one in the data: `FIXED.DAT`, `GLOB.FLX`, `SHAPES.FLX`, `TYPEFLAG.DAT`, `DAMAGE.FLX`, `ANIM.DAT`, `DTABLE.FLX`, `EUSECODE.FLX`, `UNKDS.DAT`.
- `--map N`: the new game plays out like the original's, but `MainActor_I_teleportToEgg` receives map N and egg `--egg` instead of 1 and 0x1E (`game_tests --editor-mod`).

### 20b. Crusader: No Limit (procedural levels)

**Files:** `src/editor/generator/`, `docs/GENERATEUR.md`

*Crusader: No Limit* generates new levels from the game's own pieces. The generator learns the **biomes** (floor and wall families) from the globs of the original maps, lays out rooms and corridors, and places automatic doors, the mission start and an exit teleporter. On the way to the exit, one to three locks (card doors, keypad doors whose code a monitor shows, panel doors, energy walls cut by a switch) have their key in a room reached before them. Three levels out of four climb to their exit: the rooms past a point of the way are on an upper storey (z 96), reached by lifts built as on the original maps (a platform and its pad, a call box at each end, railings round the shaft). Guards stand in the rooms (MONSTER pairs, as the original maps place their NPCs), some only at higher difficulties, facing the way the player comes. In the game, the main menu's **CRUSADER / NO LIMIT** button (between *Options* and *Credits*, drawn in the lettering of the original buttons) asks for the difficulty, generates a mission built from the original rooms (see below) from a random seed into `mods/mission-SEED` and plays it, with its own saves; *New game* goes back to the missions. `crusader-no-remorse-editor data --generate SEED [--levels N]` writes the levels to a mod folder; *Map > Generate a level (Crusader: No Limit)...* does it in the editor. The seeds are saved in the mod's `NOLIMIT.JSON`, which is enough to share the levels: `--regenerate DIR` generates them again, byte for byte. Since 25 November 2026, levels are also built **from the designers' own rooms**: `crusader-no-remorse-editor data --mission SEED --source MAP` cuts the rooms of an original map out with their furniture, scenery and guard posts, and assembles them along a mission (arrival, first contact, the key room off the way, the locked room, a breath, the climax, extraction), each room chosen for its purpose and the guards kept or added to the step's tension; the main menu's button plays those. Work in progress: a demo, to be judged in play before it grows.

**Rules**
- Pieces follow the original globs: floors of 256 units, walls one storey (96 units) high; the walls on the camera side use the black frame the designers used there, so that rooms stay visible.
- Automatic doors are made like the original ones: a door linked by its quality to a `DOOREGG` trigger egg at its centre.
- A level is kept only if it can be finished: a solver opens the locks with their keys from the start to the exit (`check_solvable`), and `generator_data_tests` plays generated levels in the engine, without a window: each lock bars its room until its key is used (the card picked up, the code read on the monitor and typed on the keypad, the switch or panel used), every room and the exit pad are then reached by the engine's own walking move, a door opens and lets the player through, the exit teleporter leads to the next level, the editor's level check finds no problem.
- Lifts are ridden in the engine by the tests: the player walks onto the platform, its pad sends it up, the player walks off upstairs, and each call box sends it down and up again (a box acts in one state only: a hidden 0x4B1 relay beside it, as on map 1, makes every use call the lift).
- Locks follow what the game's scripts need: switches, panels and monitors within 3,200 units of what they act on (`TRIGGER`'s search), wall-mounted controls on the face the camera sees, a different card number per chained level.
- The same seed gives the same level on every platform (own random generator).
