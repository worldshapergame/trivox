# Phone performance

## The problem

On a phone the game ran at under 5 fps, and no setting helped.

That points at the one cost that no setting changed: drawing the pixels of the world.

- Every block texture is computed in the fragment shader, for every pixel, every frame. Nothing is stored as an image.
- Render distance changes how many chunks are drawn, not how many pixels there are.
- Lighting runs on worker threads.
- A phone screen of 2400×1080 has 2.6 million pixels, with a GPU much smaller than a PC's behind it.

## How it was measured without a phone

There is no phone or phone GPU on the build machine, so two stand-ins were used.

**1. Phone GPU shader compilers, without the GPU.** Mesa, the open-source Linux graphics stack, has complete shader compilers for Qualcomm Adreno (freedreno) and Arm Mali (Panfrost) GPUs. Its *drm-shim* fakes the GPU device, so the game's OpenGL ES shaders compile exactly as they would for a given GPU, and the compiler reports what it produced:

- **Adreno 630** (Snapdragon 845): instructions, registers, waves.
- **Mali-G52** (Bifrost; Helio G85/G99 class phones), **Mali-G57** and **G610** (Valhall; Dimensity class): instructions, estimated cycles per unit (arithmetic, special functions, texture, load/store), threads and register spills.

Details of the method:

- `TRIVOX_DUMP_SHADERS=dir trivox --gles` writes the full GLSL ES source of every program.
- `tests/shaderstats/` holds the harness (`sc.c`), the script that runs it against a Mesa build (`stats.sh`), and `variants.py`.
- The world shader handles every material in one program. `variants.py` fixes one texture pattern and mixing mode, so the compiler removes the others. Its statistics are then the cost of one pixel of that material.
- These are Mesa's compilers, not the vendors' drivers. The work a shader asks for (multiplies, texture reads, how many copies of a function) is the same for every compiler, but register allocation and scheduling differ.

**2. A software renderer at phone resolution.** `tests/bench/phone.sh` runs a scene at 2400×1080 on the OpenGL ES path with Mesa llvmpipe, at several 3D resolutions.

- When the view is full of blocks it is limited by pixel work, like a phone.
- It runs on the CPU, so the balance of costs is different: integer multiplies are cheap and texture filtering is expensive, the reverse of a phone GPU.
- It checks the resolution scale and catches regressions. The compilers above judge the shader.

## What was wrong

1. **Integer hashing in every texture.** The textures are built from value noise.
   - Each noise sample hashed the 8 corners of its lattice cell.
   - Each hash took 9 32-bit integer multiplies, and a texture takes several samples.
   - Phone GPUs multiply 32-bit integers slowly:
     - Adreno needs 3 instructions per multiply.
     - Mali Valhall runs them on its special-function unit, which limited the old shader for every material on the Mali-G57.
2. **A 78,000-instruction shader.**
   - The texture function was called from five places: texture A, texture B, both for a blend, and the luma mix.
   - GPUs inline every call, so there were five copies of all 32 texture patterns.
   - On Mali the register allocator ran out of registers and spilled values to memory (242 spills on the G57).
3. **`discard` in the solid-block pass.**
   - Solid blocks and cut-out leaves were drawn by the same program, which can discard pixels.
   - A program that can discard turns off the early depth test that lets phone GPUs skip hidden pixels: LRZ on Adreno, Forward Pixel Kill on Mali.
   - So pixels behind other blocks were shaded too.
4. **No way to draw fewer pixels.** The 3D view always used the full screen resolution.
5. **Worker threads on every core.**
   - World generation, meshing and lighting ran on all cores but one, at normal priority.
   - On phones half the cores are small, and every busy core heats the phone, which then slows its GPU as well.

## What changed

- **Noise from a texture.**
  - A 64³ texture of random values (8 bits each, 256 KB) is read with linear filtering at a smoothstep-warped position.
  - One filtered read gives the same smooth value noise as 8 hashes and their blend.
  - The hashes that remain (per-texel speckle) take one multiply per axis plus a finaliser.
