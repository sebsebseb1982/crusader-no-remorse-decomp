# Silencer voxels

Generate the voxel library once from your own copy of Crusader: No Remorse. The game uses the local file when **Options → Enhancements → Game → Voxel Silencer** is on. A gamepad is recommended for the smooth, analogue movement and aiming. Keyboard tank controls are still available.

## Windows release

Open **Generate Silencer Voxels.exe** from the Windows release ZIP. Select the unpacked No Remorse game folder or its `STATIC` folder. Add a No Regret folder if you want the forward-roll poses too. The port data folder defaults to `data` beside the executable. If the port uses a different folder, select it before clicking **Generate**.

The helper writes `voxels/Silencer.svx` and a browser viewer under the port data folder. Reconstruction can take tens of minutes, and the window shows progress as each pose finishes. If you only have a disc image, let the port extract it on its first launch, then run the helper. Enable **Front Roll** separately in the game to use the imported move.

## From source

Install Python with NumPy, OpenCV and Pillow. Run these commands from the repository root. `data/STATIC` is the unpacked No Remorse data folder, and `data/voxels` is the output folder the game checks on launch. Replace `data` with the path you pass to the game if yours is elsewhere.

```sh
python -m pip install numpy opencv-python Pillow
python tools/silencer-voxels/reconstruct.py data/STATIC data/voxels
python tools/silencer-voxels/refine_jumps_and_falls.py data/STATIC data/voxels/Silencer.svx data/voxels
```

Open `data/voxels/Silencer Voxel Viewer.html` to orbit the reconstruction and compare its poses with the original directions. Press F3 in the game to compare the standard sprite display. For a library stored elsewhere, start the game with `--voxel-silencer <path-to-Silencer.svx>`.

To build the Windows helper, use Python 3.11 on Windows and run these commands from the repository root.

```sh
python -m pip install -r tools/silencer-voxels/requirements-windows.txt
python -m PyInstaller --noconfirm --workpath build/voxel-helper-work --distpath build/voxel-helper tools/silencer-voxels/GenerateSilencerVoxels.spec
```

## Optional forward roll

If you have No Regret, follow the [No Regret setup](../../README.md#no-regret-moves-front-roll-crouched-steps) and enable **Front Roll**. To generate voxel poses for the forward roll as well, run this additional command with the path to your unpacked No Regret `STATIC` folder.

```sh
python tools/silencer-voxels/add_forward_roll.py data/STATIC noregret/STATIC data/voxels/Silencer.svx data/voxels
```

With both Voxel Silencer and Front Roll enabled, hold RB and use the left stick relative to the Silencer's facing. Forward dives, left and right roll to the side, and back toggles crouch. You can keep aiming with the right stick. A roll can interrupt a strafe and will wait for a weapon draw to finish. Centre the left stick between moves. A flick during a roll queues the next move. Releasing RB cancels the queued move. The forward roll lands in the crouch pose for the equipped weapon.

Without No Regret data, or with Front Roll off, the controller uses its regular LB and RB bindings. The original sprite renderer supplies any poses missing from the voxel library, including the death animations.

The repository contains the tools and renderer. The game data, generated voxel library, browser comparison data, and original sprites stay in each player's local data folder.
