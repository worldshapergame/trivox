-- Models: game.model{ name, boxes = {{x0,y0,z0,x1,y1,z1}, ...}, polys = {{{x,y,z},...}, ...}, rule, flip, collide,
-- cells, profile }
-- Coordinates are 0..16 inside one voxel. +Y is up, the "front" of a model faces +Z.
-- cells = {w, h, d}: a real-size model, w x h x d voxels (up to 255/16 = 15.9 each). Its coordinates are its real
-- 1/16 units, 0..16w, 0..16h, 0..16d. It is placed at that size, standing on the cell it is placed in, centred across
-- it (half a voxel off across a side that takes an even number of cells, so it fills whole cells).
-- profile = true: a moulding drawn along x (its cross-section in y and z). A line or a curve of it is swept along the
-- way, one turned copy after the next, instead of filling the cells the way passes.
-- rule: "upright" (stays upright; placed against the side of a block its front faces away from it, on the ground
-- it faces +Z; flip=true lets it hang upside down when placed on a ceiling or the upper half of a side),
-- "attach" (its +Y points out of the face you tap: pillars, panels, buttons), "random4" (random turn, for
-- plants), "none". Where the camera looks never matters: the rotation pad turns, mirrors and sizes what you place.
local function M(name, boxes, opt)
  opt = opt or {}
  opt.name, opt.boxes = name, boxes
  return game.model(opt)
end
local function P(name, polys, opt)
  opt = opt or {}
  opt.name, opt.polys = name, polys
  return game.model(opt)
end
local function cross(name, inset, h, opt)
  local a, b = inset, 16 - inset
  opt = opt or {}
  opt.collide = false
  opt.rule = opt.rule or "random4"
  opt.category = opt.category or 3
  return P(name, {
    {{a, 0, a}, {b, 0, b}, {b, h, b}, {a, h, a}},
    {{b, 0, a}, {a, 0, b}, {a, h, b}, {b, h, a}},
  }, opt)
end

-- ---------------------------------------------------------------- basic shapes (0)
-- Thickness families: a model tapped (on the side it grows from) with one of its family in the same material
-- becomes the member as thick as both together; a family that fills the voxel at 16 ends in the full cube.
-- Only the thinnest and the half-thick member show in the creative menu: the rest come from stacking.
local function layer(t, opt)
  opt = opt or {}
  opt.family, opt.thickness, opt.grow, opt.fills = "layer", t, "+y", true
  return opt
end
M("full", {{0, 0, 0, 16, 16, 16}}, {rule = "none", category = 0})
M("slab", {{0, 0, 0, 16, 8, 16}}, layer(8, {flip = true, category = 0}))
M("layer_4", {{0, 0, 0, 16, 4, 16}}, layer(4, {flip = true, category = 0, hidden = true}))
M("layer_12", {{0, 0, 0, 16, 12, 16}}, layer(12, {flip = true, category = 0, hidden = true}))
M("carpet", {{0, 0, 0, 16, 1, 16}}, layer(1, {rule = "attach", category = 0}))
M("panel", {{0, 0, 0, 16, 3, 16}}, layer(3, {rule = "attach", category = 0, hidden = true}))
for _, t in ipairs({2, 5, 6, 7, 9, 10, 11, 13, 14, 15}) do
  M("layer_" .. t, {{0, 0, 0, 16, t, 16}}, layer(t, {flip = true, category = 0, hidden = true}))
end
M("quarter", {{0, 0, 0, 16, 8, 8}}, {flip = true, category = 0})
M("eighth", {{0, 0, 0, 8, 8, 8}}, {flip = true, category = 0})
M("mini_cube", {{4, 4, 4, 12, 12, 12}}, {rule = "none", category = 0})
M("tiny_cube", {{6, 0, 6, 10, 4, 10}}, {rule = "attach", category = 0})
M("plate", {{1, 0, 1, 15, 1, 15}}, {rule = "attach", collide = false, category = 0})