- **One texture per pixel.**
  - The texture function is called from one place.
  - Where a soft mix (noise, veins, spots, gradients) blends two textures, each texel shows the pattern of A or B at random, B with probability equal to the blend weight. It is then mixed with the other texture's mean colour by that texture's weight.
  - Every texel therefore has the mean colour of the true blend. Only the fine pattern inside it comes from one texture instead of both. Side by side with the old blend it reads the same.
  - Hard mixes (top cover, checker, stripes…) are unchanged.
  - The luma mix now shows B's pattern in A's colour; before, it was A's pattern darkened by B's. With a plain colour as A (the usual use: red bricks from wool and bricks) the result is the same.
  - An earlier version computed both textures in a loop of one or two rounds. It was just as small, but Mali's compiler spilled even more registers (341 on the G57), so it was dropped.
- **A separate program for solid blocks**, without `discard`. Cut-out blocks (leaves, plants) keep theirs.
- **Fewer vertex outputs.** The face's size, axis and orientation travel as one packed integer: 8 values per vertex instead of 17. Mali writes every vertex output to memory.
- **3D resolution** (Settings > Graphics), with **Auto**, the default. See below.
- **Tile-friendly frames.**
  - Every target is cleared when drawing starts, so nothing is loaded back from memory.
  - When the 3D view is drawn offscreen, its depth buffer is discarded once it is done (`glInvalidateFramebuffer`), so it is never written out.
- **Worker threads on Android:** half the cores, at most 4, at low priority.
- **GPU timing** and a statistics line. See below.

## Results

### Cost of one pixel, by material

Instructions per pixel on the Adreno 630:

| material | before | after |
|---|---|---|
| dirt | 1024 | **588** |
| sand | 1007 | **589** |
| stone | 1580 | **807** |
| cobblestone | 1153 | **990** |
| leaves | 1113 | **616** |
| planks | 953 | **587** |
| water | 1031 | **537** |

Estimated cycles per pixel on Mali. The bottleneck unit sets the time:

| material | Mali-G52 before | Mali-G52 after | Mali-G57 before | Mali-G57 after |
|---|---|---|---|---|
| dirt | 17.3 | **11.5** | 14.0 | **6.2** |
| sand | 16.5 | **11.0** | 14.0 | **6.2** |
| stone | 31.2 | **16.7** | 29.3 | **9.5** |
| cobblestone | 24.0 | **21.1** | 20.8 | **14.6** |
| leaves | 17.6 | **11.6** | 14.2 | **6.3** |
| planks | 18.4 | **12.2** | 16.3 | **7.4** |
| water | 21.1 | **11.8** | 18.8 | **6.3** |

- Before, every material on the G57 was limited by its special-function unit, which does the integer multiplies. After, the arithmetic is more balanced.
- Cobblestone gains least: its pattern draws stones from the nearest of 9 cells, with two hashes each.
- A pixel where two textures blend used to compute both, roughly twice the cost of either. It now costs one, like any other pixel.

### The whole world shader

The game compiles one program for all materials, so its size and register use apply to every pixel:

| | before | after |
|---|---|---|
| Adreno 630: instructions in the program | 78,351 | **11,453** |
| Mali-G52: instructions | 52,752 | **7,389** |
| Mali-G52: register spills : reloads | 35 : 23 | **6 : 16** |
| Mali-G57: instructions | 57,665 | **8,595** |
| Mali-G57: register spills : reloads | 242 : 296 | **26 : 29** |
| solid-block program: can discard pixels | yes | **no** |

- The spill counts cover the whole program. A pixel runs only its own material's part, and each material's part on its own compiles without spills.
- The Mali-G610 gives the same figures as the G57 (both Valhall).

### Software renderer at 2400×1080

`tests/bench/phone.sh` on a 4-core cloud VM with Mesa llvmpipe, OpenGL ES path, the test scene in world seed 42. Each figure is the average frame time over 6 seconds in three views: wide, looking down, and looking along the ground. These are CPU times of a software renderer and say nothing about phone fps.

Render distance 3 (little geometry, mostly pixel work):

| | wide | down | along the ground |
|---|---|---|---|
| before, 100% | 74.7 ms | 70.9 ms | 94.1 ms |
| after, 100% | **72.1 ms** | **68.9 ms** | **89.8 ms** |
| after, 50% | **40.7 ms** | **34.8 ms** | **54.0 ms** |

Render distance 8:

| | wide | down | along the ground |
|---|---|---|---|
| before, 100% | 129.3 ms | 85.5 ms | 162.4 ms |
| after, 100% | 144.9 ms | 82.2 ms | 165.9 ms |
| after, 70% | **107.6 ms** | **62.1 ms** | **125.0 ms** |
| after, 50% | **90.8 ms** | **47.6 ms** | **101.2 ms** |
| after, Auto (settled at 70%) | **116.0 ms** | **64.0 ms** | **120.2 ms** |

