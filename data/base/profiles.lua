-- Mouldings that build themselves (see src/arch/profilefit.h): the cornice, the moulding and the skirting.
-- local Pr = game.require("profiles")
-- Each kind has its block. Laid along a wall the blocks stay a run of the moulding, end to end. A square of them in
-- cross-section (k high and k deep: 2 x 2, 3 x 3, ...), along a run as long as each other, becomes one moulding k
-- times as big, as long as the run (game.family makes it the first time a build needs that size). Where two runs
-- meet at a right angle the block in the corner turns the moulding round it, mitred as a joiner or a mason does:
-- outside a building's corner (an outer corner) or inside a room's (an inner corner). Each kind's corners are also
-- blocks of their own, to place alone.
--
-- A mitred corner: the two runs meet on the plane halving the corner, each cut there. Outside a corner a point is
-- in the moulding where its distance out from the farther of the two wall planes, d = max(x, z), lies in the
-- cross-section; inside a corner, from the nearer one, d = min(x, z). So each run's part is its cross-section
-- carried to the mitre, the parts meeting there with no face between them.
local Sh = game.require("shapes")
local Pr = {}
local floor, max = math.floor, math.max

Pr.kinds = {"cornice", "moulding", "skirting"}

-- cross-sections as {z, y} in 1/16 of a block at one block (z out from the wall, y up), counter-clockwise: from the
-- bottom at the wall, out and up the front, back along the top
local K = {}
-- the cornice: the Ionic one (Vignola's), bottom to top: the bed mould (a cyma reversa and a fillet), the dentil
-- band with its dentils, a fillet, an ovolo (a quarter round), the corona (the plain overhanging face, its soffit
-- ending in a drip that hangs down so that rain drops off), its cymatium (a small cyma reversa and a fillet), the
-- sima (a cyma recta) and a last fillet; it stands out as far as it is high. The dentils as Vitruvius gives them:
-- half as wide as they are high, the gaps two thirds of their width (six to a block)
K.cornice = {
  loop = Sh.join(Sh.curve(0, 0, 1.5, 1.5, Sh.cymaReversa, 6), {{1.5, 2}, {2, 2}, {2, 5}, {4, 5}, {4, 5.5}},
    Sh.arc(4, 7.5, 2, -90, 0, 6), {{11, 7.5}, {11, 7}, {11.5, 7}, {11.5, 11.5}},
    Sh.curve(11.5, 11.5, 12.5, 12.75, Sh.cymaReversa, 6), {{12.75, 12.75}, {12.75, 13.25}},
    Sh.curve(12.75, 13.25, 15.25, 15.5, Sh.cymaRecta, 10), {{15.25, 16}, {0, 16}}),
  -- (the dentils: from y0 to y1, out from z0 (into the band a little: one solid with it) to z1; six to a block,
  -- each 0.6 of its step wide, starting 0.2 of a step in)
  dentils = {y0 = 2, y1 = 5, z0 = 1.5, z1 = 3.75, per = 6},
}
-- the moulding (a string course along a wall): a fillet, a cyma reversa and a bead (a half round) under a fillet
K.moulding = {
  loop = Sh.join({{0, 0}, {2.5, 0}, {2.5, 0.75}}, Sh.curve(2.5, 0.75, 4.5, 3.25, Sh.cymaReversa, 6),
    Sh.arc(4.5, 5.25, 1.75, -90, 90, 8), {{3.5, 7}, {3.5, 8}, {0, 8}}),
}
-- the skirting: a board along the foot of a wall, an ogee on top (round where it leaves the board, hollow into the
-- wall)
K.skirting = {
  loop = Sh.join({{0, 0}, {2, 0}, {2, 10}}, Sh.curve(2, 10, 1, 13, Sh.ogee, 6), {{1, 14}, {0, 14}}),
}

local function scaled(loop, k)
  local o = {}
  for i, p in ipairs(loop) do o[i] = {p[1] * k, p[2] * k} end
  return o
end

-- a run k blocks high and deep (its cross-section k times as big), len 1/16 units long (along x from 0): the
-- cross-section carried along, the dentils spread evenly over it (as near six to a block of their size as whole
-- dentils go)
local function run(d, k, len)
  local polys = Sh.extrude(scaled(d.loop, k), "x", 0, len)
  local boxes = {}
  local t = d.dentils
  if t then
    local n = max(1, floor(len / (16 * k / t.per) + 0.5))
    local step = len / n
    for i = 0, n - 1 do
      local x = i * step + 0.2 * step
      boxes[#boxes + 1] = {x, t.y0 * k, t.z0 * k, x + 0.6 * step, t.y1 * k, t.z1 * k}
    end
  end
  return polys, boxes
end

-- a corner, one block: the run along x (its front +z) meets the run along z (its front +x). Outer: the corner of the
-- building at the block's x = 0, z = 0 edge, the runs coming in from -x and -z. Inner: the corner of the room at
-- that edge, the runs coming in from +x and +z
local function corner(d, inner)
  local l = Sh.clean(d.loop)
  local out = {}
  for i = 1, #l do
    local a, b = l[i], l[i % #l + 1]
    local nz, ny = b[2] - a[2], a[1] - b[1]  -- (outside: right of the edge)
    if inner then
      Sh.add(out, {{a[1], a[2], a[1]}, {16, a[2], a[1]}, {16, b[2], b[1]}, {b[1], b[2], b[1]}}, {0, ny, nz})
      Sh.add(out, {{a[1], a[2], a[1]}, {a[1], a[2], 16}, {b[1], b[2], 16}, {b[1], b[2], b[1]}}, {nz, ny, 0})
    else
      Sh.add(out, {{0, a[2], a[1]}, {a[1], a[2], a[1]}, {b[1], b[2], b[1]}, {0, b[2], b[1]}}, {0, ny, nz})
      Sh.add(out, {{a[1], a[2], 0}, {a[1], a[2], a[1]}, {b[1], b[2], b[1]}, {b[1], b[2], 0}}, {nz, ny, 0})
    end
  end
  -- (the ends, where the runs go on)
  local e = inner and 16 or 0
  local s = inner and 1 or -1
  for _, t in ipairs(Sh.earclip(l)) do
    local p, q, r = l[t[1]], l[t[2]], l[t[3]]
    Sh.add(out, {{e, p[2], p[1]}, {e, q[2], q[1]}, {e, r[2], r[1]}}, {s, 0, 0})
    Sh.add(out, {{p[1], p[2], e}, {q[1], q[2], e}, {r[1], r[2], e}}, {0, 0, s})
  end
  local boxes = {}
  local t = d.dentils
  if t then
    local step = 16 / t.per
    if inner then
      -- (each run's dentils as on its own blocks, but for the one in the corner: the two rows meet there)
      for i = 1, t.per - 1 do
        local x = i * step + 0.2 * step
        boxes[#boxes + 1] = {x, t.y0, t.z0, x + 0.6 * step, t.y1, t.z1}
        boxes[#boxes + 1] = {t.z0, t.y0, x, t.z1, t.y1, x + 0.6 * step}
      end
    else
      -- (one dentil on the corner, as wide on each face as the others)
      local w = 0.6 * step
      boxes[#boxes + 1] = {t.z1 - w, t.y0, t.z1 - w, t.z1, t.y1, t.z1}
    end
  end
  return out, boxes
end

-- (game.family: "<kind>_run_<k>_<n>": a run k blocks high and deep, n blocks long)
function Pr.make(name)
  local kind, k, n = name:match("^(%a+)_run_(%d+)_(%d+)$")
  local d = kind and K[kind]
  if not d then return end
  k, n = tonumber(k), tonumber(n)
  if k < 1 or n < 1 or k > 16 or n > 64 then return end
  local polys, boxes = run(d, k, 16 * n)
  game.model{name = name, polys = polys, boxes = boxes, ccw = true, smooth = 40, cells = {n, k, k}, hidden = true,
    rule = "none", category = 2, moulding = {kind = kind, part = "run", k = k, n = n}}
end

-- each kind's blocks: the block you place (a profile: lines and curves of it sweep it along the way), its two
-- corners to place alone, and the corners a build turns runs with
function Pr.builders()
  for _, kind in ipairs(Pr.kinds) do
    local d = K[kind]
    local polys, boxes = run(d, 1, 16)
    game.model{name = kind, polys = polys, boxes = boxes, ccw = true, smooth = 40, profile = true, category = 2,
      moulding = {kind = kind, part = "builder"}}
    for _, inner in ipairs({false, true}) do
      local cp, cb = corner(d, inner)
      local name = kind .. (inner and "_inner_corner" or "_corner")
      game.model{name = name, polys = cp, boxes = cb, ccw = true, smooth = 40, category = 2}
      game.model{name = name .. "_built", polys = cp, boxes = cb, ccw = true, smooth = 40, hidden = true,
        rule = "none", category = 2, moulding = {kind = kind, part = inner and "inner" or "outer"}}
    end
    game.family{prefix = kind .. "_run_", module = "profiles", fn = "make"}
  end
end

return Pr