-- ---------------------------------------------------------------- slopes & stairs (1)
-- (no inner corners: two wedges or two stairs layered in one block make them; an outer stair corner is a slab
-- with an eighth layered in. The outer slope corner stays: it is where two slopes overlap, not where either is.)
P("wedge", {  -- high at -Z, low at +Z
  {{0, 16, 0}, {16, 16, 0}, {16, 0, 16}, {0, 0, 16}},
  {{0, 0, 0}, {0, 0, 16}, {16, 0, 16}, {16, 0, 0}},
  {{0, 0, 0}, {16, 0, 0}, {16, 16, 0}, {0, 16, 0}},
  {{0, 0, 0}, {0, 0, 16}, {0, 16, 0}},
  {{16, 0, 0}, {16, 16, 0}, {16, 0, 16}},
}, {flip = true, category = 1})
P("wedge_outer", {  -- high only at the -X-Z corner
  {{0, 16, 0}, {16, 0, 0}, {16, 0, 16}},
  {{0, 16, 0}, {16, 0, 16}, {0, 0, 16}},
  {{0, 0, 0}, {0, 16, 0}, {0, 0, 16}},
  {{0, 0, 0}, {16, 0, 0}, {0, 16, 0}},
  {{0, 0, 0}, {16, 0, 0}, {16, 0, 16}, {0, 0, 16}},
}, {flip = true, category = 1})
P("wedge_half", {  -- 0..8 high ramp
  {{0, 8, 0}, {16, 8, 0}, {16, 0, 16}, {0, 0, 16}},
  {{0, 0, 0}, {0, 0, 16}, {16, 0, 16}, {16, 0, 0}},
  {{0, 0, 0}, {16, 0, 0}, {16, 8, 0}, {0, 8, 0}},
  {{0, 0, 0}, {0, 0, 16}, {0, 8, 0}},
  {{16, 0, 0}, {16, 8, 0}, {16, 0, 16}},
}, {flip = true, category = 1})
game.model{name = "wedge_half_top", category = 1, flip = true,
  boxes = {{0, 0, 0, 16, 8, 16}},
  polys = {
    {{0, 16, 0}, {16, 16, 0}, {16, 8, 16}, {0, 8, 16}},
    {{0, 8, 0}, {16, 8, 0}, {16, 16, 0}, {0, 16, 0}},
    {{0, 8, 0}, {0, 8, 16}, {0, 16, 0}},
    {{16, 8, 0}, {16, 16, 0}, {16, 8, 16}},
  }}
M("stairs", {{0, 0, 0, 16, 8, 16}, {0, 8, 0, 16, 16, 8}}, {flip = true, category = 1})
P("spike", {  -- square pyramid
  {{0, 0, 0}, {16, 0, 0}, {8, 16, 8}},
  {{16, 0, 0}, {16, 0, 16}, {8, 16, 8}},
  {{16, 0, 16}, {0, 0, 16}, {8, 16, 8}},
  {{0, 0, 16}, {0, 0, 0}, {8, 16, 8}},
  {{0, 0, 0}, {0, 0, 16}, {16, 0, 16}, {16, 0, 0}},
}, {rule = "attach", category = 1})

-- ---------------------------------------------------------------- pillars, beams, rails (2)
local function fam(name, t, grow, fills, opt)
  opt.family, opt.thickness, opt.grow, opt.fills = name, t, grow, fills
  return opt
