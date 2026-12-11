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
- **Light that stops when it is in.** Until December 2026, a block resting as a body (a fallen lamp, stone or sand)
  kept the light's workers busy for good wherever the sun stood still (at night, or with the day cycle off). Its face
  on the ground has nothing to sample. Old light kept there from before it landed was never taken out, so its chunk
  was swept again and again: 20 million texel evaluations in 30 seconds on the build machine, for nothing. A texel
  that nothing reaches now lets old light go at once (`runSlice` in `src/light/lighting.cpp`, and the GPU tracer's
  results). A stone or lamp dropped at night is settled in under a second, and the smoke test checks it
  (`waitlit 90 bodies`).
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
- **Parallax** (the default, on phones too): the surface stands out for real. Bricks, tiles, boards and panels are
  boxes standing out of joints a texel wide, as deep as the texture says (bricks 2.5 texels, the rest 1.5). Before the
  texture is computed, the view's ray is followed into the face texel by texel (`parMarch` in `src/gfx/shaders.cpp`),
  over the joints it crosses, until it meets a box's side or a joint's floor, and that texel is drawn: a box's top, a
  box's side or the floor of a joint. Seen at a slant, boxes hide the joints behind them and show their sides, which
  are lit as sides (bright toward the light, dark away from it). Down in a joint, the box beside it keeps the light
  off, exactly where the light's ray has not yet risen out of the joint (`parShade`): the sun's, or the lamps' where
  they light the face more. Until December 2026 the texel was only shifted along the view, in one step of at most 1.5
  texels, which looked like layers sliding over each other.
  - A ray takes at most 6 texel steps on phones and 10 on computers. Where it would need more (a deep joint seen very
    flat), the relief there is made shallower, not cut off.
  - Only textures whose height has an exact cheap shape stand out: brick bond, tile grid, boards and panels (bricks,
    tiles, planks, metal, lamps). Noise surfaces would swim, so they are only shaded.
  - Nothing stands out past 40 voxels (the depth fades out from 26), on distant terrain, on model triangles, on
    cut-out or see-through faces (no texture with a height shape is one) or on turned bodies.
  - **Only chunks that need it pay for it.** The march makes the whole program larger, and a phone's compiler then
    keeps more values in memory for every pixel it draws, even where nothing stands out. So at Parallax the opaque
    faces are drawn by two programs (`opaqueShadedProg_` in `src/gfx/renderer.h`): chunks with a face whose texture
    stands out, nearer than 41 voxels, by the one with the march; all other chunks by Shaded's, which draws them
    exactly alike. Grass, soil, stone, sand, leaves and water cost at Parallax what they cost at Shaded.
  - Parallax was first left off on phones; measured, it costs them little more than Shaded does (below), and the
    textures only look as deep as they are with it, so it is the default everywhere. Shaded and Flat remain for slower
    phones.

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
  - the relief's march keeps one value through the texture and the light: what the ray stopped on, where, how deep,
    and the face's axes, packed in one integer (`pk`). The face's axes as worked out before the march, kept through it
    instead, made the lamp's texture spill about 30 values;
  - the light finds where the pixel is from the view's direction and its distance (kept anyway for the fog), not from
    the position the vertex shader passed: kept until the lamps' light needs it, that position made even dirt spill;
  - the world reflection's march runs last, with what it adds to the light worked out before it; with reflections on,
    the sky's part of the reflection is worked out after the other lights, just before the march.

### Reflection

At Shaded and Parallax the world shader lights and reflects physically, in one shared step after the texture:

- **The light atlas says what each place sees.** Each light texel's alpha (unused before) holds how much of the sun
  (high four bits) and of the sky (low four) the place sees, from the same shadow and sky rays that baked its light.
  The shader takes the sun's share out of the baked light (sun colour × cosine × visibility, exactly what the bake
  added) and lets it fall again on the texel's own normal; the rest (sky, bounced light, lamps) is turned toward the
  sky by how much of it the texel sees. A flat texel gets exactly the baked light.
