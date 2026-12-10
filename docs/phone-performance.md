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
- **No tables in vertex shaders.** A constant array read at an index that varies is a read from memory per vertex on Mali. The corner of a quad comes from the vertex's number by arithmetic: the chunks' vertex shader went from 9 to 8 cycles on a Mali-G52 and 7 to 6 on a G57. Distant terrain's vertex shaders also find their quad's run in halves; see [distant-terrain.md](distant-terrain.md#measurements).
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

Render distance 3 (little geometry, mostly pixel work; these runs drew more than that: the script set the distance after the world was made at the default distance, and chunks loaded by then stay until the player moves away. It sets it first now.):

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
- **Little kept alive through the texture.** Whatever is worked out before the texture and used after it holds a
  register all through it, and Mali's compilers spill to memory past their limit:
  - the texels-per-pixel derivative is taken at the very start. Taken late, where the light uses it, it made the G57
    spill for every material: 21 cycles a pixel instead of 13;
  - a mix works out the other texture's weight before the texture. Keeping its three inputs instead made grass sides
    spill: 35 cycles instead of 15;
  - the world reflection's march runs last, with what it adds to the light worked out before it.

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
each surface depth (Shaded and Parallax with the physically based light; the last column with world reflections at
Near, the default on phones), connected textures included:

| material | before | Flat | Shaded | Parallax | Parallax, Near reflections |
|---|---|---|---|---|---|
| dirt | 1237 | 1236 | 1785 | 1787 | 2169 |
| grass, top | 1426 | 1448 | 1883 | 1909 | 2297 |
| grass, side | 1424 | 1490 | 2004 | 2008 | 2403 |
| sand | 1229 | 1293 | 1741 | 1742 | 2134 |
| stone | 1450 | 1262 | 1796 | 1810 | 2196 |
| ore | 1240 | 1216 | 1770 | 1765 | 2146 |
| gravel | 1364 | 1311 | 1774 | 1778 | 2173 |
| cobblestone | 1655 | 1421 | 1863 | 1873 | 2258 |
| leaves | 1245 | 1315 | 1737 | 1719 | 2105 |
| bark | 1251 | 1513 | 2010 | 2006 | 2391 |
| planks | 1269 | 1363 | 1785 | 1944 | 2357 |
| bricks | 1153 | 1446 | 1878 | 2033 | 2453 |
| tiles | 1341 | 1299 | 1754 | 1926 | 2344 |
| metal | 1138 | 1227 | 1678 | 1832 | 2245 |
| lamp | 1213 | 1288 | 1726 | 1907 | 2294 |
| water | 1186 | 1281 | 1799 | 1787 | 2173 |
| stone and noise blended | 1976 | 1530 | 2057 | 2076 | 2409 |

Estimated cycles per pixel on Mali, before the remake and after it at Parallax (the default), without and with
world reflections at Near:

| material | G52 before | G52 Parallax | G52 Parallax, Near | G57 before | G57 Parallax | G57 Parallax, Near |
|---|---|---|---|---|---|---|
| dirt | 27.9 | 45.6 | 53.8 | 9.3 | 12.8 | 14.6 |
| grass, top | 31.2 | 46.9 | 55.0 | 10.9 | 12.8 | 14.6 |
| grass, side | 31.1 | 50.1 | 58.2 | 10.9 | 15.0 | 16.0 |
| sand | 27.3 | 43.5 | 51.7 | 9.3 | 11.7 | 13.5 |
| stone | 33.0 | 46.2 | 54.4 | 12.6 | 13.2 | 15.0 |
| ore | 29.0 | 46.5 | 54.7 | 9.6 | 33.0 | 34.0 |
| gravel | 29.7 | 44.1 | 52.2 | 10.9 | 11.9 | 13.8 |
| cobblestone | 37.5 | 46.3 | 54.5 | 17.8 | 12.6 | 14.4 |
| leaves | 27.8 | 43.1 | 51.3 | 9.4 | 12.1 | 13.9 |
| bark | 28.3 | 50.9 | 59.0 | 8.5 | 14.6 | 16.4 |
| planks | 28.6 | 49.2 | 57.3 | 10.5 | 13.1 | 14.9 |
| bricks | 26.0 | 50.6 | 58.6 | 8.4 | 13.4 | 15.2 |
| tiles | 28.4 | 48.5 | 56.5 | 9.0 | 12.5 | 14.3 |
| metal | 26.1 | 48.9 | 56.9 | 8.5 | 12.7 | 14.5 |
| lamp | 27.7 | 49.6 | 57.6 | 9.7 | 13.2 | 15.0 |
| water | 28.2 | 47.0 | 55.2 | 9.4 | 12.8 | 14.6 |
| stone and noise blended | 44.5 | 52.3 | 60.4 | 17.0 | 14.8 | 16.6 |

- **The physically based light costs 430–550 instructions a pixel** on the Adreno (Shaded against Flat), whatever
  the material: 2–5 cycles on the Mali-G57, 15–17 on the Mali-G52.
- **World reflections at Near add 380–420 instructions** (8 cycles on the G52, 2 on the G57). These are counted
  in full, but only smooth materials (water, glass, ice, polished stone, tiles, metal) run the march. Rough ones
  (soil, stone, grass, leaves, wood, brick) only test one branch and skip it.
- **The figures count every branch.** A material's figure includes all its variants and branches, because which
  one a pixel takes is only known at run time: the film and the moving lights count in full though they only run
  where there is a film or a moving light. Bark
  holds five barks and the cut of joined trunks, bricks include roof tiles, and water and sand include their shore.
- **Parallax adds 155–180 instructions** to the five materials that shift (4–5 cycles on the Mali-G52, 1 on the
  G57), and almost nothing to the rest.
- **No register spills on the Mali-G52**, for any material at any depth. Spills on the G57:
  - most materials spill nothing at Shaded or Parallax, and 3 values (reloaded once) with reflections;
  - grass sides spill 5 at Parallax (15 cycles, against 35 before the fix described above);
  - ore spills 7 (33 cycles). Its gem's own index of refraction is what tips it over, so it was kept;
  - these are each material's part compiled alone. A phone runs the whole program, whose spills are below.

### The whole world shader

| | before | Flat | Shaded | Parallax | Parallax, Near reflections |
|---|---|---|---|---|---|
| Adreno 630: instructions | 14,760 | 12,651 | 13,950 | 14,194 | 14,657 |
| Mali-G52: instructions | 9,938 | 8,773 | 10,783 | 10,960 | 11,232 |
| Mali-G52: spills : reloads | 378 : 191 | 44 : 19 | 129 : 139 | 110 : 142 | 110 : 142 |
| Mali-G57: instructions | 11,526 | 10,756 | 13,063 | 13,286 | 13,576 |
| Mali-G57: spills : reloads | 408 : 184 | 87 : 57 | 135 : 176 | 150 : 225 | 150 : 226 |

The program is smaller than before at every depth on the Adreno, and spills far fewer registers on both Malis at
every depth. Its spill counts are for the whole program; a pixel runs only its own material's part (see above).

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

Those runs were before the physically based light. It was measured later on a busier machine, so its frame times
are longer, and only runs taken back to back compare. It made the views 8–21% slower than the textures just before
it (Parallax both times).

World reflections, Parallax, the three settings run back to back. *Over water* looks across a pool walled by bricks,
coloured wool and lamps, with water over most of the screen, which is where reflections cost most:

| | wide | down | along the ground | over water |
|---|---|---|---|---|
| Sky only | 182.4 ms | 81.8 ms | 195.5 ms | 221.0 ms |
| Near (phones) | 175.4 ms | 79.0 ms | 196.5 ms | 246.2 ms |
| Far (computers) | 185.7 ms | 91.1 ms | 202.3 ms | 284.1 ms |

- **Near costs nothing measurable where there is little water or glass**, and 11% where water fills the screen.
- **Far costs 3–11% elsewhere and 29% over water.** Its 64 steps reach further, so it is the default only on
  computers.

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
