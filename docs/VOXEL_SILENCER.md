# Voxel Silencer

**Voxel Silencer** on the **Game** page of the enhancements draws the Silencer as a 3D model made of small cubes (voxels). The model turns smoothly to any heading instead of snapping between the sprites' eight directions. When the 3D flashlight is on, its beam follows those turns. Press **F3** to compare with the sprites.

## The model

The model is built from your own copy of the game, so the port ships none. The first time you switch the option on, the game builds the library `voxels/Silencer.svx` in its data folder. The option shows the progress as a percentage, with a bar under the panel. You can keep playing in the meantime. It takes under a minute on an 8-core processor. Switching the option off cancels the generation, and switching it on again starts over. Once the library exists, the option uses it at once. Delete the file to build it again. `--generate-voxels` builds it from the command line, then exits. `--voxel-silencer <file>` loads a library from elsewhere.

If your copy of *Crusader: No Regret* is found (see [No Regret moves](../README.md#no-regret-moves-front-roll-crouched-steps)), its forward roll and its crouched steps join the library. Without it, the game draws those moves with sprites. A library made before the crouched steps had their own model, or without No Regret, is made again once in the background when No Regret is found, and the old one is used until then. No Regret's crouched steps forward and back take the numbers of No Remorse's kneel and rise, so the library keeps them apart (actions 0x100 and up). Poses missing from the library, such as the deaths, also use sprites.

How the library is built (src/game/voxel_generator.*): the original draws each pose of the Silencer from 8 directions, 45 degrees apart and 26 degrees down. Those sprites are 8 silhouettes of one body. A grid of half-unit cubes is carved down to the cubes inside every silhouette. Before carving, each view is shifted to the quarter pixel that best fits the volume the other views give, because the sprites are not drawn exactly about the same point. The largest connected solid is kept. Each visible face takes the colours of the sprite pixels it covers in the views that see it, then the nearest colour of the game's palette. A pose is fit with up to five settings and keeps the one that spills out of the sprites and leaves gaps in them the least. The jumps and falls are fit again from their unmirrored views only, and the end of the forward fall is trimmed at the floor. The generator is a C++ port of the Python tool that came with the feature (pull request #56). It gives the same geometry for every pose, and differs only on 0.005 % of the faces' colours, all between neighbouring palette colours.

## Analogue movement

**Analogue Movement** on the **Controls** page lets the Silencer walk, run and aim at any angle. It enables directional gamepad movement and aiming even if the standard directional settings are off. It also lets the Silencer run with his weapon holstered. Keyboard Left and Right turn him in five-degree steps. Aim placement and angle wrap follow the continuous heading.

Use both options with a gamepad for continuous movement, aiming and animation. The options are independent and both start off.

### Why analogue movement changes collision and spider-bomb input

**Continuous movement.** The voxel model can face any heading, including angles between the source sprites. Giving movement and aiming the same range is what makes the continuous turns useful in play. The standard eight-direction controls remain available with either renderer.

**Wall sliding.** In eight-direction movement, the original walk and run startup could try a nearby sideways position when a stride would hit scenery. Analogue movement checks the actual path of each stride, so holding an oblique angle into a wall could leave the Silencer stuck. On a blocked stride, the game tries to keep the part of the motion that runs along the wall, so the walking animation and movement can continue without a sideways jump.

**Spider-bomb controls.** With directional movement enabled, the stick sends absolute movement commands. The analogue locomotion code treats those commands as a request to rise from a crouch and move, which could make the Silencer stand up and walk during spider-bomb control. The original spider script steers using the crouched Silencer's aim. While that script is active, the port suspends directional movement and aiming and routes horizontal left-stick input to the original relative turns. The Silencer stays crouched while the bomb changes direction, and the other movement keys and the jump do nothing until the bomb is gone.

The same lock applies without Analogue Movement, where Directional Move (or the forward key) made him stand up and walk off while the bomb went on. There the right stick and the mouse still aim the bomb.

## Optional forward roll

When No Regret's data is found and both **Analogue Movement** and **Front Roll** are enabled, hold RB and flick the left stick relative to the Silencer's facing. Forward dives, left and right roll to the side, and back toggles crouch. You can keep aiming with the right stick. A roll can interrupt a strafe and waits for any weapon draw to finish. Centre the stick between moves. A flick during a roll queues the next move, and releasing RB cancels the queue. The forward roll lands in the crouch pose for the equipped weapon. LB still rolls left at once, and RB pressed and let go without a flick rolls right (or does whatever RB is set to).

The standard LB and RB bindings apply whenever No Regret data is absent or either option is off.

## Verification

`ctest` runs `voxel_tests` (synthetic libraries, the generator's failures) and, with the game data, `voxel_generation_tests` (a whole library generated and loaded). For the save compatibility test, run `voxel_tests` with two arguments in order, the No Remorse data directory and the No Regret data directory. The No Remorse data needs a mission save at `SAVEGAME/SAVEGAME.1`. The test saves a roll pose to a temporary directory and opens it without the No Regret data.
