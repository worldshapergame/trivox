# Distant terrain (unlimited view distance)

## The problem

Render distance was the setting that cost the most, and it still stopped at a few hundred metres.

Every chunk in range costs the same, wherever it is:
- it is generated and meshed at full detail;
- it is lit face by face;
- it is drawn.

The number of chunks grows with the square of the distance, so doubling the view costs four times as much. A chunk 2 km away covers a few pixels and costs as much as the one under your feet.

## What replaced it

Past the full-detail chunks, the terrain continues as **coarse voxels**: real cubes, just bigger. It stays real voxels:
- not a heightmap;
- not a smooth stand-in surface;
- not a painted backdrop.

- **Levels.** Level *k* is made of voxels 2^k blocks wide (2, 4, 8 … blocks). There can be 20 of them.
- **Tiles.** A tile is 64×64×64 coarse voxels. A tile column covers every height of a 64×64 area.
- **Where each level reaches.** Level *k* reaches *q*·2^k blocks from the camera. A coarse voxel therefore looks the same size on screen wherever its level starts.
- **Level 1 and the chunks.** Level 1 also reaches past the loaded chunks (*Render distance*), and each level reaches at least half a tile past the one inside it.
- **The last level** ends at the *View distance* (2 to 256 km).
  - The generator and the meshes work at every one of the 20 levels (a column of level 20 takes as long to make as one of level 8). What ends the list at 256 km is the depth buffer: there a coarse voxel is still 34 depth steps deep at High in a picture 720 high, and 4 at Ultra on a 4K screen, so neighbours are told apart. Twice as far it would be half that.
- **Eighths of a tile.** Each eighth of a tile (32³ coarse voxels) is drawn only where nothing finer is drawn:
  - For level 1, an eighth is a 2×2×2 group of chunks. Chunks are drawn by whole groups, and only once all 8 chunks of a group are meshed.
  - For level *k* > 1, an eighth is one tile column of level *k*−1. It is left out when that column is there, or when the four columns of level *k*−2 in its place are, and so on down (`LodManager::covered`).
  - So exactly one level is drawn everywhere, and terrain that is still loading shows coarse rather than as a hole.
- **Among the chunks** only level 1 is drawn, in the groups of chunks that are not whole. Levels 2 and up are cut away inside a cylinder around the camera that ends a chunk and a half before the last loaded chunks: while finer levels are on their way, a coarse voxel's ground or sea can stand above the real ground there, even above the camera.

### Detail in pixels

*Distant detail* sets how big a coarse voxel may look, in pixels of the 3D picture:

| Setting | A coarse voxel looks at most |
|---|---|
| Low | 12 pixels |
| Medium (phones start here) | 8 pixels |
| High (computers start here) | 6 pixels |
| Ultra | 4 pixels |

- *q* = 2 × focal length ÷ pixels. The focal length is half the height of the 3D picture over the tangent of half the *Field of view*.
- A bigger window, a higher *3D resolution* or a narrower field of view therefore pushes every level out, and distant terrain looks as fine as before. *q* at a field of view of 50°:

  | Height of the 3D picture | Low | Medium | High | Ultra |
  |---|---|---|---|---|
  | 432 (a phone screen 1,080 high at 40%) | 76 | 117 | 152 | 235 |
  | 720 | 128 | 197 | 256 | 395 |
  | 1,080 | 197 | 279 | 395 | 558 |
  | 1,440 | 256 | 395 | 512 | 790 |

  Before, *q* was 96, 128, 192 or 256, whatever the picture's size.
- **Steps.** *q* moves in steps of an eighth of a doubling (9%): 64, 70, 76, 83, 91 … It moves only when the picture has called for a value more than three quarters of a step away, for a second. A size between two steps therefore does not move it back and forth. A change of the setting counts at once. So a coarse voxel looks within 7% of the pixels set.
- **The tiles stay.** When *q* moves, the levels' rings move, and tile columns are made and dropped at their edges only. Before, a change of detail dropped every tile.
- **Automatic resolution.** With *3D resolution* on Auto, the picture's size changes with the view: finer over near ground, coarser towards the horizon. The levels follow it down within seconds, and up by a quarter of a percent a second (`LodManager::followScale`). Looking around therefore does not make tiles anew.
- **Cost.** Every level takes about the same number of tile columns: about 3·(1.1·*q*/64 + ½)², which is 47 at *q* = 197, 75 at 256 and 167 at 395. The total grows with the **logarithm** of the distance. At High in a picture 720 high there are 6 levels to 4 km, 8 to 16 km and 12 to 256 km.

