# Models made in Blender

The scripts here make the game's detailed models in Blender and write them as OBJ files to `data/base/meshes/`.
`data/base/models.lua` loads them with `mesh = "meshes/<name>.obj"`. Run a script with Blender 4.2 or newer
(5.1 was used):

    blender --background --factory-startup --python tools/models/classical.py            # every part
    blender --background --factory-startup --python tools/models/classical.py -- urn     # only these

Then rebuild the game. The data folder is built into the game, so a new OBJ is only seen after a build.

## How a mesh has to be

- **Units.** The game reads the file in voxels. A model stands on y 0, is centred on x 0 and z 0, and its front
  faces +z. The scripts draw in 1/16 voxel units with Blender's z up and the front toward -y. The OBJ export
  (`forward_axis = NEGATIVE_Z`, `up_axis = Y`, `global_scale = 1/16`) turns that into the game's units.
- **Size.** A model at most one voxel each way fills one block. A bigger one is a real-size model, placed at its
  size: the baluster, for example, is two blocks high. The script's `scale` option in `models.lua` multiplies the
  file.
- **One solid.** Pieces are joined with Blender's exact boolean union, so there are no hidden faces inside. The
  game works out the model's solid, for collision and light, from the polygons.
- **Faces and shading.** Faces go counter-clockwise seen from outside. The file's normals shade it: smooth where
  faces meet at under 40 degrees, sharp at the edges of fillets and plinths. Flat convex quads stay quads; other
  polygons are cut into triangles when loaded.
- **Cost.** Every placed block draws all its polygons, on phones too. Keep a block under about 1,000 faces: turned
  parts use 16 to 24 sides. At most 4,096 polygons per model.
- **Original.** Draw from the real architecture and its written proportions, never from another game's or mod's
  models.

## classical.py

Each part has the elements the real one has, at the proportions its sources give. Where a source leaves a size
open, the choice is named below.

- **Baluster** (`baluster`). A vase baluster, two blocks high (about 67 cm: the usual two thirds of a parapet's
  height), 11/16 across:
  - square plinth;
  - base moulding (torus, fillet, cavetto);
  - the belly, at its widest low down and as wide as the plinth, narrowing to the neck;
  - collar (astragal and fillet);
  - the cap's ovolo;
  - square abacus.
  - The heights of the mouldings within it are my choice.
- **Urn** (`urn`). A garden urn as set on pier caps and parapets:
  - square plinth;
  - the foot's torus, then the stem;
  - the bowl swelling to its belly, then the shoulder;
  - the neck, then the lip (a bead);
  - the lid and its knob.
  - The curve of the bowl is my choice.
- **Ball finial** (`ball_finial`). For gate piers and parapets:
  - square plinth;
  - a cavetto up to the round socle;
  - the collar (an astragal);
  - the ball, nearly as wide as the plinth.
- **Corbel** (`corbel`). A stone corbel standing out of a wall, 8 wide and 12 out:
  - the top fillet (its abacus);
  - the plain face;
  - under it, a cyma reversa (round above, hollow below) curving back into the wall.

Sources: the parts of each are the usual ones of its kind; where a size is my choice, that is said above.