- **Lamps by day are not cut off.** A light texel holds up to 64 a channel: the fourth root of the light over 64, a
  byte a channel (`encodeLight` in `src/light/lighting.cpp`; the world shader squares it twice and scales the four
  blended corners once). Until December 2026 it held 4, the square root of the light over 4, and the sun alone lights
  a floor to about 3. So by day a placed lamp's light beside it was cut off. A lamp placed by hand lit the floor
  around it less than the same lamp dropped there (one that falls stays a body at rest, a moving light that the shader
  works out per pixel with no limit), and its light lost its colour toward white. In the dark the steps are as fine
  as before (about 15% at 0.01, 9% at the night sky's 0.06); in daylight about 3%, under the path tracer's noise.
  - Measured with the same lamp placed and dropped beside it, at noon, the mean pixel value (0–255) of the floor
    around each (placed / dropped): oak planks 147 / 160 before, 159 / 158 after; polished stone 180 / 194 before, 194 / 193 after; iron
    152 / 158 before, 163 / 158 after. At night nothing changed (placed lamps light a little more than dropped ones
    there, by their bounced light).
  - Cost: 0.3 to 0.5 cycles a pixel more on the Mali-G52 at Shaded and Parallax (under 1%), up to 0.2 on the G57,
    and 6 to 63 fewer instructions on the Adreno 630; no new register spills.
- **Highlights only where light is.** The sun's highlight is GGX microfacets with Smith's height-correlated
  visibility and Fresnel's reflectance, widened by the sun's disc, and times the sun the texel gets: in a shadow there
  is none, under stained glass it is tinted. Placed lamps give their own beside it, by day as at night (next point),
  and so does the brightest moving light (a carried torch, a falling lamp) where it lights a texel more than they do.
- **Lamps and bounced light from where they are.** The light atlas holds how much light reaches each place, not
  where it comes from. The light's own rays now also say that, per face, from the same samples (path traced or, at
  the Shadows setting, from the shadow rays): the middle of the lamps the samples saw, weighted by their light, and
  their share of the light other than the sun's; or, where no lamp lights the face, the mean direction of the sky's
  and bounced light. One texel a face holds it (`dirTexel` in `src/light/lighting.cpp`), after the face's light
  corners.
  - The world shader lets the lamps' share fall again on the texel's own normal, from their middle, as it does the
    sun's: bumps, bevels and the sides of the relief's boxes turn toward a lamp or away from it.
  - A lamp placed by hand gives a highlight as soon as its light is in, in daylight too: beside the sun's, as a
    falling lamp's is (a lamp falling as sand does is a moving light while it falls).
  - The sky's and bounced light is turned by its mean direction: a texel tilted toward where most of it comes from
    gets more (on a floor lit through a doorway, bumps are lit on their side toward the door).
  - The sun and the lamps each give a highlight; the brighter of them, as they light the face, is the one the
    relief's boxes shade. The lamps' highlight has the colour of the light other than the sun's where they give most
    of it; where they give less, that light is mostly the sky's (blue by day), so theirs is white there.
  - A lamp taken away takes its highlight with it: a change near a face starts its means over.
  - Distant terrain and turned bodies keep no direction: their light other than the sun's comes from above.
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
- **What it does not do**: a face keeps one direction for its lamps, their middle, so two lamps on either side of a
  face give one highlight, from between them; nor their colour apart from the rest of the light (see above);
  reflected blocks show their average colour as lit, not their texture;
  what lies beyond the copy (about 60 blocks across, 30 up and down) is not reflected: there the sky or the light
  around stands in.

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
Near, the default on phones until 11 December 2026), connected textures included. At Parallax, materials that do not stand out are drawn by
Shaded's program (see Parallax above), so their figures there are Shaded's:

| material | before | Flat | Shaded | Parallax | Parallax, Near reflections |
|---|---|---|---|---|---|
| dirt | 1237 | 1240 | 1875 | 1875 | 2307 |
| grass, top | 1426 | 1449 | 1985 | 1985 | 2412 |
| grass, side | 1424 | 1494 | 2122 | 2122 | 2546 |
| sand | 1229 | 1297 | 1849 | 1849 | 2272 |
| stone | 1450 | 1266 | 1902 | 1902 | 2336 |
| ore | 1240 | 1220 | 1879 | 1879 | 2280 |
| gravel | 1364 | 1315 | 1868 | 1868 | 2286 |
| cobblestone | 1655 | 1425 | 1955 | 1955 | 2395 |
| leaves | 1245 | 1319 | 1848 | 1848 | 2257 |
| bark | 1251 | 1517 | 2109 | 2109 | 2511 |
| planks | 1269 | 1367 | 1903 | 2469 | 2879 |
| bricks | 1153 | 1450 | 1997 | 2558 | 2990 |
| tiles | 1341 | 1303 | 1885 | 2430 | 2846 |
| metal | 1138 | 1231 | 1802 | 2481 | 2910 |
| lamp | 1213 | 1292 | 1872 | 2551 | 2987 |
| water | 1186 | 1279 | 1872 | 1872 | 2293 |
| stone and noise blended | 1976 | 1534 | 2151 | 2151 | 2561 |

Estimated cycles per pixel on Mali, before the remake and after it at Parallax (the default), without and with
world reflections at Near:

| material | G52 before | G52 Parallax | G52 Parallax, Near | G57 before | G57 Parallax | G57 Parallax, Near |
|---|---|---|---|---|---|---|
| dirt | 27.9 | 48.8 | 57.2 | 9.3 | 13.6 | 15.5 |
| grass, top | 31.2 | 49.7 | 58.1 | 10.9 | 13.7 | 15.5 |
| grass, side | 31.1 | 52.8 | 61.3 | 10.9 | 14.5 | 16.4 |
| sand | 27.3 | 46.5 | 54.9 | 9.3 | 12.6 | 14.4 |
| stone | 33.0 | 49.3 | 57.7 | 12.6 | 14.1 | 15.9 |
| ore | 29.0 | 49.8 | 58.2 | 9.6 | 31.0 | 31.0 |
| gravel | 29.7 | 47.1 | 55.5 | 10.9 | 12.5 | 14.3 |
| cobblestone | 37.5 | 49.3 | 57.8 | 17.8 | 13.1 | 14.9 |
| leaves | 27.8 | 46.1 | 54.7 | 9.4 | 12.4 | 14.3 |
| bark | 28.3 | 53.8 | 62.2 | 8.5 | 14.9 | 16.8 |
| planks | 28.6 | 62.0 | 70.5 | 10.5 | 19.0 | 20.9 |
| bricks | 26.0 | 63.7 | 72.1 | 8.4 | 18.9 | 20.8 |
| tiles | 28.4 | 61.5 | 69.8 | 9.0 | 17.7 | 19.6 |
| metal | 26.1 | 64.0 | 72.4 | 8.5 | 18.9 | 20.8 |
| lamp | 27.7 | 64.8 | 73.2 | 9.7 | 19.8 | 21.6 |
| water | 28.2 | 50.2 | 58.8 | 9.4 | 13.5 | 15.3 |
| stone and noise blended | 44.5 | 55.4 | 63.8 | 17.0 | 15.6 | 17.5 |

- **The physically based light costs 530–660 instructions a pixel** on the Adreno (Shaded against Flat), whatever
  the material: 3–6 cycles on the Mali-G57, 17–21 on the Mali-G52. About 150 of them (4 cycles on the G52, 1 on the
  G57) are where the lamps' and the bounced light come from (December 2026); the lamps' part, about 90, runs only
  on faces that lamps light.
- **World reflections at Near add 375–440 instructions** (8 cycles on the G52, up to 2 on the G57). These are counted
  in full, but only smooth materials (water, glass, ice, polished stone, tiles, metal) run the march. Rough ones
  (soil, stone, grass, leaves, wood, brick) only test one branch and skip it.
