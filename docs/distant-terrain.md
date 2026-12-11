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
  - For level 1, an eighth is a 2×2×2 group of chunks. Chunks are drawn by whole groups, and only once all 8 chunks of a group are meshed. So the world loads whole groups of 2×2 columns of chunks, those whose middle lies within the render distance (`World::update`), and a chunk at the edge of the loaded ones is meshed without waiting for the neighbours that will not be loaded (`World::neighborsSettled`).
  - For level *k* > 1, an eighth is one tile column of level *k*−1. It is left out when that column is there, or when the four columns of level *k*−2 in its place are, and so on down (`LodManager::covered`).
  - So exactly one level is drawn everywhere, and terrain that is still loading shows coarse rather than as a hole.
- **Among the chunks** only level 1 is drawn, in the groups of chunks that are not whole. Levels 2 and up are cut away inside a cylinder around the camera that ends two chunks and a quarter inside the render distance (the edge of the whole groups comes up to 2.1 chunks nearer than the render distance, at the worst place and wherever the camera is in its chunk): while finer levels are on their way, a coarse voxel's ground or sea can stand above the real ground there, even above the camera.

### Detail in pixels

*Distant detail* sets how big a coarse voxel may look, in pixels of the 3D picture:

| Setting | A coarse voxel looks at most |
|---|---|
| Low | 12 pixels |
| Medium (phones started here until 11 December 2026) | 8 pixels |
| High (computers started here until 11 December 2026) | 6 pixels |
| Ultra (where everyone starts) | 4 pixels |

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