### Made from the world generator

Tiles never need chunks. `WorldGen::generateCoarse` works out a tile column directly at coarse resolution.

**Ground and materials**
- **Heights** are sampled with a tent filter, so a coarse surface sits where the average of the voxels under it is.
- **Overhangs** come from the same 3D noise the chunks use.
- **Materials** come from the same functions the chunks use for each layer:
  - top: grass, sand, snow …;
  - the few blocks under it;
  - deep stone.
- **Sea.** Water is wherever any part of a cell lies at or below sea level, with ice on cold seas. The sea's surface is drawn at exactly sea level at every level (as chunks draw it), so no step opens where two levels meet.

**Trees, rocks and logs**

They are the generator's own: the code that grows a tree in a chunk also writes it for distant terrain, so every tree stands where it really is.

- **Up to 8-block cells** (levels 1–3). Every block of every tree, boulder and log is written, and the *outline rule* (`src/lod/lodreduce.h`) decides which cells become coarse voxels. A cell becomes one when:
  - at least half of it is filled (massive things); or
  - seen from above, at least half of it is hidden by something at least half a cell high, and no coarse voxel lies right above or below it; or
  - seen from a side, at least half of its part above the ground is hidden, and no coarse voxel lies beside it in that direction; or
  - it holds a pole: wood or stone that stands the whole height of the cell and is a quarter of the cell wide. This keeps trunks, so crowns do not float.
- **Why not "more than half filled"**, the rule used before: a trunk fills a quarter of a 2-block cell and a crown is mostly air, yet both hide what is behind them. That rule lost most of a forest.
- **What a cell shows** is what most of its matter is. Leaves count double: they are what shows of a crown, the wood is inside.
- **Thin crowns in big cells.** Leaves spread over several cells can hide half the ground without passing the rule in any one cell.
  - From 4-block cells on, the cell that holds most of them then stands for them.
  - With 8-block cells, thin trees (birch, acacia, palm) that hide less than half of any cell are kept in a share: of the trees that hide the share *c* of their cell, 2*c*² are drawn.
- **16-block cells** (level 4). A tree is smaller than a cell there, so each tree is written as a few boxes of its real size at its real place (trunk and crown, by kind and size). As many columns of cells get a canopy voxel as the crowns hide of the ground seen from above, so a forest stays as open as it is. The voxel is solid and has the colour of the leaves.
- **Coarser levels** (5 and up). The share of the ground that the biome's trees cover is the share of cells that show canopy.
- **The same pattern on every level.** Which cells of a share are drawn is not random per level. Every column of cells has a fixed number, and the four columns that make up one column of the next level divide that column's number between them (`lodDither`). A patch of forest drawn at one level therefore stays where the next level draws it. Before, every level had a random pattern of its own.

**Houses, towers, ruins and wells**

- **Up to 16-block cells** (levels 1–4, about 1 km at High detail). Each structure that reaches a tile is built by the code that builds it in chunks, and its blocks are shrunk by the outline rule. Walls one block thick and roofs are kept, as seen from the side.
- Where a structure dug into a hillside, the cell is open.
- A structure too small for any of its cells to pass the rule still shows as one cell, as long as it is at least half a cell wide. A house seen from a kilometre away is a block, not nothing.
- **Farther away** structures are not drawn yet: there a house is smaller than half a cell.

**Your edits**
- Edited and saved chunks are laid over the tiles. Their real blocks are shrunk in two rounds:
  1. *Ground and massive things.* A cell is ground where most of it is solid matter, leaves where most of it is leaves, water where most of it is water, and open otherwise. Ground shows the most common material of its top.
  2. *Thin things.* The outline rule, on everything that stands above the ground: walls one block thick, fences, trees you planted.
- What the generator drew in a cell (a tree, a house) stays as drawn while any block of its material is still in the cell. An edited chunk therefore shows its untouched trees exactly as the tiles around it do.
- The thin things are kept up to 16-block cells. Farther away an edited chunk shows its ground and whatever fills most of a cell.
- A tile is made again a few seconds after you stop editing near it.

