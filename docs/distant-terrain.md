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

- **Levels.** Level *k* is made of voxels 2^k blocks wide (2, 4, 8 … blocks).
- **Tiles.** A tile is 64×64×64 coarse voxels. A tile column covers every height of a 64×64 area.
- **Where each level reaches.** Level *k* reaches *Q*·2^k blocks from the camera. *Q* is set by *Distant detail*: Low 96, Medium 128, High 192, Ultra 256.
  - A coarse voxel therefore looks about the same size on screen wherever its level starts.
  - Every level costs about the same, so the total grows with the **logarithm** of the distance. At 16 km there are 8 levels.
- **Level 1 and the chunks.** Level 1 also reaches past the loaded chunks (*Render distance*), and each level reaches at least half a tile past the one inside it.
- **Eighths of a tile.** Each eighth of a tile (32³ coarse voxels) is drawn only where nothing finer is drawn:
  - For level 1, an eighth is a 2×2×2 group of chunks. Chunks are drawn by whole groups, and only once all 8 chunks of a group are meshed.
  - For level *k* > 1, an eighth is one level-(k−1) tile column.
  - So exactly one level is drawn everywhere, and terrain that is still loading shows coarse rather than as a hole.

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

**Light**
- Each coarse face gets two light values, like the *Shadows* mode:
  - *sun visibility* from shadow rays through the coarse voxels;
  - *sky visibility* from 13 sky directions.
- They are lit again as the sun moves: every 1.5° for near levels, up to every 6° for far ones.

**When memory runs out**
- The light of the tiles lives in textures of a fixed size, called pages: 8 MB each on phones, 16 MB on computers. One is always there. Another is added when the tiles need it, up to 3 on phones and 4 on computers, and given back when it is empty.
  - At the default settings the default world needs about 7 MB. Forests of real trees need more: 8 MB in a world that is all taiga, 11 MB in one that is all jungle. A phone adds its second page there.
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
- **No cracks.** Mesh positions are exact relative to an anchor near the camera (snapped to 1024 blocks), and the camera's offset from it goes into the matrix. Meshes that share an edge put it on exactly the same pixels, so no hairline cracks open between tiles or chunks.

## Measurements

Frame times from the ground at the spawn of seed 42, 1280×720 at full resolution, measured with Mesa llvmpipe. llvmpipe draws on the CPU, so every number is far slower than on any real GPU. Compare the rows with each other, not with 16.7 ms.

| Setup | Terrain reaches | Frame (avg) | Chunk quads | Distant quads |
|---|---|---|---|---|
| Render distance 8, distant terrain off | 85 m | 79 ms | 83k | — |
| Render distance 24, distant terrain off | 256 m | 397 ms | 793k | — |
| Render distance 8, distant terrain Medium, 8 km | 8 km | 135 ms | 131k | 106k |
| Render distance 8, distant terrain High, 16 km | 16 km | 172 ms | 131k | 211k |

- Reaching 16 km costs less than half of what reaching 256 m costs with chunks alone: fewer than half the quads, and less than half the frame time.
- With distant terrain on, the chunks are drawn to the corners of the loaded area instead of stopping at the fog, so they draw more quads (131k instead of 83k) at the same render distance.
- The distant terrain to 16 km takes 606 tiles: 28 MB of GPU memory and 29 MB of CPU memory.

Grouping the quads and drawing only the groups that can show halved the distant quads drawn, measured with Mesa llvmpipe at 1280×720 at the spawn of seed 42:
- from the ground: 441k to 223k;
- from 130 m up: 385k to 189k.