- **At full resolution, before and after are about equal here.** That is expected on this renderer:
  - llvmpipe multiplies integers cheaply and filters textures in software, so the shader change that matters on phone GPUs is about neutral on it.
  - At distance 8 much of its frame is vertex and CPU work.
  - Runs vary by about 10%: a second run of the new build at 100% gave 131 / 83 / 154 ms.
- **The 3D resolution:**
  - 50% halves the frame time at distance 3.
  - It cuts 30–45% at distance 8, where pixels are a smaller part of the frame.
- **Auto, with a timer that misreports:**
  - llvmpipe's GPU timer reports a few milliseconds for 130 ms frames at full resolution. It times the commands before the software renderer draws them.
  - Auto found that implausible and set the timer aside.
  - It lowered the scale by trial, kept 70% because frames got faster, and held it for the rest of the run.

## Surface depth

The textures were remade to look real: each one is shaded from its own shadow, base and light tones and has a
height and a slope at every texel (mortar sits back between bricks, cobbles are domed, boards and panels bevelled),
plus a roughness, a metalness and an index of refraction. Settings > Graphics > **Surface depth** sets how much of
that is drawn, and so what it costs:

- **Flat**: no relief and no reflection. The shader leaves out everything that only computes height, slope and optics.
- **Shaded**: physically based light, one shared step in the world shader whatever the material (see Reflection
  below): each texel is lit by its own normal and reflects the sun, moving lights and the sky.
- **Parallax** (the default, on phones too): also shifts the texel along the view by its depth below the face, one
  step of at most 1.5 texels, before the texture is computed. Only textures whose height has an exact cheap shape
  shift: brick bond, tile grid, boards and panels (bricks, tiles, planks, metal, lamps). Noise surfaces would swim, so
  they are only shaded. Nothing shifts past 40 voxels, on distant terrain, on model triangles or on turned bodies.
  Parallax was first left off on phones; measured, it costs them about what Shaded does (below), and the textures
  only look as deep as they are with it, so it is the default everywhere. Shaded and Flat remain for slower phones.

A phone still computes one texture per pixel. Patterns get their height and slope from what they already compute
(their cell, their noise), so the new looks paid for themselves by getting cheaper elsewhere:

- **Value noise in floats.** The noise used by most patterns found its lattice cell with integer division, about a
  hundred instructions on phones. It now works in floats (a seam every 65536 voxels, where the low bits of a texel's
  coordinate wrap).
- **Random values per cell from the noise texture** (`cellRand`) instead of integer hashes, whose multiplies are slow
  on Mali (the noise texture repeats every 64 cells).
- **Stones from 2 × 2 cells, not 3 × 3** (`cells4`): 4 lookups where cobblestone hashed 18 times.
- **Powers of two** for every cell size, so remainders are masks.
- **Merged branches**: rock, stone, speckle, strata, ore and marble share one core; so do bark and growth rings.

### Reflection

At Shaded and Parallax the world shader lights and reflects physically, in one shared step after the texture:

- **The light atlas says what each place sees.** Each light texel's alpha (unused before) holds how much of the sun
  (high four bits) and of the sky (low four) the place sees, from the same shadow and sky rays that baked its light.
  The shader takes the sun's share out of the baked light (sun colour × cosine × visibility, exactly what the bake
  added) and lets it fall again on the texel's own normal; the rest (sky, bounced light, lamps) is turned toward the
  sky by how much of it the texel sees. A flat texel gets exactly the baked light.
- **Highlights only where light is.** The sun's highlight is GGX microfacets with Smith's height-correlated
  visibility and Fresnel's reflectance, widened by the sun's disc, and times the sun the texel gets: in a shadow there
  is none, under stained glass it is tinted. The brightest moving light (a carried torch) gives one too.
- **The sky only where it is in view.** The rest of the reflection is the sky as the sky shader draws it, in the
  direction a rough lobe mostly looks, as far as the texel sees the sky (Lagarde's specular occlusion; nothing below
  the horizon or behind the face), else its surroundings, lit about as the texel is. Karis's fit of the split-sum
  scale and bias gives how much of it comes back, so glancing angles reflect more (water and glass mirror the sky at a
  low angle and let you see in from above). Energy is conserved: what a dielectric reflects does not also scatter
  back in its colour, and a metal's colour is its reflectance and nothing else.