**Known limits**
- A well shows up to 8-block cells; in 16-block cells it is smaller than half a cell.
- With 8-block cells, a birch's trunk is thinner than a pole there, so some birch crowns float.
- With 16-block cells, lone thin trees are drawn in the share they hide: of 208 birches in the test area, 80 show.
- On slopes, the ground of an edited chunk can sit one cell higher than the generator's ground beside it (about 4% of the ground cells at level 1). The generator averages heights; an edited chunk counts its real blocks.
- Levels 5 and up show the biome's usual tree cover, not the trees that are really there.
- Leaves that grew around a twig are one block of both. Distant terrain shows such a block as leaves.
- Seen from kilometres up, the land near the horizon looks grainy. A cell there is a few pixels wide and has the colour of one material (snow, leaves, sand), not the mix of what it holds.

**Light**
- Each coarse face gets two light values, like the *Shadows* mode:
  - *sun visibility* from shadow rays through the coarse voxels;
  - *sky visibility* from 13 sky directions.
- They are lit again as the sun moves: every 1.5° for near levels, up to every 6° for far ones. Two tile columns are lit at a time, those whose light is furthest behind first, so that none is left out when there are more to do than get done.

**A memory budget**
- Distant terrain may take 64 MB on the GPU and 48 MB on the CPU on phones, and 256 MB and 192 MB on computers.
- What a tile column of each level takes is known from the columns already made. From that, what all the tiles will take is worked out before they are made (`LodManager::fitPressure`).
- If that is more than 85% of either budget, every level gets coarser, in steps (*pressure*). Each step makes coarse voxels look 9% bigger and takes a sixth of the tiles away. *q* never goes under 64.
- All levels give the same, because each level takes about as many tiles as any other. Making only the far levels coarser was tried first: to save a third of the memory it made the horizon three times coarser.
- Pressure rises at once. It is let off one step every 3 seconds, and only when the tiles would then take three quarters of the budget at most, so it does not go up and down.
- Behind a moving camera some tile columns are kept for a while. If the tiles take more than the whole budget because of them, pressure rises a step too.
- When a level's ring gets smaller (by pressure, a lower resolution or a shorter view distance), the columns outside it are let go at once.
- The statistics line says "coarser to fit the memory (step *n*)" then.
- At the least detail there is, a view to 4 km takes about 12 MB of each. A smaller budget than that cannot be kept: level 1 has to reach past the chunks.

**When the light textures are full**
- The light of the tiles lives in textures of a fixed size, called pages: 8 MB each on phones, 16 MB on computers. One is always there. Another is added when the tiles need it, up to 3 on phones and 4 on computers, and given back when it is empty.
  - At a phone's default settings, with a 3D picture 720 pixels high, the default world needs about 7 MB. Forests of real trees need more: 9 MB in a world that is all taiga or all jungle. A phone adds its second page there, and for the default world at its full resolution (1,080 high: 9 MB).
- A tile column whose tiles find no room in any page is not shown at all. The coarser level goes on covering its place, so the terrain there is coarser, not missing.
- The column is made again later, once that much room is free, waiting longer after each failed try (8 seconds, then 16, up to 2 minutes).
- The statistics line counts these columns: "… coarser for lack of memory".
- Before, such a column showed the tiles that fitted, counted as made, and left a hole where the others belonged.

### Drawing it cheaply

A tile column holds about 4,000–9,000 quads, up to 11,500 in jungle (greedy meshing, the same 16-byte quads as chunks). Drawing every quad of every tile in range would cost more than it needs to, so each draw takes only what can show.

- **Grouped quads.** A tile's quads are sorted into 96 groups: 6 face directions × seam or not × 8 eighths. Each frame, every tile is drawn in one call per pass. It takes only the groups that can show:
  - the eighths no finer terrain covers;
  - the eighths the view reaches. Each eighth is tested against the view by itself: most tiles in view are in view only in part;
  - the face directions that can face the camera. A +x face at *x* = X shows only when the camera's *x* > X, so about half the side faces and almost all bottoms drop out;
  - **seam faces** only where needed. Faces inside solid ground at the edge of an eighth are kept so no gap opens against a finer or coarser neighbour, but they are drawn only where the neighbour is at another level.
