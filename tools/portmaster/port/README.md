# Crusader: No Remorse

Reimplementation of the engine of *Crusader: No Remorse* (Origin, 1995) in C++/SDL2.
Source: https://github.com/sebsebseb1982/crusader-no-remorse-decomp

Many thanks to Origin Systems for the original game.

## Installation

The zip contains:

| In the zip | Copy it to (on the SD card holding your ports) | Role |
|---|---|---|
| `Crusader No Remorse.sh` | `ROMS/Ports/Crusader No Remorse.sh` (muOS, Knulli, ROCKNIX, ArkOS: your `roms/ports` folder) | Launcher shown in the Ports menu |
| `crusader-no-remorse/` (whole folder) | `ports/crusader-no-remorse/` | Binary, licenses, artwork and game data |
| `port.json`, `gameinfo.xml`, `README.md`, `cover.png`, `screenshot.png` | nowhere | PortMaster metadata, not needed on the console |

Installing through PortMaster does this for you. Manual install (USB / SD card reader), for example
on a muOS console (RG40XX-H) where the ports live on the SD2 card:

```
SD2/
├── ROMS/Ports/
│   └── Crusader No Remorse.sh      <- launcher
└── ports/crusader-no-remorse/
    ├── crusader-no-remorse         <- binary
    ├── licenses/
    ├── data/                       <- PUT YOUR ORIGINAL GAME FILES HERE
    ├── conf/                       (created on first launch)
    └── log.txt                     (created on first launch)
```

If your ports are on SD1 instead of SD2, use the same layout on SD1. Restart the frontend
if the Crusader No Remorse entry does not show up in the Ports list.

Artwork in the Ports list (muOS): PortMaster installs it. After a manual install, copy
`crusader-no-remorse/cover.png` to `MUOS/info/catalogue/External - Ports/box/Crusader No Remorse.png`
and `crusader-no-remorse/screenshot.png` to `MUOS/info/catalogue/External - Ports/preview/Crusader No Remorse.png`
(on the card holding the `MUOS` folder, usually SD1).

## Game data

The port contains **no game files**. Copy your own copy of the game to
**`ports/crusader-no-remorse/data/`** (right next to the `crusader-no-remorse` binary), either:

- the installed game files, directly in `data/` (not in a sub-folder):

  ```
  ports/crusader-no-remorse/data/
  ├── STATIC/      USECODE/    SOUND/    FLICS/    IDATA/
  ├── CRUSADER.EXE
  └── ASYLUM.DLL
  ```

- or the CD image: drop the `.iso` file in `data/`; it is extracted on first launch
  (this takes a moment, then the `.iso` is no longer needed).

Supported: French 1.08 and US 1.23. Saves (`SAVEGAME/`) and `CRUSADER.CFG` are written in
`data/` too: keep this folder when updating the port (only replace `crusader-no-remorse/crusader-no-remorse`
and `ROMS/Ports/Crusader No Remorse.sh`).

If `data/` is empty at launch, the game shows "Game data missing" and exits; see `log.txt`.

Updating from a version that installed to `ports/crusader/` (with `ROMS/Ports/Crusader.sh`):
rename that folder to `ports/crusader-no-remorse/` (your data and saves come along), delete
the old `crusader` binary in it and the old `Crusader.sh` launcher, then install as above.

## Updates

The game can update itself over Wi-Fi: answer YES to its question about online updates, then choose
UPDATE TO x.y.z in the main menu. It never touches `data/`, and does not replace the launcher
`Crusader No Remorse.sh`. If no update shows up, `log.txt` says why.

## Controls

| Input | Action |
|---|---|
| Left stick | Move / rotate |
| Right stick up / down | Aim |
| Right stick left / right | Roll left / right |
| RT | Fire |
| A / B / X / Y | Select / Jump / Confirm / Next weapon |
| LB / RB | Step left / right |
| L3 / R3 | Shift / Crouch or stand |
| D-pad | Use item / medkit / previous item / next item |
| Start | Menu |
| Hotkey + Start | Quit |

Buttons can be remapped in Options > Enhancements > Gamepad.

Saving: pick a slot with A; the save is named after the current date and time
(set your console's clock), A again saves, B cancels.

## Compiling

`python tools/portmaster/build.py` (Zig cross-compiler), see the repository.
