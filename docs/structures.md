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

## Stage 1: blocks bigger than a voxel

Stage 1 comes in parts; this section grows with each.

### Real-size models

A model can have the size of the real thing: `game.model{cells = {w, h, d}, ...}`, drawn in its real 1/16 units
(0..16w, 0..16h, 0..16d). The base game has three: `dining_chair` (1.5 × 3 × 1.5), `dining_table` (4 × 2.5 × 2.5) and
`single_bed` (3 × 1.5 × 6). Today's one-voxel chair, table and bed stay for the old houses until Stage 2.

- **Stored as a block turn.** The registry keeps the model in the usual 0..16 cube, its longest side filling it,
  centred across and standing on the bottom, with its natural size (`ModelDef::natural`, the longest side in 1/16
  voxel). Placing it by hand or by command (`Registry::withNatural`) makes the block turn's size the natural size times
  the pad's or the command's (`sized 2`). It adds half a voxel of offset across a side that takes an even number of
  cells, so the block fills whole cells from the one it is placed in.
- From there it is any sized block: stored in pieces, one per cell it reaches (`blockPieces`), broken whole by
  holding, colliding with its real shape, lit, saved and shared in multiplayer as the block turn itself.
- **The limit** is a block turn's largest size, 1024/16 voxels (64); `game.model` refuses bigger.
  Bigger things are made of several blocks.
- `inspect` gives the size relative to the real one ("sized 2" is twice the real size).

### The layer budget

`Registry::fits(state, layer)` says whether a layer can join a cell. It cannot when the cell already has 4 layers, or
when its solid and a layer's there share any of the cell's 16³ small cells (`Registry::occupancy`: the solid as it is
drawn, turned and cut). Sheets with no inside (plants, panes of no thickness) fit with anything, and so do layers you
see through (glass, leaves, water: a lantern in a glass case).

- Placing inside by hand, `place ... inside`, a big block's pieces reaching into cells that hold something, and bodies
  taking a layer all ask it first. A piece that does not fit is left out (the pieces left close themselves).
- `withLayer` does not test it, and says so: world generation grows leaves around thin wood on purpose.

### Columns

`data/base/columns.lua` and `src/arch/columnfit.h`. Each order has one column block (`<order>_column`), and its capital
as a block of its own (`<order>_capital`). Building is done where blocks are placed or broken (`columnBuild`):

- **A stack** of column blocks of one order and material becomes one column as tall as the stack: the base at its foot,
  a shaft (`<order>_column_shaft_<k>_<n>`, made by `game.family` the first time that size is needed) and the capital
  with its top at the stack's top. One block alone is the base. A stack too short for base, capital and a shaft as long
  as the column is thick stays bases.
- **A square** of stacks k x k (any k up to 16) on the same foot and as tall as each other becomes one column k times
  as thick: the base and capital as one block of that size, the shaft made for it. The widest square is taken first.