- **The figures count every branch.** A material's figure includes all its variants and branches, because which
  one a pixel takes is only known at run time: the film, the moving lights and the lamps' direction count in full
  though they only run where there is a film, a moving light or a lamp. Bark holds five barks and the cut of joined
  trunks, bricks include roof tiles, and water and sand include their shore.
- **Parallax adds 545–680 instructions** to the five materials that stand out (14–17 cycles on the Mali-G52, 4–7 on
  the G57): the march that follows the view's ray into the face, and the boxes' shade on the light. The old one step
  along the view added 155–180. A pixel nearer than 26 voxels pays it in full; from 40 voxels on, the march is
  skipped. It adds nothing to the other materials.
- **Register spills**, each material's part compiled alone:
  - on the Mali-G52, none for any material at Flat or Shaded; the five that stand out spill 1–2 values at Parallax,
    with reflections as without (reloaded 3–11 times: the march's state);
  - on the G57, most materials spill nothing at any depth, reflections included (3 values before). Water, blended
    stone, and tiles at Shaded spill 1; grass sides 4 (14 cycles, against 35 before the fix described above); the
    five that stand out 1 at Parallax and 3 with reflections;
  - ore spills 6 on the G57 (31 cycles). Its gem's own index of refraction is what tips it over, so it was kept;
  - a phone runs the whole program, whose spills are below.

### The whole world shader

| | before | Flat | Shaded | Shaded, Near reflections | Parallax | Parallax, Near reflections |
|---|---|---|---|---|---|---|
| Adreno 630: instructions | 14,760 | 12,655 | 14,106 | 14,557 | 15,014 | 15,663 |
| Mali-G52: instructions | 9,938 | 8,776 | 10,880 | 11,152 | 11,554 | 11,824 |
| Mali-G52: spills : reloads | 378 : 191 | 44 : 19 | 129 : 139 | 129 : 139 | 117 : 209 | 117 : 209 |
| Mali-G57: instructions | 11,526 | 10,760 | 13,166 | 13,451 | 13,962 | 14,245 |
| Mali-G57: spills : reloads | 408 : 184 | 87 : 57 | 135 : 176 | 135 : 176 | 210 : 257 | 210 : 257 |

At Parallax two programs draw the opaque faces: Parallax's for chunks with a face that stands out within 41 voxels
of the camera, Shaded's for every other chunk (with Near reflections, the phone default: the "Shaded, Near
reflections" column).

- **Shaded's program** grew by 156 instructions on the Adreno for the lamps' and the bounced light's direction and
  the lamps' own highlight (the light's wider range, above, took 30 off), and spills as before. With Near reflections it spills fewer registers on the G57 than
  the one program Parallax had before December 2026 (135 values against 150; on the G52 129 against 110, reloaded
  139 times against 142).
- **Parallax's program** is about 1,000 instructions larger than before, for the march, and spills more on the G57
  (210 values against 150). Only chunks with bricks, tiles, boards or panels near the camera run it.
- **Cut-out and see-through faces** (leaves, glass, water) had the parallax code before without using it. Their
  program now has none: on the G57 it spills 234 values with Near reflections, where it spilled 280.
- The program is smaller than before the remake on the Adreno at every depth but Parallax. Spill counts are for the
  whole program; a pixel runs only its own material's part (see above).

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
- **Far costs 3–11% elsewhere and 29% over water.** Its 64 steps reach further, so until 11 December 2026 it was
  the default only on computers. Since then it is everyone's (see [The defaults](#the-defaults-since-11-december-2026)).

Standing out for real and the lamps' direction (December 2026), against the build just before them, run old, new,
new, old (each the mean of its two runs), Parallax with Near reflections, 2400 × 1080. The first four views are in a
room walled with bricks, stone bricks, planks and cobblestone and floored with polished stone, tiles, iron and gold,
lit by three lamps; the last looks down on open grass:

| | room | grazing | planks | floor | grass |
|---|---|---|---|---|---|
| before | 84.9 ms | 62.2 ms | 54.7 ms | 90.4 ms | 55.8 ms |
| now | 89.6 ms | 67.0 ms | 59.4 ms | 96.9 ms | 57.5 ms |
| now at Shaded | 81.3 ms | 58.0 ms | 50.6 ms | 92.5 ms | 58.2 ms |

