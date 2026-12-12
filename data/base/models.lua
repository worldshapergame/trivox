-- Models: game.model{ name, boxes = {{x0,y0,z0,x1,y1,z1}, ...}, polys = {{{x,y,z},...}, ...}, rule, flip, collide,
-- cells, profile, ccw, smooth, mesh }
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
-- Curves: polys of 3 or 4 corners, flat and convex; ccw = true says their corners go counter-clockwise seen from
-- outside (otherwise each faces away from the model's middle), smooth = degrees shades polygons meeting at less than
-- that as one curved surface. shapes.lua makes them (lathe: turned round an axis; extrude: an outline made solid).
-- mesh = "meshes/name.obj": a model made in Blender (see tools/models/README.md), in voxels, centred, standing on 0.
local Sh = game.require("shapes")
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
-- curved slopes, as the wedges: high at -Z, low at +Z (the outer corner high only at the -X-Z corner)
P("round_edge", Sh.extrude(Sh.join({{0, 0}}, Sh.arc(0, 0, 16, 0, 90, 8)), "x", 0, 16),
  {flip = true, category = 1, ccw = true, smooth = 40})
P("cove", Sh.extrude(Sh.join({{0, 0}}, Sh.arc(16, 16, 16, 270, 180, 8)), "x", 0, 16),
  {flip = true, category = 1, ccw = true, smooth = 40})
P("round_corner", Sh.lathe(Sh.join({{0, 0}}, Sh.arc(0, 0, 16, 0, 90, 8)), 8, {cx = 0, cz = 0, from = -90, to = 0}),
  {flip = true, category = 1, ccw = true, smooth = 40})

-- ---------------------------------------------------------------- pillars, beams, rails (2)
local function fam(name, t, grow, fills, opt)
  opt.family, opt.thickness, opt.grow, opt.fills = name, t, grow, fills
  return opt
end
M("pillar_2", {{7, 0, 7, 9, 16, 9}}, fam("pillar", 2, "xz", true, {rule = "attach", category = 2}))
M("pillar_4", {{6, 0, 6, 10, 16, 10}}, fam("pillar", 4, "xz", true, {rule = "attach", category = 2, hidden = true}))
M("pillar_8", {{4, 0, 4, 12, 16, 12}}, fam("pillar", 8, "xz", true, {rule = "attach", category = 2}))
M("pillar_12", {{2, 0, 2, 14, 16, 14}}, fam("pillar", 12, "xz", true, {rule = "attach", category = 2, hidden = true}))
-- round columns: the round pillar family, up to the cylinder (16 across)
local function column(name, t, n, opt)
  opt = fam("column", t, "xz", false, opt)
  opt.ccw, opt.smooth = true, 40
  return P(name, Sh.lathe({{0, 0}, {t / 2, 0}, {t / 2, 16}, {0, 16}}, n), opt)
end
column("column_4", 4, 10, {rule = "attach", category = 2})
column("column_8", 8, 12, {rule = "attach", category = 2})
column("column_12", 12, 16, {rule = "attach", category = 2, hidden = true})
-- stubs: a pillar from the face you tap to the middle of the block. Two layered in one block make an elbow (roots,
-- branches, bent trunks), three a T
M("stub_4", {{6, 0, 6, 10, 10, 10}}, fam("stub", 4, "xz", false, {rule = "attach", category = 2}))
M("stub_8", {{4, 0, 4, 12, 12, 12}}, fam("stub", 8, "xz", false, {rule = "attach", category = 2}))
M("stub_12", {{2, 0, 2, 14, 14, 14}}, fam("stub", 12, "xz", false, {rule = "attach", category = 2, hidden = true}))
M("beam", {{0, 4, 4, 16, 12, 12}}, {category = 2})
-- profiles: drawn along x, the cross-section in y and z, the back (-z) against a wall. A line or a curve of one
-- sweeps it: each copy turned along the way, any slope, no steps (see docs/structures.md)
-- (cross-sections as {z, y} from the bottom at the wall, out and up the front, back along the top)
-- cornice: the Ionic one (Vignola's), bottom to top: the bed mould (a cyma reversa and a fillet), the dentil band
-- with its dentils, a fillet, an ovolo (a quarter round), the corona (the plain overhanging face, its soffit ending
-- in a drip that hangs down so that rain drops off), its cymatium (a small cyma reversa and a fillet), the sima (a
-- cyma recta) and a last fillet; it stands out as far as it is high. The dentils as Vitruvius gives them: half as
-- wide as they are high, the gaps two thirds of their width (six to a block)
do
  local front = Sh.join(Sh.curve(0, 0, 1.5, 1.5, Sh.cymaReversa, 6), {{1.5, 2}, {2, 2}, {2, 5}, {4, 5}, {4, 5.5}},
    Sh.arc(4, 7.5, 2, -90, 0, 6), {{11, 7.5}, {11, 7}, {11.5, 7}, {11.5, 11.5}},
    Sh.curve(11.5, 11.5, 12.5, 12.75, Sh.cymaReversa, 6), {{12.75, 12.75}, {12.75, 13.25}},
    Sh.curve(12.75, 13.25, 15.25, 15.5, Sh.cymaRecta, 10), {{15.25, 16}, {0, 16}})
  local dentils = {}
  for i = 0, 5 do
    local x = i * 8 / 3 + 8 / 15
    dentils[#dentils + 1] = {x, 2, 1.5, x + 1.6, 5, 3.75}  -- (into the band a little: one solid with it)
  end
  game.model{name = "cornice", polys = Sh.extrude(front, "x", 0, 16), boxes = dentils, ccw = true, smooth = 40,
    profile = true, category = 2}
  -- moulding: a fillet, a cyma reversa and a bead (a half round) under a fillet
  front = Sh.join({{0, 0}, {2.5, 0}, {2.5, 0.75}}, Sh.curve(2.5, 0.75, 4.5, 3.25, Sh.cymaReversa, 6),
    Sh.arc(4.5, 5.25, 1.75, -90, 90, 8), {{3.5, 7}, {3.5, 8}, {0, 8}})
  game.model{name = "moulding", polys = Sh.extrude(front, "x", 0, 16), ccw = true, smooth = 40, profile = true,
    category = 2}
  -- skirting: a board along the foot of a wall, an ogee on top (round where it leaves the board, hollow into the
  -- wall)
  front = Sh.join({{0, 0}, {2, 0}, {2, 10}}, Sh.curve(2, 10, 1, 13, Sh.ogee, 6), {{1, 14}, {0, 14}})
  game.model{name = "skirting", polys = Sh.extrude(front, "x", 0, 16), ccw = true, smooth = 40, profile = true,
    category = 2}
end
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
-- a vase baluster (two blocks high, as in a balustrade) and a stone corbel (its back against the wall you place it
-- on), made in Blender (tools/models/classical.py)
game.model{name = "baluster", mesh = "meshes/baluster.obj", category = 2}
game.model{name = "corbel", mesh = "meshes/corbel.obj", category = 2}
-- arches: the one-block arches on their piers, then the self-building ones (a builder block per kind, and the
-- hidden arches, jambs and imposts it builds): drawn from each kind's real geometry and parts (arches.lua)
do
  local Ar = game.require("arches")
  Ar.standalone()
  Ar.builders()
end
-- columns of the five orders that build themselves (a block per order: its base; stacked, a column of the order
-- as tall and as thick as the blocks), and each order's capital (columns.lua, the meshes from classical.py)
game.require("columns").builders()
M("hollow", {{0, 0, 0, 16, 2, 16}, {0, 14, 0, 16, 16, 16}, {0, 2, 0, 2, 14, 16}, {14, 2, 0, 16, 14, 16},
  {2, 2, 0, 14, 14, 2}, {2, 2, 14, 14, 14, 16}}, {rule = "none", category = 2})

-- ---------------------------------------------------------------- round shapes (5)
-- (turned round the upright axis: profiles as {r, y} from the bottom on the axis, out and up the outside)
local function round(name, prof, n, opt)
  opt.name, opt.polys, opt.ccw, opt.smooth = name, Sh.lathe(prof, n), true, opt.smooth or 40
  return game.model(opt)
end
round("sphere", Sh.arc(0, 8, 8, -90, 90, 8), 16, {rule = "none", category = 5})
round("dome", Sh.join({{0, 0}}, Sh.arc(0, 0, 8, 0, 90, 6)), 16, {rule = "attach", category = 5})
column("cylinder", 16, 16, {rule = "attach", category = 5})
round("cone", {{0, 0}, {6, 0}, {0, 16}}, 12, {rule = "attach", category = 5})
P("pyramid", {  -- its sides as steep as a wedge's: the top of a hipped roof
  {{0, 0, 0}, {16, 0, 0}, {8, 8, 8}},
  {{16, 0, 0}, {16, 0, 16}, {8, 8, 8}},
  {{16, 0, 16}, {0, 0, 16}, {8, 8, 8}},
  {{0, 0, 16}, {0, 0, 0}, {8, 8, 8}},
  {{0, 0, 0}, {0, 0, 16}, {16, 0, 16}, {16, 0, 0}},
}, {rule = "attach", category = 5})
-- barrel (a cask): its staves bulging to the bilge, held by six iron hoops standing out from them (a head hoop at
-- each end, then the quarter hoops, then the bilge hoops either side of the middle), its heads set in below the
-- staves' ends (the chimes), and the bung in the middle stave
do
  local function r(y) return 6.5 + 1.25 * math.sin(math.pi * y / 16) end
  local prof = {{0, 1}, {5.75, 1}, {5.75, 0}}
  local function staves(y0, y1, d)
    local n = math.max(1, math.ceil((y1 - y0) / 1.5))
    for i = 0, n do
      local y = y0 + (y1 - y0) * i / n
      prof[#prof + 1] = {r(y) + d, y}
    end
  end
  local at = 0
  for _, h in ipairs({{1.25, 2.25}, {3.5, 4.5}, {6, 6.75}, {9.25, 10}, {11.5, 12.5}, {13.75, 14.75}}) do
    staves(at, h[1], 0)
    staves(h[1], h[2], 0.25)
    at = h[2]
  end
  staves(at, 16, 0)
  for _, q in ipairs({{5.75, 16}, {5.75, 15}, {0, 15}}) do prof[#prof + 1] = q end
  round("barrel", prof, 12, {boxes = {{15.25, 7.25, 7.25, 16, 8.75, 8.75}}, rule = "attach", category = 5})
end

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
-- garden ornaments for piers and parapets, made in Blender: an urn and a ball finial
game.model{name = "urn", mesh = "meshes/urn.obj", category = 4}
game.model{name = "ball_finial", mesh = "meshes/ball_finial.obj", category = 4}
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