end
M("pillar_2", {{7, 0, 7, 9, 16, 9}}, fam("pillar", 2, "xz", true, {rule = "attach", category = 2}))
M("pillar_4", {{6, 0, 6, 10, 16, 10}}, fam("pillar", 4, "xz", true, {rule = "attach", category = 2, hidden = true}))
M("pillar_8", {{4, 0, 4, 12, 16, 12}}, fam("pillar", 8, "xz", true, {rule = "attach", category = 2}))
M("pillar_12", {{2, 0, 2, 14, 16, 14}}, fam("pillar", 12, "xz", true, {rule = "attach", category = 2, hidden = true}))
-- stubs: a pillar from the face you tap to the middle of the block. Two layered in one block make an elbow (roots,
-- branches, bent trunks), three a T
M("stub_4", {{6, 0, 6, 10, 10, 10}}, fam("stub", 4, "xz", false, {rule = "attach", category = 2}))
M("stub_8", {{4, 0, 4, 12, 12, 12}}, fam("stub", 8, "xz", false, {rule = "attach", category = 2}))
M("stub_12", {{2, 0, 2, 14, 14, 14}}, fam("stub", 12, "xz", false, {rule = "attach", category = 2, hidden = true}))
M("beam", {{0, 4, 4, 16, 12, 12}}, {category = 2})
-- profiles: drawn along x, the cross-section in y and z, the back (-z) against a wall. A line or a curve of one
-- sweeps it: each copy turned along the way, any slope, no steps (see docs/structures.md)
M("cornice", {{0, 0, 0, 16, 3, 5}, {0, 3, 0, 16, 6, 8}, {0, 6, 0, 16, 9, 11}, {0, 9, 0, 16, 14, 15},
  {0, 14, 0, 16, 16, 16}}, {profile = true, category = 2})
M("moulding", {{0, 0, 0, 16, 2, 3}, {0, 2, 0, 16, 6, 5}, {0, 6, 0, 16, 8, 3}}, {profile = true, category = 2})
M("wall", {{0, 0, 4, 16, 16, 12}}, fam("pane", 8, "z", true, {category = 2}))
M("thin_wall", {{0, 0, 6, 16, 16, 10}}, fam("pane", 4, "z", true, {category = 2, hidden = true}))
M("pane", {{0, 0, 7, 16, 16, 9}}, fam("pane", 2, "z", true, {category = 2}))
for _, t in ipairs({6, 10, 12, 14}) do
  local a = 8 - t / 2
  M("pane_" .. t, {{0, 0, a, 16, 16, 16 - a}}, fam("pane", t, "z", true, {category = 2, hidden = true}))
end
M("fence", {{6, 0, 6, 10, 16, 10}, {0, 6, 7, 16, 8, 9}, {0, 12, 7, 16, 14, 9}}, {category = 2})
M("bars", {{1, 0, 7, 3, 16, 9}, {5, 0, 7, 7, 16, 9}, {9, 0, 7, 11, 16, 9}, {13, 0, 7, 15, 16, 9},
  {0, 0, 7, 16, 2, 9}, {0, 14, 7, 16, 16, 9}}, {category = 2})
M("frame", {{0, 0, 6, 16, 2, 10}, {0, 14, 6, 16, 16, 10}, {0, 2, 6, 2, 14, 10}, {14, 2, 6, 16, 14, 10}}, {category = 2})
M("ladder", {{2, 0, 0, 4, 2, 16}, {12, 0, 0, 14, 2, 16}, {4, 0, 2, 12, 1, 3}, {4, 0, 6, 12, 1, 7},
  {4, 0, 10, 12, 1, 11}, {4, 0, 14, 12, 1, 15}}, {rule = "attach", collide = false, category = 2})
M("chain", {{7, 0, 7.5, 9, 4, 8.5}, {7.5, 3, 7, 8.5, 9, 9}, {7, 8, 7.5, 9, 13, 8.5}, {7.5, 12, 7, 8.5, 16, 9}},
  {rule = "attach", collide = false, category = 2})
M("arch", {{0, 0, 0, 4, 16, 16}, {12, 0, 0, 16, 16, 16}, {4, 12, 0, 12, 16, 16}, {4, 10, 0, 6, 12, 16}, {10, 10, 0, 12, 12, 16}},
  {category = 2})