- **Where bricks, tiles, boards and panels fill the view, standing out costs 6–10%** more than the one step along
  the view did.
- **Over open grass the lamps' and the bounced light's direction costs about 2.5%** (1.5 ms; a second set of runs:
  56.5 ms before, 57.9 now, 55.9 without the direction, 56.9 without the lamps' part). Half of it is reading the
  face's direction and turning the bounced light; the other half is the lamps' part, which runs only where lamps light
  a face but makes the code after it longer. On the phone compilers a texel no lamp lights costs about one cycle more
  on the Mali-G52 than before (2%), and nothing measurable on the G57.
- **The choice of program per chunk is worth 1 ms over grass** (58.4 ms with Parallax's program everywhere), and
  in the room views nothing, since every chunk there has bricks or tiles near. Over grass Shaded and Parallax now
  draw with the same program: the 0.7 ms between them is the runs' noise.

The lamps' own highlight beside the sun's (later in December 2026): the same five views, the build from before the
December work, the one before this change and this one, run in turn three times each (each figure the mean of its
three runs). The machine was busier than for the table above, so only this table's rows compare with each other:

| | room | grazing | planks | floor | grass |
|---|---|---|---|---|---|
| before the December work | 88.3 ms | 63.9 ms | 58.5 ms | 92.8 ms | 58.2 ms |
| before the lamps' own highlight | 97.0 ms | 69.6 ms | 61.9 ms | 104.9 ms | 61.8 ms |
| now | 100.1 ms | 71.2 ms | 63.0 ms | 103.7 ms | 63.7 ms |

- **On the software renderer it costs 2–3%** (on the floor one run of the build before took 113 ms, its others 98
  and 103). That renderer shows added arithmetic in full (see above), and works out a power, such as the late
  roughness that frees the registers below, in many instructions where a GPU takes two or three.
- **On the phone compilers it costs nothing on Mali**: every material's cycles and spills, at every setting, are
  the same as before it or lower (bricks at Parallax with Near reflections: 20.8 cycles on the G57 either way, 71.8
  on the G52 against 72.2), and Parallax's whole program spills one value less on the G57. Holding the lamps'
  highlight through the sun's had first made the G57 spill more (bricks 28 cycles); the opaque pass now leaves out
  what only see-through faces need, which frees the registers it takes. The Adreno counts up to 3% more
  instructions (the lamp block at Parallax with Near reflections: 3,005 against 2,908).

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

## The defaults since 11 December 2026

Every graphics setting now starts at its best looking value, on phones as on computers: the render distance (6
chunks on phones, 24 on computers), path traced light at Unlimited quality, Parallax, Far reflections, a view
distance of 256 km at Ultra distant detail, and distant trees as cards. Until then phones started at 4 chunks, High
light quality, Near reflections, 4 km at Medium detail and trees as blocks; computers at 5 chunks, High light
quality and 4 km at High detail. Auto lowers the 3D resolution and the light detail by itself until frames fit.
Nothing lowers the rest: that is for each player to do, if their phone needs it.

`tests/bench/phone.sh` with the old phone defaults and the new ones, 2400 × 1080 on the software renderer (as in
[Software renderer at 2400×1080](#software-renderer-at-24001080)), one run each, one after the other on the same
4-core machine. The benchmark keeps distant terrain to a computer's memory limits unless told otherwise, so the last
two rows are the new defaults again with a phone's (`TRIVOX_LOD_BUDGET_MB=64,48 TRIVOX_LOD_EXACT=1
TRIVOX_LOD_EXACT_SHARE=0.5`, as an Android build has them). Average frame time in each view:

| | wide | down | along the ground | over water |
|---|---|---|---|---|
| old defaults, 100% | 270 ms | 119 ms | 340 ms | 388 ms |
| new defaults, 100% | 366 ms | 107 ms | 433 ms | 529 ms |
| old defaults, Auto | 108 ms | 48 ms | 124 ms | 130 ms |
| new defaults, Auto | 254 ms | 42 ms | 323 ms | 325 ms |
| new defaults, a phone's limits, 100% | 248 ms | 110 ms | 264 ms | 335 ms |
| new defaults, a phone's limits, Auto | 151 ms | 45 ms | 187 ms | 178 ms |

Auto stayed at its lowest, 40%, in every run: the software renderer cannot reach 60 fps at any resolution.

- **On a phone, at Auto, the new defaults take 37–50% longer where the horizon is in view**, and no longer looking
  down. That compares the last row with the old defaults at Auto: their distant terrain took 17 MB there, well under
  a phone's 64 MB, so a phone draws it as the benchmark did. At full resolution it took 71 MB, which a phone would
  have drawn coarser, so the full-resolution rows compare only with each other.
- **A phone cannot hold Ultra to 256 km in its 64 MB.** To fit, its distant terrain draws the trees without their
  crossed cards, the far ground in whole steps, and every distant voxel coarser: up to 6 pixels at Auto and 14 at
  full resolution, where Ultra asks for 4 (see the memory budget in [distant-terrain.md](distant-terrain.md)). That
  is 214,000–263,000 quads, against 80,000–105,000 with the old defaults. With a computer's limits it draws
  470,000–590,000 at 40%: that, and 1.8–2.3 times as many chunks in view (50–78 against 28–43), is why those rows
  are 2.4–2.6 times the old ones. With fewer pixels the geometry is most of the work.
- **The light keeps working.** At Unlimited quality, when nothing else needs light, the nearest chunks in view
  double their samples, up to about 4,000 a texel. After 400 seconds 17–25 chunks in view were still being refined,
  and up to 68 while the views were timed at 40%; with High, the light had settled before the views were timed, and
  at most 15 were being lit while they were. On this machine the light's work shares the four cores with the software
  renderer.
- **With a computer's limits the distant terrain to 256 km was still being made** while the first views were timed
  (472 columns waiting at the first, at full resolution), on the same cores too. With a phone's it was done by then.

On a computer (the same machine, desktop OpenGL, seed 42, the light traced on the CPU since llvmpipe has no GPU
tracing), 24 chunks are 3,334 chunks with faces around the start. Every one got its light: 34.4 million texels in 3
pages, 144 MB of GPU memory. The distant terrain to 256 km took 105 MB of GPU memory, and the game 2.6 GB at its
peak. 600 chunks came in during the first minute and 2,000 in five; the last few hundred were still coming at 39
minutes, while the distant terrain was made at the same time. With the old computer defaults (5 chunks, 4 km): 310
chunks in 65 seconds, 16 MB of light, 782 MB in all.

## Colours on blocks

Any texture can have any colour (December 2026), and the world shader does no colour work for it. A coloured texture
is drawn as a copy of its row of the texture table: the CPU colours the row's four colours (for a mod image, each of
its pixels) with the mode as an image editor works it, and the copy gets an id after the textures' (and a layer
after the images'). Every texel a pattern draws comes from those four colours, so the copy is the texture in its
colour. Two bytes of the row that the shader reads anyway and did not use say how far the copy's id is from its
texture's, so the pattern keeps its seed: the same bricks and veins, in the colour.

- **Exact for most modes.** The modes that act on each texel by itself (Hue, Saturation, Colour, Luminosity, Overlay
  and the like) are exact at the four colours and blended between them, which is close because a pattern's texels
  are blends of them. A few details are a fixed colour and keep it: glass's haze, ice's bubbles, a few small
  highlights.
- **As many copies as the GPU's textures are tall**, less the 155 textures: one per texture and colour that a block
  in the world uses, kept for the session. That is 1,893 copies where textures can only be 2,048 tall, the least
  OpenGL ES 3 allows, 8,037 where they can be 8,192 tall and 16,229 where 16,384. Past that, more are drawn without
  their colour, and the log says so once.
- **Lit as it looks.** For the light, reflections and distant terrain, the CPU works each mode into one form per
  texture (`m * t + a + l * luma(t)`, or one of four operations per channel) and colours each texture's average
  colours with it.

A first version coloured each pixel in the world shader: one more texel fetch and about ten instructions, only for
coloured materials. It cost every material, coloured or not, 4–18% more instructions on the Adreno and up to twice
the cycles on the G57 (registers spilled where none did), because the compilers kept its values through the pattern
code. So it went.

What the copies cost a pixel, against the same build without colours (`tests/shaderstats`; per material, the range
over all 17):

| | Adreno 630 instructions | Mali-G52 cycles | Mali-G57 cycles |
|---|---|---|---|
| Flat | −1.7% to +4.6% | +0.3% to +1.4% | +0.9% to +2.2% |
| Shaded | −1.5% to +2.5% | +0.2% to +1.0% | 0 to +1.6% |
| Shaded, Near reflections | −0.7% to +2.4% | +0.2% to +0.7% | 0 to +0.7% |
| Parallax | −0.9% to +3.4% | +0.2% to +0.9% | 0 to +1.1% |
| Parallax, Near reflections | −0.8% to +2.2% | +0.1% to +0.5% | 0 to +0.9% |

- **What is added is six instructions:** the seed is read from the row's two bytes instead of made from the id. The
  Malis show that, about half a percent. On the Adreno the count moves by more, both ways, as the compiler schedules
  the code differently; three materials of 17 (bricks at Flat, grass sides and dirt at Parallax) are more than 2%
  up.
- **No material spills where it did not**; water on the G57 reloads its one spilled value 5 times instead of 2, at
  the same cycles.
- **The whole programs:** within 0.1% in instructions on all three. The G57's estimate of the longest path through the
  opaque program grew 3–6% (140 to 149 cycles at Flat), with 1–4 more values spilled; no pixel runs all of it.
- A coloured block costs the same as an uncoloured one: the shader cannot tell them apart.

On the software renderer, nothing coloured, the build with colours against the one before them (`tests/bench/phone.sh`
at 2400 × 1080, full resolution, render distance 4, distant detail Medium, distant trees as blocks, Near
reflections), run old, new, old, new on a 4-core cloud machine (Intel Xeon @ 2.10GHz, Mesa 25.2.8 llvmpipe, LLVM 20)
with nothing else running. Average frame time:

| | wide | down | along the ground | over water |
|---|---|---|---|---|
| before colours, run 1 | 237.8 ms | 99.2 ms | 271.0 ms | 338.1 ms |
| with colours, run 1 | 261.4 ms | 110.4 ms | 302.4 ms | 347.2 ms |
| before colours, run 2 | 281.7 ms | 113.2 ms | 311.3 ms | 361.3 ms |
| with colours, run 2 | 280.8 ms | 118.8 ms | 291.4 ms | 375.5 ms |
| with against before, both runs | +4.4% | +7.9% | +2.0% | +3.3% |
| the two runs before colours apart | 18.5% | 14.1% | 14.8% | 6.9% |

- **No cost the runs can show.** Every difference is smaller than the gap between the two runs of the same build. The
  noise is large: in 5 of the 16 timed views the light was still being worked out on the same four cores. So a cost
  of 2–3% cannot be ruled out; the shader counts above put it at about half a percent on the Malis.
- **Over water was the only view without that noise** in all four runs, and it got slower run after run (338, 347, 361,
  376 ms), which the old, new, old, new order counts against the new build. Allowing for that, with colours it is
  0.3% faster: the same.
- An attempt on a Windows desktop was dropped: other programs kept spoiling the runs.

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
  - Lighting updates rewrite parts of the light textures (up to 64 MB each) that the GPU may still be drawing with.
  - Some drivers then copy the texture or wait for the GPU.
  - Uploads are capped per frame and stop once the light has settled, but while light is being worked out they may cost time on some phones.
- **Auto aims at 60 fps,** also on 90 and 120 Hz screens.
