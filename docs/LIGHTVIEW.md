# Toward real 3D: the `lightview` prototype

`lightview` (src/tools/lightview.cpp) is an experiment: how far can the original isometric sprites go in a 3D renderer, with no new art? It reads the game data like `mapview` and draws the same display list, then treats the picture as 3D.

The lighting itself lives in the engine (src/engine/world/lighting.*) and is in the game as the 3D LIGHTING / ECLAIRAGE 3D option (enhancements.md, section 7d). The turned camera stays in `lightview`: picking, aiming and the combat zone assume the isometric screen.

## What it does

1. **Geometry from the boxes.** Every item has a world box (TYPEFLAG.DAT footpads). The view ray through each opaque sprite pixel enters the box on its top, +x or +y face: that point and that face's normal are the pixel's 3D position. Characters (NPC ids 1..255 and NPC shapes) and pixels off their box are billboards through the box centre, with a normal rounded from the sprite's silhouette. Small bumps come from the sprite's own shading.
2. **Metric space.** The projection is a 2:1 dimetric view (camera 45° round, 30° down), so one z unit is 3.266 x/y units. Lighting works in that space.
3. **Lights.** Point lights with a smooth falloff. Automatic ones: every item with enough colour-cycled pixels (palette 1..14: lamps, screens, lasers), flashes, explosions and shots (sprites, lighting the surface under them; a bullet's impact, a spark, only a little), the muzzle flash of firearms (a short warm light at the gun on each shot, World hooks `shot_fired`; H or `--shot TYPE` fires one from the Silencer), light fixtures (a list of shapes: wall and ceiling lamps, floodlights and red wall lamps, strip lights, desk, table and standing lamps, wall globes, monitors, wall screens and terminals, vending machines and drinks fridges, the blue teleporter, force fields, electric arcs (drawn as lights, with a wide halo, flickering) and fires (wavering: what burns, the flame traps' jets); the light sits on the bulb, the brightest pixels (a vending machine's just in front of its glass, a spot shining out of it, flickering with its neon), and only the frames where the fixture is whole give light, so a lamp shot goes out; stronger the brighter the ambient; lamps glow in the air round the light, a halo hidden by what is nearer than the light along each view ray; K, `--no-fixtures`; the alarm lights and ALERT signs pulse red during an alert, J or `--alert` sets it off) and the Silencer's lamp, a spot in front of him the way he faces (L, `--no-lamp`). The map's ceiling lights (ceiling_lights.hpp, JSON files in ceiling_lights/, a plan per mission and the lamps' kinds: lamps under the rooms' ceilings that also lower the ambient light round them; O, `--no-ceiling`, F5 reads the files again, `--ceiling-file MAP.json` shows another map file's). Lights that reach nothing on the screen are left out. Ambient level adjustable.
4. **Shadows.** Rays to each light against the item boxes, cut by the sprites: a point of a box shades only where its projection falls on an opaque pixel of the item's sprite, so railings and bodies cast their outline. A spread source (a liquid's glow: `PointLight::area_x`, `area_y`) casts soft shadows: twelve points of it (an R2 sequence turned by a noise per pixel), four first and the others only where those disagree, against the boxes left in the beam from the point to the source (`beam_meets`). A light is never shadowed by the item that gives it, except a muzzle flash: it is moved just out of the shooter's box, and the shooter casts its shadow (issue #29); damaging items (lasers, electrified floors) cast no shadow.
5. **Turning the camera** (`--orbit yaw pitch`, Q/W/Z/X). Every pixel of every sprite around the view (not only those left on top after sorting) becomes a lit 3D point, splatted with a depth buffer from the turned camera.
   - Characters keep facing the camera and show the frame of the direction they present to it: their current frame is found in ANIM.DAT (action, direction, index) and taken in the direction turned by yaw / 22.5° (16 directions).
   - The far faces of boxes, never drawn, repeat the near ones mirrored through the box (-x from +x, -y from +y).