- **Thin films** (an oxide on titanium or bismuth, a coat on iridized glass): the reflection off the film's top and
  off what lies under it interfere, Airy's sum for each polarisation at 650, 532 and 450 nm, each averaged over a
  band of wavelengths so that thick films wash out as real ones do. Only textures with a film run it.
- **The world itself, on smooth surfaces** (Reflections: Near or Far). Water, glass, ice, polished stone, tiles and
  metal follow their reflected ray through the blocks around the camera and show what it meets, as that block is
  lit, or the open sky where it gets out. These are world-space reflections, not screen-space ones: what is behind
  the camera, off screen or hidden behind something else is reflected too. How it is done cheaply:
  - **A copy of the blocks on the GPU** (`WorldGrid`, `src/gfx/worldgrid.h`): 128 × 64 × 128 voxels (4 × 2 × 4
    chunks) around the camera in one RGBA8 3D texture (4 MB). A block's texel holds the light it sends back, its
    measured colour times the light on its faces as the light atlas has it (its sides, and in alpha how much
    brighter its top is), a glowing block its own light; open cells (air, water, glass, plants) are 0. A second
    texture, a byte per 4 × 4 × 4 voxels (16 KB), says where anything is. Chunks are stored wrapped, so moving on
    writes only the chunks that come into the box, a few a frame (128 KB each); a chunk is written again when its
    blocks change, and once a second at most while its light refines.
  - **A short march** (`traceWorld` in `src/gfx/shaders.cpp`): a voxel a step, and four at once across empty
    4 × 4 × 4 cells, so a ray crosses open air quickly; 24 steps at Near (phones), 64 at Far (computers). One fetch
    of the small texture a step, a second only where something is. A ray that runs out of steps keeps the average
    reflection; one that leaves the box going up sees the sky.
  - **Only where it shows.** A texel traces only when its material is smooth enough for a reflection to show
    (roughness below 0.5, blending to the average between 0.25 and 0.5), the reflection faces the viewer and it is
    not distant terrain. Brick, soil, grass, leaves and wood never pay for it beyond one branch. The ray leaves by a
    quarter of the texel's own tilt: texels are facets of a surface smooth on the whole (waves, polish), so a
    reflection wavers with the waves instead of scattering into noise.
- **What it does not do**: lamps baked into the light atlas give light but no highlight (the atlas keeps no
  direction for them); reflected blocks show their average colour as lit, not their texture; what lies beyond the
  copy (about 60 blocks across, 30 up and down) is not reflected: there the sky or the light around stands in.

What it costs is in the tables below (Shaded and Parallax include it). The film and the moving lights count in full
though they only run where there is a film or a moving light.

### Connected textures

Blocks of the same kind side by side look like one thing: log ends in a square (2 × 2 up to 8 × 8) are the cut of one
thick trunk, glass is one window and lamps one panel framed around the outside, water foams at the shore, sand is
wet along it, lava has a cooled rim, and a grass or snow cover runs down the steps of a slope. A pixel cannot look at
its neighbours (each lookup would be another texture fetch), so the mesher works it out once per face and the face
carries it:

- **No new vertex outputs.** Phone GPUs, Mali above all, write every vertex's outputs to memory. The 12 bits ride in
  the spare top bits of the quad's light index (a chunk has fewer than 2^20 block faces), and the vertex shader passes
  them on in the material id's spare top byte and four spare bits of the packed face word.
- **Greedy faces still merge**, only with faces that join alike. A trunk's quads carry their place in the square, so
  a whole square's top stays one quad.
- **Only where it shows.** A pattern reads the bits in a branch of its own; the rest of the world pays a few
  instructions to unpack them. A square of logs across a chunk's edge is read from the world past the mesher's
  one-cell border, which only happens at such squares.

What it costs, against the same textures without it (Adreno 630 instructions, Shaded): water +161, bark and sand
+83, lamps +38, grass +15 to +19 (the slope cover), every other material nothing; the whole program +507. On the
benchmark below it is within the run-to-run variation.

### Cost of one pixel, by material

