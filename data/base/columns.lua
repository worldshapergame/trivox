-- Self-building columns of the five orders (see src/arch/columnfit.h).
-- local Co = game.require("columns")
-- Each order has a column block. Alone it is the order's base; stacked, the blocks build one column as tall as
-- the stack (its base, a shaft made for that height and width, its capital at the top); a square of stacks side
-- by side (2 x 2, 3 x 3, ...) builds one column that much thicker. The order's capital is also a block of its own.
-- The bases and capitals are made in Blender (tools/models/classical.py, meshes/<order>_base.obj and
-- meshes/<order>_capital.obj, one block across); the shafts here, for each width and height when a build first
-- needs one (game.family). Sizes are in 1/16 of a block; a block is a third of a metre.
--
-- The shaft (Vitruvius III.3.12-13, Vignola):
--   its foot as thick as the column (the base's top: its apophyge ends at D/2 from the axis);
--   tapered to a top diameter set by the column's height (III.3.12: up to 15 feet the top is 5/6 of the foot;
--     15 to 20 feet 5.5/6.5; 20 to 30 6/7; 30 to 40 6.5/7.5; 40 to 50 7/8; and so on); the Tuscan always 3/4
--     (IV.7.2);
--   the entasis: straight for its lower third, above that narrowing on the curve r = R cos(a s), s going 0 to 1
--     up the rest and a the angle whose cosine is the top's radius over the foot's (Vignola's rule);
--   at its top the apophyge curving out to a fillet, on which the capital's astragal stands;
--   flutes: Doric 20 meeting in sharp arrises, each hollowed on the arc of the circle through the corners of a
--     square as wide as the flute (IV.3.9); Ionic, Corinthian and Composite 24, each a half circle (the square
--     rule, III.5.14), with fillets between them a quarter of a flute wide; their ends rounded; the Tuscan plain.
local Sh = game.require("shapes")
local Co = {}
local pi, cos, sin, acos, sqrt, max, min, floor, ceil = math.pi, math.cos, math.sin, math.acos, math.sqrt, math.max,
  math.min, math.floor, math.ceil

Co.orders = {"tuscan", "doric", "ionic", "corinthian", "composite"}
-- D: the column's diameter at its foot, one block across (the base as wide as the block: the Attic and the
-- Corinthian bases 1.5 D, the Ionic 1 3/8 D, III.5.1-3)
local O = {
  tuscan = {D = 16 / 1.5, seg = 64},
  doric = {D = 16 / 1.5, flutes = 20, arris = true},
  ionic = {D = 16 / 1.375, flutes = 24, foot = 16 / 1.375 / 6},  -- (its volutes hang 3 of 9.5 parts, D/6, below the
                                                                -- astragal on the shaft's top: III.5.7)
  corinthian = {D = 16 / 1.5, flutes = 24},
  composite = {D = 16 / 1.5, flutes = 24},
}
local BLOCK_M, FOOT_M = 1 / 3, 0.2957  -- (a block; a Roman foot)

-- the lowest and highest y of a mesh (in 1/16 of a block)
local function meshY(file)
  local s = game.read(file)
  if not s then return nil end
  local lo, hi = 1e9, -1e9
  for line in s:gmatch("[^\n]+") do
    local y = line:match("^v%s+%S+%s+(%S+)")
    if y then
      y = tonumber(y) * 16
      lo, hi = min(lo, y), max(hi, y)
    end
  end
  return lo, hi
end
-- each order's base top and capital height, from its meshes
local function sizes(o)
  local d = O[o]
  if d.baseTop then return d end
  local _, bt = meshY("meshes/" .. o .. "_base.obj")
  local lo, hi = meshY("meshes/" .. o .. "_capital.obj")
  if not bt or not lo then return nil end
  d.baseTop, d.capH = bt, hi - lo - (d.foot or 0)
  return d
end

-- the top's diameter over the foot's for a column this many feet high (III.3.12)
local function taper(o, feet)
  if o == "tuscan" then return 3 / 4 end
  if feet <= 15 then return 5 / 6 end
  if feet <= 20 then return 5.5 / 6.5 end
  local j = ceil((feet - 20) / 10)  -- (20 to 30: 6/7, then half a part more on each for every 10 feet)
  return (5.5 + 0.5 * j) / (6.5 + 0.5 * j)
end

-- the shaft's outline round the axis: for each point its angle and how deep into a flute it lies (a share of the
-- radius); its flutes' half width (a share of the radius)
local function outline(d)
  local P = {}
  if not d.flutes then
    for i = 0, d.seg - 1 do P[#P + 1] = {a = 2 * pi * i / d.seg, deep = 0} end
    return P, 0
  end
  local F = d.flutes
  local A = 2 * pi / F
  if d.arris then
    -- each flute the arc of the circle through the corners of a square on its chord (its radius the chord / sqrt 2)
    local hw = sin(A / 2)
    local m, rc = cos(A / 2), hw * sqrt(2)
    for i = 0, F - 1 do
      for j = 0, 3 do
        local psi = (-45 + 22.5 * j) * pi / 180
        local rad, tan = m + hw - rc * cos(psi), rc * sin(psi)
        P[#P + 1] = {a = A * (i + 0.5) + math.atan(tan, rad), deep = 1 - sqrt(rad * rad + tan * tan)}
      end
    end
    return P, hw
  end
  -- a half circle on its chord, then a fillet a quarter of its width (a fifth of each flute and fillet)
  local B = A * 0.8
  local hw = sin(B / 2)
  local m = cos(B / 2)
  for i = 0, F - 1 do
    for j = 0, 4 do  -- (the last: the flute's far edge, where the fillet starts)
      local psi = (-90 + 45 * j) * pi / 180
      local rad, tan = m - hw * cos(psi), hw * sin(psi)
      P[#P + 1] = {a = A * i + B / 2 + math.atan(tan, rad), deep = 1 - sqrt(rad * rad + tan * tan)}
    end
  end
  return P, hw
end

-- the shaft of a column k blocks thick and n high, made as the model `name`
function Co.shaft(o, k, n, name)
  local d = sizes(o)
  if not d or k < 1 or n < 2 or k > 16 or n > 64 then return end
  local R = d.D * k / 2
  local y0, y1 = d.baseTop * k, 16 * n - d.capH * k
  local p = d.D * k / 24  -- (the apophyge's reach and the fillet's height at the top)
  local ye = y1 - 2 * p   -- (where the shaft's curve ends and the apophyge starts)
  if ye - y0 < 2 then return end
  local rt = R * taper(o, n * BLOCK_M / FOOT_M)
  local th = acos(rt / R)
  local L = ye - y0
  local ys = y0 + L / 3
  local function radius(y)
    if y <= ys then return R end
    return R * cos(th * min(1, (y - ys) / (ye - ys)))
  end
  local P, hw = outline(d)
  local l0, l1 = R * hw, rt * hw  -- (a flute's end: rounded over its half width)
  local function depth(y)
    if not d.flutes then return 0 end
    local t = 1
    for _, e in ipairs({{y - y0, l0}, {ye - y, l1}}) do
      local u = e[1] / e[2]
      if u < 1 then t = min(t, sqrt(max(0, 1 - (1 - max(0, u)) ^ 2))) end
    end
    return t
  end
  -- the rows up the shaft: {y, r, t}
  local ysAt = {y0, ys, ye}
  for i = 1, 8 do ysAt[#ysAt + 1] = ys + (ye - ys) * i / 8 end
  if d.flutes then
    for _, u in ipairs({0.15, 0.5, 1}) do
      ysAt[#ysAt + 1] = y0 + u * l0
      ysAt[#ysAt + 1] = ye - u * l1
    end
  end
  table.sort(ysAt)
  local rows = {}
  for _, y in ipairs(ysAt) do
    if y >= y0 - 1e-6 and y <= ye + 1e-6 and (#rows == 0 or y - rows[#rows].y > 1e-3) then
      rows[#rows + 1] = {y = y, r = radius(y), t = depth(y)}
    end
  end
  for i = 1, 3 do  -- the apophyge (a quarter circle, hollow, out to the fillet), the fillet
    local a = 30 * i * pi / 180
    rows[#rows + 1] = {y = ye + p * sin(a), r = rt + p - p * cos(a), t = 0}
  end
  rows[#rows + 1] = {y = y1, r = rt + p, t = 0}

  local c = 8 * k
  local N = #P
  local function at(row, j)
    local q = P[(j - 1) % N + 1]
    local r = row.r * (1 - row.t * q.deep)
    return {c + r * cos(q.a), row.y, c - r * sin(q.a)}
  end
  local polys = {}
  for i = 1, #rows - 1 do
    for j = 1, N do
      Sh.add(polys, {at(rows[i], j), at(rows[i], j + 1), at(rows[i + 1], j + 1), at(rows[i + 1], j)},
        {cos(P[j].a), 0, -sin(P[j].a)})
    end
  end
  for _, e in ipairs({{rows[1], -1}, {rows[#rows], 1}}) do  -- its ends (flat: plain circles)
    for j = 1, N, 2 do
      Sh.add(polys, {{c, e[1].y, c}, at(e[1], j), at(e[1], j + 1), at(e[1], j + 2)}, {0, e[2], 0})
    end
  end
  -- its solid: in each block's height, three boxes inside its narrowest outline
  local deepest = 0
  for _, q in ipairs(P) do deepest = max(deepest, q.deep) end
  local solid = {}
  for b = floor(y0 / 16), ceil(y1 / 16) - 1 do
    local ya, yb = max(y0, 16 * b), min(y1, 16 * b + 16)
    if yb - ya > 1e-3 then
      local ri = radius(min(yb, ye)) * (1 - deepest) - 0.05
      local a, s, h = ri * cos(pi / 8), ri * sin(pi / 8), ri * cos(pi / 4)
      solid[#solid + 1] = {c - a, ya, c - s, c + a, yb, c + s}
      solid[#solid + 1] = {c - s, ya, c - a, c + s, yb, c + a}
      solid[#solid + 1] = {c - h, ya, c - h, c + h, yb, c + h}
    end
  end
  game.model{name = name, polys = polys, ccw = true, smooth = 50, solid = solid, cells = {k, n, k}, hidden = true,
    rule = "none", category = 2, column = {order = o, part = "shaft", k = k, n = n}}
end

-- (game.family: "<order>_column_shaft_<k>_<n>")
function Co.make(name)
  local o, k, n = name:match("^(%a+)_column_shaft_(%d+)_(%d+)$")
  if o and O[o] then Co.shaft(o, tonumber(k), tonumber(n), name) end
end

-- each order's blocks: the column block (its base), the capital to place on its own, and the capital a column
-- is built with (the same, its top at the block's top)
function Co.builders()
  for _, o in ipairs(Co.orders) do
    if sizes(o) then
      game.model{name = o .. "_column", mesh = "meshes/" .. o .. "_base.obj", category = 2,
        column = {order = o, part = "builder"}}
      game.model{name = o .. "_capital", mesh = "meshes/" .. o .. "_capital.obj", category = 2}
      game.model{name = o .. "_column_capital", mesh = "meshes/" .. o .. "_capital.obj", top = true, hidden = true,
        rule = "none", category = 2, column = {order = o, part = "capital", foot = O[o].foot}}
      game.family{prefix = o .. "_column_shaft_", module = "columns", fn = "make"}
    end
  end
end

return Co