M("hollow", {{0, 0, 0, 16, 2, 16}, {0, 14, 0, 16, 16, 16}, {0, 2, 0, 2, 14, 16}, {14, 2, 0, 16, 14, 16},
  {2, 2, 0, 14, 14, 2}, {2, 2, 14, 14, 14, 16}}, {rule = "none", category = 2})

-- ---------------------------------------------------------------- round shapes (5)
M("sphere", {{2, 2, 2, 14, 14, 14}, {0, 4, 4, 16, 12, 12}, {4, 0, 4, 12, 16, 12}, {4, 4, 0, 12, 12, 16}},
  {rule = "none", category = 5})
M("dome", {{2, 0, 2, 14, 6, 14}, {0, 0, 4, 16, 4, 12}, {4, 0, 0, 12, 4, 16}, {4, 6, 4, 12, 8, 12}},
  {rule = "attach", category = 5})
M("cylinder", {{4, 0, 0, 12, 16, 16}, {0, 0, 4, 16, 16, 12}, {2, 0, 2, 14, 16, 14}}, {rule = "attach", category = 5})
M("cone", {{3, 0, 3, 13, 4, 13}, {4.5, 4, 4.5, 11.5, 8, 11.5}, {6, 8, 6, 10, 12, 10}, {7, 12, 7, 9, 16, 9}},
  {rule = "attach", category = 5})
M("pyramid", {{0, 0, 0, 16, 4, 16}, {2, 4, 2, 14, 8, 14}, {4, 8, 4, 12, 12, 12}, {6, 12, 6, 10, 16, 10}},
  {rule = "attach", category = 5})
M("barrel", {{3, 0, 1, 13, 16, 15}, {1, 0, 3, 15, 16, 13}, {2, 1, 2, 14, 15, 14}}, {rule = "attach", category = 5})

-- ---------------------------------------------------------------- plants & nature (3)
cross("cross", 0, 16)
cross("tuft", 2, 8)
cross("flower", 3, 14)
cross("reed", 1, 16)
cross("sprout", 5, 5)
M("bush", {{2, 0, 2, 14, 10, 14}, {4, 10, 4, 12, 13, 12}, {0, 2, 5, 16, 8, 11}}, {rule = "random4", category = 3})
M("leaf_cluster", {{0, 2, 3, 16, 14, 13}, {3, 0, 0, 13, 16, 16}, {2, 3, 2, 14, 13, 14}}, {rule = "random4", category = 3})
M("pebbles", {{2, 0, 3, 6, 2, 7}, {9, 0, 2, 12, 1.5, 5}, {6, 0, 9, 11, 2.5, 13}, {11, 0, 10, 14, 1, 13}},
  {rule = "random4", collide = false, category = 3})
M("mushroom", {{7, 0, 7, 9, 7, 9}, {4, 7, 4, 12, 10, 12}, {5, 10, 5, 11, 11, 11}}, {rule = "random4", collide = false, category = 3})
M("crystal", {{6, 0, 6, 10, 14, 10}, {3, 0, 8, 6, 8, 11}, {10, 0, 4, 13, 10, 7}, {9, 0, 10, 11, 6, 12}},
  {rule = "attach", category = 3})
game.model{name = "frond", rule = "random4", collide = false, category = 3, polys = {
  {{0, 10, 0}, {16, 10, 0}, {16, 3, 16}, {0, 3, 16}},
}}
M("curtain", {{0, 0, 7.5, 16, 16, 8.5}}, {collide = false, category = 3})  -- hanging vines, top to bottom
M("lily_pad", {{1, 0, 1, 15, 0.5, 15}}, {rule = "random4", collide = false, category = 3})
M("stump", {{3, 0, 3, 13, 6, 13}, {1, 0, 6, 15, 2, 10}}, {rule = "random4", category = 3})
M("twig", {{1, 0, 7.25, 15, 1.5, 8.75}, {9, 0, 8.75, 13, 1, 10.25}, {4, 0, 5.75, 7, 1, 7.25}},
  {rule = "random4", collide = false, category = 3})