Instructions per pixel on the Adreno 630 (Mesa's compiler, counted with nops), before the remake and after it at
each surface depth, connected textures included:

| material | before | Flat | Shaded | Parallax |
|---|---|---|---|---|
| dirt | 1237 | **1220** | 1391 | 1397 |
| grass, top | 1426 | **1423** | 1496 | 1490 |
| grass, side | 1424 | 1462 | 1606 | 1608 |
| sand | 1229 | 1278 | 1358 | 1367 |
| stone | 1450 | **1246** | **1424** | **1415** |
| ore | 1240 | **1200** | 1373 | 1380 |
| gravel | 1364 | **1295** | 1399 | 1391 |
| cobblestone | 1655 | **1405** | **1535** | **1512** |
| leaves | 1245 | 1299 | 1370 | 1374 |
| bark | 1251 | 1497 | 1610 | 1611 |
| planks | 1269 | 1347 | 1418 | 1579 |
| bricks | 1153 | 1383 | 1472 | 1634 |
| tiles | 1341 | **1283** | 1390 | 1537 |
| metal | 1138 | 1229 | 1303 | 1463 |
| lamp | 1213 | **1212** | 1299 | 1468 |
| water | 1186 | 1259 | 1425 | 1411 |
| stone and noise blended | 1976 | **1524** | **1627** | **1618** |

Estimated cycles per pixel on Mali, before and after:

| material | G52 before | G52 Shaded | G52 Parallax | G57 before | G57 Shaded | G57 Parallax |
|---|---|---|---|---|---|---|
| dirt | 27.9 | 32.5 | 32.5 | 9.3 | 9.9 | 9.9 |
| grass, side | 31.1 | 36.8 | 36.8 | 10.9 | 11.7 | 11.7 |
| sand | 27.3 | 30.6 | 30.5 | 9.3 | 9.6 | 9.6 |
| stone | 33.0 | 33.4 | 33.5 | 12.6 | **9.6** | **9.6** |
| ore | 29.0 | 33.4 | 33.4 | 9.6 | 9.6 | 16.0 |
| cobblestone | 37.5 | **33.6** | **33.7** | 17.8 | **10.6** | **10.6** |
| leaves | 27.8 | 30.5 | 30.4 | 9.4 | 10.2 | 10.2 |
| bark | 28.3 | 38.0 | 37.9 | 8.5 | 12.6 | 12.6 |
| planks | 28.6 | 32.5 | 36.2 | 10.5 | **10.4** | 11.1 |
| bricks | 26.0 | 32.1 | 36.0 | 8.4 | 10.1 | 10.9 |
| metal | 26.1 | 30.6 | 35.0 | 8.5 | 9.2 | 10.8 |
| lamp | 27.7 | 30.2 | 34.5 | 9.7 | 10.0 | 10.9 |
| water | 28.2 | 34.7 | 34.5 | 9.4 | 10.9 | 10.9 |
| stone and noise blended | 44.5 | **39.2** | **39.3** | 17.0 | **11.2** | **11.2** |

- **Shaded costs most materials 2–15% more** than the old textures did. Stone, cobblestone and blended pixels cost
  less than before.
- **Bark, bricks and water count more than they run.** A pattern's figure covers all its variants and branches, since
  which one a pixel takes is only known at run time. Bark holds five barks (furrowed, birch, palm, cactus and cut
  ends) and the cut of joined trunks; bricks include roof tiles; water and sand include their shore, which only
  faces at a shore run.
- **Parallax adds 147–169 instructions** to the five materials that shift (on the Mali-G52, about 4 cycles), and almost
  nothing to the rest.
- Each material's part compiles without spilling registers, except on the G57 grass sides (3 spills at Shaded, 4 at
  Parallax) and, at Parallax, ore (2; its 16 cycles above) and blended pixels (1). These are the parts compiled
  alone; a phone runs the whole program, whose spills are below.

### The whole world shader

| | before | Flat | Shaded | Parallax |
|---|---|---|---|---|
| Adreno 630: instructions | 14,760 | **12,352** | **13,235** | **13,390** |
| Mali-G52: instructions | 9,938 | **8,561** | **9,805** | 9,999 |
| Mali-G52: spills : reloads | 378 : 191 | **116 : 78** | **221 : 91** | **209 : 111** |
| Mali-G57: instructions | 11,526 | **10,474** | 11,936 | 12,214 |
| Mali-G57: spills : reloads | 408 : 184 | **152 : 100** | **227 : 155** | **240 : 163** |

The program is smaller than before at every depth on the Adreno, and spills fewer registers on both Malis at every
depth. Its
spill counts are for the whole program; a pixel runs only its own material's part (see above).