Testing each eighth against the view and leaving out the layers that cannot face the camera takes off a quarter to a half again (255k to 139k quads in the opening view of the phone benchmark). The picture stays the same pixel for pixel: see `lodsame` under [How it is checked](#how-it-is-checked).

Each tile column is made on a worker thread (`LodStats` in the statistics line):
- generating it takes 15–30 ms;
- meshing it takes 20–27 ms;
- lighting it takes 4–10 ms.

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

**The drawing leaves out nothing that shows.**
- `lodsame` in a test script (`tests/lod.txt`) draws the same frame twice: once with every quad of the tiles in view, once with only the quads picked. It fails if a single pixel differs. The animation clock and the exposure stand still meanwhile.
- `testLod` checks the layer tables against every height the camera can have, under and over the tile too: no top or underside a draw leaves out can face the camera.

Before the rewrite (majority cells, no structures), from six directions, as cover / leak:

| Scene | 2-block cells | 4-block cells | 8-block cells | 16-block cells |
|---|---|---|---|---|
| Taiga | 0.032 / 23% | 0.028 / 27% | 0.040 / 30% | 0.055 / 24% |
| Forest | 0.025 / 20% | 0.031 / 33% | 0.045 / 41% | 0.053 / 25% |
| Jungle | 0.060 / 26% | 0.063 / 43% | 0.098 / 54% | 0.106 / 44% |
| Plains | 0.019 / 7% | 0.014 / 9% | 0.015 / 8% | 0.018 / 5% |
| Savanna | 0.015 / 6% | 0.010 / 8% | 0.011 / 6% | 0.014 / 4% |
| Mountains | 0.036 / 14% | 0.024 / 17% | 0.025 / 16% | 0.027 / 10% |
| Mixed (default world) | 0.022 / 13% | 0.026 / 23% | 0.030 / 23% | 0.035 / 14% |

In a forest, a quarter to a half of the rays that should hit something miss it or hit far behind it. Those are the trunks and crown edges the majority rule drops.

**What it costs.** Before the rewrite, measured here so each step can be held against it:

- *Making a tile column*, on one thread (`TRIVOX_TEST_ONLY=lodtime build/trivox_tests`), in the default world and in a taiga forest:

  | Level | Default world: ms (generate + mesh + light) | Quads | Taiga: ms (generate + mesh + light) | Quads |
  |---|---|---|---|---|
  | 1 | 53 (18 + 22 + 13) | 6,141 | 42 (15 + 17 + 10) | 5,604 |
  | 2 | 40 (17 + 17 + 6) | 3,957 | 41 (17 + 16 + 7) | 4,798 |
  | 3 | 45 (24 + 16 + 5) | 2,961 | 56 (35 + 16 + 5) | 4,210 |
  | 4 | 27 (8 + 16 + 3) | 3,615 | 27 (9 + 15 + 3) | 4,684 |
  | 5 | 32 (11 + 18 + 3) | 4,106 | 29 (11 + 15 + 3) | 5,195 |
  | 6 | 31 (13 + 16 + 2) | 4,671 | 32 (14 + 16 + 2) | 5,302 |

- *In the game*, High detail to 4 km, 1280×720 (`tests/lodcompare.sh`, chunks to 3): the village view holds 557 tiles, draws 155 of them with 197k quads, and takes 22 MB of GPU and 26 MB of CPU memory. The taiga view: 544 tiles, 144 drawn with 250k quads, 27 MB and 27 MB.
- *On a phone-sized screen* (`tests/bench/phone.sh`: 2,400×1,080, OpenGL ES, Mesa llvmpipe, the 3D view at full size): 174 ms a frame looking wide, 78 ms looking down, 193 ms along the ground, 261 ms over the lake.
- *Shading a pixel of it*: distant terrain is drawn by the world's own shader (13,950 instructions on an Adreno 630). One texture's path through it takes 1,680–2,060 instructions there, 43–52 cycles on a Mali-G52 and 12–15 on a Mali-G57 (`tests/shaderstats`, see [phone-performance.md](phone-performance.md)).

**In the game.** `tests/lodcompare.sh` draws four views with chunks ending 3 chunks from the camera, so everything beyond is distant terrain: a village (houses, a well, a tower, and a small house built by hand with walls one block thick) and a taiga forest, each from near and from far. The two near views are drawn again with chunks out to 12, and each pair is written side by side with how much it differs. `BEFORE=<folder of an earlier run>` also puts each view beside that run's.

**A full light texture.** `TRIVOX_LOD_ROWS=300 build/trivox --test tests/lod.txt` runs with a single page of light far too small (300 rows of 1,024 texels). The pictures must show coarser terrain and no holes.

**Phone-sized pages.** `TRIVOX_LOD_ROWS=4096 TRIVOX_LOD_PAGES=3` gives a computer the pages a phone has. In a world of jungle alone (`create 42 0 biome=12` in a test script) the test log must then report 0 columns coarser for lack of memory, with the light in two pages.