M("rock", {{2, 0, 3, 13, 6, 13}, {3, 0, 2, 11, 5, 14}, {1, 0, 5, 14, 4, 11}, {4, 6, 4, 11, 9, 11}, {5, 9, 6, 9, 10, 10}},
  {rule = "random4", category = 3})

-- ---------------------------------------------------------------- furniture & details (4)
M("table", {{0, 13, 0, 16, 16, 16}, {1, 0, 1, 3, 13, 3}, {13, 0, 1, 15, 13, 3}, {1, 0, 13, 3, 13, 15}, {13, 0, 13, 15, 13, 15}},
  {category = 4})
M("chair", {{2, 7, 2, 14, 9, 14}, {2, 0, 2, 4, 7, 4}, {12, 0, 2, 14, 7, 4}, {2, 0, 12, 4, 7, 14}, {12, 0, 12, 14, 7, 14},
  {2, 9, 2, 14, 16, 4}}, {category = 4})
M("lantern", {{5, 0, 5, 11, 8, 11}, {6, 8, 6, 10, 9, 10}, {7, 9, 7, 9, 12, 9}}, {flip = true, collide = false, category = 4})
M("button", {{5, 0, 6, 11, 2, 10}}, {rule = "attach", collide = false, category = 4})
M("post_lamp", {{7, 0, 7, 9, 10, 9}, {6, 10, 6, 10, 14, 10}}, {rule = "attach", category = 4})
M("shelf", {{0, 0, 8, 16, 2, 16}, {0, 7, 8, 16, 9, 16}, {0, 14, 8, 16, 16, 16}, {0, 0, 15, 2, 16, 16}, {14, 0, 15, 16, 16, 16}},
  {category = 4})
M("crate", {{0, 0, 0, 16, 16, 16}}, {rule = "none", category = 4, hidden = true})
M("bed", {{0, 0, 0, 16, 5, 16}, {0, 5, 0, 16, 7, 5}}, {category = 4})
-- real size (cells = {w, h, d} voxels: drawn in real 1/16 units, 0..16w etc.; the player is 1.8 wide and 6 tall)
M("dining_chair", {{0, 21, 0, 24, 24, 24}, {1, 0, 1, 4, 21, 4}, {20, 0, 1, 23, 21, 4}, {1, 0, 20, 4, 21, 23},
  {20, 0, 20, 23, 21, 23}, {1, 24, 0, 4, 48, 3}, {20, 24, 0, 23, 48, 3}, {4, 30, 0, 20, 46, 2}},
  {cells = {1.5, 3, 1.5}, category = 4})
M("dining_table", {{0, 37, 0, 64, 40, 40}, {2, 0, 2, 5, 37, 5}, {59, 0, 2, 62, 37, 5}, {2, 0, 35, 5, 37, 38},
  {59, 0, 35, 62, 37, 38}}, {cells = {4, 2.5, 2.5}, category = 4})
M("single_bed", {{0, 0, 0, 3, 3, 3}, {45, 0, 0, 48, 3, 3}, {0, 0, 93, 3, 3, 96}, {45, 0, 93, 48, 3, 96},
  {0, 3, 0, 48, 9, 96}, {1, 9, 1, 47, 15, 95}, {6, 15, 5, 42, 19, 20}, {0, 0, 0, 48, 24, 3}},
  {cells = {3, 1.5, 6}, category = 4})
M("back_panel", {{0, 0, 0, 16, 16, 2}}, {flip = true, category = 4})
M("step", {{0, 0, 8, 16, 4, 16}}, {flip = true, category = 4})
M("rail_post", {{6, 0, 6, 10, 12, 10}, {5, 12, 5, 11, 14, 11}}, {category = 4})