### On the software renderer

`tests/bench/phone.sh` as above (render distance 3, full resolution), the build from before the remake and this one
run one after the other with nothing else running, average frame time over 6 seconds:

| | wide | down | along the ground |
|---|---|---|---|
| before the remake | 101.8 ms | 40.2 ms | 137.4 ms |
| Flat | 106.6 ms | 44.3 ms | 135.0 ms |
| Shaded | 118.6 ms | 47.4 ms | 141.4 ms |
| Parallax | 117.1 ms | 49.1 ms | 143.3 ms |

- **Parallax costs what Shaded does**, within the few percent runs vary by. That, and that the textures only look as
  deep as they are with it, is why it is the default on phones too.
- **Shaded and Parallax are about 15% slower than the old textures in the wide view**, 3–4% along the ground.
  llvmpipe runs every instruction on the CPU, so it shows the added arithmetic in full; on a phone's GPU the counts
  above are the better guide. Flat costs about what the old textures did, and a lower 3D resolution (or Auto, below)
  takes back far more than any of this.

## 3D resolution and Auto

Settings > Graphics > **3D resolution** draws the world at 40–100% of the screen resolution (per side) into an offscreen image and stretches it over the screen. The interface is drawn afterwards at full resolution, so text stays sharp. At 50% the world has a quarter of the pixels.

**Auto**, the default, picks the sharpest resolution that keeps 60 fps.

- **With GPU timing** (`GL_EXT_disjoint_timer_query`; many phone drivers have it, not all):
  - It measures how long the GPU spends on the 3D view.
  - That time grows with the number of pixels, so it computes the scale that fits 80% of a 60 fps frame.
  - It lowers the scale quickly and raises it in small steps.
  - The rest of the frame is left for the interface.
- **Without it, or when the timer is not believable**:
  - Frames slower than 60 fps for half a second, while the game's own CPU work takes well under the frame time, suggest the GPU is the limit, so the scale is lowered as a trial.
  - If frames are not at least 10% faster a second later, something else was the limit (a display held at 30 Hz, for example). The trial is undone and not repeated for a minute, then for longer each time.
  - The scale is raised in steps after a few seconds at 60 fps.
  - A scale that just failed is not retried for 30 seconds.
- **Not believable** means one of two things:
  - The timer reports more GPU time than the frames take.
  - Or it reports a small part of slow frames that the CPU does not explain. A tile-based GPU can be timed before it draws: the frame is drawn when it is shown.
  - After the second kind, the timer is not used again in that session.
- **Measured, not assumed**:
  - Auto measures the real time between frames.
  - A single long stall (loading, the app returning from the background) counts as at most three times the average frame.

`tests/tests.cpp` (testResolutionAuto) checks Auto against simulated devices:

- a phone at 60 ms per frame
- a fast PC
- a device limited by its CPU, where lowering the resolution would not help, so Auto does not
- a device without timing behind vsync
- the lower limit
- a timer that reports a tiny GPU time while frames are slow
- a display held at 30 fps, where a lower resolution cannot help (the view stays sharp)
- a single long stall

## Checking on a phone

Settings > Graphics > **Show statistics** adds a line like:

```
3D 1680x756 (70% auto)  frame 16.7 ms  CPU 6.2 ms  GPU 11.8 ms
```

- **3D**: the size of the 3D view and its scale.
- **frame**: time between frames (16.7 ms is 60 fps, 33.3 ms is 30 fps).
- **CPU**: the game's own work in a frame.
- **GPU**: the GPU time for the 3D view. It shows `n/a` when the driver cannot measure it.

How to read it:

- **GPU close to frame**: the phone is limited by pixels. A lower 3D resolution helps, and Auto does that by itself.
- **CPU close to frame**: the game's work is the limit. Render distance and lighting settings matter there.

## Limits

- **No real phone was measured.** The compiler figures come from Mesa's Adreno and Mali compilers; the vendors' drivers compile differently in detail.
- **The software-renderer frame times are for a desktop CPU,** not a phone. They show relative changes, not phone fps.
- **Light atlas uploads.**
  - Lighting updates rewrite parts of a 16 MB texture that the GPU may still be drawing with.
  - Some drivers then copy the texture or wait for the GPU.
  - Uploads are capped per frame and stop once the light has settled, but while light is being worked out they may cost time on some phones.
- **Auto aims at 60 fps,** also on 90 and 120 Hz screens.
