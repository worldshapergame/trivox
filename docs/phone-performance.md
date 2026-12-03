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