- **Layers.** Most of the land in view lies in eighths the camera is level with, where neither tops nor undersides can be left out as a group. So the tops and undersides of each group are kept in the order of their layers, with a small table of where each layer ends (`LodLayers` in `src/lod/lodmesh.h`). A draw takes the tops up to the camera's layer and the undersides above it.
- **Vertex pulling.** The quads are read from an integer texture (`kLodVS` in `src/gfx/shaders.cpp`). A list of up to 16 runs in a uniform array picks them, so the selection needs no extra draw calls and no copying.
- **Four vertices a quad.** A quad is drawn as a strip of two triangles (4 vertices), not as two separate triangles (6). That is a third fewer vertices to work out, for chunks and distant terrain alike.
- **Two depth ranges.**
  - Near things (up to the chunk distance) are drawn first, into the front half of the depth buffer, then distant terrain into the back half. Both keep their precision: 0.1 block up close, kilometres far away.
  - Far terrain hidden behind near hills is rejected by the depth test before it is shaded.
  - The sky is drawn last, only where nothing else is.
  - Distant water is drawn 8 depth steps towards the camera. The sea lies less than a block over its floor wherever it is shallower than half a coarse voxel. Seen from kilometres up and tens of kilometres away, that is less than one step of the depth buffer, and the water lost against its own floor from pixel to pixel: from 10 km up, 6% of the pixels of the far sea showed sand. Nothing else can get behind the water by those 8 steps: on screen it lies over nothing but its floor.
- **No cracks.** Mesh positions are exact relative to an anchor near the camera (snapped to 1024 blocks), and the camera's offset from it goes into the matrix. Meshes that share an edge put it on exactly the same pixels, so no hairline cracks open between tiles or chunks.

## Measurements

Frame times from the ground at the spawn of seed 42, 1280×720 at full resolution, light on *Shadows*, measured with Mesa llvmpipe. llvmpipe draws on the CPU, so every number is far slower than on any real GPU. Compare the rows with each other, not with 16.7 ms.

| Setup | Terrain reaches | Frame (avg) | Chunk quads | Distant quads |
|---|---|---|---|---|
| Render distance 8, distant terrain off | 85 m | 98 ms | 54k | — |
| Render distance 24, distant terrain off | 256 m | 380 ms | 614k | — |
| Render distance 8, distant terrain Medium, 8 km | 8 km | 146 ms | 51k | 154k |
| Render distance 8, distant terrain High, 16 km | 16 km | 177 ms | 51k | 253k |

- Reaching 16 km costs half of what reaching 256 m costs with chunks alone: half the quads and a little under half the frame time.
- The machine these numbers come from is shared, and the same view differs by a tenth from one measurement to the next, at times by a fifth. So each time is the middle one (the median) of 10 or more measurements of 12 seconds, spread over several runs of the game, with the sun standing still. Render distance 24 was measured in one run beside the first row: 3.9 times its frame time.
- The distant terrain to 16 km takes 916 tiles: 54 MB of GPU memory and 49 MB of CPU memory.
- Before detail went by pixels, *q* was 128 at Medium and 192 at High for every picture. In a picture 720 high it is 197 and 256 now. The same two rows took 123 and 142 ms then, measured the same way, with 82k and 162k distant quads: the finer terrain costs a fifth to a quarter of the frame time here.

Grouping the quads and drawing only the groups that can show halved the distant quads drawn, measured when that was added (Mesa llvmpipe, 1280×720, at the spawn of seed 42):
- from the ground: 441k to 223k;
- from 130 m up: 385k to 189k.