Tiles never need chunks. `WorldGen::generateCoarse` works out a tile column directly at coarse resolution. Near the player, they are made a second time from the real chunks: see [Exact tiles](#exact-tiles-the-real-voxels-near-the-player).

**Ground and materials**
- **Heights** are sampled with a tent filter, so a coarse surface sits where the average of the voxels under it is.
- **Overhangs** come from the same 3D noise the chunks use.
- **Materials** come from the same functions the chunks use for each layer:
  - top: grass, sand, snow …;
  - the few blocks under it;
  - deep stone.
- **Sea.** Water is wherever any part of a cell lies at or below sea level, with ice on cold seas. The sea's surface is drawn at exactly sea level at every level (as chunks draw it), so no step opens where two levels meet.
- **Tops in half-cell steps.** The top of the ground is drawn at the bottom, the middle or the top of its cell, whichever is nearest to the real surface. A cell whose ground ends within a quarter of a cell of its middle is ground in its lower half only. So the outline of bare ground is kept to half a cell, not a whole one.
  - The heights are taken where the surface of the blocks really is: half a block up from the generator's height, and half a block along the slope.
  - A cell that something stands on (a tree, a house, the next cell of ground) is whole.
  - A half cell is open to light: its top is lit from inside its cell.
  - Edited chunks follow the same rule from their real blocks: ground whose lower half is at least half full and whose upper half is less than half full is a half cell.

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
- **Coarser levels** (5 and up). A tree is much smaller than a cell there. The forest is a colour: the top cell of each column of ground mixes the colour of the canopy into its own, in the share of the ground that the biome's trees cover (`CoarseGrid::canopy`). Its top and the sides of that cell take the mix; the cells under it, and ground under water, do not. It is the same at every level, with no pattern: before, a random share of the cells was painted as canopy, in a pattern that changed from level to level and made far hills look speckled.
- **The same pattern on every level.** Where a share of the cells is drawn (thin trees with 8-block cells, crowns with 16-block cells), which cells are drawn is not random per level. Every column of cells has a fixed number, and the four columns that make up one column of the next level divide that column's number between them (`lodDither`). A patch of forest drawn at one level therefore stays where the next level draws it.

**Houses, towers, ruins and wells**

- **Up to 8-block cells** (levels 1–3). Each structure that reaches a tile is built by the code that builds it in chunks, and its blocks are shrunk by the outline rule. Walls one block thick and roofs are kept, as seen from the side.
- Where a structure dug into a hillside, the cell is open.
- A structure too small for any of its cells to pass the rule still shows as one cell, as long as it is at least half a cell wide.
- **16- to 64-block cells** (levels 4–6: from 500 m to 4 km at Medium detail in a picture 720 high). A structure is smaller than a cell there, so each one is drawn as one box of its size, in eighths of a cell (`WorldGen::structureBoxes`, `CoarseGrid::boxes`):
  - a house from its floor to the middle of its roof, a round tower as the square of the same area, a ruin to the height of its walls, a well with its rim;
  - the roof's material on top, the walls' on the sides, as the structure's style picks them;
  - standing on the ground the level draws: where the cells bury its floor it is lifted onto them, and it reaches down to them. A stilt hut stays on its stilts (they are too thin to draw), unless buried.
  - A box is left out when it is less than an eighth of a cell: under a pixel at the level's distance. So a house shows out to about 4 km, 1 to 6 pixels big, where before there was nothing past the fourth level.
- **Farther away** a house is less than a pixel, and structures are not drawn.

**Your edits**
- Edited and saved chunks are laid over the tiles. Their real blocks are shrunk in two rounds:
  1. *Ground and massive things.* A cell is ground where most of it is solid matter, leaves where most of it is leaves, water where most of it is water, and open otherwise. Ground shows the most common material of its top.
  2. *Thin things.* The outline rule, on everything that stands above the ground: walls one block thick, fences, trees you planted.
- What the generator drew in a cell (a tree, a house) stays as drawn while any block of its material is still in the cell. An edited chunk therefore shows its untouched trees exactly as the tiles around it do.
- The thin things are kept up to 16-block cells. Farther away an edited chunk shows its ground and whatever fills most of a cell.
- A structure drawn as a box (levels 4–6) stays standing when its chunk is edited, and what is built there is laid over it. Taking the box away would make a house one lives in, whose chunk is edited, vanish beyond 1 km. So a house you pulled down still shows as a box from far away.
- A tile is made again a few seconds after you stop editing near it.

**Known limits**
- A house is one box from 16-block cells on: an L-shaped house is a box over all of it, a tower's roof does not narrow.
- Up to 8-block cells, a thin thing the outline rule keeps (a wall one block thick, a fence) is drawn as a whole cell, fatter than it is. Exact tiles do the same: they shrink the real voxels by the same rules. A box thinner than a cell would need places finer than a cell in the quads. Trees are the exception where they are drawn as crossed cards: see [Crossed cards](#crossed-cards-trees-near-the-player).
- From level 5 on, a forest you cut down still shows the canopy's colour: the mix is the biome's, and edited chunks do not change it there.
- With 8-block cells, a birch's trunk is thinner than a pole there, so some birch crowns float.
- With 16-block cells, lone thin trees are drawn in the share they hide: of 208 birches in the test area, 80 show.
- On slopes, the ground of an edited chunk can sit one cell higher than the generator's ground beside it (about 4% of the ground cells at level 1). The generator averages heights; an edited chunk counts its real blocks.
- Levels 5 and up show the biome's usual tree cover, not the trees that are really there.
- Leaves that grew around a twig are one block of both. Distant terrain shows such a block as leaves.
- Seen from kilometres up, the land near the horizon looks grainy. A cell there is a few pixels wide and has the colour of one material (snow, sand, grass), not the mix of what it holds. Forests are the exception from level 5 on: there the canopy is mixed into the ground's colour.
- Grass, flowers and other plants on the ground are not drawn in distant terrain, so a far meadow is a little brighter than the real one (by 5–9% in the comparison pictures): the ground between the plants is lighter than they are.

**Light**
- Each coarse face gets two light values, like the *Shadows* mode:
  - *sun visibility* from shadow rays through the coarse voxels;
  - *sky visibility* from 13 sky directions.
- They are lit again as the sun moves: every 1.5° for near levels, up to every 6° for far ones. Two tile columns are lit at a time, those whose light is furthest behind first, so that none is left out when there are more to do than get done.
- **Leaves.** A coarse voxel of leaves is a closed block, but the crown it stands for is a rough skin of leaves with gaps that show leaves deeper in, much of it in the crown's own shade. So a face of leaves takes only a share of the light: about half of the sun's and 55% of the sky's (`lodShareCode`). The shares were set with far pictures of a forest and a village, path traced with the real trees and drawn as distant terrain: the far crowns are then within 1–5% of the real ones' brightness. Lit like any other face, they were 30–40% too bright. Crossed cards take the light in full: see [Crossed cards](#crossed-cards-trees-near-the-player).

**A memory budget**
- Distant terrain may take 64 MB on the GPU and 48 MB on the CPU on phones, and 256 MB and 192 MB on computers.
- What a tile column of each level takes is known from the columns already made. From that, what all the tiles will take is worked out before they are made (`LodManager::fitPressure`).
- If that is more than 85% of either budget, distant terrain gets coarser, in steps (*pressure*):
  - The first step gives up the crossed cards, where levels have them (see [Crossed cards](#crossed-cards-trees-near-the-player)): in a forest they take half again of the GPU memory of their levels and more than twice the CPU memory. The tile columns of those levels are made again without them, nearest first. The statistics line says "trees without cards to fit the memory" then.
  - The next gives up the half-cell tops of the ground on levels 3 and up (they take about a third more quads there). Tile columns are made again with whole cells, nearest first.
  - Each step after that makes every level coarser: coarse voxels look 9% bigger and a sixth of the tiles go. *q* never goes under 64.
- What cards take is known from the columns that have them, as a share of the same columns without them. Given up, cards are no longer there to say what they take, so the share they took last stands for them: worked out afresh, cards given up in a forest would seem cheap, come back and be given up again, every few seconds. Before any column with cards is made, they are taken to add what they add in the default world (0.9 times a column's GPU memory and 1.4 times its CPU memory).
- All levels give the same, because each level takes about as many tiles as any other. Making only the far levels coarser was tried first: to save a third of the memory it made the horizon three times coarser.
- Pressure rises at once. It is let off one step every 3 seconds, and only when the tiles would then take three quarters of the budget at most, so it does not go up and down.
- Behind a moving camera some tile columns are kept for a while. If the tiles take more than the whole budget because of them, pressure rises a step too.
- When a level's ring gets smaller (by pressure, a lower resolution or a shorter view distance), the columns outside it are let go at once.
- The statistics line says "coarser to fit the memory (step *n*)" then.
- At the least detail there is, a view to 4 km takes about 12 MB of each. A smaller budget than that cannot be kept: level 1 has to reach past the chunks.

**When the light textures are full**
- The light and colour of the tiles live in textures of a fixed size, called pages: 16 MB each on phones, 32 MB on computers, half of it light and half colour. One is always there. Another is added when the tiles need it, up to 3 on phones and 4 on computers, and given back when it is empty.
  - At a phone's default detail, with a 3D picture 720 pixels high, the default world needs about 15 MB, forests of real trees 15–18 MB, and a phone adds its second page. So it does at its full resolution (1,080 high: 17 MB). At the resolution it picks itself, about 430 high on the phone benchmark, 8 MB fit in one.
- A tile column whose tiles find no room in any page is not shown at all. The coarser level goes on covering its place, so the terrain there is coarser, not missing.
- The column is made again later, once that much room is free, waiting longer after each failed try (8 seconds, then 16, up to 2 minutes).
- The statistics line counts these columns: "… coarser for lack of memory".
- Before, such a column showed the tiles that fitted, counted as made, and left a hole where the others belonged.

### Exact tiles: the real voxels near the player

The tile columns of the nearest levels are made a second time, from the real chunks: what the generator makes there, with your edits (`lodMakeExact` in `src/lod/lod.cpp`). Their blocks are shrunk as those of edited chunks are (see *Your edits* above), so the tiles show what the chunks would: overhangs, the mouths of caves, sand that slid, every hole dug and everything built. A column shows the generator's tiles first; its exact tiles take their place a few seconds later.

- **Which levels.** Level 1 on phones, levels 1 and 2 on computers (`LodManager::setExactLevels`). Each level costs three to four times the one before (see the table below). Level 3 made exact is no closer to the real voxels than its generator's tiles, so it is left out.
- **Which chunks.** Every chunk is made whole (`World::realCells`: as the world holds it where it is loaded or edited, else by the generator), so every chunk left out saves work. `LodExactList` finds them as it goes:
  - First, in each column of chunks of the tile, from as deep as anything there can be open up to the tile's highest cell. *As deep* is the lowest ground in the column of chunks and a cell around it, less as deep as overhangs can open the ground there. The lowest ground comes from the grid (where a house is dug in) and from the generator's heights (where a cliff drops beside it, down to its foot).
  - Overhangs are noise added to the ground only near its surface, so how deep they open it has a bound: 23 blocks in the default world, 37 in amplified mountains (`WorldGen::overhangReach`). In one column of chunks it is less, by the least value of that noise there and the most mountainous column (`WorldGen::overhangDepth`).
  - Caves begin 7 blocks under the surface. Their mouths open in cliffs and where overhangs open the ground, both inside the chunks taken; what is seen through a mouth goes as deep as the chunks taken go (see the limits below).
  - Edited chunks of the tile and of its pad are all taken.
  - Then the real voxels bring in more. A chunk with matter in its top layer brings in the one over it: the thin top of a crown, which the grid left out, or a roof. A chunk brought in that way, with matter at a side, brings in the one beside it.
  - The first rule took the whole bound under the grid's lowest ground everywhere. The depth for each column of chunks takes 21–27% fewer chunks at levels 1 and 2 (15–17% at level 3), and a fifth to a third less work.
- **Heights worked out once for each column of chunks.** The generator works out the heights, biomes and noise of 34 × 34 columns for every chunk: its own and one around. The chunks of an exact tile share them, once for each column of chunks (`WorldGen::chunkColumns`). The chunks come out the same: the unit test makes three columns of chunks both ways, from under the ground to over it.
- **In batches, never in the way.** A column is made in batches of 50 ms on a worker, at the lowest priority. Between batches it hands its worker on. Exact columns have job slots of their own, one fewer than the generator's columns have (at least one), and none while more than 8 of the generator's columns wait (at the start, after a jump, when the levels move). Columns already begun come first, then those in view, then the rest, the nearest first in each.
- **Half a core on phones.** On phones the batches may take half a core, in processor time, on average over a few seconds (`LodManager::setExactShare`). Processor time, not the time that passed: with other threads on the same core a batch lasts longer than it works.
- **Edits.** A column is made exact again 3 seconds after the last edit in it, and shows its earlier exact tiles until then.
- **Seams.** An exact tile can differ at its sides from what its neighbour expected there: the neighbour's pad came from the generator. So the faces at the sides of an exact column are drawn as they are toward another level, and no gap opens.
- **No room.** Exact tiles that find no room in the light textures are let go: the column is made again by the generator, and is not made exact again for a minute.

What it changes, against the real voxels, in the nine scenes from six directions (`TRIVOX_LOD_EXACT=1 TRIVOX_TEST_ONLY=lodscenes build/trivox_tests`: levels 1 to 3 made from the real chunks), in how much less or more error than the generator's tiles:

| Level | Outline (cover) | Colour | Rays that pass (leak) |
|---|---|---|---|
| 1 | 1–14% less | 9–31% less | 2–35% fewer |
| 2 | 0–2% less | 4–9% less | 2–12% fewer |
| 3 | 1–3% more | the same (±1%) | 3–15% fewer |

- Open land gains most: plains and savanna have a third less colour error and leak at level 1, the default world a fifth less colour error. Forests gain least (9–16% in colour): their trees were already the generator's own.
- At level 3 the ground counted block by block, as edited chunks count it, has a little more outline error than the generator's heights.

What it costs, on one thread (`TRIVOX_TEST_ONLY=lodexact build/trivox_tests`: four tile columns around the origin, the default world, generated and meshed without light):

| Level | Generator's tile column | Exact tile column (chunks + laid over + mesh) | Chunks | With the first rule |
|---|---|---|---|---|
| 1 | 61 ms | 191 ms (114 + 41 + 36) | 34 | 237 ms, 44 chunks |
| 2 | 50 ms | 616 ms (446 + 149 + 22) | 137 | 763 ms, 176 chunks |
| 3 | 61 ms | 2,314 ms (1,700 + 597 + 18) | 583 | 2,820 ms, 699 chunks |

- A generator's column costs about the same at every level. An exact one costs about 3 times as much at level 1, 12 times at level 2 and 35–50 times at level 3, in each of the four worlds measured (the default world, taiga, mountains and amplified mountains).
- *Quads.* An exact tile column at level 1 has 15–36% more quads than the generator's (10,674 against 8,983 in the default world, 4,825 against 3,543 in mountains). Its face cells are only 9–13% more. Three quarters of the extra quads are bare ground. Where the ground is steep, the real blocks show stone (about 550 more cells of stone show in a tile column; the generator's tiles show dirt there). Stone reflects otherwise than the dirt around it, so their faces do not merge into one quad. And the steps of the real ground have a quarter more side than the generator's smooth heights give, in smaller pieces.
- *Walking*, at a phone's default (a 3D picture 432 pixels high, where level 1 reaches 256 blocks), 13 blocks a second for 150 seconds, looking ahead, on the 4-core machine the other measurements here come from. Its cores are about three times as fast as a phone's, so half a phone's core is a sixth of one here (`TRIVOX_LOD_EXACT_SHARE=0.167`):
  - With no limit, exact columns took 0.17 of a core here: half of a phone's core, if a phone's core is three times slower. At most 3 columns waited to be made exact.
  - With half a phone's core (0.167 here) they took 0.16. 4 to 7 columns waited (2 to 5 of them in view). At the 0.6 columns a second the walk needs, that is about 8 seconds behind. The last ones were made 16 seconds after the walk stopped.
  - So a phone needs about half a core to keep up, the limit set for it; at the limit, the exact tiles come a few seconds late.
- *Memory*, at a phone's settings in a 3D picture 720 pixels high: 40 MB of GPU memory instead of 38, 31 MB of CPU memory instead of 30, and 7% more quads drawn (171k against 160k). Light and colour need 16.1 MB instead of 15.4, so the phone adds its second page. After a walk of 650 tile columns the budget was one step further than without exact tiles (step 3 against 2): coarse voxels looked 9.3 pixels big instead of 8.5. At the resolution a phone picks itself (432 pixels high), a walk ended at 36 MB and 25 MB, no step coarser.
- *Frame time*, on the phone-sized benchmark (`tests/bench/phone.sh`; see *What it costs* under [How it is checked](#how-it-is-checked)), with exact tiles and without, four runs each, taking turns. 5–8% more distant quads are drawn (220k against 209k along the ground at full resolution). At full resolution the frames took 4–12% longer. At 70% and 50% they ranged from 7% faster to 9% slower, about as much as the view with no distant terrain in it varied between the two sets of runs (−7% to +4%). Against the build from before the rewrite, at a phone's default, the frames are as fast or faster: see there.
- **Why not a faster generator for areas.** A generator that makes a whole area at once, instead of chunk by chunk, was planned. What chunks of one column share, their heights, is shared now. The rest is the work of each block (terrain, caves, materials) or tied to a chunk's own edges (trees, structures, settling sand), and nine places in the generator depend on them. What is left to gain is 5–10%, for a risk to the real world's output.

**Known limits of exact tiles**
- A cave seen through its mouth ends where the chunks taken end.
- What the generator leaves hanging on nothing (rock cut free by a cave) falls when its chunk is loaded. In the exact tiles of a chunk not loaded it hangs where the generator put it, as in the generator's tiles.
- They shrink by the same rules as the generator's tiles: a thin thing is drawn as a whole cell, unless it is drawn as crossed cards (below).
- In multiplayer, the edits shown are those this game has.

### Crossed cards: trees near the player

A crown is mostly air, with leaves all over its outline. The outline rule keeps a cell of it as a whole cube, so near distant trees were stacks of cubes: pines without their points, round crowns boxy, every tree fatter than it is. Near the player, the cells that hold leaves or the wood of trees are drawn as **crossed cards** instead (`CoarseGrid::cards`, `meshLodTile`).

- **What a card is.** Three squares through the middle of the cell, one across each axis. Each is cut out as the cell's real outline seen along that axis, in 4 × 4 parts (`OutlineCells::masks4`). Where the outline rule kept the cell, its cards take the place of its cube. Where it did not (a cell a crown only reaches into), the cards show what the cube left out.
- **Which cells.** Those that hold leaves or the wood of trees (bark, log ends: `OutlineCells::cardable`), whether the outline rule kept them or not. Not a cell that is ground or a structure's, or a tree's cell that is whole from every side: a cube shows those as they are. Sand left on a slope, a stone or a plank wall stay cubes: on a beach, cards of sand stood inside the ground and showed as black specks.
- **Which levels.** Levels 1 to 3, the default on phones too since 11 December 2026 (before it, none on phones: on the phone benchmark, cards on level 1 alone took up to a tenth more time per frame; see *With crossed cards* under [How it is checked](#how-it-is-checked)). *Distant trees* in Settings > Graphics picks blocks, cards on the nearest level, or on the nearest three (`LodManager::setCardLevels`; `TRIVOX_LOD_CARDS=<levels>` sets another number whatever the setting, 0 for none). Farther away a tree is smaller than a cell. Cards are made the same way in the generator's tiles and in exact tiles, and not at all for a level drawn without them.
- **Drawing.** Cards are a pass of their own: the flat shader with a cut-out (a pixel whose part of the outline is empty is discarded), seen and lit from either side. Each face cell of a card has two texels: the light of the side facing along the axis with the cell's colour, then the light of the other side with the cut-out. Cards side by side in one slice merge into one quad, as other faces do.
- **Light.** A card is lit from inside its own cell: its sun and sky rays start a quarter of a cell in front of it and pass through its own cell. It takes the light in full, not the share a cube of leaves takes (see *Leaves* under *Light* above): its holes are real, and the crown's shade shows in the cards deeper in. Beside the same taiga in real voxels, seen from near, a forest of cards was 28% darker with the shares of a cube, and is within 0–8% in full.
- **Memory.** Cards are what the memory budget gives up first (see *A memory budget* above). In the game, the taiga seen from far (`tests/lodcompare.sh`: 1280×720, Medium, to 4 km) takes 59 MB of GPU memory and 53 MB of CPU memory with cards, against 46 MB and 35 MB without; the village 44 MB and 40 MB, against 38 MB and 32 MB.

What they change, against the real voxels, in the nine scenes from six directions (`TRIVOX_LOD_CARDS=1 TRIVOX_TEST_ONLY=lodscenes build/trivox_tests`), as the outline's error (cover) without cards → with them:

| Scene | 2-block cells | 4-block cells | 8-block cells |
|---|---|---|---|
| Taiga | 0.0074 → 0.0025 | 0.0087 → 0.0051 | 0.0134 → 0.0110 |
| Forest | 0.0076 → 0.0027 | 0.0097 → 0.0051 | 0.0150 → 0.0100 |
| Jungle | 0.0121 → 0.0039 | 0.0175 → 0.0092 | 0.0248 → 0.0177 |
| Birch forest | 0.0124 → 0.0040 | 0.0138 → 0.0080 | 0.0192 → 0.0156 |
| Swamp | 0.0086 → 0.0032 | 0.0105 → 0.0054 | 0.0160 → 0.0120 |
| Plains | 0.0044 → 0.0020 | 0.0062 → 0.0036 | 0.0115 → 0.0085 |
| Savanna | 0.0040 → 0.0021 | 0.0055 → 0.0031 | 0.0097 → 0.0075 |
| Mountains | 0.0067 → 0.0025 | 0.0069 → 0.0042 | 0.0122 → 0.0098 |
| Mixed (default world) | 0.0061 → 0.0024 | 0.0083 → 0.0044 | 0.0143 → 0.0099 |

- The outline's error falls by half to two thirds with 2-block cells, by two fifths to a half with 4-block cells and by a fifth to a third with 8-block cells. In taiga, forest and jungle it is 7–11% of what it was before the rewrite with 2-block cells and 15–18% with 4-block cells (see the tables under *How it is checked*). The plan asked for a quarter.
- Rays that stop before the real thing (*early*) fall four- to tenfold with 2-block cells in the forests (taiga: 6.5% → 1.1%) and two- to threefold in open land. The colour's error falls by a fifth to two fifths with 2-block cells, and by up to a fifth with 8-block cells.
- More rays pass where real leaves are (*leak*) with 2- and 4-block cells: taiga 1.1% → 1.9% and 2.2% → 2.9%, jungle 1.5% → 3.0% and 1.9% → 5.2%. A ray that grazes a corner of a cell can pass it without crossing any of the three cards. With 8-block cells fewer pass (taiga 3.1% → 0.6%, birch forest 9.3% → 1.5%).

What they cost, per tile column, on one thread (`TRIVOX_TEST_ONLY=lodtime build/trivox_tests`, which meshes and lights each column of levels 1 to 3 with cards as well):

| Level | Default world: mesh + light | Quads (of cards) | Light texels | GPU / CPU memory | Taiga: GPU / CPU memory |
|---|---|---|---|---|---|
| 1 | 29 → 36 ms | 8,983 → 9,650 (6,147) | 21,329 → 43,448 | +43% / +104% | +52% / +136% |
| 2 | 20 → 25 ms | 6,572 → 5,894 (3,316) | 16,995 → 34,757 | +35% / +105% | +53% / +152% |
| 3 | 15 → 17 ms | 4,423 → 4,740 (1,926) | 14,656 → 25,952 | +39% / +77% | +66% / +144% |

- A tile column takes about as many quads as before: the cards replace cubes with up to five faces each. Their face cells take two texels each, so the light texels about double, and the CPU memory with them (the light is kept for when the sun moves on).
- Jungle takes the most: +51–57% of GPU memory and +122–163% of CPU memory at levels 1–3. Plains take the least: +9–17% and +16–25%.
- Generating a column takes 3–6% longer with cards at level 1 and 0–2% longer at levels 2 and 3 (the "generated" lines of `lodtime`): the cards are worked out from the outlines the outline rule needs anyway.
- **On phones.** By the phones' compilers (`tests/shaderstats`) a pixel of a card costs 180 instructions on an Adreno 630, 4.0 cycles on a Mali-G52 and 1.75 on a Mali-G57: 1.1–1.2 times a pixel of the flat shader (149, 3.3 and 1.6), for the cut-out. A corner costs 7% more on the Adreno (362 instructions against 339) and the same on Mali (12 + 12 and 9 + 9 cycles). What costs more is that there are more of them, side by side and one behind another, and that a pixel discarded by the cut-out keeps a phone from skipping what is behind it. On the phone benchmark, cards on level 1 took 9–11% more time per frame in two of the four views (see *With crossed cards* under [How it is checked](#how-it-is-checked)), against 5% allowed. So phones drew trees as blocks by default until 11 December 2026, when every setting started at its best looking one.

### Drawing it cheaply

A tile column holds about 4,000–9,000 quads, up to 11,500 in jungle (greedy meshing, the same 16-byte quads as chunks). Drawing every quad of every tile in range would cost more than it needs to, so each draw takes only what can show.

- **Grouped quads.** A tile's quads are sorted into 96 groups: 6 face directions × seam or not × 8 eighths. Each frame, every tile is drawn in one call per pass. It takes only the groups that can show:
  - the eighths no finer terrain covers;
  - the eighths the view reaches. Each eighth is tested against the view by itself: most tiles in view are in view only in part;
  - the face directions that can face the camera. A +x face at *x* = X shows only when the camera's *x* > X, so about half the side faces and almost all bottoms drop out;
  - **seam faces** only where needed. Faces inside solid ground at the edge of an eighth are kept so no gap opens against a finer or coarser neighbour, but they are drawn only where the neighbour is at another level.
- **Layers.** Most of the land in view lies in eighths the camera is level with, where neither tops nor undersides can be left out as a group. So the tops and undersides of each group are kept in the order of their layers, with a small table of where each layer ends (`LodLayers` in `src/lod/lodmesh.h`). A draw takes the tops up to the camera's layer and the undersides above it.
- **A shader of its own.** Nearly all of distant terrain is drawn *flat*: each face of a coarse voxel has one colour, the average of what its block shows on that side (the top of grass green, its sides earth), stored with its light (`LodMesh::color`, 16 bits a face). A pixel of it reads two texels, its colour and its light, and is lit by the sun and the sky as the world shader lights a block: its highlight, how much it reflects of the sky by its angle, its fog and tone map. What depends on the angle is worked out per corner of a quad, where the camera's distance makes it the same over a few pixels.
  - Faces of different materials that reflect alike (soil, grass, sand and gravel; rock and snow; leaves and planks) merge into one quad, so a field of mixed ground is a few quads.
  - Blocks that glow keep the world shader, with their material, as chunks draw them. Water, ice and glass do too, after everything else.
  - A pixel of the flat shader costs 7–9% of what the world shader cost there on an Adreno 630, 6–8% on a Mali-G52 and 11–14% on a Mali-G57. Its corners cost what the world shader's did on Mali and a third more on the Adreno (see [Measurements](#measurements)).
- **Vertex pulling.** The quads are read from an integer texture (`kLodVS` in `src/gfx/shaders.cpp`). A list of up to 16 runs in a uniform array picks them, so the selection needs no extra draw calls and no copying. A vertex finds its run in halves, in 4 reads of the list (`kLodRunsVS`): a loop over the runs took up to 15, and was most of what a vertex of distant terrain cost on Mali, where each read of such a list is a read from memory.
- **Four vertices a quad.** A quad is drawn as a strip of two triangles (4 vertices), not as two separate triangles (6). That is a third fewer vertices to work out, for chunks and distant terrain alike. Which corner a vertex is comes from its number by arithmetic (`kStripVS`), not from a table, for the same reason.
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

- The unit tests run this on a taiga forest from two directions (`testLodFidelity`) and fail when distant terrain gets worse than the recorded numbers. Structures drawn as boxes are drawn as boxes here too.
- They run it with crossed cards as well (drawn as cards in the pictures too). With cards the outline's error must be less than without at levels 1–3, and at most a quarter of what it was before the rewrite at levels 1 and 2. In the generator's grids of that forest and in its exact tiles, every card must be of leaves or the wood of trees, in a cell that is open, kept or grown, each once and in the order of their cells; a grid made for a level without cards must have none and be the same otherwise.
- They also run it on bare ground, with half-cell tops and with whole cells. The half tops take about four tenths off the outline's error up to 8-block cells, and a quarter with 16-block cells:

  | Bare ground, cover | 2-block cells | 4-block cells | 8-block cells | 16-block cells |
  |---|---|---|---|---|
  | Half-cell tops | 0.0012 | 0.0019 | 0.0033 | 0.0058 |
  | Whole cells | 0.0018 | 0.0031 | 0.0054 | 0.0078 |
  | Whole cells, before the heights were taken half a block up and along the slope | — | 0.0033 | — | — |

  What is left is the width of a cell: a slope that rises a block at a time is drawn as one step per cell. Half tops do not halve the error, as hoped: at 4-block cells it is 58% of what it was. Rays that should hit the ground and pass it fall by half with 4-block cells (0.0017 against 0.0034 of them), by four tenths with 8- and 16-block cells and by a seventh with 2-block cells.
- `TRIVOX_TEST_ONLY=lodscenes build/trivox_tests` runs nine scenes from six directions. With `TRIVOX_LOD_OUT=<folder>` it also writes the pictures, and with `TRIVOX_LOD_CARDS=1` it draws crossed cards.

**Trees and houses at their places.** `lodTruths` in the unit tests makes the land of six biomes twice, as real chunks and as tiles, and checks levels 1–4 (`TRIVOX_TEST_ONLY=lodtruth build/trivox_tests` prints the counts):
- *Every tree is there.* Up to 4-block cells, every tree has a coarse voxel in its place. With 8-block cells, every tree whose crown is a cell wide has one, and at least half of the thin ones (birch, acacia, palm).
- *Nothing stands where nothing is.* All but a few in a thousand of the cells drawn as tree or house hold some of the real thing (a few in a hundred with 16-block cells).
- *Forests are as open as they are.* With 16-block cells, as many columns hold a canopy voxel (or lie under a structure's box) as the ground is covered seen from above (between 0.6 and 1.5 times).
- *Edited chunks show the same.* The same land handed over as edited chunks gives 99% of the generator's cells (97% with 16-block cells), little more, and no ground in the colour of leaves.
- *Every structure is there.* Each house, tower, ruin and well near the origin has cells at levels 1–3, unless it is smaller than half a cell's face, and one box at levels 4–6: over its ground plan to the rounding of an eighth of a cell, from the ground to its roof. Handed over as edited chunks, it stays as drawn, box and all (`lodStructures`).

`lodCrowns` checks the boxes that stand for trees in 16-block cells against grown trees of every kind: their area seen from three sides, and how much the two overlap.

**Exact tiles take every chunk that shows.** `testLodExact` in the unit tests (`TRIVOX_TEST_ONLY=lod` runs the distant terrain tests alone):
- It makes exact tiles in hills, amplified mountains and caves (overhangs half again and twice as deep), at levels 1 to 3. Each is drawn from four sides beside the same grid with two more chunks under every column of chunks taken and one more over it. They must look the same: a chunk left out that shows would differ. With `TRIVOX_EXACT_TILES=12` (81 tiles), 78 were the same to the pixel, and 3 differed in 1 to 3 rays of 100,000: caves seen through their mouths, which go deeper with more chunks. `TRIVOX_LOD_EXACT_PRINT=1` prints every tile.
- In a world, with a pillar built and a pit dug, an exact tile must equal, cell for cell, the chunks it was made from laid over the generator's grid: the loaded chunks as the world has them, the others as the generator makes them. The pillar stands in it and the pit is open; in the generator's tile neither shows.
- The chunks a column of chunks makes with the heights worked out once must equal those made the usual way.

In the game, the statistics line counts the exact columns, those still to make and what one costs. The test log's `lodstats` adds those in view and the work of all of them, in time passed and in processor time; `waitworld` in a test script waits for them too. `TRIVOX_LOD_EXACT=<levels>` sets how many levels are made exact (0: none), and `TRIVOX_LOD_EXACT_SHARE=<share of a core>` the limit (0: none).

**The levels.**
- `testLod` in the unit tests checks, for every step of *q* and every step of pressure, that each level reaches past the one inside it and level 1 past the chunks. It also checks that a size between two steps does not move the levels, that the least detail still reaches 256 km within 20 levels, that less budget never makes anything finer, and how the levels follow an automatic resolution.
- `lodcover` in a test script takes 6,048 places on the ground around the camera, out to the view distance, and fails unless each is drawn by one level and no more. `tests/lod.txt` runs it on the ground, 400 m up and 2,500 m up, and on the ground again after *Distant trees* is switched to Blocks and back (the columns with cards are made again).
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
- It meshes a tile with crossed cards: a crown kept as a cube, leaves beside it, lava and water with cards in them. Without cards asked for there are none. With them, the crown's cube is gone and its cards are there, one across each axis its outline shows on, merged with the card beside them in their slice, never across slices; each face cell has its two texels, the second with the outline seen across that axis. What glows stays a cube, and so does water a card stands in.
- It checks that the memory budget gives up the cards first: with cards that do not fit, the first step of pressure takes them away and changes nothing else; the half tops go at the next step, and the levels get coarser only after that.
- It also meshes a tile with a house and a hall as boxes, a hill, a pond and a forest of trees much smaller than the cells. Each box gets a top and four sides, one quad in each eighth of the tile it reaches into, with a face cell per cell of a quad's size in the colours of its roof and walls; the tops of each eighth stay in the order of their layers, the boxes' among the ground's; the forest's colour is on the top cells and their sides, half of it where half the ground is covered, and none on the ground under the pond.

From six directions, as cover / leak, with the trees and structures of the generator and the ground's tops in half-cell steps (`TRIVOX_TEST_ONLY=lodscenes`):

| Scene | 2-block cells | 4-block cells | 8-block cells | 16-block cells |
|---|---|---|---|---|
| Taiga | 0.007 / 1% | 0.009 / 2% | 0.013 / 3% | 0.020 / 3% |
| Forest | 0.008 / 1% | 0.010 / 2% | 0.015 / 1% | 0.022 / 1% |
| Jungle | 0.012 / 1% | 0.018 / 2% | 0.025 / 2% | 0.035 / 3% |
| Birch forest | 0.012 / 1% | 0.014 / 5% | 0.019 / 9% | 0.025 / 4% |
| Swamp | 0.009 / 1% | 0.011 / 2% | 0.016 / 1% | 0.025 / 2% |
| Plains | 0.004 / 1% | 0.006 / 1% | 0.011 / 1% | 0.017 / 1% |
| Savanna | 0.004 / 1% | 0.005 / 1% | 0.010 / 2% | 0.015 / 2% |
| Mountains | 0.007 / 1% | 0.007 / 1% | 0.012 / 3% | 0.022 / 5% |
| Mixed (default world) | 0.006 / 1% | 0.008 / 1% | 0.014 / 1% | 0.020 / 1% |

Before the tops of the ground were in half-cell steps (whole cells, the heights not yet taken where the blocks' surface is) the open land was a quarter to a third worse: plains 0.006, 0.007, 0.013 and 0.019, savanna 0.005, 0.006, 0.011 and 0.017, the default world 0.007, 0.009, 0.015 and 0.022.

Before trees and structures were the generator's own (a cell was a tree when more than half of it was; no structures):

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

- *Making a tile column*, on one thread (`TRIVOX_TEST_ONLY=lodtime build/trivox_tests`), in the default world and in a taiga forest, with the tops of the ground in half-cell steps and houses as boxes from level 4:

  | Level | Default world: ms (generate + mesh + light) | Quads | Taiga: ms (generate + mesh + light) | Quads |
  |---|---|---|---|---|
  | 1 | 57 (25 + 13 + 19) | 8,983 | 52 (24 + 12 + 17) | 9,015 |
  | 2 | 46 (27 + 8 + 11) | 6,572 | 46 (27 + 8 + 11) | 7,443 |
  | 3 | 51 (38 + 6 + 8) | 4,423 | 68 (54 + 6 + 8) | 6,189 |
  | 4 | 36 (25 + 6 + 6) | 5,095 | 40 (28 + 6 + 6) | 7,279 |
  | 5 | 26 (17 + 5 + 4) | 3,492 | 27 (17 + 5 + 5) | 3,494 |
  | 6 | 31 (21 + 5 + 5) | 4,503 | 32 (22 + 5 + 4) | 4,479 |

  The same tests with whole cells and houses as cells to level 4, measured right before on the same machine (the step's flat shader already in): 50, 44, 48, 45, 24 and 27 ms with 8,148, 5,763, 3,798, 4,113, 2,624 and 2,916 quads in the default world. So all six levels take 4% longer (248 ms against 238): the half tops cost a tenth more at most levels, and level 4 got a fifth faster, because houses are no longer built there block by block. The half tops take 10–15% more quads at levels 1–3 and a third to a half more at levels 5 and 6, where the flat shader had merged the most. (The numbers in this section were measured at different times on a shared machine: compare within a table, not between tables.)

  Jungle costs the most: 59, 61, 103 and 40 ms at levels 1–4, with 10,000–12,200 quads a column.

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

- *In the game*, Medium detail to 4 km, 1280×720 at full resolution (`tests/lodcompare.sh`, chunks to 3). Medium there is what High was before detail went by pixels (*q* 197 against 192). Before the flat shader and half tops in brackets:

  | View | Tiles | Drawn | Quads drawn | GPU memory | CPU memory |
  |---|---|---|---|---|---|
  | Village | 556 (560) | 150 (154) | 229k (207k) | 34 MB (26 MB) | 30 MB (28 MB) |
  | Taiga | 569 (570) | 151 (152) | 268k (272k) | 42 MB (35 MB) | 33 MB (32 MB) |

  Beside the same views in real voxels, the near pictures differ by 8.8 (village) and 6.9 (taiga) on average, on a scale of 0 to 255. With the world shader and whole cells they differed by 11.4 and 10.7, and before distant terrain had the real trees and houses by 16.5 and 19.6. In the taiga the half tops cost no quads: what they add, the flat shader saves by merging faces that only differed in texture.
- *Memory by detail*, to 4 km in the default world (the spawn of seed 42), 3D picture 720 pixels high:

  | Distant detail | Levels | Tile columns | Tiles | GPU memory | CPU memory | Of that, light and colour |
  |---|---|---|---|---|---|---|
  | Low | 7 | 148 | 277 | 21 MB | 17 MB | 9 MB |
  | Medium | 6 | 256 | 477 | 38 MB | 30 MB | 15 MB |
  | High | 6 | 356 | 658 | 55 MB | 42 MB | 22 MB |
  | Ultra | 5 | 724 | 1,337 | 115 MB | 90 MB | 46 MB |

  - With the world shader and whole cells, when light alone took 2 bytes a face cell: 16 and 16 MB at Low, 29 and 28 at Medium, 41 and 40 at High, 86 and 86 at Ultra. The colour doubles what the light took. The rest grew by 2–8%: the half tops' quads, less what the flat shader saves by merging faces that only differed in texture.
  - A picture 1,080 high at High is the last row too (*q* 395): four times the GPU memory and three and a half times the CPU memory it took before detail went by pixels, when *q* was 192 on every screen (255 tile columns, 28 MB and 26 MB).
  - Farther costs little: from 3,000 m up at High in a picture 1,080 high, a view to 64 km takes 692 tile columns (77 MB and 55 MB), one to 256 km 988 (101 MB and 72 MB). With the world shader and whole cells that was 66 and 47 MB, and 98 and 64 MB. The colour adds as much as the light took, but the flat shader merges far land into fewer quads: a third fewer are drawn (269k against 370k to 64 km, 398k against 615k to 256 km).
- *Memory in forests*, to 4 km, 3D picture 720 pixels high, GPU and CPU. In brackets: with the world shader and whole cells.

  | World | Phone (Medium, 64 MB and 48 MB allowed) | Computer (High) | Before detail went by pixels (one detail for both) |
  |---|---|---|---|
  | Default | 38 MB and 30 MB (29 and 28) | 55 MB and 42 MB (41 and 40) | 27 MB and 26 MB |
  | All taiga | 40 MB and 29 MB at pressure step 2 (42 and 33) | 72 MB and 50 MB (59 and 47) | 39 MB and 31 MB |
  | All jungle | 49 MB and 32 MB at pressure step 4 (43 and 32, two steps coarser) | 99 MB and 62 MB (79 and 60) | 52 MB and 39 MB |

  - In forest the phone's budget is at work: the tiles as set would take more than 85% of the memory allowed, by the governor's reckoning. The levels past the second lose their half tops (the first step), and every level gets coarser by the steps after it: in taiga coarse voxels look 8.5 pixels big instead of 7.8, in jungle 10.1 (9.3 with whole cells). No tile column is left coarser for lack of room in the light pages.
  - A phone at full resolution (2,400×1,080) is at pressure step 4 in the default world as well: 10.8 pixels, 40 MB and 33 MB (with whole cells two steps coarser: 9.9 pixels, 38 MB and 37 MB).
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
- *On a phone-sized screen, with the flat shader and half tops*: the same benchmark with a phone's pages of light as well (`TRIVOX_LOD_ROWS=4096 TRIVOX_LOD_PAGES=3 LODDETAIL=1 TRIVOX_LOD_BUDGET_MB=64,48 tests/bench/phone.sh`), against the build before (the world shader, whole cells), six runs each, taking turns. In ms a frame, the middle run of the six. The machine was slower than for the table above, and the same view differs by up to a fifth from run to run:

  | View | 3D resolution 100% | 70% | 50% | Automatic (40% here) |
  |---|---|---|---|---|
  | Looking wide | 274 → 251 | 209 → 208 | 148 → 141 | 122 → 113 |
  | Looking down | 118 → 115 | 80 → 81 | 52 → 53 | 45 → 44 |
  | Along the ground | 302 → 279 | 240 → 235 | 169 → 194 | 146 → 149 |
  | Over the lake | 369 → 388 | 271 → 286 | 187 → 198 | 161 → 159 |

  - At a phone's default (Automatic) and at full resolution it is as fast or faster. At 50% two views take 6–15% longer. Mesa's llvmpipe shades vertices on one thread and pixels on all four, so it weighs corners far more than a phone does, and the half tops add quads (165k against 153k along the ground at 50%). By the phones' compilers a corner costs on Mali what it did (see below), so a phone should not be slower there; a phone is the last word.
  - Memory: light and colour take 4 bytes a face cell, where light alone took 2. At 70% that is 38 MB and 30 MB (29 MB and 28 MB before), at the same detail. At 100% the budget takes away the half tops of the levels past the second and makes every level three steps coarser: a coarse voxel looks 10.8 pixels big, against 9.9 before (40 MB and 33 MB).
- *On a phone-sized screen, with exact tiles, against the build from before the rewrite* (62ea6da): the same benchmark with a phone's settings (Medium, exact tiles at level 1, a phone's memory budget and pages), the two builds taking turns. Auto comes down to 40% on this machine, its lowest, so the views were timed at a fixed 40%, each once its light had settled. In ms a frame, the middle of four rounds (two with distant terrain off); in brackets, the middle of the rounds' differences:

  | View | Distant terrain on: before → now | Off: before → now |
  |---|---|---|
  | Looking wide | 116 → 107 (−7%) | 91 → 89 (−2%) |
  | Looking down | 46 → 41 (−7%) | 42 → 38 (−10%) |
  | Along the ground | 139 → 139 (+6%) | 111 → 106 (−5%) |
  | Over the lake | 165 → 156 (−3%) | 116 → 117 (+2%) |

  - The chunks alone are faster: a quad is drawn as a strip of 4 corners, where it took 6.
  - Along the ground the new distant terrain costs more than the old, and the frame is about as fast as before: from 3% faster to 9% slower in three rounds (3% slower in the middle one), and 23% slower in a fourth in which everything ran slower (a tile column took 75 ms to make instead of 65). Held for 30 seconds, that view kept the thread that drives the drawing (it also shades the corners in llvmpipe) as busy in both builds, 0.82 of a core, and the four threads that shade pixels a little less busy than before.
  - Timed as the benchmark did until now, as soon as the tiles were made after Auto was switched on, the views found the distant terrain still made for the bigger picture Auto starts from (296 tile columns instead of 148), with its replacements being made: 12% slower than before looking wide and 17% along the ground. The old build's distant terrain did not follow the resolution, so it was not affected. The benchmark now waits 30 seconds for Auto and the levels to settle. The *Automatic* columns of the two tables above were timed the old way.
- *With crossed cards*: the same benchmark (a phone's settings, exact tiles at level 1, a fixed 40%, each view timed once its light had settled), the same build with cards on level 1 and without, three rounds taking turns. In ms a frame, the middle of three; in brackets, the middle of the rounds' differences:

  | View | No cards → cards on level 1 | Distant quads drawn |
  |---|---|---|
  | Looking wide | 100 → 103 (+0%) | 80,767 → 81,508 |
  | Looking down | 37 → 39 (+9%) | none |
  | Along the ground | 130 → 131 (+1%) | 120,774 → 134,702 |
  | Over the lake | 137 → 150 (+11%) | 131,764 → 161,968 |

  - Over the lake the cards of the forest beyond add 23% to the quads drawn, and the frame takes 11% longer. Looking down no distant terrain is drawn: the time goes to the cards' light, worked out while the view was timed (402,000–521,000 texels against 255,000–328,000), on the four cores llvmpipe draws with. A phone lights on cores of its own and should lose less there; elsewhere it should lose as much or more, as a pixel the cut-out discards keeps it from skipping what lies behind (see *On phones* under [Crossed cards](#crossed-cards-trees-near-the-player)).
  - The plan allowed 5%. So phones drew trees as blocks (*Distant trees* on Blocks) until 11 December 2026, and computers kept cards on levels 1 to 3.
  - With cards off, as phones now have them, against the build before the cards: the same benchmark, six rounds taking turns. The two drew the same distant quads and the same chunks in every view. In the middle of the rounds' differences: along the ground +2%, over the lake −4%, looking down 0%. Looking wide it was 7–22% slower in all six rounds (+10% in the middle). That view timed alone, four rounds taking turns, was 3% faster (99–113 ms against 103–133), and as fast with distant terrain off (80–99 ms in both). With cards off, nothing they add runs while a frame is drawn.
- *With the chunks out to the render distance* (10 December 2026; see *Eighths of a tile* under [What replaced it](#what-replaced-it)): the same benchmark (a phone's settings, cards off, a fixed 40%, each view timed once its light had settled), the build before against this one, with the render distance set before the world is made. In ms a frame, the middle of the rounds (seven for the build before and for 4, three for 5 and 3); in brackets, the middle of the rounds' differences from the build before; then the chunks drawn in the view:

  | View | Before, at 5 | Now at 5 | Now at 4 | Now at 3 |
  |---|---|---|---|---|
  | Looking wide | 116, 16 chunks | 129 (+7%), 49 | 122 (+1%), 32 | 111 (−9%), 16 |
  | Looking down | 44, 12 | 49 (−1%), 13 | 48 (+0%), 12 | 46 (−7%), 12 |
  | Along the ground | 132, 43 | 141 (+5%), 63 | 134 (+1%), 43 | 120 (−13%), 33 |
  | Over the lake | 154, 19 | 166 (+8%), 36 | 151 (+4%), 28 | 138 (−10%), 19 |

  - Before, a chunk was drawn once its six neighbours were there, and the world loaded none past the render distance, so the outermost ring was never drawn: at 5, chunks reached about 3 chunks out. Now 5 draws up to three times the chunks, and the frame takes 5–8% longer in three views of four.
  - Phones must be no slower at their default than before. So they start at 4 now: it draws as many chunks as 5 did before or more (twice as many looking wide), and its frames took as long, within the tenth a round varies by. A phone still on the old default, 5, moves to 4 (`Settings::load`); a distance chosen otherwise is kept. Computers stay at 5.
  - The world loads as many columns of chunks as before (80 at 5, against 81 in a circle), but meshes the chunks at the edge too: in the benchmark's world 310 chunks have something to draw, against 168. That costs once, while they load, not in every frame.
- *Shading it* (`tests/shaderstats`, see [phone-performance.md](phone-performance.md); `STAGE=vertex` gives the vertex shaders):

  | | Adreno 630 | Mali-G52 | Mali-G57 |
  |---|---|---|---|
  | A pixel, flat shader | 150 instructions | 3.3 cycles | 1.6 cycles |
  | A pixel before: one texture's path through the world shader | 1,680–2,060 instructions | 43–52 cycles | 12–15 cycles |
  | A corner, flat shader | 339 instructions | 12 + 12 cycles | 9 + 9 cycles |
  | A corner before | 252 instructions | 10 + 14 cycles | 5 + 12 cycles |
  | A pixel of a crossed card | 180 instructions | 4.0 cycles | 1.75 cycles |
  | A corner of a crossed card | 362 instructions | 12 + 12 cycles | 9 + 9 cycles |

  - A pixel costs 7–9%, 6–8% and 11–14% of what it did. The corners cost as much as before on Mali (its two numbers: the vertex shader's two parts) and a third more on the Adreno, where the reflection is worked out.
  - The flat shader's corners first cost 396 instructions, 17 + 21 and 13 + 18 cycles: the search for a quad's run (see *Vertex pulling* above) and two tables. Where a quad is one or two pixels big, as far away and at a phone's low resolutions, the corners are most of what distant terrain costs (a corner is shaded for every quad drawn, a pixel only where one shows), and on a Mali-G57 the flat shader then cost more than the world shader had. The chunks' vertex shader lost its table too: 119 to 114 instructions, 9 to 8 and 7 to 6 cycles.

**In the game.** `tests/lodcompare.sh` draws four views with chunks ending 3 chunks from the camera, so everything beyond is distant terrain: a village (houses, a well, a tower, and a small house built by hand with walls one block thick) and a taiga forest, each from near and from far. The two near views are drawn again with chunks out to 12, and each pair is written side by side with how much it differs. `BEFORE=<folder of an earlier run>` also puts each view beside that run's.
- Where the chunks end differed from run to run until 10 December 2026. A chunk was drawn once its six neighbours were there, and the world loaded none past the render distance, so after a jump the outermost ring of chunks was not drawn, and distant terrain showed there instead; chunks still loaded around the place the camera came from could be those neighbours. In the taiga view with chunks out to 3, 24 to 60 chunks had something to draw in different runs, before the rewrite as well (31 and 32), and the light meter, reading another scene, set the exposure up to 15% apart. Now a chunk at the edge is drawn without the neighbours that will not come (see *Eighths of a tile* above), and the chunks end at the render distance whatever was loaded before: 124 chunks in the taiga view and 131 in the village's, in each of two runs, against 60 and 42 in the build before. Near trees that the build before drew as distant terrain stand there as real voxels.

**A full light texture.** `TRIVOX_LOD_ROWS=1500 build/trivox --test tests/lod.txt` runs with a single page of light far too small: 1,500 rows of 1,024 face cells, 6 MB (light and colour) where the tiles ask for 22. Seven tenths of the tile columns find no room (250 of 356; the test log counts them as coarser for lack of memory). The pictures must show coarser terrain, and `lodcover` in the script must find no place undrawn and none drawn twice. A page too small for the coarsest level alone (300 rows) leaves the far rim open; a page in the game is never that small.

**Phone-sized pages.** `TRIVOX_LOD_ROWS=4096 TRIVOX_LOD_PAGES=3` gives a computer the pages a phone has. In a world of jungle alone (`create 42 0 biome=12` in a test script) the test log must then report 0 columns coarser for lack of memory, with the light and colour in two pages.
