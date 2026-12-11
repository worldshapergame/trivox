# Handoff: where the work stands, and how to carry on (11 December 2026)

Written by the cloud session that did the work so far, for a new Claude Code session on the owner's own computer.
Read all of it before doing anything. The owner will keep using the cloud session when away from the computer, so
**both sessions share one branch**: fetch and merge before you start, and push after every commit (see "Git").

Before the first push to `main`, delete this file in its own commit (`git rm HANDOFF.md`): it belongs on the branch,
not in the game's history.

## 1. The project

- Trivox: a voxel sandbox game in C++ (SDL3, OpenGL and OpenGL ES 3), for Linux, Windows and Android.
- GitHub repository: `worldshapergame/trivox` (public). CI is `.github/workflows/build.yml`, with jobs linux (unit
  tests and smoke tests), windows (a cross-build), android (the APK) and publish. It runs on pushes to `main`, on `v*` tags
  and on manual dispatch, not on pushes to the work branch.
- Work branch: `ccr-777edea5-b0k2xq`. `main` gets a commit only after every check passed (see "Finishing a stage").
- `README.md` describes the game. `docs/` holds the design and measurement docs, and `docs/structures.md` is the
  structures engine's doc.

## 2. What the owner asked for

These are their words, verbatim. Everything in the plan comes from them.

**The structures engine**:

> now i want you to design a kickass engine for creating procedural structures, and ill drop you the first piece of lore for trivox, in trivox all civilizations across history exist simultaneously in the same world, so the engine must be cappable of creating literally any architectural style anywhere in the world at any moment and anything inbetween or that doesnt exist, it should be also integrated with commands so that the player can make the buildings he wants with the same potential as world gen has, for now you dont have to integrate them realistically into the world so dont plan that, just the buildings themselves, you can start with just two styles even, to make sure the procedural framework works and makes sense, we will start with the most influential styles and gradually move to the least, it not only makes buildings rather any type of structure, from a palace, to a tower to a well or a fountain, and it can in itself introduce these structures inside other structures like a palace that has a fountain but everything is non hardcoded and its all procedural, its also environment aware, so that not only does it not appear underground or floating, but the entire building is properly oriented according to the sun, the slope its at, if theres trees around, if the terrain is soft like sand or hard like rock, if its cold or hot, it will gradually morph based on where you place the building unless you override it, it can even place them on water and will come up with realistic ways to make it fit, you can even force place them with commands floating and it will make realistic ways so that it fits, not just by extending its foundation unrealistically long downwards but by creating a full complex deserving of being placed at such height so that it looks normal, and of course, theres intense interior planning, researched by actual historical interior planning, with tons of new blocks and textures the necessary for the historical styles (bear in mind for example you can make blocks occupy more than one voxel and twist them around etc so that for example a pediment is not a miserable single voxel but encompasses many above a window or entrance, for example you did it wrong with the current houses because the ladders are a single voxel and the player doesnt fit through the gap to go up the ceiling, the ladder doesnt make you go up either as you press the up and down arrow on the right so make sure to make the block models you add interactive if necessary, you also made the chairs way too small in the cabins you made being only 2 voxels big), of course the interior planning should include basics like stairways that dont lead into a wall on any of their ends or the player wont bump their head on the ceiling across them, or placing things in front of doors in a way so that the room is inaccessible, each room by itself should have a functionality like in most of historical room planning unless they dont, even in the commands you can however set as many information regarding the building as there is possible allowing for tons of customization what you dont say is what the procedural fills in, you can even define the shape of the building, and it all has a neat visualization ingame as you type the command (incase you type it and its not a command block typing it), make sure to use the block mixing to the max in order to have gradients/weathering in the buildings that are proper to the region, desert weathering, overgrown weathering, ocean weathering, ruins weathering, burning weathering, you can have any degree of weathering of any of these or all of them simultaneously or just a few if you wanted, make sure the new blocks and textures you add for this are also useful for building for the player, make sure to make a whole other sepparate engine that runs in parallel that checks each building for floating blocks or improper things that should be corrected like missing walls or cut things or underground parts or some parts that bite too much into the terrain, plan all of this in many many stages so you can be as ambitious as you want and still achieve it in the end

**Colour any block** (added before Stage 1):

> also add a new system so that you can color blocks any color you want, you can access this customization by pressing a button on top of the first or second list of textures (depending if you have mixing on) and it opens a color hue wheel with a triangle inside (see the way worldshaper does it on the worldshaper repository) that allows you to pick the exact color, use this for the building generation if necessary so you have a potentially infinite color palette, it also uses different color modes like multiply addition etc so you can get it exactly how you want it, do this before stage 1 and incorporate it into later stages if you find it necessary

**New default settings** (added before Stage 1; done):

> Make these the default settings for pc and phone: Render distance (chunks): 6 (on pc make it 24); 3D resolution: auto; Lighting: Path traced; Light quality: Unlimited; Light detail: auto; Surface depth: Parallax; Reflections: Far; Unlimited view distance: ON; View distance: 256 km; Distant detail: Ultra; Distant trees: Cards; Field of view: 50; Show statistics: OFF

The owner approved the plan, which is in Appendix A, verbatim. Follow it stage by stage.

## 3. Standing instructions from the owner

- **Don't use agents.** No sub-agents and no parallel sessions, unless the owner says otherwise.
- **Send the APK as soon as it is built**, so they can install it before CI finishes. Never cancel CI.
- No pull requests unless asked. Push to `main` only as described in "Finishing a stage".
- Give short status lines regularly, in plain words. They are not a programmer by trade; say what changed for the
  player.
- Everything must run well on phones. That is the reason for the shader and benchmark checks.
- Textures must be original (procedural or drawn for the game). Do not modify SDL.
- Keep the owner's personal details (name, e-mail) out of commits, docs and anything pushed.

## 4. Where the work stands

| Step | State |
|---|---|
| Stage 0: test land, baselines, `tests/arch.txt`, `docs/structures.md` | done, on `main` (765f2bf) |
| New default settings | done, on `main` (944fdc3), CI run 70, APK sent |
| Colour any block | **committed on the branch (11644fd), not on `main` yet**: three checks left, then main and the APK |
| Stages 1–21, then more styles | not started (Stage 1 is next) |

### Colour any block: what is done

Commit 11644fd on `ccr-777edea5-b0k2xq`. Its message and `docs/phone-performance.md` ("Colours on blocks") give the
whole design and its numbers. In short:

- A `Layer` has `paintA` and `paintB`: 16-bit ids of paints, interned per session, at most 65,535. A `Paint` is a
  colour, a mode (16 of them: None, Paint, Multiply, Screen, Add, Subtract, Overlay, Soft light, Hard light, Darken,
  Lighten, Colour, Hue, Saturation, Luminosity, Replace) and an amount. Code is in `src/world/paint.{h,cpp}`.
- In files and on the network, bit 7 of the mix byte says a paint follows. A chunk is saved as version 4 only when
  it holds a coloured block. The protocol is 12 (`src/core/util.h`).
- **Drawing:** the world shader does no colour work. A coloured texture is drawn as a copy of its row of the texture
  table, whose four palette colours (and, for a mod image, its pixels) the CPU has coloured with `paintReference`.
  The copy gets an id after the textures' (`Renderer::paintedTex` and `paintCopy` in `src/gfx/renderer.cpp`).
  Bytes 1 and 2 of the copy's row hold "copy id − texture id", so `texColor` reads the same pattern seed (one line in
  `src/gfx/shaders.cpp`). Those bytes used to hold the alpha mode and animation, which the shader never read.
- A first version coloured each pixel in the shader. It cost every material 4–18% more on the phone compilers, so it
  was replaced. The final per-material change is: Mali-G52 +0.1% to +1.4% cycles, G57 0 to +2.2%, Adreno 630 −1.7% to
  +4.6% instructions.
- Light, reflections and distant terrain use CPU forms of each mode on the textures' average colours
  (`Registry::paintFormOf` and `deriveMaterial`).
- The picker is in `src/ui/colourwheel.{h,cpp}`. Commands, region filters (`coloured`, `uncoloured`), `inspect`,
  Lua (`game.state{colour=..., colour_mode=..., colour_amount=..., colour_b=...}`, `game.layers`) and the colour
  names (`data/base/colours.lua`) are all done.