Testing each eighth against the view and leaving out the layers that cannot face the camera takes off a quarter to a half again (255k to 139k quads in the opening view of the phone benchmark). The picture stays the same pixel for pixel: see `lodsame` under [How it is checked](#how-it-is-checked).

Each tile column is made on a worker thread (`LodStats` in the statistics line). On one thread of the machine these numbers come from:
- generating it takes 11–63 ms (most with 8-block cells in jungle, where every block of every tree is written);
- meshing it takes 3–10 ms;
- lighting it takes 3–14 ms.

Lighting the tile columns again as the sun moves (a day lasts 20 minutes) takes about 0.11 seconds of that thread's work each second for the 356 tile columns of a view to 4 km at High in a picture 720 high. The test log gives it: "re-lighting … ms a second".

## How it is checked

Distant terrain must show the world that is really there, so it is measured against the real voxels.

**The real world must not change.** Saved worlds keep only their edits, and players in one game each make the chunks themselves, so a seed has to go on making the same world. `testWorldgenGolden` in `tests/tests.cpp` holds fixed check values of the generator's output:
- the default world;
- each of the 12 land biomes alone (ground, plants and trees);
- one structure of each kind (house, tower, ruin, well, stilt hut).

The values name block states by their model and texture names, so they depend neither on the order tests run in nor on other content being added. A change to the generator that is meant changes them in the same commit.

**Against the real voxels, as numbers.** `tests/lodcompare.h` takes a box of land 256 blocks wide, makes its real chunks with the generator, and makes the coarse cells each level draws there. Both are drawn with parallel rays from the same directions, with a coarse cell 6 pixels wide, and the two pictures are compared:

| Measure | Meaning |
|---|---|
| cover | how much of a pixel's coverage differs, on average: 0 is the same outline |
| leak | rays that hit real voxels but pass the coarse cells, or hit them more than 2.5 cells farther on |
| early | rays the coarse cells stop more than 2.5 cells before the real voxels |
| colour | colour difference where either shows something (0 to 255) |

- The unit tests run this on a taiga forest from two directions (`testLodFidelity`) and fail when distant terrain gets worse than the recorded numbers.
- `TRIVOX_TEST_ONLY=lodscenes build/trivox_tests` runs seven scenes from six directions. With `TRIVOX_LOD_OUT=<folder>` it also writes the pictures.

**Trees and houses at their places.** `lodTruths` in the unit tests makes the land of six biomes twice, as real chunks and as tiles, and checks levels 1–4 (`TRIVOX_TEST_ONLY=lodtruth build/trivox_tests` prints the counts):
- *Every tree is there.* Up to 4-block cells, every tree has a coarse voxel in its place. With 8-block cells, every tree whose crown is a cell wide has one, and at least half of the thin ones (birch, acacia, palm).
- *Nothing stands where nothing is.* All but a few in a thousand of the cells drawn as tree or house hold some of the real thing (a few in a hundred with 16-block cells).
- *Forests are as open as they are.* With 16-block cells, as many columns hold a canopy voxel as the ground is covered seen from above (between 0.6 and 1.5 times).
- *Edited chunks show the same.* The same land handed over as edited chunks gives 99% of the generator's cells (97% with 16-block cells), little more, and no ground in the colour of leaves.
- *Every structure is there.* Each house, tower, ruin and well near the origin has cells at levels 1–4, unless it is smaller than half a cell's face (`lodStructures`).

`lodCrowns` checks the boxes that stand for trees in 16-block cells against grown trees of every kind: their area seen from three sides, and how much the two overlap.

**The levels.**
- `testLod` in the unit tests checks, for every step of *q* and every step of pressure, that each level reaches past the one inside it and level 1 past the chunks. It also checks that a size between two steps does not move the levels, that the least detail still reaches 256 km within 20 levels, that less budget never makes anything finer, and how the levels follow an automatic resolution.
- `lodcover` in a test script takes 6,048 places on the ground around the camera, out to the view distance, and fails unless each is drawn by one level and no more. `tests/lod.txt` runs it on the ground, 400 m up and 2,500 m up.
  - It leaves out the places among the chunks. Levels 2 and up are never drawn there, and the chunks and level 1 share the ground by the chunks' groups (see [What replaced it](#what-replaced-it)).
- *A resolution that changes* (`setting res 0.5` and back, 1280×720, High): of the 356 tile columns, 16 are made going down and 204 coming back up. `setting fov 90` and back does the same. `lodcover` passes at each stop.
- *While the levels change* (`tests/lodchange.txt`): the resolution goes up, then the detail down and up, and `lodcover` is asked every few frames meanwhile. Two things it found are fixed:
  - When the levels come to reach farther, fewer of them are needed. The level no longer needed was dropped after half a second, seconds before the last level had been filled in out to the view distance: a hole in the distance (12% of the places, going from Low to Ultra). It now stays until the last level has every column it wants.
  - A level leaves out whole quarters of a tile only. A column whose parent is missing would be drawn over by the level above that, until its three neighbours are there too. It now waits for them, and so does everything finer in its place (`LodManager::drawnOver`).
  - Level 1 does not wait where it reaches in among the chunks: no level above is drawn there, so nothing would be.
- *Columns that find no room* (`lodstall` at the end of `tests/lodchange.txt`): every other tile column of a level is taken away, as when its tiles find no room in memory, for levels 3, 2, 4 and 1 in turn. `lodcover` has to go on finding every place drawn once.
- *A budget far too small* (`TRIVOX_LOD_BUDGET_MB=8`): pressure goes to its last step, the tiles take 12 MB, `lodcover` finds no hole and `lodsame` no missing quad.

**The drawing leaves out nothing that shows.**
- `lodsame` in a test script (`tests/lod.txt`) draws the same frame twice: once with every quad of the tiles in view, once with only the quads picked. It fails if a single pixel differs. The animation clock and the exposure stand still meanwhile.
- `testLod` checks the layer tables against every height the camera can have, under and over the tile too: no top or underside a draw leaves out can face the camera.

From six directions, as cover / leak, with the trees and structures of the generator (`TRIVOX_TEST_ONLY=lodscenes`):

| Scene | 2-block cells | 4-block cells | 8-block cells | 16-block cells |
|---|---|---|---|---|
| Taiga | 0.008 / 1% | 0.009 / 2% | 0.014 / 3% | 0.021 / 3% |
| Forest | 0.008 / 1% | 0.010 / 2% | 0.015 / 1% | 0.023 / 1% |
| Jungle | 0.012 / 2% | 0.018 / 2% | 0.025 / 2% | 0.035 / 3% |
| Birch forest | 0.013 / 2% | 0.014 / 5% | 0.020 / 10% | 0.027 / 5% |
| Swamp | 0.009 / 2% | 0.011 / 2% | 0.017 / 2% | 0.026 / 3% |
| Plains | 0.006 / 2% | 0.007 / 1% | 0.013 / 1% | 0.019 / 2% |
| Savanna | 0.005 / 2% | 0.006 / 1% | 0.011 / 2% | 0.017 / 3% |
| Mountains | 0.008 / 1% | 0.008 / 2% | 0.013 / 3% | 0.024 / 5% |
| Mixed (default world) | 0.007 / 2% | 0.009 / 2% | 0.015 / 1% | 0.022 / 2% |

Before that (a cell was a tree when more than half of it was; no structures):

| Scene | 2-block cells | 4-block cells | 8-block cells | 16-block cells |
|---|---|---|---|---|
| Taiga | 0.032 / 23% | 0.028 / 27% | 0.040 / 30% | 0.055 / 24% |
| Forest | 0.025 / 20% | 0.031 / 33% | 0.045 / 41% | 0.053 / 25% |
| Jungle | 0.060 / 26% | 0.063 / 43% | 0.098 / 54% | 0.106 / 44% |
| Plains | 0.019 / 7% | 0.014 / 9% | 0.015 / 8% | 0.018 / 5% |
| Savanna | 0.015 / 6% | 0.010 / 8% | 0.011 / 6% | 0.014 / 4% |
| Mountains | 0.036 / 14% | 0.024 / 17% | 0.025 / 16% | 0.027 / 10% |
| Mixed (default world) | 0.022 / 13% | 0.026 / 23% | 0.030 / 23% | 0.035 / 14% |

- Then, in a forest, a quarter to a half of the rays that should hit something missed it or hit far behind it: the trunks and crown edges that rule dropped. Now 1–3% do in taiga, forest and jungle. The most is 10%, in birch forest with 8-block cells, where thin trees are drawn in a share.
- The outline of a forest is 2 to 5 times closer to the real one.
- Whole cubes are fatter than the trunks and crowns they stand for, so some rays stop before the real thing (*early*). In taiga, forest and jungle: 6–10% with 2-block cells (15–17% before), 9–16% with 4-block cells (11–15% before), 8–15% with 8-block cells and 3–9% with 16-block cells. In those two, almost no ray stopped early before (0–4%), because most of the trees were missing.

**What it costs.**

- *Making a tile column*, on one thread (`TRIVOX_TEST_ONLY=lodtime build/trivox_tests`), in the default world and in a taiga forest:

  | Level | Default world: ms (generate + mesh + light) | Quads | Taiga: ms (generate + mesh + light) | Quads |
  |---|---|---|---|---|
  | 1 | 46 (22 + 10 + 14) | 8,465 | 35 (16 + 7 + 12) | 8,646 |
  | 2 | 34 (20 + 5 + 8) | 6,270 | 32 (19 + 5 + 8) | 7,224 |
  | 3 | 35 (26 + 4 + 5) | 4,352 | 47 (37 + 4 + 6) | 6,116 |
  | 4 | 30 (23 + 4 + 4) | 4,843 | 30 (22 + 4 + 4) | 7,432 |
  | 5 | 16 (11 + 3 + 3) | 4,161 | 17 (11 + 3 + 3) | 5,335 |
  | 6 | 19 (14 + 3 + 3) | 4,705 | 19 (14 + 3 + 3) | 5,405 |

  Jungle, which was not measured before, costs the most: 43, 48, 75 and 30 ms at levels 1–4, with 9,100–11,500 quads a column.

  Before trees and structures were the generator's own:

  | Level | Default world: ms (generate + mesh + light) | Quads | Taiga: ms (generate + mesh + light) | Quads |
  |---|---|---|---|---|
  | 1 | 53 (18 + 22 + 13) | 6,141 | 42 (15 + 17 + 10) | 5,604 |
  | 2 | 40 (17 + 17 + 6) | 3,957 | 41 (17 + 16 + 7) | 4,798 |
  | 3 | 45 (24 + 16 + 5) | 2,961 | 56 (35 + 16 + 5) | 4,210 |
  | 4 | 27 (8 + 16 + 3) | 3,615 | 27 (9 + 15 + 3) | 4,684 |
  | 5 | 32 (11 + 18 + 3) | 4,106 | 29 (11 + 15 + 3) | 5,195 |
  | 6 | 31 (13 + 16 + 2) | 4,671 | 32 (14 + 16 + 2) | 5,302 |

  Generating takes longer where real trees are grown, at level 4 most: every tree's place and kind is worked out there. Meshing got two to six times faster. Together a column takes less time than before at every level but the fourth (30 ms against 27).

- *In the game*, Medium detail to 4 km, 1280×720 at full resolution (`tests/lodcompare.sh`, chunks to 3). Medium there is what High was before detail went by pixels (*q* 197 against 192):

  | View | Tiles | Drawn | Quads drawn | GPU memory | CPU memory |
  |---|---|---|---|---|---|
  | Village | 560 | 154 | 207k | 26 MB | 28 MB |
  | Taiga | 570 | 152 | 272k | 35 MB | 32 MB |

  Beside the same views in real voxels, the near pictures differ by 11.4 (village) and 10.7 (taiga) on average, on a scale of 0 to 255; before distant terrain had the real trees and houses, by 16.5 and 19.6. Against the pictures from before detail went by pixels, they differ by 0.5 and 3.6: the same look at the same detail.
- *Memory by detail*, to 4 km in the default world (the spawn of seed 42), 3D picture 720 pixels high:

  | Distant detail | Levels | Tile columns | Tiles | GPU memory | CPU memory | Of that, light |
  |---|---|---|---|---|---|---|
  | Low | 7 | 148 | 278 | 16 MB | 16 MB | 4 MB |
  | Medium | 6 | 256 | 478 | 29 MB | 28 MB | 7 MB |
  | High | 6 | 356 | 660 | 41 MB | 40 MB | 10 MB |
  | Ultra | 5 | 724 | 1,340 | 86 MB | 86 MB | 21 MB |

  - A picture 1,080 high at High is the last row too (*q* 395): 3 times what it took before, when *q* was 192 on every screen (255 tile columns, 28 MB and 26 MB).
  - Farther costs little: from 3,000 m up at High in a picture 1,080 high, a view to 64 km takes 692 tile columns (66 MB and 47 MB), one to 256 km 988 (98 MB and 64 MB).
- *Memory in forests*, to 4 km, 3D picture 720 pixels high, GPU and CPU:

  | World | Phone (Medium, 64 MB and 48 MB allowed) | Computer (High) | Before (one detail for both) |
  |---|---|---|---|
  | Default | 29 MB and 28 MB | 41 MB and 40 MB | 27 MB and 26 MB |
  | All taiga | 42 MB and 33 MB | 59 MB and 47 MB | 39 MB and 31 MB |
  | All jungle | 43 MB and 32 MB, two steps coarser | 79 MB and 60 MB | 52 MB and 39 MB |

  - In jungle the phone's budget is at work: the tiles as set would take more than 85% of the 48 MB, so coarse voxels look 9.3 pixels big instead of 7.8.
  - A phone at full resolution (2,400×1,080) is two steps coarser in the default world as well: 9.9 pixels, 38 MB and 37 MB.
- *On a phone-sized screen* (`tests/bench/phone.sh`: 2,400×1,080, OpenGL ES, Mesa llvmpipe, a phone's settings and memory budget), in ms a frame, before detail went by pixels and now. Four runs each; a view with no distant terrain in it (looking down) differs by up to 5% from run to run:

  | View | 3D resolution 100% | 70% | 50% | Automatic (40% here) |
  |---|---|---|---|---|
  | Looking wide | 167 → 178 | 121 → 124 | 97 → 92 | 85 → 77 |
  | Looking down | 77 → 78 | 51 → 51 | 37 → 37 | 29 → 31 |
  | Along the ground | 191 → 199 | 144 → 142 | 113 → 111 | 102 → 91 |
  | Over the lake | 240 → 243 | 166 → 165 | 124 → 119 | 110 → 99 |

  Distant quads drawn, in thousands (before: 129, 182 and 193 at every resolution):

  | View | 100% | 70% | 50% | Automatic |
  |---|---|---|---|---|
  | Looking wide | 190 | 141 | 121 | 82 |
  | Along the ground | 232 | 184 | 153 | 105 |
  | Over the lake | 252 | 205 | 177 | 137 |

  - Before, a coarse voxel looked 12 pixels big at 100%, 8 at 70%, 6 at 50% and 5 at 40%: the same tiles whatever the picture. Now it looks 8 pixels big at each (10 at 100%, where the memory budget is at work).
  - So a phone at full resolution shows finer distant terrain than before, for up to 7% of the frame time in the widest view. At 70% both are the same. Below that it shows coarser terrain and is up to a tenth faster; *Distant detail* on High gives what it showed before at 50%.
  - With *Distant detail* on Low at 100% (12 pixels, as before) the times are those of before: 170, 76, 193 and 241 ms.
- *Shading a pixel of it*: distant terrain is drawn by the world's own shader (13,950 instructions on an Adreno 630). One texture's path through it takes 1,680–2,060 instructions there, 43–52 cycles on a Mali-G52 and 12–15 on a Mali-G57 (`tests/shaderstats`, see [phone-performance.md](phone-performance.md)).

**In the game.** `tests/lodcompare.sh` draws four views with chunks ending 3 chunks from the camera, so everything beyond is distant terrain: a village (houses, a well, a tower, and a small house built by hand with walls one block thick) and a taiga forest, each from near and from far. The two near views are drawn again with chunks out to 12, and each pair is written side by side with how much it differs. `BEFORE=<folder of an earlier run>` also puts each view beside that run's.

**A full light texture.** `TRIVOX_LOD_ROWS=1500 build/trivox --test tests/lod.txt` runs with a single page of light far too small: 1,500 rows of 1,024 texels, 3 MB where the tiles ask for 10. Two thirds of the tile columns find no room (236 of 356; the test log counts them as coarser for lack of memory). The pictures must show coarser terrain, and `lodcover` in the script must find no place undrawn and none drawn twice. A page too small for the coarsest level alone (300 rows) leaves the far rim open; a page in the game is never that small.

**Phone-sized pages.** `TRIVOX_LOD_ROWS=4096 TRIVOX_LOD_PAGES=3` gives a computer the pages a phone has. In a world of jungle alone (`create 42 0 biome=12` in a test script) the test log must then report 0 columns coarser for lack of memory, with the light in two pages.
