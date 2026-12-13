-- Ladders that build themselves (src/arch/ladderfit.cpp builds them).
-- The ladder block: a wooden ladder at its real size, upright against the wall it is placed on (its z goes up the
-- wall, its y out of it): two stiles 6 x 8 cm, round rungs 5 cm thick a third of a metre apart (the first 30 cm off
-- the floor), 37.5 cm clear between the stiles and 50 cm across (EN 131 asks 28 cm clear at least and rungs 25 to
-- 30 cm apart; OSHA 10 to 14 inches). A rustic ladder: heavier stiles and rungs than a bought one, so it reads from
-- afar. Blocks of it stacked up a wall become one ladder as tall as the stack, leaning on the wall: its top against
-- the wall, its foot a quarter of its height out (the 1 in 4 rule: one out for every four up, about 76 degrees), or
-- steeper where that does not fit.
local Sh = game.require("shapes")
local La = {}
local W, SW, D, R = 24, 3, 4, 1.25  -- across, a stile's width and depth, a rung's radius (1/16 voxel)

-- a rung across the stiles at height z, its middle `y` out from the wall
local function rung(z, y, out)
  return Sh.extrude(Sh.arc(z, y, R, 0, 360, 10), "x", SW - 0.5, W - SW + 0.5, out)
end

-- the leaning ladder n voxels high whose foot is r/16 voxel out from the wall ("ladder_lean_<n>_<r>"): its stiles
-- sheared (cut level at the foot and the top), a rung every voxel, the first 30 cm up
function La.lean(n, r, name)
  local H = 16 * n
  local function back(z) return r * (1 - z / H) end
  local polys = {}
  for _, s in ipairs({{0, SW}, {W - SW, W}}) do
    local x0, x1 = s[1], s[2]
    local b0, b1 = back(0), back(H)
    local fb0, ff0, tb0, tf0 = {x0, b0, 0}, {x0, b0 + D, 0}, {x0, b1, H}, {x0, b1 + D, H}
    local fb1, ff1, tb1, tf1 = {x1, b0, 0}, {x1, b0 + D, 0}, {x1, b1, H}, {x1, b1 + D, H}
    Sh.add(polys, {ff0, ff1, tf1, tf0}, {0, H, r})    -- front
    Sh.add(polys, {fb0, tb0, tb1, fb1}, {0, -H, -r})  -- back
    Sh.add(polys, {fb0, ff0, tf0, tb0}, {-1, 0, 0})
    Sh.add(polys, {fb1, tb1, tf1, ff1}, {1, 0, 0})
    Sh.add(polys, {fb0, fb1, ff1, ff0}, {0, 0, -1})   -- its foot, level on the floor
    Sh.add(polys, {tb0, tf0, tf1, tb1}, {0, 0, 1})    -- its top
  end
  for i = 1, n do
    local z = 16 * i - 1.5
    rung(z, back(z) + D / 2, polys)
  end
  -- in steps of a quarter voxel up: what stops you (all of it, back to the wall, no further out than its front at the
  -- step's top: never in front of the ladder you see by more than a quarter step) and its solid (the stiles, inside
  -- what you see)
  local collision, solid = {}, {}
  for j = 0, 4 * n - 1 do
    local z0, z1 = 4 * j, 4 * j + 4
    collision[#collision + 1] = {0, 0, z0, W, back(z1) + D, z1}
    solid[#solid + 1] = {0, back(z0), z0, SW, back(z1) + D, z1}
    solid[#solid + 1] = {W - SW, back(z0), z0, W, back(z1) + D, z1}
  end
  game.model{name = name, polys = polys, ccw = true, smooth = 50, collision = collision, solid = solid,
    cells = {W / 16, (r + D) / 16, n}, hidden = true, rule = "none", category = 2, use = "climb", lean = r / H}
end

-- (game.family: "ladder_lean_<n>_<r>")
function La.make(name)
  local n, r = name:match("^ladder_lean_(%d+)_(%d+)$")
  n, r = tonumber(n), tonumber(r)
  if n and r and n >= 1 and n <= 64 and r <= 16 * n then La.lean(n, r, name) end
end

function La.builders()
  game.model{name = "ladder", cells = {W / 16, D / 16, 1}, boxes = {{0, 0, 0, SW, D, 16}, {W - SW, 0, 0, W, D, 16}},
    polys = rung(14.5, D / 2), ccw = true, smooth = 50, collision = {{0, 0, 0, W, D, 16}}, rule = "attach",
    use = "climb", category = 2}
  game.family{prefix = "ladder_lean_", module = "ladders", fn = "make"}
end

return La