- **The shaft** (Vitruvius III.3.12-13, IV.3.9, IV.7.2; Vignola's entasis): its top 5/6 of its foot up to 15 feet,
  less tapered as it gets taller (the Tuscan always 3/4); straight for its lower third, then narrowing on Vignola's
  curve; the apophyge and fillet at its top. Doric 20 flutes meeting in sharp arrises, Ionic, Corinthian and Composite
  24 with fillets, the Tuscan plain.
- **Breaking** one block builds again what is left (two columns, each with its capital, where a column breaks in
  the middle); holding breaks the whole column. The capital keeps the way it faced (the Ionic's volutes). A capital's
  offset (the half block that puts an even-width column's capital on the cells' corner) is in the frame of its turn,
  so it is turned back first: the capital sits on the shaft whichever way the blocks were placed.
- Tests: `TRIVOX_TEST_ONLY=columns` (each order's radius, flute count, taper and plinth, the abacus widths, merging,
  breaking, facing; a 2 x 2 Corinthian placed facing each of the four ways, its capital in all 8 of its cells with
  its middle on the column's axis). Pictures: `work/tours/columns5.txt` style tours (all five orders, 1 x 1 and 3 x 3).

### Mouldings

`data/base/profiles.lua` and `src/arch/profilefit.h`. The cornice (Vignola's Ionic), the moulding and the skirting each
have a block (`cornice`, `moulding`, `skirting`: profiles, so a line or curve of one still sweeps it), and two
corners as blocks of their own (`<kind>_corner`, `<kind>_inner_corner`). Building is done where blocks are placed or
broken (`profileBuild`), over the blocks of one kind and material standing upright, each facing the way it was placed:

- **A run**: the blocks in a line along the way they face across stay blocks of the moulding, end to end.
- **A square cross-section**: runs k high and k deep (any k up to 16), facing the same way, from the same start and as
  long as each other, become one moulding k times as big (`<kind>_run_<k>_<n>`, made by `game.family` the first time
  that size is needed; a run longer than 64 blocks goes on in another piece). The cornice's dentils are spread evenly
  over the run, as near six to a block of their size as whole dentils go.
- **A corner**: where a run's end (k x k x k blocks) has a run of the same size at a right angle beside it, the end
  becomes the corner, mitred as a mason or joiner cuts it: the runs meet on the plane halving the corner. Outside a
  building's corner (the other run behind the end, facing the way the end lies) a point is in the moulding where its
  distance out from the farther wall plane lies in the cross-section, d = max(x, z); inside a room's corner (the other
  run in front, facing back along this one) from the nearer, d = min(x, z). The outer cornice corner has one dentil
  on the corner, as wide on each face as the others; inside, the two rows of dentils meet. The corner's block may
  face either way: the corner comes out the same.
- **Breaking** one block builds again what is left (the blocks a big moulding was made of stay, as blocks of their
  own); holding breaks the whole piece. A big moulding leaves cells of its box empty: a block placed beside one of
  them still joins it.
- Tests: `TRIVOX_TEST_ONLY=mouldings` (the corners' shapes against the cross-section, runs of 1 and 2, a piece of 64
  and one of 6, breaking, outer and inner corners of 1 and 2 placed either way, building again changes nothing).
  Pictures: `work/tours/mouldings.txt` (the tour's `place X Y Z -z` puts a block against the wall on that side).

### Turned and sized

`src/arch/framed.h`. An arch, column or moulding block placed with a turn of the rotation pad other than upright
(any angle, upside down, on its side) or at a size other than its own becomes a framed builder (`<model>~f`). It is
drawn as the block it is, and builds with the others of its kind laid against it in the frame they share, not the
grid's:

- **Laying** (`framedPlace`). The first builder goes anywhere. Each next one is tapped onto a face of one laid
  before and goes in beside it, a step of its size along its own turned axes, whatever the angle. The face is the
  one the tap's line comes in by, so a slanting tap still picks the face it meets. The new builder's place is
  snapped to the group's lattice, so a long run does not drift.
- **Building** (`framedBuild`). The group (builders of one kind, turn, size and material, joined face to face along
  their axes) is built as the same builders upright in the grid would build, then turned and sized back into the
  world from the group's first cell: the same arch, column or moulding at any angle and size. The builders that
  went into it become markers (`<model>~m`, nothing drawn: the built pieces show them); the pieces are `<part>~b`.
  Builders that build nothing (a single line of moulding) stay as they are.
- **Growing it.** A builder tapped onto what was built goes in beside the builder that built that piece, on the
  side the tap comes in by. An arch built with one leg still short hangs that leg down past its builders: a tap on
  the side or underside of what hangs puts the next builder under the leg's last, and the arch builds again with
  the leg longer.
- **Breaking** a built piece takes out the builder nearest it, and the rest go back to builders and build again;
  holding breaks the whole build.
- Tests: `TRIVOX_TEST_ONLY=framed`. Arches upside down, tilted 30 degrees, twice the size, tilted and half as big
  again, and a Gothic leaning back 25 degrees and half as big again, laid as a player lays them: each agrees with
  the upright arch, turned and sized, in at least 99% of the points sampled (upside down and twice the size in
  all). Laid in another order they come out the same. The second leg is laid row by row after the arch built, by
  side and underside taps. Also breaking and laying again, a tilted column stacked, and a moulding upside down and
  tilted 20 degrees. Pictures: `work/tools/framed_tour.py` writes `work/tours/framed.txt` (six groups, every
  builder after the first placed by a tap) and the same builders in grid cells for an older build.

### Models of any detail

A model's polygons have no practical limit (`MAX_MODEL_POLYS` only guards against broken files). Above 16 polygons the
model, each turned or resized shape of it and the GPU light tracer's copy get a tree of boxes over them
(`src/world/polybvh.h`, median split, at most 24 deep), so a ray, a tap, a point test or a light sample meets only
the polygons near it. The tests check that the tree finds exactly what testing every polygon finds.

The light of a model's many small polygons is shared: one light texel for the corners facing about the same way (26
directions) in each eighth of the cell. Each triangle corner takes its own group's light, blended across the triangle
in the vertex shader, so a curved surface's light changes smoothly instead of in patches from one triangle to the next.

### Sweeps

A profile is a moulding drawn along its x, its cross-section in y and z, its back (−z) against a wall:
`game.model{profile = true, ...}`. The base game has `cornice` and `moulding`. A `line` or a `curve` of a profile
does not fill the cells the way passes. It chains copies of the block along the way (`src/arch/sweep.h`):

- **Each copy is a block turn**, one voxel long and across (`sized` and `thickness 2` make them bigger). Its middle
  line (the model's y 8, z 8) lies on the way and its x runs along it. Its top stays as near up as the way lets it,
  so a raking cornice leans with the slope and does not twist.
- **Turns go in 1/256 steps** of a full turn, yaw and pitch, so a long straight run is one turn repeated. A 12.5°
  rake becomes 9/256 of a turn (12.66°).
- **No gaps.** Copies overlap by a sixteenth and a little more, and come closer together on a bend, so the outer
  corners still meet. The chain runs half a voxel past each end, to the edge of the end cells.
- **Its back goes against the wall.** The front faces right of the way, walking from its start. If there is more
  solid on the right than on the left, the way is turned round. A profile standing free faces right.
- **Into the cells as layers.** Several copies' pieces in one cell become layers of it (four at most). In a cell
  that holds something, a piece joins it only if it fits (see the layer budget); a full stone cell keeps what it has.
- **Known:** seen from close by, faint lines show at some joints, where the overlapping copies' faces meet a
  sixteenth or less apart.

### The slope fitter

`roof <area> pitch N [facing DIR] with M [thickness T]` covers an area with a roof (`src/arch/slope.h`). Its eaves
rest on top of the area's lowest blocks. With a direction it is one plane falling that way. Without one it is a gable:
two planes falling to the long sides and meeting at a ridge along the middle. Each pitch is fitted the way that
shows it best:

- **14° or less** (a rise of a quarter voxel or less per voxel): a stack of layers in each column, its top as high
  as the plane over the column's middle, in 1/16 steps.
- **45°**: wedges. **26.6°** (one up for two across): half wedges and half wedges on a half block, in turn. Both are
  exact.
- **Any other pitch**: turned layers, chained down the plane like a sweep's copies, the pitch in 1/256 steps of a
  turn (30° becomes 21/256, 29.53°). They are as thick as the rise across a column and 2/16 more (measured straight
  down), so the blocks and layers filling under them reach their underside at each column's high edge and still stay
  1/16 under the plane at its low edge: no gap under them, nothing poking through. They start below the eave, so the
  eave is cut straight down.
- **No steps between them.** Offsets go in 1/16 voxel, so a copy sits a little off the plane (up to 1/23 voxel when
  placed evenly). Each copy goes where its offset's rounding leaves it nearest the plane: within 1/128 if it can, as
  far up as it can go, searching a quarter voxel back, overlapping the one before by 1/32 at least. The tests find all
  within 1/86 voxel of the plane.
- **Each plane keeps to its own columns.** A turned layer reaching past them is cut at their side, so a gable's two
  planes meet at the ridge with nothing sticking up, and a one-plane roof ends straight at its high edge.
- **An odd width's ridge** runs over the middle of its middle column, where no cell side can cut the planes off.
  The column is filled flat to the planes' feet and two turned wedges make the point: a corner of each at the ridge,
  one side of each along its plane. The corner is the widest that fits between the planes (the wedge's 90° and 45°
  corners, the half wedge's 63.4° and 26.6° ones), so the two together fill the angle; at 45° one wedge fills it
  alone. Past 76.7° not even the 26.6° corner fits: one wedge stands under the ridge as high as it can without
  crossing either plane, so the ridge falls short of its point, by up to 0.73 voxel at 80°. An even width meets on a
  cell side and has no such limit. Layer roofs are flat over the middle column, as over every column.
- **Thickness** is straight down, `thickness 1` by default. Under wedges the same shape turned over closes the
  underside, so the roof is a sloping slab; under layers the bottom steps like the top. A steep turned roof is at
  least its turned layer.
- **Into the cells as layers**, as sweeps go: the roof's layers may overlap each other, and each is tested only
  against what the cell held. A full block of the roof keeps only itself. A cell over four layers drops the one the
  others hide; the tests check none is ever dropped.
- **Known:** where turned copies meet, a hairline can still show close by, as with the sweeps.

### Checks

- Unit tests (`TRIVOX_TEST_ONLY=big`, and in the full run):
  - the three models' natural sizes;
  - the cells each covers (the chair 2 × 3 × 2 from its own cell, the bed 3 × 2 × 6) and their sizes doubled;
  - the chair's pieces adding up to its real volume, every one colliding, the seat's top at 1.5;
  - a quarter-turned table; saving every piece;
  - the budget: slabs, cubes, plants, the four-layer limit, and the bed's pieces against an upper slab;
  - sweeps (`testSweeps`): a cornice raking 30 voxels at 12.5°, one level along z drawn the other way, and one
    around a quarter circle of radius 6. None leaves a gap: points inside its cross-section, every 1/32 voxel along
    the way, are all in some piece's solid. No piece is left out, and the rake's copies all have one turn, 9/256 of
    a turn about z.
  - the slope fitter (`testSlopes`): the fit each pitch gets; planes at 10, 12.5, 20, 26.57, 30, 45, 60 and 75°,
    falling each of the four ways, 1 and 2 thick; gables 9 and 10 wide at 10, 20, 26.57, 30, 45, 50, 60, 70, 75 and
    80° (an odd width's ridge at its point, but 80°'s within 0.73 voxel, and nothing hanging under the middle
    column's underside). The roof's solid is
    read 1/16 voxel at a time every 1/8 voxel across: its top is on the plane (within 1/16, at right angles to it;
    turned layers 3/32; layers within half a column's rise), it is solid straight down at least as thick as asked
    (less half a column's rise for layers and turned layers), no layer is left out, all of a plane's turned layers
    have one turn, and each sits within 1/64 voxel of the plane.
- Commands (`testTransformCommands`): `place single bed` fills the bed's 24 cells and `undo` takes them all;
  `place dining chair sized 2`; `line ... with cornice` along a wall makes turned pieces in the cells in front of it
  only (the way turned round to put its back to the wall), and `undo` takes them. `roof ... pitch 30` makes a gable
  of turned layers with its ridge where it belongs and nothing past its eaves, and on plaster walls leaves the walls
  as they were; `roof ... pitch 45 facing south
  thickness 2` makes wedges, low at the south eave; `undo` takes both.
- Two players ([tests/multiplayer.sh](../tests/multiplayer.sh)): the host places a real-size dining chair and the
  visitor's command builds a 30° roof five wide; both log a fingerprint of every layer there (model, texture,
  orientation and transform, which `game.layers` gives), and the two must match with at least 50 turned pieces
  (11 December 2026: 94 cells, 178 turned, the same on both).
- Pictures: [tests/big.txt](../tests/big.txt): the old furniture and the real-size, by day and by a lamp at night;
  cornices along a wall, raking and level, and a curve of one standing free; roofs at 10, 26.6, 30, 45 and 60°.

## Stage 2: blocks you use

Stage 2 comes in parts; this section grows with each.

### Ladders you climb

A model says what it does when used: `use = "climb" | "sit" | "open" | "toggle"` in `game.model` (`ModelDef::use`).
The base game's `ladder` (`data/base/ladders.lua`) is real size and climbable: 50 cm wide (1.5 voxels), stiles 6 x 8
cm, round rungs 5 cm thick and 33 cm apart (one a voxel, 30 cm above its foot), 37.5 cm clear between the stiles: a
rustic ladder, heavier than a bought one, so it reads from afar. Colliding with it is its box (the player cannot pass
through it).

- **It builds itself** (`src/arch/ladderfit.cpp`, `ladderBuild`): one ladder block placed on a wall stands upright
  against it. Blocks of it stacked up the same wall (the same material, the same way, in one column) become one ladder
  as tall as the stack, leaning on the wall: its top against the wall at the stack's top, its foot out a quarter of
  its height (the 1 in 4 rule: one out for every four up, about 76 degrees), on the floor in front of the stack's
  bottom. Where something stands in the way it leans steeper (a fifth, a sixth, an eighth, a twelfth, upright at
  last). A block placed above or below builds it again, longer; breaking one builds again what is left (two ladders,
  if it was a rung in the middle); breaking a whole ladder takes it all. A leaning ladder is one model,
  `ladder_lean_<n>_<r>` (n voxels high, its foot r/16 voxel out: made when first needed, as `game.family` models
  are), its pieces in the cells it reaches. Placing one where it would lean into the player steps the player back
  out of its way, or says "Step back from the wall to let the ladder lean".
- **Taking hold** (`Player::update`, `ladderNear`): within 0.3 voxel of a ladder, the up arrow (Space), walking into
  it (within 60 degrees of it) or the hold button (F; the Climb button on a phone, shown beside a ladder) takes hold.
  Off the ground beside a ladder, the player always holds it: walking off a floor into the hole a ladder goes through
  does not fall.
- **On it** there is no gravity: the up and down arrows move along it at 2 m/s, and nothing else moves the player up
  or down. On a leaning ladder the body follows its slope: in against it going up, out from it before each step down.
  Its rungs are no stair (walking into one does not step up onto it). The feet go no higher than its top. At its top
  the hands keep hold within 2.2 voxels (of that ladder, not another one's foot there), so a step to the floor beside
  it (the far side of a hole is 4 voxels from its wall) gets off without falling.
- **Letting go:** on the ground, the down arrow or a step away lets go (the down arrow then crouches). Flying passes a
  ladder by.
- **Going down from the top:** standing on its top, the down arrow first moves the player out in front of it (the way
  out of its wall), holding it.
- **Where the world puts them** (`ladderUp` in `src/gen/structures.cpp`, the same pieces a stack of blocks builds),
  all leaning a quarter: in a house of two storeys against the -X wall at the far end, through a hole 3 wide and 4
  deep in the floor above (the player is 0.6 m wide, and climbing a leaning ladder their back is further out than at
  its top); in a tower one up each storey, the first against the wall opposite the door and each next one against the
  other wall, through a hole 3 wide and 4 deep in every floor and the platform, with a niche in the wall (in the
  narrowest towers, 3 m across, they lean an eighth through holes 3 deep, so that a step off one's top has room before
  the next one's foot); up a stilt hut's stilts, from the ground (or the water) to the door's sill, its foot on a
  landing of planks 3 wide, level with the highest ground in front of it (a swamp's ground is uneven). No window or
  arrow slit is left behind a ladder.
- Fixed with them: the chimney is built on the gable end where it belongs (x and z were swapped on houses whose ridge
  runs north-south), never on the door's wall, and a fireplace only under a chimney. A bed no longer stands in a door
  in the -X wall.
- **Checks** (`testClimb`, `TRIVOX_TEST_ONLY=climb`): blocks stacked up a wall one by one become one leaning ladder
  each time (its foot on the floor, its top at the stack's top), a stone in front makes it steeper, breaking a rung in
  the middle leaves two ladders, breaking it whole leaves nothing, and building it again works. A wall, an upper floor
  with a hole 4 deep and a leaning ladder in it: walking into it climbs it along its slope (never more than 0.1 voxel
  off it) and it stops the player as a wall; the up arrow stops at its top; a step back stands on the floor; at 20
  frames a second, walking onto its top and a step back off it stands on the floor (not down the hole, which the
  picture tour first showed); walking back over the hole is held, not a fall; the down arrow takes the player down
  along its slope to its foot, lets go and crouches; the hold button holds without moving; flying ignores it. Then a
  generated house of two storeys, a tower, the narrowest tower and a stilt hut: a house and a stilt hut have exactly
  one ladder, a tower one a storey; each is climbed to its top with the up arrow and stepped off onto the floor (into
  the stilt hut's door).

## What today's builder gets wrong

Read from `src/gen/structures.cpp`, and seen in the tour's pictures. Stage 2 fixes the first part for the world's
houses; the new engine does none of it.

- ~~**Ladders are decoration.**~~ Fixed in Stage 2: ladders are real size and climbed, through 3 x 3 holes.
- **Chairs** are a stool and a back panel, 2 blocks tall; tables and beds are as small. **Doors** are empty gaps of
  3 × 7, and no block in the game can be used (opened, sat on, switched).
- ~~**The chimney is misplaced**~~ and ~~**a fireplace is built without a chimney**~~: fixed in Stage 2.
- **The basement is sealed:** there is no way down.
- **The steps from the door go down to the lowest ground under the house,** not to the ground in front of the door.
- **What it writes reaches only 4 blocks past the walls,** so cuts and fills on a slope can end in a step.
- **Nothing about the site matters:** the door faces a random side, or the one given; the sun, the slope's direction
  and trees play no part. On water it stands on stilts or digs its foundations down to the bottom (the 10 m lake
  house: 9,107 blocks, most of them foundation).
- **Five sets of materials,** one per biome style.