Checks already passed on the final build:

- the unit tests (2,527 passed);
- the shader statistics at all five depth and reflection settings;
- the picture tour `tests/colours.txt` on GL and GLES (looked at; within 2 levels of 255 of the per-pixel version);
- `tests/multiplayer.sh`.

A world saved before colours opened unchanged, and the old build reopened it unchanged. That check ran on the
version before the drawing redesign, and the save code has not changed since.

### Colour any block: what is left, in order

1. **Smoke tests** on GL and GLES (as in `build.yml`): `build/trivox --test tests/smoke.txt --data DIR`, and the
   same with `--gles`. Both must exit 0.
2. **Windows build.** CI's windows job cross-builds from Linux with MinGW. Locally, build however the owner's
   machine builds.
3. **The phone benchmark with nothing coloured.** Compare the build before colours (944fdc3) with 11644fd on the
   same machine, alone with nothing else running, alternating A B A B:
   `SCALES="1" DIST=4 LODDETAIL=1 REFLECT=1 LODCARDS=0 tests/bench/phone.sh path/to/trivox workdir` on Mesa's
   software renderer (`LIBGL_ALWAYS_SOFTWARE=1`, Linux or WSL; the script's comments say what display it needs).
   Each run warms the light for 400 s. A difference within run-to-run noise (a few percent) passes. Add a short
   paragraph with the numbers at the end of "Colours on blocks" in `docs/phone-performance.md`. Say which machine it
   ran on: earlier numbers in that file come from a 4-core cloud machine, so compare only within this A/B.
4. Commit the docs, then finish as described in "Finishing a stage": push to `main`, wait for CI, send the APK, and
   send pictures. For pictures, the colour tour's shots are best: `col_modes1`, `col_colours`, `col_mixes`,
   `col_night` and `col_picker`.
5. Then send the owner a short report. Cover what they can do now (the picker, the modes, the commands), that
   colours cost the phone nothing more, and the numbers.

Not sent yet: a written report on the new default settings. Its numbers are in `docs/phone-performance.md` ("The
defaults since 11 December 2026"); the owner already has the APK and pictures. Offer it in one or two sentences; do
not make a production of it.

### Next: Stage 1 (blocks bigger than a voxel)

See Appendix A. The pieces are:

- real-size models (`game.model{cells = {w, h, d}}`);
- sweeps (chains of turned, sized profile blocks: `line of cornice from A to B`, `arc of ...`);
- the slope fitter (any roof pitch);
- the layer budget check (`Registry::withLayer` does not test overlap, despite its comment).

It passes when big blocks place, break whole, collide, light correctly and survive saving and multiplayer, and a
30-voxel raking cornice at 12.5° shows no gaps. `docs/structures.md` gets the stage's notes. Stage 0's baselines
(build times, states added, commit time, picture tour) are there.

## 5. How to build and check

- **Build:** CMake and Ninja. The cloud session used `build/` (Release) and `build-win/` (MinGW cross). Targets are
  `trivox` and `trivox_tests`.
- **Unit tests:** `build/trivox_tests`, which must print "N passed, 0 failed". `TRIVOX_TEST_ONLY=name` runs one group.
- **Commands reference:** the base data is embedded at build time. After changing commands, regenerate it with
  `build/trivox_tests --docs data/docs/commands.md`, then rebuild; `testDocs` checks it.
- **Smoke tests:** see step 1 above.
- **Two players:** `tests/multiplayer.sh build/trivox WORKDIR` (Linux; needs python3, openssl and xvfb-run).
- **Picture tours:** `build/trivox --test tests/colours.txt --data DIR --shots DIR` (add `--gles` for the phone
  path). `tests/arch.txt` is the structures tour. Look at every picture yourself.
- **Phone benchmark:** `tests/bench/phone.sh`. Read its header. It is a timing measurement: run it with nothing else
  on the machine, never during a build.
- **Shader cost on phone GPUs:** `tests/shaderstats/`. `stats.sh` runs Mesa's Adreno (freedreno) and Mali
  (panfrost) compilers through drm-shim, with no GPU needed. It needs a Mesa build with drm-shim; the script's
  header says how (Linux or WSL). `variants.py` specialises the world shader to one material. Appendix B has the
  helper scripts the cloud session used to make the tables. **Run this first after any shader change: it takes about
  5 minutes and is the check most likely to fail.** The pass rule from the plan: materials stay within 2% of the
  previous build (Adreno instruction counts move a few percent either way with scheduling; the Mali cycles show the
  real cost).
- **Order checks from cheap to slow:** unit tests and shader cost first, then tours, two players and saves, and the
  phone benchmark last, alone. The colour stage lost an hour by running the shader check last.

## 6. Git

- Work on `ccr-777edea5-b0k2xq`. Start every session with `git fetch origin` and merge `origin/ccr-777edea5-b0k2xq`:
  the cloud session may have pushed. Push after every commit, so the cloud session can carry on from it.
- Commit messages explain what changed for the player and why, then how, then what was checked (see 11644fd and
  944fdc3). Never put model names or the owner's personal details in them.
- Never rewrite history that has been pushed. Never force-push.

## 7. Finishing a stage

Every stage ends with:

1. all tests passing;
2. the docs corrected (README, `docs/structures.md`, and whichever doc the stage touches);
3. a build on `main`;
4. the APK sent to the owner;
5. before and after pictures sent to the owner.

To put a commit on `main`:

1. CI must be idle:
   - `gh api "repos/worldshapergame/trivox/actions/runs?per_page=5&status=in_progress" --jq .total_count` returns 0;
   - the same with `status=queued` returns 0.
2. `git fetch origin main && git merge-base --is-ancestor origin/main HEAD` must succeed. If it fails, merge `main`
   in first.
3. `git push origin <commit>:main`.

CI then builds everything. The android job's artifact is a zip whose only entry is `trivox-android.apk`. Before
sending it, check:

- the zip's only entry is that file;
- the signer certificate's SHA-256 is `9af8bd54ad4d4887fe8dcdf1f1043dfc9cb37f057a1f96299be763a311ecb040` (for
  example `apksigner verify --print-certs`). Every test APK is signed with the same key, so updates install over each
  other.

Name it `trivox-dev-build<run number>.apk` and give it to the owner.

## Appendix A: the approved plan (verbatim)

### A procedural structures engine: any style, any structure, anywhere

#### Context

In Trivox, every civilization in history exists at once, in the same world. You asked for a structures engine that
can build anything that requires:

- **Any style:** any architectural style, any blend between styles, and styles that never existed.
- **Any structure:** palaces, towers, wells, fountains and every other kind, with structures inside structures, and
  nothing hard-coded.
- **The world around it:** each building fits its surroundings. That means the sun, the slope, nearby trees, hard or
  soft ground, cold or heat, water, and even a forced height in the air.
- **Interiors:** rooms planned the way history planned them.
- **Blocks:** many new blocks and textures, including blocks bigger than a voxel and interactive ones.
- **Weathering:** done by mixing blocks, any degree and any combination.
- **Commands:** as strong as the generator itself, with a live preview while you type.
- **Inspection:** a separate engine, running in parallel, that inspects every building.

Placing buildings in world generation is left out, as you asked.

**What exists today** (read from the code):
- **Structures:** five kinds (house, tower, ruin, well, stilt hut) come from one function, `buildStructure`. It writes
  one chunk at a time and knows only five sets of materials, one per biome.
- **Orientation:** the door faces a random side. The sun, the slope and trees play no part.
- **Ladders** are decoration: the player cannot climb at all, and every ladder hole is 1×1 voxel. The player is
  1.8 voxels wide, so upper floors, tower tops and stilt huts can only be reached by flying.
- **Chairs** are a stool plus a back panel, two voxels tall.
- **Doors** are empty 3×7 gaps. No block in the game can be used (opened, sat on, switched).
- **What the block system already offers:**
  - up to 4 layers per voxel;
  - any turn, mirror, offset and size per block;
  - blocks bigger than a voxel, kept as pieces (one per cell, uniform size up to about 16 voxels);
  - two-texture mixes in 16 patterns;
  - the bond rules that decide what floats;
  - undoable edits that go in a slice per frame;
  - a typing preview that draws outlines only.

The engine builds on all of these.

**The first two styles: Classical (Greek and Roman) and Chinese.**
- They are the two most influential building traditions. Classical shaped Renaissance, Baroque, Neoclassical and
  public buildings worldwide. Chinese shaped Japan, Korea and Vietnam for two thousand years.
- They are also as far apart as two styles can be:
  - masonry against timber frame;
  - pediments against curved hipped roofs;
  - room-to-room houses against courts of separate halls.

  If the framework handles both, it handles the rest.
- The order of the styles after them is at the end of the plan. Change any of it when you approve.

**Added after approval** (both come before Stage 1):
- **New default settings** for computers and phones, as you listed them.
- **Colour any block:** any colour on any texture, chosen with a hue wheel and triangle like WorldShaper's, with
  blend modes (multiply, add and others). The structures engine uses it for an unlimited palette.

#### What you get

- `/build` makes any structure type in any style or blend, sized and shaped as you say. Whatever you leave out, the
  engine decides, and `explain` shows what it decided.
- **While you type** the command in the chat, the building appears see-through where it will stand. It shows its
  masses at once and every block when you pause, with the inspector's warnings. Command blocks do not show it.
- **Buildings fit where they stand:**
  - on rock, soil, sand, mud, snow, water or a slope;
  - facing the sun;
  - keeping or cleanly clearing trees;
  - shaped by heat or cold;
  - built from the land's own stone and wood.
  - Moved across the world, a building changes gradually, unless you override it.
- **Placed high in the air,** a building stands on a whole complex that carries it down to the ground, with a way up.
- **Interiors:**
  - every room has a use taken from history;
  - doors and stairs work;
  - stairs keep headroom;
  - furniture is real size and never blocks a door or a passage.
- **Using blocks:** you climb ladders with the up and down arrows, sit on chairs and benches, and open doors, gates,
  shutters and hatches.
- **New blocks:** many new blocks, from column parts and roof tiles to furniture, and many new textures, all in the
  creative menu and in commands. The engine's parts are also your tools: `furnish`, `weather`, `roof`, `stairs`,
  `door`, `column`, `pediment` and `check`.
- **Weathering:** desert, overgrown, ocean, ruin and fire. Each takes any degree, and any of them combine.
- **The inspector,** a separate engine, checks every building before it goes in and fixes what it can. It checks for:
  - floating blocks;
  - missing walls;
  - cut-off parts;
  - buried rooms;
  - digging too deep into the ground;
  - blocked doors;
  - stairs into walls.

  `/check` runs it on anything, including your own builds.

**What it will not do (now)**
- Place buildings in world generation. The world keeps today's houses, with their ladders, chairs and doors fixed.
- Seasons or latitude. The world's sun follows one path every day. "Toward the sun" means south (+Z).
- Copy famous buildings. It builds typologies and rules taken from history, not replicas.
- Simulate stresses. Stability follows rules, such as loads continuing down to the ground, plus the game's own bond
  rules.
- Turn textures smoothly. A texture on a block turned at an odd angle stays aligned to the nearest of the 24 grid
  orientations, as the game draws it today. So ornament turned at odd angles uses materials without joints, such as
  marble or stucco.

#### How it works

1. **One spec.** Every decision is a field of one `Spec`: the type, the style blend, the size, the shape, the
   floors, the rooms, the children, the materials of each part, the site overrides, the weathering and the seed.
   - A field is either **said** (by the command) or **filled in** (from the land, the style or chance).
   - The command can set every field. That is what "the same power as world generation" means here.
2. **Levels.** The engine builds in passes over one plan: site, masses, spaces, walls and frame, details and
   furniture, weathering, then voxels. The preview can stop after any pass.
3. **Stable randomness.** Each decision draws from its own random stream, named by where it is made (for example
   `rooms/floor 1/kitchen`). Changing one value changes only what depends on it, so what you see while typing is what
   you get.
   - Decisions about cells use integers and 1/16 voxel steps, as the block turn data does, so every device builds
     the same cells.
4. **Styles are genomes**, written as Lua data.
   - **Numbers** in one shared space: proportions, a module, storey height, wall thickness, window share, roof pitch
     and curve, eave depth, symmetry, ornament, liking for courtyards.
   - **Weighted choices:** structural system, roof kinds, opening shapes, columns, ornament sets.
   - **Materials by role** (wall, trim, column, roof, floor, door, metal), room programs per type, furniture sets, and
     responses to climate.
   - **Blends:** numbers mix by weight. Choices are drawn by weight in coherent groups (roof, eaves and brackets
     together), so a blend stays buildable.
   - **Invented styles** are genomes drawn within buildable limits.
5. **Structure types are recipes** (Lua): a program of spaces, ways to arrange them, and slots for children. A
   fountain in a palace court is a full structure built by the same engine inside its slot, to any depth. Mods can add
   types, styles, rooms and furniture.
6. **Interiors follow historical programs.**
   - Each room has a use, a size, a privacy depth, a preferred side of the sun, neighbours it wants, light, and the
     furniture of that use.
   - The program is laid out on the style's grid of bays. The layout comes from the arrangements history used: axial
     courts, a central hall, rooms along a corridor, a tower stack.
   - Doors follow the access graph. Stairs and furniture respect the player's body.
7. **Voxels from elements.**
   - Masses become cubes, slabs and thin layers.
   - Roofs at any pitch come from a slope fitter: stacks of layers in 1/16 steps, wedges, and turned panels.
   - Cornices, raking cornices, arches, curved eaves and spiral stairs are **sweeps**: chains of turned, sized
     profile blocks.
   - Real-size models fill in the rest.
   - Every cell keeps to the 4-layer limit: ornament gives way to structure.
8. **The inspector** is separate code on its own worker jobs. It reads only the finished cells, the plan and the
   world, and shares no code with the builder. It checks while the builder goes on, repairs by rule, checks again,
   and reports what is left.
9. **Weathering is block mixing used to the full.** Each kind has a field (exposure, degree, patches).
   - The strongest kind at a cell sets its mix (second texture, pattern, share in steps).
   - The next colours its material (sooty, salt-stained, bleached, wet), using the colour system.
   - Free layers carry sand, moss, vines and plants.
   - Ruin and fire also change the shape.

#### Stages

Every stage ends the same way:
- all tests pass;
- the docs are corrected;
- a build goes on main and to your phone (the APK in chat);
- before and after pictures are posted here.

Then I go on to the next stage unless you stop me. Bigger stages are split into a, b, c as I go.

##### Stage 0: Safety nets (nothing visible)
- **Test terrains**, all made with commands in the flat test world so every machine gets the same ones:
  - flat ground, a 30° slope and a cliff;
  - sand, mud and snow;
  - a 2 m and a 10 m deep lake, and a sea shore;
  - dense forest.
- **Baselines:**
  - build times;
  - states, materials and turns added per build;
  - commit time per 10,000 cells;
  - the phone bench and the shader statistics.
- A picture tour script, `tests/arch.txt`, and a new `docs/structures.md`.

##### New default settings (right after Stage 0)
**You get** these graphics settings on a first start, and from Reset:

| Setting | Phone | Computer | Until now (phone / computer) |
|---|---|---|---|
| Render distance (chunks) | 6 | 24 | 4 / 5 |
| 3D resolution | Auto | Auto | the same |
| Lighting | Path traced | Path traced | the same |
| Light quality | Unlimited | Unlimited | High |
| Light detail | Auto | Auto | the same |
| Surface depth | Parallax | Parallax | the same |
| Reflections | Far | Far | Near / Far |
| Unlimited view distance | On | On | the same |
| View distance | 256 km | 256 km | 4 km |
| Distant detail | Ultra | Ultra | Medium / High |
| Distant trees | Cards | Cards | Blocks / Cards |
| Field of view | 50 | 50 | the same |
| Show statistics | Off | Off | the same |

**How:**
- The new values go in `src/app/settings.h`.
- `kDefaultsVersion` goes up to 3 (`src/app/settings.cpp`), as the code already does whenever the graphics defaults
  change. Graphics settings saved by an earlier build are replaced by these once; controls, name and the rest are
  kept.
- From version 3 every file carries `renderDistance2`, so the old rule for the `renderDistance` key goes.
  `testSettings` is updated to match.
- The test scripts that measure something else set their own render distance, view distance and light quality, so
  CI stays as fast as now:
  - `tests/smoke.txt`;
  - the scripts in `tests/multiplayer.sh`;
  - `lod.txt` and `lodchange.txt`, where they do not set them already.
- **Measured and reported to you:**
  - load time and memory at 24 chunks on a computer;
  - the phone bench with the old and the new phone defaults, on the llvmpipe stand-in.

  Auto resolution and Auto light detail already lower themselves to hold 60 fps.
- Docs: `docs/phone-performance.md`, `docs/distant-terrain.md` and the README, wherever they give the defaults.
- Its own commit, build on main and APK, before the colour system.

##### Colour any block (before Stage 1)
**You see:**
- **In the creative menu:** a colour button above the texture list. With Mixing on there is one above each of the two
  texture lists, so each texture of a mix has its own colour. The button shows the colour, or "No colour".
- **The picker**, as in WorldShaper:
  - a hue ring with a triangle inside that turns with the hue: its coloured corner points at the hue, and black and
    white sit on the other two corners. Drag on the ring for the hue, and in the triangle for lightness and strength;
  - R G B and H S V sliders and a #RRGGBB field, which all follow each other;
  - **Mode** and **Amount** (0–100%);
  - the last 12 colours used, a row of historical pigments, and "No colour".
  - The big preview in the corner shows the coloured block as you drag. It goes onto the hotbar like any block.
- **Modes**, applied to the texture as image editors apply them:
  - **Paint** (the default): the block comes out exactly the colour you picked, and keeps its texture's light and
    dark;
  - Multiply, Screen, Add, Subtract, Overlay, Soft light, Hard light, Darken and Lighten;
  - Colour, Hue, Saturation and Luminosity;
  - Replace: the flat colour (the relief still shows).
- **Lit as it looks:** coloured glass colours the light through it, and a coloured lamp shines in its colour. Light
  bounced off a coloured wall takes its colour. Reflections and distant terrain show the colours too.
- **Commands:**
  ```
  fill selection with marble coloured #c03020
  place vermilion planks
  paint selection with ochre multiply 60%
  fill selection with stone and moss, moss coloured olive
  replace red marble with blue marble
  paint selection with no colour
  ```
  - **Colour names:** about 150 everyday ones, and about 40 historical pigments (vermilion, ochre, ultramarine,
    malachite, verdigris, Egyptian blue, Han purple, lead white, lamp black, terracotta, celadon, imperial yellow…).
  - **Hex:** `#rgb` and `#rrggbb`. A `#` followed by a space is still a comment.
  - Texture names come first: `red sand` stays the red sand texture.
  - `paint` with only a colour keeps each block's textures and colours them.
  - `inspect` gives a block's colour back: by name where one matches exactly, otherwise in hex.
- **Lua:** `game.state{tex = "marble", colour = "#c03020", colour_mode = "multiply", colour_amount = 0.6}`, with
  `colour_b` and the rest for the second texture of a mix. `game.layers` returns them. Mods can add colour names.
- Saves and multiplayer keep the colours. Worlds without coloured blocks can still be read by older builds.

**How:**
- **Data:**
  - A `Paint` is a colour, a mode and an amount. Paints are interned per session with 16-bit ids, as turns are;
    files and the network carry the paint itself.
  - `Layer` gets `paintA` and `paintB`, growing from 16 to 20 bytes. `Material` adds them to what makes it the same.
  - In files and messages, a flag bit in the mix byte says a paint follows, as turn data follows the orientation byte.
    A chunk gets version 4 only when it holds coloured blocks. The multiplayer protocol version goes up.
  - A session holds at most 65,535 colours. Past that, the nearest colour already in use is taken, and the command
    says so.
- **The shader:**
  - The CPU turns every mode into one shape per texture, `out = M·t + A + ℓ·lum(t)` (exact for most modes), or into
    one of four per-channel operations (darken, lighten, overlay and soft light).
  - A material's spare word points at its paint record (0 for none). A paint table texture holds two texels per
    coloured material, one per texture.
  - The world shader applies the colour right after `texColor`: one texel fetch and about ten instructions, only for
    coloured materials. Coming after the big function, it keeps nothing more in registers through it (Mali's limit).
  - Mixes, Luma and Tint use each texture's own colour.
  - The icon, preview and body shaders, which share `materialColor`, get the paint table too.
- **Light and distant terrain:** `deriveMaterial` applies the paint to each texture's mean colour, in the texel's own
  gamma values as the Luma mix does. That covers albedo, glow, the colours per face and the glass tint. The path
  tracer, the GPU light, reflections and distant terrain read those.
- **The picker:** `src/ui/colourwheel.{h,cpp}`, ported from WorldShaper's `src/ui/colour_picker.cpp` to the game's
  own UI:
  - a ring of 96 segments with feathered edges;
  - a triangle that turns with the hue;
  - the drag mode is fixed when you press; a drag outside the triangle slides along its edge;
  - greys keep their hue.

  It needs `Draw2D::triangle` with a colour per corner. Recent colours are saved in the settings.
- **Commands:**
  - the lexer reads `#` followed by 3 or 6 hex digits, ending a word, as a colour;
  - the parser takes a colour before a texture, or after it: `coloured`, `colored`, `painted` or `dyed`, then the
    colour, a mode and an amount. Each texture of a mix can have its own;
  - region filters accept colours (`red stone`, `coloured`);
  - suggestions list colour names with a swatch of each.
- **What must keep the colour:** every place that rebuilds a layer from its parts. That includes `Registry::mixed`
  and `simple` callers in `gen/lodgen.cpp` and `gen/worldgen.cpp`, `blockPieces`, the `paint` and `replace` commands,
  and `stateWords`.

**Pass when:**
- **Unit tests:**
  - every mode's CPU form matches its reference formula over a grid of texels and colours;
  - Paint gives each texture's mean exactly the picked colour, within 1/255, wherever that colour can be reached;
  - coloured blocks survive save and load, and the network, unchanged;
  - the command words work: hex, names, modes, amounts, mixes; comments stay comments; `inspect` gives back words
    that make the same block;
  - the 65,535 cap behaves as described.
- **A picture tour,** `tests/colours.txt`, on GL and GLES:
  - every mode on several textures;
  - a coloured mix;
  - coloured glass and lamps at night;
  - the picker open.
- **Shader statistics** (`tests/shaderstats`, Mali and Adreno compilers): uncoloured blocks cost within 2% of today,
  coloured ones within 10%.
- The phone bench is unchanged when nothing is coloured, and old saves load unchanged.

**Later stages use it:**
- **Stage 9:** a style's materials by role carry colours, as pigment names or hex. Blends mix colours in OKLab, so the
  steps look even. Colours are rounded to steps, so each build adds a bounded number of block states.
- **Stages 10 and 11:**
  - coloured plaster and marbles;
  - vermilion columns;
  - glazed tiles in imperial yellow, green and blue, from one tile texture instead of a texture per glaze.
- **Stage 14:** the land's stone and wood in the land's own colours.
- **Stages 18 and 19:** weathering colours are paints, replacing the hidden tinted textures planned there:
  - soot multiplies dark;
  - salt screens white;
  - sun bleaches the colour out;
  - damp darkens.
- **Stage 20:** `walls of travertine coloured ochre`, `roof of tiles coloured imperial yellow`.

##### Stage 1: Blocks bigger than a voxel, made for it
**You see:** new blocks in the creative menu at real size. A chair is 1.5 × 3 × 1.5 voxels; a bed is 3 × 1.5 × 6.
They are placed whole and broken whole, and the rotation pad still turns and resizes them.
- **Real-size models:** `game.model{cells = {w, h, d}}` is drawn at real size. It is stored as today's block turn
  with a natural size, so hand placing, `place` and the engine all use that size. The largest single block is about
  15 voxels; bigger things are made of several blocks.
- **Sweeps:** a chain of a profile block, turned and sized, along a line or an arc. Turns go in 1/256 steps, so the
  turned copies stay a bounded set. Also available as commands: `line of cornice from A to B`, `arc of ...`.
- **The slope fitter:** any roof pitch, from layer stacks, wedges and turned panels.
- **A layer budget check:** what fits in a cell. Today `withLayer` does not test overlap, despite its comment.
- **Pass when:**
  - big blocks place, break whole, collide, light correctly, and survive saving and multiplayer;
  - a 30-voxel raking cornice at 12.5° shows no gaps.

##### Stage 2: Climbing, sitting, opening; today's houses fixed
**You see:**
- **Ladders:**
  - you climb with the up and down arrows (Space and Shift, or walking into the ladder, on a computer);
  - you step off at the top;
  - the hole in the floor is big enough to pass.
- Chairs, benches and beds you sit on.
- Doors, gates, shutters and hatches that open and close.
- Lamps you switch on and off.
- **The world's houses:**
  - real-size chairs, table and bed;
  - a 3×3 hatch with a ladder you can climb;
  - doors that open;
  - tower and stilt-hut ladders that work.

**How:**
- **Use, on models:** `use = "climb" | "sit" | "open" | "toggle"` (plus seat position and hinge). On phones, a
  button ("Climb", "Sit", "Open") appears while you aim at such a block within reach. On a computer the key is E.
- **Player:** a climbing state and a sitting state.
  - Climbing: no gravity, the arrows move you along the ladder, and pushing forward at the top steps you off.
  - Sitting: the eye at seated height; the stick or the down arrow stands you up.
- **Doors** are big blocks that turn 90° about their hinge. An open door is the same block, turned. The door does
  not open if something is in its way. Opening is an ordinary edit, so other players see it.
- **The old houses** get the new furniture, ladders, hatches and doors. While there, I fix three bugs I found:
  - the chimney is misplaced on houses whose ridge runs north–south;
  - a fireplace is built even without a chimney;
  - the basement is sealed, with no way down.

  The golden check values for structures are updated.
- **Pass when:**
  - a scripted walk climbs to the top of every ladder in a house, a tower and a stilt hut, pressing the arrows;
  - sit, stand, open and close work on GL, on GLES and with two players.

##### Stage 3: The builder's core
**You see:**
- `build hall`: a plain test building, with walls, floors, a roof, a door and windows, made by the new engine.
- Big builds go in without stalling the game.
- `inspect` on any of its blocks prints the exact build line, with every value filled in.

**How:**
- New `src/arch/`:
  - `Spec`;
  - the plan of elements;
  - `StructGrid`, sparse 32³ bricks that know each cell's element, room and role;
  - the rasterizer;
  - the commit.
- **Off the main thread:** generation runs as jobs on worker threads, never inside a frame. Its cells go in as an
  edit list, with undo, slices per frame and far chunks loaded as today. If per-cell slices prove too slow for a
  palace, a chunk-at-a-time path is added (measured first).
- **A structure registry:** each build's spec and box, saved with the world, for `inspect` and the inspector.
- **Old kinds:** house, tower, ruin, well and stilt hut, named without a style, keep today's builder until their
  styles are remade in the new engine.
- **Pass when:**
  - the same spec gives the same cells (hash test);
  - a 200 × 200 test hall builds with no frame slower than today;
  - undo restores everything.

##### Stage 4: The inspector, a separate engine in parallel
**You see:** `check selection` and `check structure at there` list problems and mark them in the world. Every build
is checked before it goes in, and what can be fixed is fixed.

**How:**
- New `src/inspect/` with its own job queue. It reads only cells, plan and world.
- **Checks:**
  - **Floating matter**, by the game's own bond rules.
  - **Missing walls:** the outside air finds a way into a room other than a door or a window.
  - **Cut things:**
    - big blocks missing pieces;
    - elements cut off by the build box;
    - a roof pushed through the terrain.
  - **Buried parts:** rooms, doors or windows under the ground, unless it is a basement.
  - **Digging too deep into the terrain:** a cut deeper or larger than the walls built to hold it back, or soil left
    hanging over it.
  - **Other:**
    - more than 4 layers in a cell;
    - water inside rooms;
    - sand or gravel that would pour into a dig;
    - fire next to anything that burns.
- **Repairs**, one rule per check:
  - fill the gap with the wall's material;
  - remove a stray piece;
  - add a wall that holds back the ground;
  - close the window;
  - add steps;
  - make loose sand static.

  Then it checks again.
- **Pass when:**
  - planted defects, one per check, are all found and fixed;
  - 2,000 random test halls on the test terrains come out clean;
  - clean hand-made builds raise no alarm.

##### Stage 5: Standing on the ground
**You see:** builds that sit right on any ground. They are never underground and never floating.
- Footings and plinths on gentle slopes.
- Terraces and walls holding back the ground on steep slopes.
- Cellars, and lower floors that open onto the ground downhill.
- Steps from every door to the real ground.

**How:**
- **The site probe** reads:
  - heights, slope and which way it faces;
  - what the ground is (rock, soil, sand or gravel, mud, snow, water) down to a depth;
  - the open sky.

  It reads the world where chunks are loaded and the generator's columns where they are not.
- **Ground fit** decides floor levels, cut and fill, terraces, footings down to firm ground, and the entrances.
- **Pass when:** on every test terrain, every door has a walkable way to the ground and the inspector is clean.

##### Stage 6: Shapes, wings and roofs
**You see:**
- **Shapes:** `shape L`, `U`, `T`, `H`, `cross`, `courtyard`, `ring`, `circle`, `polygon ...`, and `shape selection`
  (the footprint of what you selected).
- Wings, towers and courts.
- **Roofs:** flat, shed, gable, hip, pyramid, cone, dome and curved, at any pitch.
- While you type, the outline and the masses show at once.

**How:**
- **A massing grammar:** split, extrude, set back, attach, mirror and repeat, giving storeys and courts.
- **A roof builder:** hips on any footprint the shapes make, with eaves, gables, ridges and valleys.
- **Pass when:**
  - every shape with every roof, on flat and sloped test ground, is inspector-clean, with no leaks at joints or
    valleys;
  - the outline preview takes under 5 ms.

##### Stage 7: Rooms, stairs and furniture
**You see:**
- Every room has a use.
- Doors are where you would expect them, and windows where rooms need light.
- Stairs land in rooms and keep their headroom all the way.
- Ladders come with hatches.
- Furniture is real size and never blocks a door, a window or a way through.

**How:**
- **Layout:** the program is laid out on the bay grid by the style's arrangement. Several candidates are scored on:
  - size fit, neighbours and privacy depth;
  - side of the sun and symmetry;
  - walking distances.

  The best one is kept.
- **Doors:** every room is reachable from the entrance, and private rooms lie deeper. Doors are at least 3 wide and 7
  tall.
- **Windows:** by the room's use, side and climate, on the façade's rhythm, never across a wall or a floor.
- **Stairs:**
  - kinds: straight, L, U and spiral (steps turned about the axis), or a ladder with a 3×3 hatch;
  - 7 voxels of headroom over every tread;
  - landings of at least 3×3 at both ends, opening into a room, never facing a wall.
- **Furniture** comes from recipes per room use: anchor pieces, groups (a table with its chairs), pieces along the
  walls. Each piece's use zone and every door's swing stay free.
- **Inspector, second round:**
  - walks the building with the player's body (1.8 × 6, and crouching 3) from outside to every room and to every
    piece of furniture's use zone;
  - checks door swings, stair ends and headroom;
  - checks windows against partitions and furniture.
- **Pass when:**
  - in 2,000 random houses and halls, every room can be reached on foot;
  - no stair leads into a wall or under a low ceiling, and nothing stands in front of a door;
  - a scripted walk reaches every floor.

##### Stage 8: Structures inside structures
**You see:** `build palace with fountain in courtyard`, `with towers at the corners`, `with garden behind`, and
compounds of several buildings inside walls with gates.

**How:**
- **Slots** in each type: court middle, garden, corners, gate, axis ends, roof, inside rooms. A child is a full spec
  built inside its slot, to any depth, within a size budget.
- **Compounds:** buildings, courts and walls along axes, joined by covered walks, gates and paths.
- **Starter types**, in a plain "vernacular" style until the real styles come: fountain, well, court, garden, wall,
  gate, pavilion and tower.
- **Pass when:**
  - random nesting three levels deep is inspector-clean;
  - a type that does not fit its slot is refused with the reason.

##### Stage 9: Styles as genomes
**You see:** `style` in build lines and `/styles` to list them. The vernacular style is the test bed; nothing new to
look at yet.

**How:**
- **New Lua data:** `game.style{}`, `game.structure_type{}`, `game.room{}` and `game.furniture{}`.
- Blending and weighted draws work as described under "How it works".
- Each style is checked when it loads; a missing role falls back to the vernacular one.
- **Pass when:**
  - a style a mod writes in Lua builds every type;
  - a style blended with itself gives the identical building.

##### Stage 10: Classical (Greek and Roman)
**You see:**
- **Temples** on stepped bases, with Tuscan, Doric, Ionic and Corinthian columns in their real proportions, and
  pediments that span the front.
- **Roman houses:**
  - an entrance passage;
  - an atrium with its pool under the roof opening, and the household shrine;
  - a study;
  - bedrooms;
  - a dining room with couches on three sides of the table;
  - a colonnaded garden with a fountain;
  - a kitchen;
  - shops on the street.
- **Palaces:**
  - a throne hall and an audience hall;
  - colonnaded courts with fountains;
  - a banquet hall;
  - a private wing and a service court.
- Towers, wells, fountains and gates.

**How:**
- **A research brief,** `docs/styles/classical.md`, with sources:
  - **Vitruvius:**
    - the orders and their proportions;
    - which side each room faces: bedrooms and libraries east, winter dining rooms west, summer rooms north;
    - the atrium's proportions.
  - the houses of Pompeii and Herculaneum;
  - the Greek houses of Olynthus;
  - Palladio's room proportions.
- **Proportions:** every dimension is in modules of the column's lower diameter, snapped to 1/16 voxel.
- **Textures**, original and procedural:
  - travertine and coloured marbles;
  - ashlar, thin Roman brick and net-pattern brickwork;
  - white stucco, and wall paintings in zones (dado, main field, frieze);
  - floor mosaics and marble inlay;
  - terracotta roof tiles;
  - bronze and gilding.
- **Blocks:**
  - column parts: bases, plain and fluted shaft drums, the four capitals;
  - the entablature: architrave, frieze with triglyphs, cornices with dentils and modillions, raking cornice
    pieces;
  - roof-edge ornaments (acroteria, antefixes);
  - arches with voussoirs and keystone, pilasters and balusters;
  - coffers, niches and dome pieces;
  - doors in bronze and in panelled wood;
  - **Roman furniture:**
    - a couch, a dining table and a marble table;
    - a cabinet and a strongbox;
    - a folding stool, a chair and a throne;
    - a lamp stand and a brazier;
    - a storage jar and an amphora rack;
    - a loom and a shrine.
- **Pass when:**
  - every type, at its smallest and largest size, on the test terrains, is inspector-clean;
  - measured proportions are within 3% of the brief's rules;
  - the pictures pass review.

##### Stage 11: Chinese
**You see:**
- **Halls** of 3, 5, 7 or 9 bays, the widest in the middle, with round columns on stone bases and bracket sets under
  deep eaves.
- **Roofs** curving up at the corners: hip, hip-and-gable, gable and pyramid, with double eaves for the grandest.
- **Courtyard houses:**
  - a gate in the south-east corner, then a screen wall;
  - an outer court, and an inner gate on the axis;
  - the main hall on the north side facing south;
  - side halls joined by covered walks.
- **Palaces:** courts in a row on terraces of white stone.
- **Also:** pagodas, wells under pavilions, ponds with pavilions and zigzag bridges, and ceremonial gateways.

**How:**
- **A research brief,** `docs/styles/chinese.md`:
  - **the Song building standard (Yingzao Fashi):** the timber module in eight grades, and the roof curve;
  - **the Qing rules:** the module taken from the bracket's mouth;
  - Beijing courtyard houses, and palace and temple layouts;
  - the rank of roof kinds.
- **Textures:**
  - vermilion and black lacquer, painted beams and gold leaf;
  - glazed roof tiles in yellow, green and blue;
  - grey brick, white marble and rammed earth;
  - see-through lattice in several patterns, window paper and bamboo.
- **Blocks:**
  - columns with drum bases, bracket set pieces and beams;
  - round and square rafters, tube-tile rows and ridges;
  - ridge-end and hip ornaments (original designs) and the corner pieces of upturned eaves;
  - lattice doors and windows, moon gate pieces, a screen wall and marble balustrades;
  - lanterns;
  - **furniture:**
    - armchairs, round-back chairs and drum stools;
    - a square table, an altar table and cabinets;
    - a heated bed platform with its low table, and a canopy bed;
    - a folding screen and an incense burner.
- **Pass when:** the same tests as Stage 10 pass.

##### Stage 12: In between, and styles that never existed
**You see:**
- `style 70% classical 30% chinese`: columns with bracket capitals, curved pediments, a smooth path between the two
  styles.
- `style new`: an invented, named style, different for every seed.
- `style new like chinese 40%`: a cousin of an existing style.
- `define style Aurelian as ...`: your own style, saved with the world.

**How:**
- **Morphing elements:** roof curve, eave lift, capital kind and column profile have in-between forms. A blend can
  show shapes neither parent style has.
- **Invented styles** follow coherence rules and get a generated name.
- **Pass when:**
  - blends from 0% to 100% in 10% steps build every type cleanly;
  - each step changes the building gradually (measured);
  - 500 invented styles build cleanly.

##### Stage 13: Seeing it while you type
**You see:** while you type `/build ...` in the chat, the building appears see-through where it would go:
- first its masses, then every block once you pause;
- a line saying what was decided: style, size, rooms, which way it faces and why, and what the ground made it do;
- the inspector's warnings in red.

Command block panels show only the outline, as you asked.

**How:**
- The preview runs the same engine on workers, one pass at a time, and restarts at every keystroke.
- Today's see-through block renderer covers one 32³ box. It is split into see-through chunks, meshed nearest first and
  capped on phones.
- **Pass when:**
  - the masses update in under 5 ms per keystroke;
  - the full preview of a house appears within 0.5 s (estimated 1.5 s on a phone);
  - the built result equals the last preview, cell for cell.

##### Stage 14: Sun, climate and the land's materials
**You see:**
- **The sun:** main fronts and courts face the sun's side (south), unless told otherwise.
- Rooms are on the side history put them.
- Eaves are deep enough to shade windows at noon.
- **Climate:**
  - **cold:** steeper roofs, thicker walls, smaller windows, more hearths;
  - **dry heat:** thick walls, small high windows, flat roofs, courts;
  - **wet heat:** raised floors, deep eaves, verandas.
- **Local materials:** sandstone in the desert, granite in the mountains, the local trees' wood.
- Moved across the world, the same build changes gradually. `ignore climate`, `climate cold` and `walls of marble`
  override it.

**How:**
- The sun's direction comes from the game's own sky: it rises in the east, passes 19° south of the zenith and sets in
  the west.
- Each style carries its own climate responses: numbers that shift with temperature, humidity, altitude and distance
  to the sea.
- **Pass when:**
  - a transect (the same build every 64 voxels from desert to taiga) changes gradually;
  - every build in it is inspector-clean.

##### Stage 15: Trees, and hard or soft ground
**You see:**
- **Trees:** buildings keep them where they can, by shifting or turning a little, or wrapping a court around a tree.
  With `clear trees` they remove whole trees, leaving no leaves hanging.
- **Foundations** suit the ground:
  - keyed into rock;
  - footings in soil;
  - rafts or piles in sand;
  - stilts in mud and marsh;
  - piles through snow.
- Sand around a dig is held back by walls.

**How:**
- **A tree finder:** trunks and crowns, read from the world's blocks. The options for each tree are scored.
- **Pass when:**
  - nothing floats in the forest test;
  - each kind of ground gets its foundation;
  - every build is inspector-clean.

##### Stage 16: On water
**You see:**
- **Shallow water:** buildings on piles, with a boardwalk to the shore.
- **Deeper water:** stone piers with a causeway or a bridge.
- **Deep water:** an island with quay walls, or a floating platform.
- Landing steps down to the water.
- Rooms stay dry, with no air pockets under water.

**Pass when:**
- the lake, river and sea tests are inspector-clean, including the water checks;
- you can walk from the shore to every room.

##### Stage 17: High in the air
**You see:** `build temple at height 40`, or one aimed at the sky, stands on a complex fit for that height, with
every part carrying its weight down to the ground and a way up:
- low: a podium with grand stairs;
- higher: terraces with ramps;
- arcaded supports like those under Roman palaces;
- a base building with rooms of its own;
- an artificial crag of natural rock with steps cut into it.

**How:** each style chooses its kinds of substructure by height and ground. Columns stand over columns, walls over
walls.

**Pass when:**
- at 10, 30, 60 and 120 voxels up, over flat ground, a slope and water, every build is inspector-clean;
- you can walk from the ground to the entrance.

##### Stage 18: Weathered surfaces: desert, overgrown, ocean
**You see:** `weathered desert 40% overgrown 20% ocean 10%`, in any mix and any degree. Without it, a build weathers
the way its land would.
- **Desert:** sand drifts against walls and on ledges, sun-bleached faces, edges worn by sand.
- **Overgrown:** moss on shaded, damp faces and on tops; vines down walls; plants in joints and on roofs.
- **Ocean:**
  - salt crust, a wet band and green slime at the water line;
  - barnacles and weed below it;
  - rust on metal.

**How:**
- A field per kind, as described under "How it works".
- **Weathering colours** are paints from the colour system: soot, salt, bleaching, damp, rust and patina, each a mode
  and an amount.
- **Bounded storage:** shares come in a few steps and only a few seeds are used, so each building adds a bounded
  number of block states.
- **Behaviour:** mixes keep their wall's behaviour. A mix that is more than half sand would fall, so sand stays under
  half, or the block is static.
- **Pass when:**
  - each kind alone, and all of them together, at 25%, 50% and 100% on both styles, is inspector-clean;
  - the states added stay within budget.

##### Stage 19: Ruins and fire
**You see:**
- **`ruined 60%`:**
  - roofs and timber go first, then upper walls;
  - columns stay standing, and arches stay whole or have fallen;
  - edges are broken and jagged;
  - rubble lies where it fell;
  - rooms fill with soil and plants.
- **`burnt 40%`:**
  - charred beams, and soot plumes above windows and doors;
  - fallen-in roofs and ash on the floors;
  - scorched stone and missing glass;
  - embers while the fire is fresh.
- Both combine with the other kinds.

**How:**
- **Decay** follows each material's durability and exposure.
- **Collapse:** whatever loses its support, by the game's bond rules, falls and becomes rubble below it.
- **Broken edges** become slabs, steps and wedges of the same material.
- **Inspector:** ruins are checked with a ruin profile: nothing may float, but open walls are allowed.
- **A fire bug to check and fix:** burnt wood seems to leave air today instead of ash. The fire code reads the fire's
  `burns_into`, not the wood's.

**Pass when:** builds from 0% to 100% on both styles are inspector-clean.

##### Stage 20: Every parameter in words, and the builder's parts as your tools
**You see:**
- **Every choice can be said:**
  ```
  build palace classical size 120 by 80 floors 2 shape courtyard facing south rooms 30
  with throne hall, 2 kitchens, library facing east, with fountain in courtyard
  walls of travertine, roof of green glazed tiles, columns corinthian, ornament 80%
  weathered desert 20% seed 7
  ```
- **`explain`** prints everything the engine filled in, ready to copy.
- **The builder's parts as your tools:**
  - `furnish selection as bedroom chinese`
  - `weather selection overgrown 50%`
  - `roof selection hip curved`
  - `stairs from A to B`
  - `door at there`
  - `column ionic at there height 15`
  - `pediment over selection`
  - `check selection`

**How:**
- **New kinds of value** in the parser: structure types, styles, rooms, materials by role and weathering. They are
  filled from the content registry, as block names are, so types and styles from mods get suggestions and colours
  too.
- **Docs:** the reference is generated as today. A new tutorial lesson, "Buildings", gets pictures; the picture box
  grows past 32³ to fit buildings.

**Pass when:**
- a test sets every `Spec` field from words;
- the output of `explain` builds the identical building;
- the docs test passes.

##### Stage 21: Phones, playing together, finish
- **Phones:**
  - generation runs below the light and the meshes near the camera;
  - preview caps;
  - the chunk-at-a-time commit, if needed;
  - memory peaks;
  - shader cost of the new patterns on the Mali and Adreno compilers.
- **Two players:** the host builds and the visitor sees it. The visitor's preview runs on their own device.
- **Pass when:**
  - the phone bench stays within 5% with a palace in view;
  - the budgets below are met.

##### Then: more styles, from the most influential down
Each gets a stage shaped like Stages 10 and 11, with research brief, textures, blocks, types and furniture:
1. Gothic
2. Islamic: early Arab, Ottoman, Persian and Moorish
3. Renaissance and Baroque (largely new numbers on Classical)
4. Indian: northern and southern Hindu temples, Buddhist stupas
5. Modernist
6. Byzantine
7. Romanesque
8. Japanese
9. Ancient Egyptian
10. Ancient Persian
11. Mesoamerican
12. Khmer and Southeast Asian
13. Andean
14. West African Sahel (mud architecture)
15. Norse and Slavic timber

Today's village, nordic, desert, mountain and tropical houses are remade as styles along the way, and then the old
builder retires. This order is my reading of influence; change it any time.

#### Budgets

| | Phone (estimated, 3× slower) | Computer |
|---|---|---|
| A house generated | under 60 ms, on a worker | under 20 ms |
| A palace 120 × 80, 2 floors | under 1.5 s, on workers | under 0.5 s |
| Masses in the preview, per keystroke | under 15 ms | under 5 ms |
| Frame time while building | no slower than today | no slower than today |
| Block states added per palace | under 20,000 | under 20,000 |
| Memory while generating a palace | under 64 MB | under 256 MB |
| New texture patterns | per-pixel cost within 10% of today's (Mali, Adreno) | — |

#### How I check it

- **Unit tests** (`testArch*` in `tests/tests.cpp`):
  - spec resolution and same cells per spec (hashes);
  - the rasterizer: sweeps, slope fitter, layer budget;
  - each inspector check, against planted defects;
  - the planner's rules: reachability, headroom, landings, door clearance;
  - proportions, blends, and weathering's state budget.
- **The inspector as a fuzzer:** in every stage, thousands of random specs per type, style, terrain and weathering
  must come out with zero problems. Repairs are counted: each one is a builder bug to fix at the source.
- **Scripted walks** (`hold` on the arrows): climb, sit, open, and reach every floor.
- **Picture tours** (`tests/arch.txt`): every type, style, blend, terrain and weathering, shown here before and after.
- Smoke tests on GL and GLES, the Windows cross-build, CI, the phone bench and the shader statistics.
- **I cannot run a phone here.** Your phone is the final check of each stage.

#### Technical notes (for the work itself)

**New files:**
- `src/arch/`: `spec`, `style`, `types`, `site`, `massing`, `roofs`, `rooms`, `stairs`, `furnish`, `elements`,
  `raster`, `sweep`, `weather`, `commit`, `preview`, `registry`.
- `src/inspect/`: `inspector`, `checks`, `repairs`.
- `data/base/arch/`: styles, types, rooms and furniture in Lua; also `models_arch.lua` and `textures_arch.lua`.
- `docs/structures.md` and `docs/styles/*.md`.
- The colour system: `src/world/paint.{h,cpp}` (paints, modes and their CPU form, colour names), `src/ui/colourwheel.{h,cpp}`,
  `data/base/colours.lua` (colour names and pigments) and `tests/colours.txt`.

**Changed by the colour system:**
- `src/world/registry.{h,cpp}`: `Layer`, `Material`, `internMaterial`, `deriveMaterial` and `mixed`.
- `src/world/world.cpp`: `writeLayer`, `readLayer` and the chunk version.
- `src/gfx/renderer.cpp` (`syncMaterials`, the paint table) and `src/gfx/shaders.cpp` (`materialColor`).
- `src/gfx/draw2d.{h,cpp}`: a triangle with a colour per corner.
- `src/game/creative.{h,cpp}`: the colour buttons and the picker panel.
- `src/cmd/lexer.cpp`, `parser.cpp`, `vocab.cpp`, `region.cpp` and `cmdutil.cpp` (`stateWords`); the `paint` command.
- `src/mods/mods.cpp`: `readLayer` and `game.layers`.
- `src/net/` (the protocol version) and `src/app/settings.*` (recent colours).

**Changed files:**
- `src/cmd/commands_gen.cpp` (`build`); `src/cmd/parser.cpp`, `vocab.cpp` and `ast.h` (new value kinds); docs
  generation.
- `src/game/player.{h,cpp}` (climbing, sitting).
- `src/game/game.cpp`: the use button and E key, see-through chunks; the arrows in `drawHUD`; input in `frame`.
- `src/build/place.cpp` (big blocks, doors).
- `src/world/registry.{h,cpp}`: model `cells`, `use`, seat and hinge; the overlap test.
- `src/mods/mods.cpp`: `l_model` fields; `game.style`, `structure_type`, `room` and `furniture`.
- `src/gfx/renderer.{h,cpp}` (see-through chunks) and `src/gfx/shaders.cpp` (new patterns).
- `src/gen/structures.cpp` (the old houses' fixes).
- `tests/tests.cpp`, README and `data/docs/commands.md`.

**Reuse, not rewrite:**
- **Blocks:** `Registry::simple`, `mixed`, `internLayers`, `withLayer`, `internXform`, `blockCells` and `canonical`;
  `layerAffine` and `orientationFrom`; `blockPieces` (`build/place.cpp`) for big blocks and turning doors.
- **Floating:** `findLoosePieces` and `bonded` (`phys/support`), and the bodies' anchoring rules (`bodies.cpp`).
- **Mixes:** `mixShares`, `blockShare`, `mixSharePercent` and `simplerTexture` (`world/mixshare`), for how a weathered
  mix behaves.
- **Site:** `WorldGen::column` (temperature, humidity, biome), `surfaceY`, `topMaterial`, `subMaterial`,
  `deepMaterial` and `seaLevelVox`; the commands' `Reader`.
- **Commands:**
  - definitions: `CmdDef`, `PhraseDef`, `P()`;
  - reading values: `Exec::ph`, `size`, `dir`, `pos1` and `blocks`;
  - edits: `EditOp`, `startList`, `Exec::edit` and `UndoRec`;
  - preview: `CommandHost::preview` and `PreviewShape`;
  - names and docs: `Vocab`, `referenceMarkdown`, and `SceneMaker` for pictures.
- **Threads:** `g_jobs` (priorities) and `postMain`.
- **Drawing:** `Renderer::drawGhost`, `cellsMesh`, `buildIconMesh` and `drawLines`.
- **Player:** `Player::update`, `fits` and `sweep`.
- **Tests:** `testWorldgenGolden` (`kStructure`), `testNoFloating`, `testNatureCommands`, `testCommands` and
  `testDocs`; script verbs `cmd`, `tp`, `look`, `hold`, `shot` and `check`.

**Player numbers:**
- width 1.8 voxels, height 6, crouching 3, eye at 5.4;
- steps up 1 voxel; a jump reaches about 4.

**What follows from them:**
- doors at least 3 × 7;
- headroom at least 7;
- hatches and corridors at least 3 wide;
- seat height 1.375 voxels (0.46 m), table 2.25 voxels (0.75 m).
- **Stairs:** half-voxel risers with 1-voxel treads (about 27°, comfortable). Steep 45° stairs only where history used
  them.

**The sun:** `SkyState::compute` uses `(cos a, sin a, 0.35)`. It rises at +X (east), is about 19° toward +Z (south)
at noon, and sets at −X. North is −Z.

**Traps:**
- `runBuild` reads kind and style flags by bit position, so adding flags earlier breaks them. `Stmt::flags` holds 64
  flags at most. New input goes in phrases.
- `EditOp::plan` runs in one piece on the main thread. Generate in jobs and give the commit a list.
- The see-through block renderer covers only 32³ around one cell, so it must be split.
- `featureSite` calls `nearStructure`, which calls `structurePlan`. The builder reads trees from the world's blocks,
  never through `featureSite`.
- `Registry::withLayer` does not test overlap.
- Mixes:
  - a mix behaves like its majority texture;
  - its alpha is the greater of the two, so a cut-out texture (leaves, vines) mixed into a wall makes the wall cut-out.
    Vines go in layers, not mixes;
  - Gradient V/H repeats every 32 voxels or less, so per-cell share steps are used instead.
- States, materials and turns are interned for good, with a cap of 2^24 each. Shares, seeds and turn angles are
  quantised.
- Pieces are skipped inside full opaque cubes. A cell holds 4 layers at most.
- Undo keeps at most 64 MiB, so a palace may be too big to undo. The command says so.
- The old builder's other faults:
  - its door steps go down to the lowest ground, not to the ground in front of the door;
  - its write box reaches only 4 voxels past the walls.

  The new engine sizes its box from the plan.

## Appendix B: shader statistics helpers

The cloud session kept these in its scratch space. Adjust the paths: `MESA` is the Mesa build directory, and `SC`
the compiled `tests/shaderstats/sc.c` harness.

`dump.sh BIN OUTDIR SURFACE REFLECT`: dumps the world shaders as compiled at one surface depth (0 Flat, 1 Shaded,
2 Parallax) and reflection setting (0 sky only, 1 Near, 2 Far):

```sh
#!/bin/sh
mkdir -p "$2" && cd "$2" && printf 'setting surface %s\nsetting reflect %s\nwait 4\nquit\n' "$3" "$4" > q.txt
TRIVOX_DUMP_SHADERS=. LIBGL_ALWAYS_SOFTWARE=1 timeout 300 xvfb-run -a -s "-screen 0 640x480x24" "$1" --gles --test q.txt > q.log 2>&1
```

`table.py DIR`: one line per material (variants.py's cases) and for the two whole programs. Each line gives Adreno 630
instructions, then instructions, cycles and spills:reloads for Mali-G52 and G57. Run it from the repository root.

```python
#!/usr/bin/env python3
import subprocess, sys, os, re, glob
D = sys.argv[1]
M = os.environ["MESA"]; SC = os.environ["SC"]
subprocess.run(["python3", "tests/shaderstats/variants.py", D + "/world_opaque.frag", D + "/var"], check=True, stdout=subprocess.DEVNULL)
def run(driver, gpu, vert, frag):
    env = dict(os.environ, MESA_BUILD=M, SC=SC, DRIVER=driver, GPU=gpu)
    out = subprocess.run(["sh", "tests/shaderstats/stats.sh", vert, frag], env=env, capture_output=True, text=True).stdout
    if "FAIL" in out: return "FAIL"
    if driver == "freedreno":
        return str(max([int(m.group(1)) for m in re.finditer(r"(\d+) instr, (\d+) nops", out)] or [0]))
    best = None
    for line in out.splitlines():
        m = re.match(r"(\d+) instrs?,.*?([\d.]+) cycles.*?(\d+):(\d+) spills:fills", line)
        if m and (best is None or int(m.group(1)) > best[0]): best = (int(m.group(1)), float(m.group(2)), m.group(3) + ":" + m.group(4))
    return "%d/%.1f/%s" % best if best else "?"
rows = [("PROGRAM world_opaque", D + "/world_opaque.vert", D + "/world_opaque.frag"),
        ("PROGRAM world_quads", D + "/world_quads.vert", D + "/world_quads.frag")]
for f in sorted(glob.glob(D + "/var/*.frag")):
    v = f[:-5] + ".vert"
    if not os.path.exists(v): open(v, "w").write(open(D + "/world_opaque.vert").read())
    rows.append((os.path.basename(f)[:-5], v, f))
print("%-22s %10s %22s %22s" % ("case", "Adreno630", "G52 instr/cyc/spill", "G57 instr/cyc/spill"))
for name, v, f in rows:
    print("%-22s %10s %22s %22s" % (name, run("freedreno", "630", v, f), run("panfrost", "7212", v, f), run("panfrost", "9003", v, f)), flush=True)
```

Compare two builds by making tables for both at the same five settings: `2 1`, `2 0`, `1 1`, `1 0` and `0 0`. If
`variants.py` has changed between them, use the older build's own copy of it for its tables.
