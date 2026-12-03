# Light detail and view-dependent lighting

## What the setting does

Settings > Graphics > **Light detail** gives each block face N×N light values (texels) instead of one, from 1×1 up to 8×8. More texels mean sharper shadow edges and finer light across each face.

- The plain light (one value per face) is always computed first, so the world is never dark while detail is still being worked out.
- Detail is then added to the faces you can see, nearest first.
- **Auto** chooses N for you.

Each texel is path traced or shadow traced on its own, so N×N detail costs up to N² times the work of plain light. Four things keep that cost down:

1. **Faces you can't see get only plain light.**
   - Chunks outside the view frustum are skipped.
   - So are faces turned away from the camera. A face pointing +x can only be seen from the +x side of it; polygons, which are drawn two sided, always count as visible.
   - Hidden faces are refined one texel at a time, only until the face as a whole has the samples a plain texel gets. That is all bounce light needs from them.
   - When they come into view they are refined in full. Nothing is thrown away.
2. **Chunks behind solid ground count as out of view (cave culling).**
   - The frustum alone still includes everything underground below the view: caves, ore pockets, the far side of hills.
   - When a chunk is meshed, a flood fill over its open cells (anything but full opaque cubes) records which of its six sides are joined by open space. That is 15 bits per chunk.
   - Each frame, a search starts at the camera's chunk. It steps to a neighbour only through a side that connects to the side it came in by, never back against a direction it already moved in, and only into chunks inside the frustum. A straight line of sight can't turn back, so a chunk the search never reaches can't be seen.
   - Those chunks are neither drawn nor lit in detail. The same result drives the renderer and the lighting.
   - A chunk with no record yet (not meshed, or all air) counts as open, so nothing visible is ever culled. Screenshots with cave culling on and off are identical.
3. **No texel smaller than about 4 pixels on screen.**
   - A chunk's detail is capped by how large its faces appear: `N ≤ focal_px / distance / 4`.
   - Detail beyond that cap cannot be seen, so it is never computed.
   - Atlas memory goes to the nearest visible chunks first.
4. **A frame-time guard.**
   - Lighting jobs run on worker threads.
   - The guard lowers how many run at once when frames get slower than they are without lighting work, and raises it again when there is room.
   - Each job works on a batch of chunks for about a frame and a half.
   - Uploads to the GPU are capped per frame, so a large detail block never stalls a frame.

**Auto** picks the largest N whose extra detail work for what is in view the device finishes in about 3 seconds, at its measured rate. The rate is texel evaluations per second, measured while lighting is running, and so already reflects the guard.

- Fewer faces in view leaves more work per face, so N goes up.
- A wide view of many chunks brings N down.

## Benchmark

`tests/bench/light_detail.sh` runs the same scene with the view-dependent work turned on and off (`setting lightcull 1/0`), in shadows and path-traced mode, at detail 4.

- It first lights the fully loaded world plainly.
- Then it raises detail to 4 and measures:
  - **view**: time until everything in view is lit in detail
  - **rest**: time until everything loaded is
  - **turn**: time until the view is lit again after turning 180°
- It also records texel evaluations (the work done), MB uploaded to the GPU, frame times, and the atlas texels used by detail.

### Results

These runs used a 4-core cloud VM drawing with Mesa llvmpipe, a software renderer, at 1280×720. The scene is the test pavilion in world seed 42 at the default render distance (574 chunks loaded, 197 in view). The frame-time guard was on in every run. Work is counted in texel evaluations: one light estimate for one texel.

**Shadows mode, light detail 4**

| | view-dependent off | view-dependent on |
|---|---|---|
| view lit in detail after | 5.77 s | **1.64 s** (3.5× sooner) |
| work for that | 1,927k evaluations, 24.7M rays | **448k evaluations, 7.1M rays** (4.3× less) |
| uploaded to the GPU | 16.1 MB | **4.9 MB** |
| atlas texels used by detail | 1.93M | **0.58M** |
| rest of the loaded world | 0.77 s, 7k evaluations | 0.66 s, 0 evaluations |
| after turning 180° | 0.71 s, 5k evaluations | 1.48 s, 265k evaluations |
| **total work** | 1,939k evaluations | **713k evaluations** (2.7× less) |

**Path-traced mode, light detail 4**

| | view-dependent off | view-dependent on |
|---|---|---|
| view lit in detail after | 53.3 s | **13.5 s** (3.9× sooner) |
| work for that | 50.1M evaluations, 181M rays | **11.4M evaluations, 38.5M rays** (4.4× less) |
| uploaded to the GPU | 152.7 MB | **35.5 MB** |
| rest of the loaded world | 0.82 s, 266k evaluations | 0.66 s, 0 evaluations |
| after turning 180° | 0.83 s, 20k evaluations | 10.5 s, 6.8M evaluations |
| **total work** | 50.4M evaluations | **18.2M evaluations** (2.8× less) |

The trade-off shows up in the turn row. With view-dependent work off, everything around you had already been lit in detail, so turning around costs nothing. That was paid for up front, with 4× the time and work before what you were looking at was finished. With it on, the new view is lit in detail after turning, in 1.5 s for shadows and 10.5 s for path tracing. Even counting the turn, the total work is 2.7–2.8× lower. Nothing is ever dark meanwhile: every face always has its plain light.


### Cave culling

`ONLY=cave tests/bench/light_detail.sh` runs the same scene with cave culling on and off (`setting cavecull 1/0`). The other view-dependent work is on in both. Each frame-time row averages 6 seconds of frames at light detail 1 in shadows mode. The same machine and renderer as above draw everything on the CPU, so drawing less leaves more CPU for lighting too.

| | cave culling off | cave culling on |
|---|---|---|
| wide view: chunks drawn, draw calls | 193, 308 | **112, 194** |
| wide view: frame time (avg / p95) | 99.0 / 123.6 ms | **78.1 / 93.5 ms** |
| looking down: chunks drawn, draw calls | 108, 156 | **9, 17** |
| looking down: frame time (avg / p95) | 61.4 / 73.4 ms | **30.0 / 35.1 ms** (2× faster) |
| looking along the ground: frame time | 117.6 ms | **99.5 ms** |
| looking up at the trees: frame time | 112.4 ms | **103.0 ms** |
| chunks counted as in view for lighting (wide / down) | 197 / 113 | **113 / 9** |
| path traced, plain light for everything loaded | 37.1 s, 28.2M evaluations | **31.6 s**, 28.2M evaluations |
| path traced, detail 4: view lit after | 14.2 s, 11.4M evaluations | **9.8 s, 10.0M evaluations** |
| Auto, path traced (wide / looking down) | 1×1 / 1×1 | **2×2 / 2×2** |
| cost of the search | – | 0.05–0.25 ms per frame |

- Cave culling never hides anything that could be seen: screenshots of all four views with it on and off are identical, apart from an animated hotbar icon.
- What it removes is what solid ground hides: chunks under the terrain in view, and behind hills.
- Auto shows the effect: with fewer faces in view, the same 3 seconds of work buys more texels per face. Looking down, cave culling leaves 24k faces in view instead of 95k. At this machine's path-tracing rate that makes 2×2 affordable where 1×1 was the limit; a faster device gets more.