6. **Smoke.** Explosions and shots leave puffs of value noise (three octaves, rising) that grow and thin out; each pixel's view ray is marched through them in front of its surface, lit by the same lights, an explosion's puffs glowing at first. Broken machines (screens, computers, consoles, copiers, fans, heaters, chargers, generators, cameras; a list of shapes and broken frames) smoulder: a thin wisp from the clock, as the steam. Fires give off a thick dark smoke, hot at first, as long as they burn; pierced pipes leak small white puffs of steam out of their hole (the pixels that differ from the whole frame), blown gas tanks from their top. `--puff sx sy` and `--ticks N` (or P on the pointer) to see it.
7. **Liquids.** The green liquids (a list of shapes, the bubbling green puddle included) glow in drifting patches of value noise, light their surroundings with one green light per 1024 x 1024 cell, high over it and as wide as its liquid (soft shadows), which also lowers the ambient light round it (down to 10 %), and steam: puffs computed from the clock and the pool's place each frame, with no state. `--no-liquids` (or V) to compare.

On the GPU (src/platform/gl_lighting.*, OpenGL 3.3 or ES 3.0, a hidden window): the processor captures which item shows at each pixel and gathers lights, occluders and puffs into textures, with an atlas of the sprites' masks and silhouette normals, and for each 32×32 tile of the screen the lights reaching it with, for each, the occluders in between, the halos and the puffs over it (its points bounded item by item); one fragment shader computes geometry, bumps, lights, shadows and smoke, going through its tile's lists only, and the picture is read back. Otherwise on a pool of worker threads, by 16×16 tiles that keep the same lists. Both give the same picture (`--cpu` to compare). `--bench N` gives the time of a frame and of its lighting: on No Remorse map 7's acid lake (`lightview data 7 35206 27078`: 18 lights, 78 puffs of steam, soft shadows), 2.8 ms of lighting at 640×480 and 11 ms at 1920×1080 on an RTX 4080 (8 and 31 ms before the tiles' lists, No Remorse issue #35), 61 and 264 ms on the processor; turning the camera stays on the processor (about 40 ms). It also prints each step (LightingTimes: capture, gather, prepare, the GPU's upload, shaders and read-back, or the processor's shading), as the game's F11 overlay shows them.

`--quality low|medium|high` (the game's LIGHTING QUALITY, `LightingQualityParams`): medium is the lighting above; the GPU builds one program for each (the quality's numbers are constants of the shader, so medium's is the shader as it was). Low finds the shadows in a first pass at half resolution, a texel for each 2×2 block of pixels (in one tile), with the share of each of the tile's first 24 lights it sees on 4 bits and the surface it is on (a box face by its plane, a billboard by its item); the picture's pass then takes, for each light, the bilinear mix of the up to four texels round the pixel on the same surface (any, at an edge), 4 points for soft shadows, smoke at 4 samples and two octaves. High: 24 points, the lamps a source of 12 units (soft shadows that widen with distance), smoke at 16 samples and four octaves, the steam lit at each sample. On the acid lake at 640×480, the shaders take 0.7, 1.8 and 2.7 ms (RTX 4080); medium's picture is the same, pixel for pixel, as before the qualities.

## Findings

- The reconstructed geometry is clean (`--normals`): floors, walls and crates come out as boxes without manual data.
- Dynamic light changes the mood more than the picture: the sprites already have their lighting painted in. It works best dark (`--ambient 0`), with the glowing items as the light sources.
- Turning the camera works far better than expected once every sprite pixel is kept: no holes up to ±25°, and the scene stays coherent at 45°, 90° and even 180°. Thin walls are convincing from behind; thick objects look solid with the mirrored far faces, though their back is a guess.
- Characters turn convincingly with their 8 or 16 directions. They stay flat billboards.
- Holes left: under items whose floor was never drawn (pits), and the edge of the loaded area.

## Next steps, if pursued

- The turned camera on the GPU too (points or quads per sprite pixel with a depth buffer).
- A turned camera in the game: picking, aiming and the combat zone assume the isometric screen and would need a definition for it.

## Useful commands

```sh
lightview data 1                                             # interactive, map 1
lightview data --save private/e2e/saves/garde-mort-debout.sav --ambient 0 --png out.png
lightview data --save private/e2e/saves/tapis-roulants-traverses.sav --orbit 180 0 --png back.png
lightview data 1 --probe 480 260 --png out.png              # what shadows a pixel, light by light
lightview data 7 35206 27078 --bench 20 --png out.png       # time of a frame and of its lighting (acid lake)
lightview data 7 35206 27078 --bench 20 --quality low --png out.png   # the same at low quality
lightview data 1 58000 54000 --ceiling-file plan.json --png out.png   # another map file's ceiling lights
```
