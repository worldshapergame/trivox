# Buildings: the structures engine

In Trivox every civilization in history exists at once, in the same world. The structures engine is being built to
make any structure in any architectural style: any blend of styles, styles that never existed, and structures inside
structures. Each building fits where it stands, and it can be made from commands with the same power as world
generation. It comes in stages; this file says what each stage did and holds the measurements.

| Stage | What | State |
|---|---|---|
| 0 | Safety nets: the test land, the baselines, the picture tour | done |
| | New default settings for phones and computers ([docs/phone-performance.md](phone-performance.md#the-defaults-since-11-december-2026)) | done |
| | Colour any block: a hue wheel and triangle in the creative menu, blend modes, colours in commands and Lua (the engine's palette; what it costs: [docs/phone-performance.md](phone-performance.md#colours-on-blocks)) | done |
| 1 | Blocks bigger than a voxel: real-size models, sweeps, the slope fitter, the layer budget | next |
| 2 | Climbing, sitting, opening; today's houses fixed | |
| 3 | The builder's core: the spec, the plan, the rasterizer, the commit, the structure registry | |
| 4 | The inspector, a separate engine running in parallel | |
| 5 | Standing on the ground | |
| 6 | Shapes, wings and roofs | |
| 7 | Rooms, stairs and furniture | |
| 8 | Structures inside structures | |
| 9 | Styles as genomes | |
| 10, 11 | Classical (Greek and Roman), Chinese | |
| 12 | Blends, and styles that never existed | |
| 13 | Seeing it while you type | |
| 14 | Sun, climate and the land's materials | |
| 15 | Trees, and hard or soft ground | |
| 16 | On water | |
| 17 | High in the air | |
| 18 | Weathered surfaces: desert, overgrown, ocean | |
| 19 | Ruins and fire | |
| 20 | Every parameter in words; the builder's parts as tools | |
| 21 | Phones, playing together, finish | |

Then more styles, from the most influential down: Gothic, Islamic, Renaissance and Baroque, Indian, Modernist,
Byzantine, Romanesque, Japanese, Ancient Egyptian, Ancient Persian, Mesoamerican, Khmer, Andean, Sahel, Norse and
Slavic.

## The test land

Every later stage is tested on the same land: twelve patches in a flat world, each 160 blocks across and 192 blocks
apart, made by commands. The lines are in [tests/arch.txt](../tests/arch.txt) under `# patch NAME X Z`. The unit
tests read that file and run the same lines in a world of their own, so a line changed there changes both. The flat
world's ground is grass at y 12 whatever the seed (`create 42 4`).

| Patch | Middle (x z) | What it is | Checked |
|---|---|---|---|
| flat | 0 0 | grass at y 12 | the ground at y 12 all over |
| hill | 192 0 | a round hill 15 high, radius 40 | its top at 27; about 37° at its steepest |
| slope | 384 0 | 30° down to the south (a ramp of dirt made natural and smoothed), a plateau 36 high behind it | 27–33° over 40 blocks; the plateau at 48 |
| cliff | 576 0 | a wall of stone 20 high facing west, grass and dirt on top | stone all the way up the face; grass on top at 32 |
| sand | 0 -192 | sand 10 deep, a dune 8 high | sand from y 3 to 12; the dune's top at 20 |
| mud | 192 -192 | mud 8 deep | mud from y 5 to 12 |
| snow | 384 -192 | 4 blocks of snow on the grass | snow from y 13 to 16 |
| forest | 576 -192 | oaks and pines, 80% of the spots, seed 5 | 479 trees (at least 40) |
| pond | 0 -384 | a bowl 2 m (6 blocks) deep in the middle, shallow at its banks | 6 deep in the middle, 1–3 near the bank |
| lake | 192 -384 | 10 m (30 blocks) deep, in three steps of 10 | 30, 20 and 10 deep |
| shore | 384 -384 | a sea 12 deep to the south, a beach of sand going down into it | 12 deep out at sea, shallower on the beach, dry land to the north |
| river | 576 -384 | 5 deep, 13 wide, from one end of the patch to the other, banks smoothed | at least 4 deep along it, dry beside it |

The shapes that are made from where you look (`ramp`) are made looking north, in the tour and in the unit tests.

### Running it

```
TRIVOX_TEST_ONLY=arch ./build/trivox_tests      # the land, checked, and today's builder timed (part of the full run too)
./build/trivox --test tests/arch.txt --data DIR --shots DIR       # the pictures (add --gles for the phone path)
```

The tour makes the land, builds today's buildings on it (one under each `# site NAME X Y Z` line: X Y Z is the ground
there, the top of the water on water, which the unit tests check), takes a picture of each with
`view X Y Z YAW PITCH DISTANCE` (the eye that far from that block, looking at it), and prints what each cost the
game's main thread (`cmdstats`). Last it shows all the land from above, with distant terrain on. Distant terrain is
off while it builds: under software rendering it takes minutes to settle after every move.

## Baselines: today's builder

The numbers the new engine is measured against. Measured on 11 December 2026 at e6318ac plus the test land, in the
unit tests' world (no light, no meshing, no other players: the commands' own main-thread work), Release build, Intel
Xeon at 2.1 GHz, 4 cores. A command runs as the game runs it: what it does in the frame it is sent in, then 1.5 ms a
frame.

| Site | Blocks | Main thread | In the first frame | Frames after it | New states | New materials |
|---|---|---|---|---|---|---|
| flat_house | 3,128 | 2.3–5.5 ms | 1.9–2.3 ms | 1–2 | 26 | 12 |
| flat_tower | 2,628 | 2.7–4.7 ms | 2.2–3.0 ms | 1–2 | 3 | 1 |
| flat_ruin | 1,160 | 1.3–1.7 ms | 1.3–1.7 ms | 0–1 | 3 | 1 |
| flat_well | 574 | 1.9–2.2 ms | 1.9–2.2 ms | 1 | 3 | 1 |
| flat_hut (stilt hut) | 1,815 | 1.6–1.8 ms | 1.6–1.8 ms | 1 | 0 | 0 |
| hill_house | 3,021 | 2.0–2.9 ms | 1.9–2.0 ms | 1 | 0 | 0 |
| slope_house | 3,199 | 3.2–7.5 ms | 2.2–5.8 ms | 1–2 | 0 | 0 |
| cliff_tower | 1,831 | 3.2–4.8 ms | 2.3–3.4 ms | 1 | 3 | 2 |
| cliff_house | 7,731 | 3.6–4.9 ms | 1.9–2.5 ms | 2 | 1 | 0 |
| sand_house (desert) | 5,582 | 2.7–5.0 ms | 2.0–2.7 ms | 1–2 | 3 | 2 |
| mud_hut | 2,473 | 3.6–4.3 ms | 3.0–3.5 ms | 1 | 0 | 0 |
| snow_house (nordic) | 4,047 | 2.6–4.1 ms | 2.5–2.8 ms | 1–2 | 5 | 1 |
| forest_house | 4,244 | 3.9–5.5 ms | 3.0–3.7 ms | 1–2 | 0 | 0 |
| pond_hut | 2,299 | 2.6–4.7 ms | 2.3–3.0 ms | 1–2 | 2 | 0 |
| lake_house | 9,107 | 4.1–4.6 ms | 2.4–2.6 ms | 2 | 2 | 0 |
| shore_hut | 2,148 | 1.8 ms | 1.8 ms | 1 | 0 | 0 |
| river_house | 2,133 | 2.0–2.1 ms | 1.9–2.1 ms | 1 | 3 | 0 |

The ranges are three runs. New states and materials are those the building added to the block tables (in a fresh
run: `TRIVOX_TEST_ONLY=arch`).

- **Today's builder works out a whole building in the frame the command is sent in:** 1.3–5.8 ms here. A phone is
  about three times slower, so that is up to about 17 ms, a whole frame at 60 fps. The new engine works out buildings
  on worker threads and only puts the blocks in on the main thread, 1.5 ms a frame (Stage 3). No frame may be slower
  than today's.
- **Putting blocks in** costs the main thread about 0.8 ms per 10,000 blocks, whether the edit is an area (a `fill`:
  0.75–0.94 ms) or a list of blocks (a `flood` once it has found its water: 0.75–0.85 ms). A palace of 120 × 80
  blocks with two storeys is a few hundred thousand blocks: about 20–30 ms in all, over 15–20 frames.
- **The block tables** keep each different block state, material and turn for good (up to 2^24 of each). The 17
  buildings added 54 states and 20 materials in all, and no turns; the first house alone 26 and 12. Of the land, the
  forest added 1,458 states (its trees' blocks), the other patches 4 to 10 each. The world generator's own blocks
  make up the rest, added when it starts making chunks: 44 states, 38 materials and 1 turn before the first chunk,
  4,422, 82 and 4,492 at the end. Budget for the new engine: under 20,000 states per palace, weathering included (Stage 18).

### Phones and shaders

No shader changed in Stage 0. The baselines are the figures in [phone-performance.md](phone-performance.md) as of
e6318ac: "The whole world shader" (instructions and spills on the Adreno 630, Mali-G52 and G57) and "On the software
renderer" (frame times at 2400 × 1080). New texture patterns for the styles (Stages 10, 11 and 18) are measured
against them: within 10% per pixel of today's.

### Budgets

| | Phone (estimated, 3× slower) | Computer |
|---|---|---|
| A house generated | under 60 ms, on a worker | under 20 ms |
| A palace 120 × 80, 2 floors | under 1.5 s, on workers | under 0.5 s |
| Masses in the preview, per keystroke | under 15 ms | under 5 ms |
| Frame time while building | no slower than today | no slower than today |
| Block states added per palace | under 20,000 | under 20,000 |
| Memory while generating a palace | under 64 MB | under 256 MB |
| New texture patterns | per-pixel cost within 10% of today's (Mali, Adreno) | — |

## What today's builder gets wrong

Read from `src/gen/structures.cpp`, and seen in the tour's pictures. Stage 2 fixes the first part for the world's
houses; the new engine does none of it.

- **Ladders are decoration.** The player cannot climb, and every ladder hole is 1 × 1 block where the player is 1.8
  wide: upper floors, tower tops and stilt huts can only be reached by flying.
- **Chairs** are a stool and a back panel, 2 blocks tall; tables and beds are as small. **Doors** are empty gaps of
  3 × 7, and no block in the game can be used (opened, sat on, switched).
- **The chimney is misplaced** on houses whose ridge runs north–south (x and z swapped), and **a fireplace is built
  without a chimney** (a condition that is always true).
- **The basement is sealed:** there is no way down.
- **The steps from the door go down to the lowest ground under the house,** not to the ground in front of the door.
- **What it writes reaches only 4 blocks past the walls,** so cuts and fills on a slope can end in a step.
- **Nothing about the site matters:** the door faces a random side, or the one given; the sun, the slope's direction
  and trees play no part. On water it stands on stilts or digs its foundations down to the bottom (the 10 m lake
  house: 9,107 blocks, most of them foundation).
- **Five sets of materials,** one per biome style.
