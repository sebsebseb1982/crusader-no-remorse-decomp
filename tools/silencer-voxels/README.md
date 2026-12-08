# Silencer voxels

Generate the voxel library once from your copy of Crusader: No Remorse. The port reads `voxels/Silencer.svx` from its data folder. Sprites are used for poses absent from the library, including the death animations.

## Generate the library

Use Python 3.11 and run these commands from the repository root. If you have a disc image, launch the port once to unpack it. Replace `data` in the commands with the path to your port data folder if it differs.

```sh
python -m pip install -r tools/silencer-voxels/requirements.txt
python tools/silencer-voxels/generate_voxels.py data --port-data data
```

Run the helper with no arguments to select folders in its window. The window requires Tk. Generation can take tens of minutes and prints progress as each pose finishes. Open `data/voxels/Silencer Voxel Viewer.html` to orbit the reconstruction and compare poses with the sprites.

## In-game options

- **Voxel Silencer** on the **Game** page enables the generated model and smooth visual turns. When the 3D flashlight is enabled, its beam follows those turns. Press F3 to compare with the sprite display.
- **Analogue Movement** on the **Controls** page lets the Silencer walk, run and aim at any angle. It enables directional gamepad movement and aiming even if the standard directional settings are off. It also lets the Silencer run with his weapon holstered. Keyboard Left and Right turn him in five-degree steps. Aim placement and angle wrap follow the continuous heading.

Use both options with a gamepad for continuous movement, aiming and animation. The options are independent and both start off by default. To load a library outside the data folder, start the game with `--voxel-silencer <path-to-Silencer.svx>`.

## Why analogue movement changes collision and spider-bomb input

**Continuous movement.** The voxel model can face any heading, including angles between the source sprites. Giving movement and aiming the same range is what makes the continuous turns useful in play. The standard eight-direction controls remain available with either renderer.

**Wall sliding.** In eight-direction movement, the original walk and run startup could try a nearby sideways position when a stride would hit scenery. Analogue movement checks the actual path of each stride, so holding an oblique angle into a wall could leave the Silencer stuck. On a blocked stride, the game tries to keep the part of the motion that runs along the wall, so the walking animation and movement can continue without a sideways jump.

**Spider-bomb controls.** With directional movement enabled, the stick sends absolute movement commands. The analogue locomotion code treats those commands as a request to rise from a crouch and move, which could make the Silencer stand up and walk during spider-bomb control. The original spider script steers using the crouched Silencer's aim. While that script is active, the port suspends directional movement and aiming and routes horizontal left-stick input to the original relative turns. The Silencer stays crouched while the bomb changes direction.

## Optional forward roll

Follow the [No Regret setup](../../README.md#no-regret-moves-front-roll-crouched-steps) to enable the move in No Remorse. For its voxel poses, give the generator an unpacked No Regret folder whose `STATIC` contains `ANIM.DAT`, `SHAPES.FLX` and `GAMEPAL.PAL`. The command below assumes that you unpacked No Regret into a folder of that name beside this repository.

```sh
python tools/silencer-voxels/generate_voxels.py data --port-data data --regret "../No Regret"
```

In the helper window, select that folder under **No Regret folder (optional)**. If the voxel library lacks the forward-roll poses, the game uses sprites for the move.

When No Regret data is available and both **Analogue Movement** and **Front Roll** are enabled, hold RB and flick the left stick relative to the Silencer's facing. Forward dives, left and right roll to the side, and back toggles crouch. You can keep aiming with the right stick. A roll can interrupt a strafe and waits for any weapon draw to finish. Centre the stick between moves. A flick during a roll queues the next move, and releasing RB cancels the queue. The forward roll lands in the crouch pose for the equipped weapon.

The standard LB and RB bindings apply whenever No Regret data is absent or either option is off. Game data and generated output stay in your local data folder.

## Verification

Run the regular test suite with `ctest --test-dir build --output-on-failure` after building. For the save compatibility test, run the built `voxel_tests` executable with two arguments in order, the No Remorse data directory and the No Regret data directory. The No Remorse data needs a mission save at `SAVEGAME/SAVEGAME.1`. The test saves a roll pose to a temporary directory and opens it without the No Regret data.
