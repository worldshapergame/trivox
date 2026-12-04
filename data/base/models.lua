-- Models: game.model{ name, boxes = {{x0,y0,z0,x1,y1,z1}, ...}, polys = {{{x,y,z},...}, ...}, rule, flip, collide }
-- Coordinates are 0..16 inside one voxel. +Y is up, the "front" of a model faces +Z.
-- rule: "upright" (stays upright, turns to face you; flip=true lets it hang upside down when placed on
-- a ceiling or the upper half of a side), "attach" (its +Y points out of the face you tap: pillars,
-- panels, buttons), "random4" (random turn, for plants), "none".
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
M("full", {{0, 0, 0, 16, 16, 16}}, {rule = "none", category = 0})
M("slab", {{0, 0, 0, 16, 8, 16}}, {flip = true, category = 0})
M("layer_4", {{0, 0, 0, 16, 4, 16}}, {flip = true, category = 0})
M("layer_12", {{0, 0, 0, 16, 12, 16}}, {flip = true, category = 0})
M("carpet", {{0, 0, 0, 16, 1, 16}}, {rule = "attach", category = 0})
M("panel", {{0, 0, 0, 16, 3, 16}}, {rule = "attach", category = 0})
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
M("pillar_2", {{7, 0, 7, 9, 16, 9}}, {rule = "attach", category = 2})
M("pillar_4", {{6, 0, 6, 10, 16, 10}}, {rule = "attach", category = 2})
M("pillar_8", {{4, 0, 4, 12, 16, 12}}, {rule = "attach", category = 2})
M("pillar_12", {{2, 0, 2, 14, 16, 14}}, {rule = "attach", category = 2})
-- stubs: a pillar from the face you tap to the middle of the block. Two layered in one block make an elbow (roots,
-- branches, bent trunks), three a T
M("stub_4", {{6, 0, 6, 10, 10, 10}}, {rule = "attach", category = 2})
M("stub_8", {{4, 0, 4, 12, 12, 12}}, {rule = "attach", category = 2})
M("stub_12", {{2, 0, 2, 14, 14, 14}}, {rule = "attach", category = 2})
M("beam", {{0, 4, 4, 16, 12, 12}}, {category = 2})
M("wall", {{0, 0, 4, 16, 16, 12}}, {category = 2})
M("thin_wall", {{0, 0, 6, 16, 16, 10}}, {category = 2})
M("pane", {{0, 0, 7, 16, 16, 9}}, {category = 2})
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
M("back_panel", {{0, 0, 0, 16, 16, 2}}, {flip = true, category = 4})
M("step", {{0, 0, 8, 16, 4, 16}}, {flip = true, category = 4})
M("rail_post", {{6, 0, 6, 10, 12, 10}, {5, 12, 5, 11, 14, 11}}, {category = 4})
