# Trivox

Trivox is an original creative-mode voxel sandbox written in C++. Each block is a third of a metre, so a person is 6 blocks tall. The same code and the same touch-first controls run on Android, Windows and Linux, and players on all three can play together.

Status: early development. The world, building, physics, lighting, unlimited view distance, the creative menu, mods and multiplayer all work.

## Download

Every push to `main` is built for all three platforms. The files are on the [Latest build](https://github.com/worldshapergame/trivox/releases/tag/latest) page:

- **Android:** `trivox-android.apk`. Open it on the phone and allow installing from that source. Later builds install over earlier ones.
- **Windows:** `trivox-windows-x86_64.zip`. Unzip it and run `trivox.exe`.
- **Linux:** `trivox-linux-x86_64.tar.gz`. Unpack it and run `./trivox`.

## What's in it

- **Everything is procedural.** There are no image files: textures are generated in world space, so they never tile.
- **Realistic surfaces.** Every texture is shaded from its own light, base and shadow tones, and has real depth: mortar
  sits back between bricks, boards and metal panels are bevelled, cobbles are domed, bark is furrowed, leaves curve and
  tilt, knitted wool has stitches. Each texture also carries roughness, metalness, height and slope, and an index of
  refraction.
  - Glass is never even: each pane is its own melt, thicker and thinner in broad waves and drawn-out streaks, deeper
    in colour and less clear where it is thicker, with patches of weathered haze; its reflections waver with it.
  - Glowing blocks glow unevenly: a lamp is brightest in the middle of its frosted diffuser and dimmer toward its
    unlit frame and behind its bars, glowstone and crystal facets each glow at their own strength, and molten lava is
    hotter in some places than others. The light a block gives is the average of what it draws glowing.
- **Physically based reflection.** Surfaces reflect by their roughness, metalness and index of refraction (GGX
  microfacets, Fresnel, energy conserved), from light that is really there:
  - the light atlas also stores how much of the sun and of the sky each place sees, so the sun's light falls on each
    texel's own normal, and its highlight shows only where sunlight reaches (shadows cut it, glass tints it);
  - the sky is reflected only where it is in view (a covered or cave surface reflects its dim surroundings instead),
    with glancing angles reflecting more, so water and glass mirror the sky at a low angle and let you see in from
    above; moving lights (a carried torch) give highlights too;
  - lamps and glowing blocks light each texel from where they are: the light's rays also record, for each face, where
    its light comes from (the lamps' middle, or the mean direction of the sky's and bounced light), so bumps,
    bevels and the sides of bricks turn toward a lamp or away from it, and a lamp placed by hand gives highlights as
    soon as its light is in, by day as at night (not only lamps that fall); by day it lights what is around it as
    brightly as the same lamp dropped there, in its own colour (the stored light goes up to 64 where the sun gives a
    floor about 3, so a lamp's light on top of the sun's is not cut off);
  - smooth surfaces (water, glass, ice, polished stone, tiles, metal) reflect the world itself: their reflected rays
    run through a copy of the blocks around the camera on the GPU and show the blocks they meet as those are lit,
    lamps and lava glowing in them, what is behind the camera or off screen too (world-space, not screen-space).
    Settings > Graphics > *Reflections*: *Sky only*, *Near* or *Far* (the default);
  - metals' colours are their measured reflectance (iron 56%, copper, gold), tarnish is an oxide, not metal;
  - thin films interfere for real: heat-tinted titanium (straw, bronze, purple, blue with the oxide's thickness),
    bismuth crystals, iridized glass, at red, green and blue wavelengths, washing out as real thick films do.
  - Settings > Graphics > *Surface depth*: *Flat* (cheapest: plain colours, no reflection), *Shaded* (each texel lit
    by its own normal, reflections) or *Parallax* (bricks, tiles, boards and panels stand out of their joints for
    real: seen at a slant they hide the joints behind them and show their sides, lit as sides, and the boxes shade
    the joints from the sun or a lamp; the default, on phones too). What each costs a phone:
    [docs/phone-performance.md](docs/phone-performance.md).
  - With Show statistics on, *Texture channels* shows one channel at a time: colour, roughness, metal, height or the
    surface normal.
  - Mods set them per texture (`roughness`, `metal`, `relief`, `parallax`, `ior`, `film`, `film_ior`) and per pixel in
    their own patterns (see `data/base/textures.lua`).
- **Connected textures.** Blocks of the same kind side by side look like one thing:
  - log ends in a square (2 x 2 up to 8 x 8, standing or lying) are the cut of one thick trunk: its growth rings around
    the square's middle, a darker heartwood and bark only around the outside (a 2 x 3 stays separate logs);
  - glass side by side is one window and lamps one light panel, framed only around the outside;
  - water shows foam lapping at the shore, sand is wet along the waterline, and lava has cooled to a dark crust along
    its edges;
  - grass and snow cover runs down the side of each step of a slope, so a hillside of steps stays green.
  Mods choose it per texture with `connect` (`trunk`, `frame`, `shore` or `none`; see `data/base/textures.lua`).
- **Worldgen.**
  - The world creator's settings shape the world; a preset only sets the sliders. **Sea level** moves the water, not the land: raise it to drown the lowlands, lower it to drain the seas (rivers still cut down to just under the water). **Flatness** pulls the land toward a flat **ground height** (1 is a flat world), and rivers, caves, trees and plants still come with their own sliders, so a flat world can have rivers, forests, caves and flowers. **Land** gives more land or more sea. **Biome** makes all the land one biome (the sea and shores stay). **Grass**, **Flowers**, **Mushrooms** and **Details** (stones, twigs, fallen leaves, rocks, logs) set each kind; **Vegetation** scales them all. The Flat preset is grass on flat ground at 4 m with everything else off. Worlds saved before keep their land as it was.
  - Terrain is smoothed with slopes. Where a hill turns an inside corner, two slopes share one cell.
  - Buildings have foundations that go down to solid ground.
  - Trees have roots. Thin wood (branches, roots, bent palm and acacia trunks, cactus arms) is built block by block. Each block touches the next through a face: a pillar where the wood runs straight, two stubs in one cell where it turns. Palm fronds and vines hang on what holds them.
  - Tree crowns are made of leafy branches, not blobs of leaves. Limbs grow from the trunk and fork into twigs, and every twig carries its own spray of leaves, drooping a little, with side shoots, so you can see the branches and the sky between them. Oaks get a rounded crown, birches small hanging sprays up the trunk, spruces whorls of needle-covered branches (a fishbone of shoots, snow on top in cold places), jungle giants a broad high canopy and acacias a flat umbrella. A forest shows fewer faces than the old leaf blobs did, so it costs phones less to draw and to light.
  - Small things are turned, sized and moved about: grass tufts, flowers (sometimes two in a cell), mushrooms with pale stems and red or brown caps (alone or in pairs), pebbles, stones, twigs, fallen leaves and blossom petals, reeds, lily pads, seagrass, moss, crystals and cave cones all come in many turns and sizes, so no two patches look alike. Each kind is a fixed set of copies built from integer turns, so every device makes the same world.
  - Bigger than a voxel: giant mushrooms (a stem up to 5 voxels high under a cap up to 6 across) grow in swamps and forests, and turned, tipped rocks lie half sunk in the ground of plains, mountains and deserts. They are written as pieces, like blocks you place at that size.
  - Nothing generates floating. Every chunk is checked for matter that hangs on nothing. A stone left in a sand bank becomes sand, and tiny crumbs go. Anything bigger falls once the chunks around it have loaded. Roots never cut loose what stood on the ground they replace.
- **Buildings, being remade.** A structures engine is on its way: any structure (a palace, a tower, a well, a fountain, one inside another) in any architectural style, in blends of styles and in styles that never existed, fitted to the ground, the sun, the climate and what grows around it, and made from commands with the same power as the world generator. It comes in stages; the plan, the test land and the measurements are in [docs/structures.md](docs/structures.md).
- **Building with any shape.**
  - Around 60 models: slabs, stairs, slopes, pillars, arches, furniture, plants and more. There are no separate corner models where two models in one cell do the job: an inner stair corner is two stairs in one cell. Worlds saved with the old corner models load them as those pairs.
  - Any texture works on any model, and two textures can be mixed with patterns such as veins, spots, stripes or overlays.
  - **Any colour on any texture.** In the creative menu, the colour button over the texture list (over each of the two
    lists with Mixing on, so each texture of a mix has its own colour) opens a colour picker: a hue ring with a
    triangle inside that turns with the hue (drag on the ring for the hue, in the triangle for lightness and
    strength), R G B and H S V sliders and a #RRGGBB field that follow each other, how the colour lies on the texture
    and how much of it (*Amount*), the last 12 colours used and a row of historical pigments.
    - *Paint* (the default): the block comes out the colour picked and keeps its texture's light and dark. The other
      modes work as image editors have them: Multiply, Screen, Add, Subtract, Overlay, Soft light, Hard light, Darken,
      Lighten, Colour, Hue, Saturation, Luminosity, and Replace (the colour itself; the relief still shows).
    - Coloured blocks are lit as they look: coloured glass colours the light through it, a coloured lamp shines in its
      colour, light bounced off a coloured wall takes its colour, and reflections and distant terrain show the colours.
    - Commands take colours too (`marble coloured #c03020`, `vermilion planks`, see [Commands](#commands)), and so do
      mods. Saves and multiplayer keep them; a world without coloured blocks is still read by older builds. A world
      holds up to 65,535 different colours: past that, a command takes the nearest one there is and says so.
    - A coloured block costs the phone nothing more to draw: each texture in each colour is drawn from a coloured copy
      of the texture, with the same pattern. A phone holds at least 1,893 such copies (most hold thousands more);
      past that, more are drawn without their colour (see
      [docs/phone-performance.md](docs/phone-performance.md#colours-on-blocks)).
  - Up to 4 models can share one cell (the "Inside" mode), as long as their solid parts don't overlap. Plants, panes
    of no thickness and blocks you see through (glass, leaves, water) fit with anything: a lantern goes in a glass
    case. Tapping one of them breaks just that one.
  - **Furniture at real size.** Some models have the size of the real thing: a dining chair is 1.5 × 3 × 1.5 voxels, a
    dining table 4 × 2.5 × 2.5 and a single bed 3 × 1.5 × 6. They are placed at that size, by hand and by commands
    (`place single bed`). The rotation pad still turns them, and its size scales them from their real size. Mods give
    a model its real size with `cells = {w, h, d}` (see `data/base/models.lua`). The largest is 64 voxels; bigger
    things are made of several blocks.
  - **Cornices along any slope.** A line or a curve of a cornice or a moulding is laid along the way at any slope or
    bend, as turned copies with no gaps or steps, its back against the wall beside it
    (`line from here to there with stone cornice`). Mods make such a profile with `profile = true`.
  - **Arches that build themselves.** Roman, Gothic, segmental, Arabian (horseshoe) and Indian (multifoil) arch
    blocks: lay them as two legs and a row over the top, as an upside-down U or a square's top and sides, and the
    opening between becomes that arch, of any span. Each wedge stone (voussoir) stands out of the wall with its
    edges chamfered and its joints cut in and darker, so the stones read from near and far. The old one-block
    arches stay.
  - **Columns of the five orders.** Tuscan, Doric, Ionic, Corinthian and Composite each have a column block. One alone
    is the order's base; stacked, the blocks become one column as tall as the stack: its base, a shaft made for that
    height (tapered by its height and swelling as Vitruvius gives it, with the order's flutes) and the order's capital
    on top. Columns side by side in a square of any size (2 x 2, 3 x 3, ...), as tall as each other, become one
    column that much thicker. Breaking a block builds again what is left. Each order's capital is also a block of
    its own. The bases and capitals are made in Blender (`tools/models/classical.py`).
  - **Mouldings that build themselves.** The cornice, the moulding and the skirting: laid along a wall the blocks
    stay a run of the moulding; blocks standing k high and k deep (2 x 2, 3 x 3, ...) along a run, as long as each
    other, become one moulding k times as big; where two runs of one size meet at a right angle the corner block
    turns the moulding round it, mitred, outside a building's corner or inside a room's. Each kind's two corners are
    also blocks of their own.
  - **Arches, columns and mouldings at any angle and size.** Turned with the rotation pad (any angle, not only
    quarter turns: tilted, leaning, upside down, lying on their back) or sized, these blocks still build themselves.
    Place the first, then tap each next one onto a face of the one before (up one leg, across the top, down the
    other; a column's blocks onto its top): each goes in beside the last, along its own slant, and the group builds
    the same arch, column or moulding as upright, turned and sized as its blocks are. A leg still short when the
    arch builds hangs down past its blocks: tap the side or underside of what hangs to make the leg longer.
  - **Models of any detail.** A model may have any number of polygons (a Composite capital has about 40,000): a tree
    of boxes over them keeps taps, collisions and light as quick as for a simple one. Mods can make a family of models
    on demand (`game.family{prefix = ..., module = ..., fn = ...}`: `data/base/columns.lua` makes each column's shaft
    the first time a column of that size is built).
  - **Roofs at any pitch.** `roof selection pitch 35 with slate` puts a gable over an area (`facing south`: one
    slope). 45° is built of wedges and 26.6° of half wedges; gentle roofs of layers; any other pitch of turned layers
    with blocks under them, with no gaps and nothing sticking through.
  - A block stands on the face you place it on, and its front (a stair's low step, a slope's low edge) faces you: on the ground or a ceiling it turns toward where you look from, on a wall it faces out of the wall. Slabs, stairs and slopes placed on a ceiling or the upper half of a side hang upside down.
  - Slabs, layers, panes, walls and pillars grow thicker: tap one with another of its kind in the same texture (on a side it grows from) and it becomes the thicker model. Two slabs make a full block.
  - **The rotation pad** (above the mode button in Place and Inside modes on touch screens; keys on PC, with no buttons on screen) turns, mirrors, sizes and moves the next blocks. Its buttons work as you see the block (it is placed facing you), whichever way you look:
    - top corners: mirror left-right (vertical line) and up-down (horizontal line);
    - top and bottom middle: tilt away from you or toward you;
    - middle left and right: roll to the left or right;
    - bottom corners: turn left or right about the vertical.
    Each press turns by the step (15 degrees at first). The middle shows the block as it will be placed on the ground, seen from where you look and as big as the box takes, with a thin arrow pointing the way you face. Tap it to straighten the block (turn and mirrors back). Hold it for the settings: the step (typed, or one degree at a time with - and +), the size (a quarter of a voxel to 8 voxels) and an offset (to your right, up, toward you), all shown live on a bigger preview with the one-voxel cube drawn around it so you see what sticks out. After each turn or mirror the block shows see-through for a moment where it would go.
    On PC: Up and Down tilt, Left and Right roll, Ctrl + Left and Right turn about the vertical, `,` mirrors sideways, `.` mirrors upside down, Backspace straightens, and R opens the settings (which also list these keys).
  - Turned, mirrored, scaled and moved blocks are real blocks: they collide, carry weight, cast shadows and are saved and shared in multiplayer like any other. A block bigger than a voxel, or one that sticks out of its cell, is stored in pieces, one per cell it reaches. A piece that would overlap a solid part of what is already in a cell (by the same rule as Inside) is left out there. A tap (or click) breaks it like voxels: only the piece in that cell goes. Holding breaks the whole block. Where a piece is gone, the pieces left are closed with flat cut faces, so a block missing pieces (broken, fallen, or placed into another block) never shows holes into its inside.
  - **Blocks behave like their texture.** A block made with the sand texture falls like sand whatever its shape; water flows, wood burns, lamps glow. A mix behaves like the texture that covers most of the block. At exactly half each (as the sliders show it, to 1%), the simpler, more static texture wins: solid before powder, liquid, gas and fire.
- **Rigid voxel physics.**
  - Anything no longer connected to the ground breaks off and falls as one piece. Cut a roof loose and it drops.
  - Pieces can be pushed, stacked, picked up and turned. A piece you push glides along at its own pace (heavier pieces are slower) instead of jumping a block at a time, and a carried piece glides after your aim.
  - A carried piece turns with you: when you turn, it turns too, 15 degrees at a time about its vertical axis, so the side facing you keeps facing you. While you carry something, the rotation pad (or its keys) turns it any way you like, a step at a time; its middle turns it back the way it came loose. A turned piece keeps its exact blocks: it is drawn, lit, shadowed and edited turned, stays turned when dropped, and is saved and shared in multiplayer that way. It collides with its blocks sampled onto the world's grid, so it rests on the ground and stacks like any other piece.
  - Whether two blocks are connected depends on their real shapes. For example, a block does not stick to the top of a bottom slab.
  - Physics runs on worker threads, so the frame rate does not depend on how many pieces are moving or how big they are.
- **Exact collision.** Players and falling pieces collide with each model's real shape. Slopes use a 1/16-block staircase that follows the visible surface.
- **Falling sand.** Sand, gravel and snow pile up. Water and lava flow, fire spreads, and smoke and steam rise. It runs cheaply on a background thread.
  - **Water finds its level.** Connected water levels out like communicating vessels: fill one side of a U-shaped pipe and the other side rises to match; dig a pit beside a pond, open it to the pond, and the pit fills to the pond's level while the pond drops by as much (water is never made or lost). Water open to the air that cannot flow any lower looks, through the water it touches, for a free cell below its own level. Each search is bounded, and a search that finds nothing is not repeated in the same tick, so a still lake costs almost nothing, on phones too.
  - The simulation moves whole cells, so sand, water and the like turned or resized to more than a cell are placed as whole cells: every cell whose centre the block covers gets a whole block of it. Sand twice the size is 2x2x2 cells of sand, and water three times the size is 27 cells of water, which then fall and flow like any other. A turned block that sticks out of its cell becomes the one cell it mostly fills. One small enough to stay inside its cell keeps its turned shape and falls as it is. The see-through preview shows these cells before you place them. Pieces of such blocks from older worlds become whole cells the first time they move.
- **Explosives.** Two textures blow up: *TNT* (a bundle of dynamite sticks) and *nuclear* (yellow, stamped with the
  radiation symbol once per block face in staggered rows). Build anything from them (a block, a slab, a mix with
  stone) and it carries as much explosive as it holds.
  - Fire, lava or another blast sets them off. Every explosive voxel joined to the one that caught goes off with it as one blast,
    so a bigger lump is a bigger blast: the energy is per voxel, and the reach grows with its cube root, as real craters do.
    The fuse fizzes and smokes for 2.5 s (a nuclear one hums for 4 s). A charge set off by another blast goes off a
    moment later, so chains ripple outward, and charges going off together close by merge into one bigger blast.
  - The blast's rays break what they can and are slowed by what they cross: stone shelters more than dirt, a wall
    shields what is behind it. The crater's walls are scorched black (char is mixed into their texture, more near the
    centre). Pieces of the walls break off in irregular fragments that tumble away. Sand, gravel, water and gas are
    thrown outward as far as their weight allows, then fall and flow back. Every loose piece nearby is thrown away
    from it, even pieces that were standing still or attached, and players are knocked back when the shock reaches them.
  - You see a fireball and flash that light up the surroundings in real time, sparks, flying debris, a ring of dust
    along the ground and smoke rising. A nuclear blast is far stronger and wider: a blinding flash, a mushroom
    cloud that climbs for seconds with its fireball glowing inside, a base surge of dust, and fires burning across the area it reaches.
  - Built to go off by the hundred: the blast is worked out on a worker thread, and the main thread spends at most
    about 2 ms a frame putting its changes into the world. In a test chain of 360 charges, the main thread spent 0.4 ms a frame
    on average. Particles are capped at a few thousand and drawn in a few instanced draws.
  - In multiplayer the host works the blast out and everyone sees, hears and feels the same blast.
- **Sound.** Explosions and fuses are synthesized when they happen; no recordings ship with the game. Sound reaches you at
  the speed of sound (a blast 340 m away is heard a second after it is seen). It gets quieter and duller with
  distance and comes from its side. TNT cracks and thumps. A nuclear blast is a deep, long roar with the ground shock
  and rolling thunder after it. Many blasts at once are mixed into one roll instead of clipping. Volume: *Settings > Other*.
- **Per-face lighting.**
  - *Shadows* mode: sun shadows, sky occlusion and lamps.
  - *Path traced* mode: progressive multi-bounce lighting that converges, then stops working (a block resting as a
    body too: its face on the ground, which no light reaches, keeps the light it has).
    - It is smoothed: light is blended across each face and its neighbours, so the light values never show as blocks.
    - Light appears everywhere quickly, with a first rough pass over every chunk, and then sharpens. The *Unlimited* quality keeps sharpening while nothing changes, as far as the device allows.
    - Edits and detail changes start from the light that was already there instead of from black.
    - There is no minimum brightness: a sealed room is pitch black. **Auto exposure** adapts to bright and dark places, as eyes do.
    - Lamps cast shadows from what they sit on or in. A lantern on a table leaves the floor under the table dark.
  - Light rays hit the exact shape of every block, including slopes, slabs, stairs and loose pieces.
  - The smoothing and the path tracer's denoising cover model faces too: their light is blended across each face as a block face's is, a row of slopes, slabs or stairs is smoothed like a flat floor, a stair's top step set into a floor blends into the blocks beside it, and while few samples are in they average a wider area.
  - **See-through blocks are drawn back to front**, face by face, as you move, so a wall of coloured glass behind another never shows in front of it. Where water meets ice or glass, only the ice's or glass's face is drawn (two see-through faces in one plane made a dark wall along a frozen sea's edge). Water under ice fills its cell up to the ice.
  - **Tinted light.** Glass, water, ice and other see-through blocks colour the light that passes through them by the average colour of their texture: red glass casts red sun shadows and red skylight, a lamp behind blue glass lights the room blue (in both lighting modes, CPU or GPU), and deep water turns light blue-green. Stained glass passes only its own colour; clear glass passes nearly all light. Light too bright for the screen keeps its colour instead of turning white; only far brighter light (what glows, the sun's glint on water) washes toward white, more the brighter it is, as in an eye or a camera, so a lamp's hot middle and lava's hottest streaks show brighter than their edges.
  - When the sky's light changes (the sun going down, or the time set in Pause > World), every chunk's light is scaled to the new level at once, near or far, and then refined, so nothing keeps daylight into the night.
  - **Real nights.** A night is as dark as a real one. The moon goes through its phases (a 29.5-day month) and lights the night by its phase: a full moon gives a dim, blue-grey light with soft shadows, a crescent much less, and a new moon leaves only starlight. Auto exposure adapts your eyes, but a moonless night stays almost black, so bring a lamp.
  - **Light detail** (Settings > Graphics): each block face can hold N×N light values instead of one, from 1×1 up to 8×8, which gives sharper shadows and finer light. The **Auto** button picks the most detail the device can handle while keeping 60 fps.
  - Lighting work follows what you can see. Faces that are off screen or turned away from you get only basic light, and detail goes to the nearest visible faces first, never finer than a few pixels on screen. With fewer faces in view, Auto can afford more detail for each.
  - A frame-time guard limits how many lighting threads run, so lighting never drags the frame rate down.
  - **GPU light tracing** (PCs, Settings > Graphics, on by default). With path-traced lighting, on a computer whose graphics driver has OpenGL 4.3, the graphics card traces the light rays:
    - It keeps a copy of the light-blocking blocks around you, exact shapes included, and updates it with every edit before the next rays.
    - For each light sample it traces the sun, the sky or a bounce, and the lamps nearby. The CPU still decides what needs light and adds up the results, so the light is the same as the CPU tracer's.
    - It frees the CPU cores for loading and meshing chunks.
    - World generation, physics and everything multiplayer depends on stay on the CPU, so a PC with GPU tracing plays with phones and other PCs as before.
    - Without OpenGL 4.3 (phones, macOS, old drivers), the CPU traces light as before, and the setting says it is not available.
  - **Coloured light.** A glowing block lights its surroundings in the average colour of its glowing face, so a red lamp casts red light.
  - **Light that moves.** A glowing thing you carry, or one that falls or slides, lights what is around it as it moves, every frame, in its own colour; so do explosions, with a flash that fades. Up to 8 of the brightest such lights near you are drawn at once, without shadows, so it costs the same on a phone.
- **Unlimited view distance.**
  - Past the full-detail chunks, the terrain carries on as real voxels that double in size each time the distance doubles (2, 4, 8 … blocks). Each step outwards costs about the same, so seeing 16 km costs little more than seeing 2 km.
  - Distant terrain comes straight from the world generator, in the same shapes and materials. Trees stand where they really are, trunks included. Near you, a distant voxel of leaves or branches is drawn as three crossed cards cut out in the shape of the real tree in it, so pines are pointed and crowns round (on the nearest three levels; *Distant trees* can turn the cards off). Houses, towers, ruins and wells show while they are a pixel or more: block by block nearer, then as small boxes in their roof and wall colours. With *Distant detail* on Medium that is out to 2.5–4 km on a phone (by the resolution it picks), and on High 8 km on a full HD computer screen, with the view distance set that far. Far forests are a mix of the canopy's colour and the ground's, the ground's outline is kept to half a distant voxel, and each face of a distant voxel has its own colour, drawn by a shader that costs a tenth of the world's. It has sun shadows and sky light, and your edits show in it, walls one block thick included. Next to the full-detail chunks it is made a second time from the real voxels, a few seconds after it appears, so it shows what the chunks hold there: overhangs, cave mouths, every edit (the nearest level on phones, the nearest two on computers). Nothing is a painted backdrop or a smooth stand-in surface.
  - Settings > Graphics:
    - *View distance*: 2 to 256 km. The default is 256 km.
    - *Distant detail*: how big a distant voxel may look, in pixels of the 3D picture: 12 (Low), 8 (Medium), 6 (High) or 4 (Ultra). A bigger or sharper picture gets more distant voxels, so it looks as fine as a small one. The default is Ultra.
    - *Distant trees*: near trees as blocks of their real shape (Blocks), or as crossed cards cut out as their leaves on the nearest level of distant terrain (Cards, near) or the nearest three (Cards, the default). On a phone the cards cost about a tenth more time per frame.
    - Distant terrain keeps to a memory budget (64 MB on phones, 256 MB on computers, of GPU memory). If a setting asks for more, near trees are drawn as whole voxels again (the crossed cards go first), then distant voxels get bigger (all of them by the same share), and the statistics line says so.
    - *Render distance*: how far the full-detail chunks go, in chunks of 32 blocks: 6 on phones and 24 on computers to start with. They reach it all around. Every chunk has its light: at 24 that takes about 140 MB of GPU memory, in pages of 64 MB, up to four on a computer (a phone's 6 chunks fill a quarter of one). Before 11 December 2026 it all had to fit in one, and chunks past it were lit flat.
  - How it works, and the measurements: [docs/distant-terrain.md](docs/distant-terrain.md).
- **Runs on phones.** Every texture is computed per pixel, so phones are limited by how many pixels they shade.
  - **3D resolution** (Settings > Graphics) draws the world with fewer pixels than the screen and stretches it to fit; the interface stays sharp. **Auto** (the default) measures the GPU time of each frame (or, where the phone can't, the frame times) and picks the sharpest resolution that keeps 60 fps.
  - Settings > Graphics > Show statistics shows the frame, CPU and GPU time and the 3D resolution in use.
  - How the shaders were made cheaper for phone GPUs, and the measurements: [docs/phone-performance.md](docs/phone-performance.md).
- **Lua 5.4 mods.** The base game is itself a mod. Import a single `.lua` file, a mod `.zip`, or a zip containing many mods, and manage them in the Mods screen.

## Playing together

Friends can join your world from anywhere, on any mix of Android, Windows and Linux. No server or account is needed,
and nobody has to change router settings.

1. **Host:** open one of your worlds, press Pause and choose **Play together**, then **Open to friends**. You get a
   code like `N7JS-AXKV`. Send it to your friends any way you like (**Copy code** puts it on the clipboard).
2. **Friends:** on the title screen choose **Play together**, type the code and press **Join**.

- Up to 8 players. Everyone sees the others, their names and what they build, and can chat (T, or the chat button).
- The code works for anyone already in the game: a friend who is visiting finds it under Pause > Players and code,
  and anyone they give it to joins the same game.
- The world stays the host's. Visitors' edits are saved in it, and the host's world keeps running while the host is
  in a menu. When the host closes the game to friends or quits, everyone else goes back to the menu.
- **Mods:** a visitor plays with exactly the host's mods. Mods the visitor already has (the same version) are used as
  they are; the others are listed with their size and downloaded from the host once the visitor agrees. Downloaded
  mods are kept apart from the visitor's own and deleted when they leave, so their own mods, settings and worlds are
  never changed.
- **How it connects:** devices connect directly to each other (peer to peer over UDP). To find each other they leave
  short notes on free public servers: Nostr relays (secure WebSockets on port 443, which almost every network allows)
  and, as a second path, MQTT brokers over TLS. The notes are encrypted with the room code's key and signed with a
  throwaway key made for that session, so the servers can't read them, see no account and never see the game itself.
- **Encrypted between players:** everything the devices then send each other (chat, the world, edits, positions) is
  encrypted and authenticated with ChaCha20-Poly1305, under a key for each direction of each connection made from
  the room code and both sides' connection credentials. Someone on the same Wi-Fi sees noise, and nothing from a
  device without the room code is accepted. Offers and answers carry the game's protocol version, so a player on a
  different version is told to update instead of waiting.
- **Rules:** the first time someone opens Play together, the game shows the [Play together rules](docs/play-rules.md)
  (what isn't allowed, and how to mute, block, report and remove) and asks them to agree. Settings > Other > About and
  licences shows them again.
- **Getting through routers:** each device asks free STUN servers (Google's, Cloudflare's and others, one of them on
  port 443) how its network maps addresses, tries IPv6 too (which skips most carrier NAT), and asks the home router to
  forward a port where the router allows it (UPnP or NAT-PMP; the port is given back when the game ends). Each side
  tells the other what it found, so when two networks can't reach each other the game says whose network is the
  hard one and what to try: usually Wi-Fi instead of mobile data, or a phone's hotspot. Two strict networks (often
  two phones on mobile data without IPv6) can't connect directly; nothing free can join those.
- **Check connection** (on the Play together screen) shows what this device's network allows: how many room servers
  it reaches, whether its NAT is open, moderate or strict, whether IPv6 works and whether the router forwards ports,
  with what that means for friends.
- **Players** (Play together while in a game): each other player has **Options**:
  - **Mute** hides their chat for this game.
  - **Block** hides their chat from then on, by name. When you host, it also removes them, and the game refuses them
    when they try to join again. The Play together screen lists blocked names, each with **Unblock**.
  - **Report** opens your email app with a message to the game's support address. It holds their name, the time, the
    game version and their last chat lines (even muted ones), and you add what happened. A build without a support
    address copies the report instead.
  - **Remove** (host only) takes them out of the game. They can come back with the code unless blocked.
  Names are what players call themselves, so blocking keeps a name out, not a person.

## Building tools

Shapes, carving, copies and the switches of a world editor are part of the ordinary Place and Break, on a phone as
on a PC. What you hold shows first as a see-through preview (a ghost), the rotation pad turns, mirrors and sizes
whatever it is, and each action is one step of undo, shared with the commands' `undo`.

- **The Build wheel** picks a shape and its settings: hold Left Alt on a PC (let go over a shape to pick it; a tap
  of Alt flips between Single and the last shape), hold the mode button on a phone, or tap the shape chip left of
  the rotation pad.
- **Shapes:** Single (a tap, as always), Line, Wall, Floor, Box, Ball, Prism (3 to 64 sides, a top size that makes a
  cone or a pyramid, a star), Circle, and Face. Filled, hollow (1 to 5 thick) or frame; equal sides on or off.
  - **Smooth** (the default): slanted lines, walls and floors are made of blocks turned to follow them (a diagonal
    beam is planks laid along it), and round shapes trim their edge blocks to the exact surface. **Stepped** is the
    classic block look.
  - Each block goes in as a tap would put it, at the held block's size: a wall of 2-voxel stones is laid stone by
    stone, and arches, columns and mouldings in a shape build themselves.
  - Break takes the same shapes away: a smooth Ball in Break leaves a round hole.
  - **Extra points** bend and stretch a shape: a line becomes a curve through them, a wall follows the curve, a
    floor takes them as its corners, a box or a ball grows to take them in, a prism's top leans to them, a circle
    goes through three at any tilt.
- **Face** (WorldShaper's truder): aim at a face and the flat surface it belongs to is picked, across different
  blocks. Place pushes it out a layer at a time, Break pulls it in. Options: depth, the whole face, its edges, its
  inside or a border round it, overwrite, the held block or the face's own blocks, corners joined or not.
- **Carving:** switch Break from Cells to Carve and the held block becomes the cutting tool, at the pad's turn, size
  and offset. A ball 2 voxels wide makes a round dent, a turned slab a slanted notch, an arch an arched doorway;
  a Line of balls cuts a smooth groove. Every model is cut exactly, including arches, columns, ladders and loose
  bodies, and a carved ladder can still be climbed. A copied build can carve too (see Select).
- **Repeats** (the wheel's right panel), up to 4 chained, on taps, shapes, Face, carving and stamps: **Mirror** (up
  to three planes, or one through three points at any tilt), **Array** (a count and a step, straight or along a
  curve through points, turning with it), **Radial** (slices round an axis), and **Random** (each block from the
  hotbar slots you tick, at random or in turn). Their planes and axes show as fine drifting lines.
- **Select** (a mode: B on a PC, or a tap on the mode button's list): two corners make a box, a double tap (Ctrl+click)
  takes the joined blocks of one kind, and the box's sides can be dragged. Then Copy, Cut, Paste, Duplicate, Move,
  Stack, Smear, Erase, Fill, Replace, Mirror and Extrude.
  - A pasted copy floats as a ghost with handles: move it, turn it to any angle and size it with the pad (a phone:
    drag it, pinch to size, twist to turn by the pad's step, or by any angle with Turn: free). It stays for more
    stamps until Done.
  - **Copies:** +N spreads N copies from where it was copied up to the ghost, sharing out its turn and size, so a
    row twists and tapers; -N repeats the whole move N times, for spirals and coiling stairs.
  - **How it lands:** Exact (every block keeps its own turn, size and offset), Stepped (a block per cell), Loose (one
    body that rests on what is under it) or Carve (its shape is cut out of what is there). It overwrites everything,
    only solid blocks or only air.
- **Powers** (the wheel's right panel; a chip beside the hotbar shows each one on):
  - **Air:** with nothing nearer, a tap places in the air at a set distance (3 to 48 voxels).
  - **Replace:** placing swaps the block you aim at for the one you hold.
  - **Fast:** a held button keeps placing or breaking wherever the aim sweeps (a phone: hold still a moment, then
    drag), never on what that hold just placed and never through what it just dug.
  - **Static:** what you place never falls (the pad's Static).
  - **Far reach:** 256 voxels instead of 96.
  - **No clip:** flying passes through blocks (off: flying bumps into them).
- **Survival building** (Pause > World, `building survival`, or `rule survival building on`): every tool and power
  stays, limited in reach. One action reaches 15 voxels from the eye, 32 voxels a side, 1,024 blocks and 8 copies
  and repeats multiplied together; a selection is 32 voxels a side at most; Far reach and No clip are off. A preview
  past a limit fades, its box is crossed and it says why. In a shared game it is the host's setting, and the host
  checks what visitors build.
- **The look says what will happen**, not a colour: a thin solid outline and a soft shimmer to place, a marching
  dashed outline and sliding stripes to break or carve, a double outline and a slow breathing for a stamp, corner
  brackets for a selection. Colours stay for what belongs to commands. Settings > *Reduce motion* stills them.
- **Playing together:** everyone sees what the others are about to build (their ghosts, shapes, selections,
  floating copies and repeat planes), fainter, with their name. Settings > *Show what others are about to build*
  hides them. A visitor's undo takes back only their own actions.
- **Undo:** Ctrl+Z and Ctrl+Y on a PC; on a phone an undo arrow shows for a few seconds after each action, and the
  wheel has Undo and Redo.

## Controls

Phones use touch controls. On a PC the mouse and keyboard work like in other block games; touching a touchscreen
switches to the touch controls, and clicking the mouse switches back.

| Action | Touch | PC |
|---|---|---|
| Move | joystick, bottom left | WASD |
| Jump / fly up | ▲ (double-tap to toggle flying: you then pass through everything, unless the No clip power is off) | Space (double-tap to fly) |
| Crouch (1 m, the view glides down) / fly down | ▼ | Shift |
| Climb a ladder | walk into it or ▲; ▼ goes down; the Climb button (shown beside a ladder) holds on | walk into it or Space; Shift goes down; F holds on |
| Look | drag anywhere | move the mouse |
| Break | Break mode, tap the block; hold still on a bigger block to break all of it (a ring fills) | left click; hold on a bigger block to break all of it, keep holding to keep breaking |
| Place | Place mode, tap where it goes | right click (hold to keep placing) |
| Place inside a block (layers) | Inside mode, tap the block | hold Z and right click |
| Carry | Grab mode, tap to pick up, tap again to drop | hold the middle button; let go to drop |
| Turn what you carry | turn yourself (15° steps), or the rotation pad | turn yourself, or the pad's keys below |
| Turn / mirror the next block | the rotation pad above the mode button | Up/Down tilt, Left/Right roll, Ctrl + Left/Right turn, `,` mirror sideways, `.` mirror upside down |
| Straighten it / pad settings | tap / hold the pad's middle | Backspace / R |
| Hotbar | tap a slot | 1-9 or the mouse wheel |
| Build wheel (shapes, Carve, repeats, powers) | hold the mode button, or tap the shape chip left of the pad | hold Left Alt |
| Draw a shape | hold a block a moment, then drag (or tap the start, then the end); handles adjust it, â builds | right click each point (left click in Break), the last one builds; the wheel moves the point nearer or further; Esc drops it |
| Extra point for a shape | + Point, then tap | X (C clears them) |
| Select | Select mode: tap two corners, double-tap for joined blocks, the bar over the hotbar | B; left click, then right click; Ctrl+click for joined blocks; Ctrl+C / X / V / D, Delete, Enter |
| Undo / redo | the arrow shown after each action, or the wheel | Ctrl+Z / Ctrl+Y |
| Creative menu | + at the end of the hotbar | E |
| Pause / chat / a command | buttons at the top left | Esc / T / `/` |
| A block's panel (a command block's commands, or what any block is) | Tweak mode, tap the block | hold right click on a command block; I for the block at the crosshair |

With touch, a tap acts exactly where you tap. On a PC everything acts at the crosshair, and the block it points at is
outlined. Grabbing something loose carries all of it; grabbing something attached lifts just that block, and whatever
rested only on it falls.

## Commands

Type `/` and a command in the chat (`/` on a PC opens it with the `/` typed; T, or the chat button, opens it empty).
Commands read like plain English, and several can share one line, separated by `;` or `then`:

```
/fill from 0 40 0 to 10 45 10 with stone and moss veins 30% hollow
/place ice under me
/delete ice
/replace oak planks with birch stairs in selection; undo
/give glass to me
/tp @Bob to there
/repeat 5 times { place lantern 3 above here; wait 1 s }
```

- **Words do what the sentence needs.** `player` (or `me`) is the person in `/tp player to spawn` and the place under
  their feet in `/place ice under player`. `ice` means every block made of ice (any shape, any layer); `ice cube` or
  `icecube` means only whole ice cubes. A block with no shape named is a cube. Phrases can come in any order, and
  textures and shapes have everyday names (`oak`, `cobblestone`, `slope`, `ball`, `post`).
- **Numbers are blocks** (3 blocks = 1 metre) unless they say otherwise: `5m`, `2c` (chunks), `30deg`, `2 s`, `40%`.
  North is −Z and east is +X; `~` counts from where you stand and `^` from where you look.
- **Building:** place, fill (hollow, walls, floor, ceiling, outline, frame, keep), replace, delete, paint. Blocks can
  be mixed (`stone and moss veins 30%`), turned (`facing north`, `turned 30`), resized (`sized 2.5`), offset, layered
  (`lantern inside there`) or varied (`50% stone, 50% andesite`).
- **Colours:** a colour goes before its texture (`red marble`, `#c03020 planks`, `colour sand stone`) or after it
  (`marble coloured #c03020`; also `colored`, `painted`, `dyed`, `stained`; a hex colour needs no word:
  `marble #c03020`), with how it lies on the texture and how much of it: `planks coloured ochre multiply 60%`.
  - Colours have names: 169 everyday ones (`red`, `light blue`, `olive`, `grey` or `gray`) and 40 historical
    pigments (`vermilion`, `yellow ochre`, `ultramarine`, `malachite`, `verdigris`, `Egyptian blue`, `Han purple`,
    `lead white`, `lamp black`, `terracotta`, `celadon`, `imperial yellow`...), or `#rgb` and `#rrggbb`. Texture names
    come first: `red sand` is the red sand texture, `colour red sand` sand coloured red, and `red sand coloured red`
    the red sand texture in red.
  - Each texture of a mix has its own: `stone and blue moss`, `stone coloured red and moss coloured olive veins`,
    `stone and moss, moss coloured olive`.
  - `paint` with a colour alone keeps each block's textures and colours them (`paint selection with ochre`,
    `paint selection with no colour`); `paint` with a texture puts that texture in its colour.
  - Filters: `replace red marble with blue marble`, `delete uncoloured stone`, `count coloured in selection`, `count
    red in selection` (any texture in that colour).
  - `inspect` gives a block's colour back by name where one is exactly it, in hex otherwise.
  - A `#` followed by a space, or one where no colour can go (`place stone at there #add more later`), still starts a
    comment.
- **Areas:** `from A to B`, `selection`, `around me radius 6`, `sphere/cylinder of radius R at A`, `within R of A`,
  `connected glass at there`, `chunk at here`, and `A and B`, `A except B`.
- **Copying and transforming** work on what you name, or the selection, and the selection goes with it:
  - `copy`, `cut` and `paste` (`paste`, `paste at ~ ~ ~5 rotated 90 mirrored left-right`), `move selection 5 up`,
    `clone selection 8 north 5 times`, `stack selection 3 up gap 1`.
  - `rotate` (`turn`, `spin`), `tilt` (its top away from you) and `roll`, by any angle, about any axis or a place
    (`rotate selection 90 around x`, `rotate selection 45 around there`). Quarter turns stay on the grid and are exact:
    stairs face the new way and every block's own turn, size, offset and mirror go with it, so four quarter turns
    give back exactly what was there. Any other angle turns the build the way a grabbed thing turns: it becomes one
    body, drawn and lit turned, that rests on what is under it (grab it to turn it more; undo puts the blocks back).
    One block alone turns in its own cell, as the rotation pad turns it.
  - `mirror` (`flip`): left-right as you see it, `along x`, `up-down`, or `mirror selection to the east` for a
    mirrored copy beside it (build one half, mirror the other). Mirrored blocks are mirror images: stairs face the
    other way.
  - `resize` (`scale`, `stretch`): `scale selection 2`, `resize selection by 50%`, `resize selection to 20 10 20`,
    `stretch selection by 1 2 1`. A whole number makes every block that many times bigger, exactly (a slab twice as
    big is a slab two blocks wide and one tall); other sizes take the nearest block, and shrinking keeps what most of
    the blocks were.
  - While you type, the world shows where the result goes (a light cyan box, turned with it).
- **Shapes:** sphere, ellipsoid, dome, cylinder (tube and pipe are
  hollow and open), cone, pyramid, box, torus, disc, arch, helix, ramp, staircase, prism (`sides 8`) and `write` (letters
  of the game's font made of blocks). For example `sphere of glass radius 8`, `box of planks 9 by 5 by 9 hollow`,
  `cylinder of stone radius 3 height 12 pointing east`, `arch of stone bricks width 9 height 8 turned 90`,
  `write "Welcome" with gold scale 2`. Without `at` a shape stands on the face you look at; without a block it is made
  of what you hold. `hollow` (or `thickness 2`) keeps a shell, `open` leaves the ends off, `keep` only fills air and
  `replacing water` only changes what matches; `turned` and `tilted` turn the shape itself.
  - Balls, domes, cylinders, discs, cones, pyramids, prisms and turned boxes are smooth: the blocks their surface
    crosses are trimmed to it exactly, so a ball of stone is round. `stepped` makes whole blocks instead (a block
    wherever its centre is inside), as the other shapes always are.
  - **Carving** takes a shape out of what is there, cutting every block it reaches to its exact surface, whatever the
    block's own shape: `carve sphere radius 3` (into the block you look at), `carve tunnel radius 2 height 20 at there
    pointing north`, `carve well radius 2 height 10`, `carve box 5 by 3 by 5 at there turned 30`. `carve with` cuts
    with any block's own shape, turned and sized: `carve with slab stone at there tilted 30`,
    `carve with cylinder stone at there sized 2 6 2 tilted 90`. `only stone` carves only what matches.
- **Growing and building:** `grow oak at there`, `grow jungle giant at 10 40 -20`, `grow pine there snowy` (oak, birch,
  pine, jungle giant, acacia, blossom, palm, cactus, boulder, fallen log, giant mushroom, rock; without a species, what
  the land there grows), `forest around me radius 40` (`density 80%`, `spacing 12`, species to mix; every spot grows
  what its own land grows, only on soil with room above), `build house at there`, `build nordic tower there stories 5`,
  `build ruin`, `build well`, `build stilt hut` (styles village, nordic, desert, mountain, tropical; `facing south`,
  `size 20 by 14`, `seed 3`). They are made by the same code that makes the world, so they look like what you find
  exploring, sit on the ground the same way (foundations down to the lowest ground, dug into hillsides) and can be
  undone.
- **Land and nature:** `hill at there radius 15 height 10`, `crater`, `flatten`, `raise`/`lower`, `smooth` (steps
  become slopes), `roughen`, `erode`/`dilate`, `cover selection with snow`, `scatter red flower tuft on grass in
  selection chance 5%`, `naturalize`, `flood selection` (water to the brim; it refuses to pour into a hole without a
  bottom) and `drain`, `ignite at there`/`extinguish`, `explode at there power 100` (not undoable), `nuke`,
  `drop selection` (it comes loose and falls), `launch`, `hollow`, `line`/`curve` through places,
  `reshape selection into slab` (shapes change, textures stay), `unmix`, `expand`/`contract` (the selection), `biome`,
  `spawnpoint here`.
- **Rules** of the world (saved with it): `rule sand falls off` (powders hang where they are), `liquids flow`,
  `gas rises`, `fire burns`, `explosives`, `command blocks`, `time passes`. What stops waits and goes on where it was
  when the rule is back on; `/rules` lists them.
- **Your own commands:** `define tower $h $what { cylinder of $what radius 3 height $h at there; dome of glass radius 3
  at there + $h up }` and then `/tower 20 stone` works like a built-in one (suggested and coloured too, also for the
  other players in a shared game). `alias h = help`, `undefine`, `definitions`. Definitions are saved with the world
  (`commands.json`, with its rules and `global` variables).
- **Logic:** variables (`let $h = 12`, `set $h to $h + 1`, `global $score`), `if`/`unless`/`else`, `repeat 5 times`,
  `repeat while`, `for each $p in everyone { place glass under $p }`, `for each $i from 1 to 10 step 2 {...}`,
  `for each $c in tnt within 20 {...}`, `wait`, `after`, `every` (background tasks), `tasks`, `stop`.
- **Also:** select, pos1/pos2, inspect (prints the exact command that makes the block), count, find, measure, where,
  list, help, calc, tp, give, fly, look, time, say, tell, toast, undo, redo, history, cancel, save.
- Every command that changes blocks can be undone (`/undo`, `/redo`, `/history`). There is no limit on how many
  blocks one command changes or on how long a line is. Big edits go in a slice per frame, so the game never stalls,
  and areas far away load while they are built (one too big to keep for undo says so).
- `/help` lists the commands and `/help fill` explains one. In a shared game the host runs every command; visitors
  can use them unless the host turns **Visitors can use commands** off (Play together screen or Settings > Other).

**Tutorials.** Pause > **Tutorials** teaches the whole language in twelve illustrated lessons (getting started, how a
line is read, places and areas, blocks, shapes, copy/move/rotate/resize, land and buildings, variables and logic,
your own commands and mods, command blocks, colours and keys, undo and playing together), followed by a searchable
reference of every command, rule, texture, shape and mix. Every command line in them is coloured as it is in the
chat and has a **Try** button that puts it in the chat. The pictures are made by the commands themselves: each one
runs for real in a small world of its own and is drawn from what it built, with its areas outlined in their colours
(before and after, for commands that change something); the rest are drawings of directions, units, keys, the phone
controls and command-block chains. `/tutorial` opens the tab (`/tutorial command blocks`, `/tutorial fill`), and
`/help` with a topic instead of a command (`/help areas`) names the lesson about it.

The lessons and reference are one Markdown file, [data/docs/commands.md](data/docs/commands.md), built into the game
byte for byte: it starts with the line `TRIVOX COMMAND LANGUAGE REFERENCE`, so `strings trivox | less` (or any tool
that reads text out of a binary, also inside the Android APK's `libmain.so`) shows the complete language, grammar
included. The reference half is written by the game itself (`trivox_tests --docs data/docs/commands.md`), and the
tests fail if it falls behind, if a command line in the docs does not parse, if a lesson has no picture or if a
picture cannot be made. Every new lesson needs at least one `![scene: ...]`, `![blocks: ...]` or `![diagram: ...]`
picture.

**While you type**, the line helps:

- **Every word is coloured by what it is**, and its outline adds a second meaning: commands are gold (outlined red
  when they destroy or replace blocks, green when they make them, blue when they only look), a texture is written in
  its own colour (outlined green where it is what gets made, amber where it is what is matched), shapes are cyan, a
  mix fades from one texture's colour to the other's, numbers are green (coordinates outlined red, green and blue for
  x, y and z), places are violet, players pink (outlined plum for the person, red-orange for where they stand),
  keywords grey and logic orange. Each area gets a line over its words in its own colour, a wavy red line marks a
  mistake and a dotted yellow one something assumed (no shape given: a cube).
- **The world shows what the line will touch:** each area is outlined in the colour of the line over its words (faint
  where something is in front of it) and every place it names is marked with a cross, as you type. The selection
  stays outlined, with its size over it.
- **Suggestions** follow what the sentence needs next (commands, keywords, textures and shapes with their block icons,
  mixes, places, players, variables), forgiving typos, and favour what you use and what you hold or look at. The grey
  text after the caret shows the rest of the word and what the command still needs; the line under the input says
  what is wrong, or how the command goes.
- **PC:** Up/Down pick a suggestion and Enter takes it (with none picked Enter sends the line), Tab completes the word
  (again for the next suggestion, Shift+Tab back), Esc closes the list and then the chat. Up/Down on an empty line (or
  one with only `/`, or PageUp/PageDown anywhere) bring back the lines you sent before, kept between sessions, to send
  again or change. Left/Right, Home/End, Ctrl+arrows (a word at a time), Shift to
  select, Backspace/Delete (with Ctrl: a word), Ctrl+A/C/X/V.
- **Phone:** tap a suggestion chip to take it; the **⇥** button beside the input completes the word, **↑**/**↓** bring
  back the lines you sent before (older/newer) and **➤** sends. Tap in the text to move the caret.

### Command blocks

Any block made of the **command** texture (a dark metal panel with a glowing prompt; any shape, either texture of a
mix, any layer) is a command block: it holds commands and runs them.

- **Open it** in Tweak mode (the wrench, last in the mode list) by tapping it, or on a PC by holding right click on
  it (a short click still places). Its panel has the commands, with the same colours and suggestions as the chat
  (Enter starts a new line; on a PC Ctrl+Enter saves), when it runs, **Run** to run it now, **Copy** for the command
  that makes it again, and what it said last. The panel saves when it closes.
- **When it runs:** only when something runs it (a command, another block, Run), every few seconds, when a player
  comes near, every few seconds while one is near, when someone steps on it, when someone touches it, when the world
  opens, when a block next to it changes, or on a signal (`signal door` runs every block listening for `door`).
- **Commands make them:** `place command block at there running { fill selection with glass; say "done" } every 5 s`,
  `set commands of there to { ... }`, `set trigger of there to when a player is near 6`, `enable`/`disable`. Blocks run others with
  `run block at 10 40 3`, `run command blocks within 10` or `signal door`; a block runs at most once per tick, so one
  that runs itself is a clock, never a freeze.
- **Inside a block** `self` (and `here`) is the block itself, and `me`/`player` is the player who set it off, or the
  nearest one.
- Tweak on any other block shows what it is and the exact command that makes it (change it and **Apply** to replace
  the block), and sets it as a corner of the selection. On a phone, `there` in a command means the block you last
  tapped in Tweak mode.
- Command blocks are saved with the world (`commandblocks.json`, readable text). One that comes loose and falls, or
  that you carry, keeps its commands, and they run again once it rests on the grid. In a shared game they run on the
  host; visitors see and edit them unless the host turns **Visitors can use commands** off.

### Commands from mods

A Lua mod can add commands that work like the built-in ones (suggestions, colours, `/help`):

```lua
game.command{
  name = "greet", synonyms = {"hello"}, help = "says hello to players",
  object = "players", object_required = true,
  phrases = { {keys = "with", kind = "text", help = "what to say"} },
  flags = {"loud"},
  examples = {"greet me with \"hi\""},
  run = function(ctx, args)          -- ctx: player, pos, there, self, line; args: object, phrases, flags
    for _, name in ipairs(args.object) do game.chat(name .. ": " .. (args.with or "hello")) end
    return "greeted " .. #args.object  -- what the command says (false, "why" for an error)
  end,
}
game.on("command", function(who, line) return not line:find("nuke") end)  -- false: the line does not run
game.command_block(8, 13, -8, {text = "say tick", trigger = "every", param = 2})  -- reads or changes one
```

`game.run(line)` runs a line of commands as the player and gives back a job: `job.ok` says whether the line could be
read (if not, `job.error` says why and `job.column` where), and once it has finished `job.done` is true and
`job.blocks` says how many blocks it changed (`job.ok` false and `job.error` if it failed on the way). Big edits take
a few frames, so `game.run` returns before they are done; to go on afterwards, pass a function, called with the job.
Lines given the same `undo` name come off with one `/undo` (each line on its own otherwise; a line of several
commands always undoes as one):

```
game.on("world_ready", function()   -- the ground around the player is there (world_loaded comes earlier)
  local job = game.run("fill from 0 40 0 to 4 44 4 with glass", {undo = "tower", on_done = function(job)
    if not job.ok then game.chat("tower: " .. job.error) return end
    game.run("place lamp at 2 45 2", {undo = "tower"})
  end})
  if not job.ok then game.log("line " .. job.column .. ": " .. job.error) end
end)
game.after(2, function() game.chat("two seconds later") end)   -- once, after that many seconds
game.on("tick", function(dt) end)                               -- every frame
local s = game.get(2, 45, 2)          -- the block there (0: air)
local layers = game.layers(s)         -- what it is: {{model = "full", tex = "lamp_warm", ...}} (and static = true)
game.set(2, 46, 2, game.state{model = "full", tex = "stone", static = true})  -- static: stays put
-- colours: by name, "#rrggbb" or 0xRRGGBB; colour_mode ("paint", "multiply", "soft light"...) and colour_amount (0..1);
-- colour_b and the rest for a mix's second texture. game.layers gives them back the same way ("#c03020", "multiply", 0.6)
game.set(2, 47, 2, game.state{tex = "marble", colour = "#c03020", colour_mode = "multiply", colour_amount = 0.6})
game.colours{{"temple red", "#a8322a"}}                  -- a colour name for commands, the picker and inspect
game.colours({{"woad", "#3b5a8a"}}, {pigment = true})    -- one in the picker's row of pigments
```

More for mods: `game.player()` has `x`, `y`, `z` in metres, `block` (the block the feet are in, as commands count:
3 blocks a metre), `there` (the block looked at; nil at the sky), `yaw` and `pitch`; `game.store(name [, text [, "append"]])` keeps text with the open world (its `mods/` folder);
`game.json(value)` and `game.unjson(text)`; `game.hosting()` (false on a visitor's side); `game.show(text [, kind])`
puts a line in this screen's chat only; `game.chat_live(title, text)` a faint block under the chat that is no chat
line (the title, then the last lines of the text; replaced by each call, gone with no arguments); `game.events(since)` gives the game's log after a line number (every chat
line, command and what it said, block placed or broken, player joining, zone entered, behaviour run or failed,
picture taken, error), with the last line's number; `game.note(kind, text)` adds a line of the mod's own;
`game.lua(code)` runs Lua the way the `lua` command does (what it printed comes back); `game.docs(topic)` gives a part
of the command docs; `game.picture(name)` the PNG of a picture the `picture` command took, and `game.base64(bytes)`;
`game.text(x, y, text, size, colour)`, `game.rect(x, y, w, h, colour)` and `game.text_width(text, size)` draw in the
`draw_hud` event. `game.shape{...}` and `game.carve{...}` make a shape or carve one out from a table, the way the
commands do (smooth unless `stepped = true`), and give back a job as `game.run` does (`undo`, `quiet` and `on_done`
too):

```
game.shape{"sphere", block = "stone", radius = 6, at = {0, 50, 0}, hollow = true, undo = "cave"}
game.carve{"tunnel", radius = 2, height = 20, at = {0, 50, 0}, pointing = "north", undo = "cave"}
game.carve{with = "slab stone", at = {4, 45, 2}, tilted = 30, sized = 2}   -- a block's own shape, turned and sized
```

`game.stamp{...}` lands what a box holds somewhere else, the way the `stamp` command does: turned any way, sized,
in copies, stepped or carved out of what is there, without touching anyone's clipboard:

```
game.stamp{from = {0, 40, 0}, to = {4, 48, 4}, at = {20, 40, 0}, turned = 30}
game.stamp{from = {0, 40, 0}, to = {4, 40, 0}, at = {2, 41, 0}, turned = 30, copies = -12}   -- a spiral stair
game.stamp{area = "selection", at = {10, 45, 3}, sized = 2, carved = true}   -- its shape cut out, twice the size
```


**Check a build before you paste it.** `trivox --check build.txt` reads a file of commands the way the game does
(with the mods installed, so their commands, textures and models count; `--data DIR` for another data folder) and
prints each mistake as `file:line:column: error: ...` with a suggestion when one is near, without opening a window or
running anything. It exits with 1 when something does not read, so it fits in CI. A `define` counts from where it is
made, as it does when the same text is pasted into the chat or a command block. The full reference of every command
is [data/docs/commands.md](data/docs/commands.md) (the same text as the game's built-in help).

### Places with names, behaviours and pictures

- **Zones** name an area of any shape: `zone castle is selection about "the old castle"`, `zone tower is cylinder at
  10 60 4 radius 4 height 20 part of castle`. **Marks** name one place: `mark gate at there`. Both work wherever an
  area or a place goes (`fill zone tower with glass`, `tp me to mark gate`), are listed by `zones` and `marks`, and
  are saved with the world. Nothing in the world shows them.
- **Behaviours** are rules the world runs by itself: `whenever i walk on water { place ice at $block }`, `whenever
  someone enters zone home { say welcome $player }`, `whenever i see stone { paint $blocks with red }`, `whenever
  every 10 s { ... }`, or any condition (`whenever time is night { ... }`). `behaviours` lists them, `unhook` stops
  one; one that fails five times in a row stops by itself and tells you why.
- **Measuring**: `shape of zone tower` gives an area's exact geometry (boxes of each kind of block, and the parts of
  blocks that are not whole cubes, in 16ths), `scan` what it is made of, `slice ... at y 40` a cut through it and
  `map of ...` a view from above, both as rows of letters.
- **Pictures**: `picture` takes one of what you see (`picture of zone castle from above`, `picture from mark hill at
  zone tower size 320 by 180`), saved in the world's `pictures` folder. Every pixel knows which block it shows and
  how far it is: `highlight stone in picture castle as red` colours the pixels that show something and says where
  they are, `read picture` gives it as letters, `pixel 40 20` tells one pixel.
- `there` while you look at the sky is the place 24 blocks along your look (`there distance 40` changes it; `there 10
  away` is always 10 blocks along it), so it is never an error.

## World time

The time of day belongs to the world, not to a device: it is saved with the world, and everyone playing in it shares
the same sky. Change it in Pause > **World**:

- Drag the knob around the **time dial**. Noon is at the top, midnight at the bottom, sunrise on the left and sunset on
  the right, so the knob follows the sun. Inside the ring, a small scene shows that time: the sky changes, the sun and
  the moon (in its phase) rise over the hills and set, stars come out, and the windows of a house light up at night.
  Dragging past midnight moves to the next day (or back), so the moon's phase changes too.
- The **<** and **>** buttons move a day back or forward. The moon's phase is shown under the time.
- **Time passes** turns the day/night cycle on or off for the whole world.

In a shared world, the host and the visitors can all set the time, and everyone sees the change.

## Settings

Phones and PCs start with the same settings, the best looking ones, but for the render distance: 3D resolution Auto,
path-traced lighting at Unlimited quality, GPU light tracing on (PCs that support it), light detail Auto, surface
depth Parallax, reflections Far, unlimited view distance on to 256 km, distant detail Ultra, distant trees as Cards,
field of view 50, sound volume 80%, statistics off. The render distance is 6 chunks on phones and 24 on PCs. Auto
lowers the 3D resolution and the light detail where a device cannot keep 60 fps with them; the rest is for you to
lower if it is too much for yours (what they cost on a phone:
[docs/phone-performance.md](docs/phone-performance.md#the-defaults-since-11-december-2026)). Graphics settings saved
by a build from before 11 December 2026 give way to these once; controls and the rest are kept. Each settings tab has
a Reset button (tap it twice) that puts that tab back to these defaults.

Settings > Other > **About and licences** shows the game's version, what it does with data (nothing leaves the
device except what playing together needs; see [the privacy policy](docs/privacy-policy.md)), the Play together
rules, and the licence of every
library it is made with. The same licence texts are in the `licenses` folder of the Windows and Linux downloads.

## Building from source

The repository uses a git submodule, so clone it with `--recursive` (or run `git submodule update --init` after cloning).

```sh
git clone --recursive https://github.com/worldshapergame/trivox
cd trivox
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/trivox            # run the game
./build/trivox_tests      # unit tests
TRIVOX_TEST_ONLY=arch ./build/trivox_tests          # one group of them: buildings (the test land, today's builder timed)
TRIVOX_TEST_ONLY=columns ./build/trivox_tests       # the columns, and models of many polygons
TRIVOX_TEST_ONLY=mouldings ./build/trivox_tests     # the self-building cornices, mouldings and skirtings
tests/signal_check.sh build/trivox_tests /tmp/sig   # signalling through local relays and brokers (python3, openssl)
tests/nat_check.sh build/trivox_tests /tmp/nat      # NAT probe and port forwarding against stand-ins (python3)
tests/multiplayer.sh build/trivox /tmp/mp           # two players on one machine (python3, openssl, xvfb-run)
./build/trivox_tests --net                          # the public relays and brokers, from here
./build/trivox_tests --nat                          # this network's NAT and router, from here
```

On Linux you need the X11/Wayland, GL and audio development packages that SDL3 asks for. On Debian or Ubuntu:

```sh
sudo apt install libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev \
  libxkbcommon-dev libwayland-dev libegl1-mesa-dev libgl1-mesa-dev libasound2-dev libpulse-dev
```

To cross-compile for Windows with MinGW:

```sh
cmake -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-win
```

To build the APK you need JDK 17, the Android SDK (platform 36) with NDK 29.0.14206865 and CMake 4.1.2, and
Gradle 9.9.3. Open `android/` in Android Studio, or run:

```sh
cd android
gradle assembleRelease    # app/build/outputs/apk/release/app-release.apk: "Trivox (dev)"
python3 ../tools/check_16k.py app/build/outputs/apk/release/app-release.apk   # ready for 16 KB memory pages?
```

There are two Android builds:

- **Test builds:** every build is one unless asked otherwise, including CI's "Latest build". Its id is
  `io.github.worldshapergame.trivox.dev` and its name "Trivox (dev)", so it installs beside the Play Store version.
  It is signed with a debug key: the keystore given with `-PtrivoxDevKeystore=<file>` (store password and key
  password `android`, alias `androiddebugkey`), or else the build tools' own, which differs from machine to machine.
  A new test APK installs over an old one only when both are signed with the same key, so CI signs every one with
  one kept key and checks that the APK carries it (`tools/check_signing.sh`). That key is:
  - the repository secret `TRIVOX_DEV_KEYSTORE_B64` when it is set: such a keystore in base64, for example from
    `keytool -genkeypair -keystore debug.keystore -storepass android -keypass android -alias androiddebugkey -keyalg RSA -validity 10000 -dname "CN=Android Debug,O=Android,C=US"`;
  - otherwise a key that the first build makes and the build cache keeps. GitHub drops a cache entry that nobody has
    read for 7 days, so the workflow "Keep the test signing key" reads it twice a week.

  When the key is lost or replaced, the next APK needs the old app uninstalled first, which deletes its worlds.
- **The Play Store build:** `gradle bundleRelease -PtrivoxStore=true` makes the bundle (`.aab`) for Google Play, with
  id `io.github.worldshapergame.trivox`. It must be signed with the upload key: set `TRIVOX_KEYSTORE`,
  `TRIVOX_KEYSTORE_PASSWORD`, `TRIVOX_KEY_ALIAS` and `TRIVOX_KEY_PASSWORD`. Without them the build stops.
  - On a `v*` tag, CI builds it with the key from the repository secrets (`TRIVOX_KEYSTORE_B64`, base64, and the
    passwords). It checks that the bundle is signed and ready for 16 KB pages, and keeps it as the run's
    `play-bundle` artifact for uploading in Play Console. It is not published.
  - The support address for players' reports comes from the repository variable `TRIVOX_SUPPORT_EMAIL`
    (`-DTRIVOX_SUPPORT_EMAIL=` for CMake, `-PtrivoxSupportEmail=` for Gradle). A tag build stops without it.

### Third-party libraries

All libraries are vendored under `third_party/`. SDL3 is a submodule.

- SDL3 (zlib)
- Lua 5.4 (MIT)
- libjuice (MPL-2.0)
- Mbed TLS 3.6 (Apache-2.0): secure connections to the relays and brokers
- libsecp256k1 (MIT): Schnorr signatures for the relays' notes
- miniupnpc 2.3 (BSD-3-Clause) and libnatpmp (BSD-3-Clause): asking the router to forward a port
- KCP (MIT)
- miniz (MIT)
- stb (public domain)
- font8x8 (public domain)
