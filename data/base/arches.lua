-- Arches, drawn from the real geometry and the real parts of each kind (sources: docs/structures.md, "Arches").
-- local Ar = game.require("arches")
--   Ar.standalone()   the one-block arches with their piers (arch, arch_pointed, arch_segmental, arch_quarter)
--   Ar.builders()     the self-building arches: a builder block per kind (roman_arch, ...), and hidden its jambs,
--                     imposts and pier halves (see arch/archfit.h); the arches it builds (<kind>_arch_<span>) are
--                     made when first needed (Ar.make, a family)
-- Every arch is a flat drawing seen from the front (x across, y up, 1/16 voxel; the springing line at y = 0, the
-- opening from x = 0 to the span S) made solid front to back. Parts that stand out of a real wall (an impost, a
-- hood mould, an alfiz, a keystone, the outer fascia of an archivolt) are flush with the block's faces; the wall
-- around them (spandrels, piers) is set back a little on both faces, as are recessed orders and joints.
local Ar = {}
local pi, cos, sin, sqrt, abs, floor, ceil, max, min = math.pi, math.cos, math.sin, math.sqrt, math.abs, math.floor,
  math.ceil, math.max, math.min
local rad, deg, asin, atan = math.rad, math.deg, math.asin, math.atan

local function lerp(a, b, t) return {a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t} end
local function polar(c, r, a) a = rad(a); return {c[1] + r * cos(a), c[2] + r * sin(a)} end
local function unit(dx, dy) local l = sqrt(dx * dx + dy * dy); return {dx / l, dy / l} end
local function off(p, d, s) return {p[1] + d[1] * s, p[2] + d[2] * s} end
local function odd(x, lo) local n = max(lo, floor(x + 0.5)); return n % 2 == 1 and n or n + 1 end
local function rect(x0, y0, x1, y1, k) return {pts = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}, k = k} end
-- where the ray from o along unit d leaves the circle (c, r)
local function exitCircle(o, d, c, r)
  local ox, oy = o[1] - c[1], o[2] - c[2]
  local b = ox * d[1] + oy * d[2]
  local t = -b + sqrt(max(0, b * b - (ox * ox + oy * oy - r * r)))
  return off(o, d, t)
end

-- ---------------------------------------------------------------- drawing to polygons
-- (bev: each edge's chamfer, from corner i to the next: an edge cut short keeps it, the box's own edges have none;
-- gives the outline and its edges' chamfers)
local function clipBox(p, x0, x1, y0, y1, bev)
  local w = {}
  for i = 1, #p do w[i] = bev and bev[i] or 0 end
  local function clip(q, inside, cut)
    local o, ow = {}, {}
    for i = 1, #q do
      local a, b = q[i], q[i % #q + 1]
      local ia, ib = inside(a), inside(b)
      if ia then o[#o + 1] = a; ow[#ow + 1] = w[i] end
      if ia ~= ib then o[#o + 1] = cut(a, b); ow[#ow + 1] = ia and 0 or w[i] end
    end
    w = ow
    return o
  end
  local function atX(x) return function(a, b) return {x, a[2] + (b[2] - a[2]) * (x - a[1]) / (b[1] - a[1])} end end
  local function atY(y) return function(a, b) return {a[1] + (b[1] - a[1]) * (y - a[2]) / (b[2] - a[2]), y} end end
  p = clip(p, function(a) return a[1] >= x0 end, atX(x0))
  p = clip(p, function(a) return a[1] <= x1 end, atX(x1))
  p = clip(p, function(a) return a[2] >= y0 end, atY(y0))
  p = clip(p, function(a) return a[2] <= y1 end, atY(y1))
  return p, w
end
-- the regions (convex, each set back k on both faces) inside box {x0, x1, y0, y1} as a solid 16 deep, x and y from
-- the box's corner: a model's `relief` (the engine draws it: between two regions only the step between their faces,
-- and its solid exactly on the 1/16 grid; see the README's models)
local function solid(regions, box)
  local rs = {}
  for i, r in ipairs(regions) do
    local t = {r.k}
    for _, c in ipairs(r.pts) do t[#t + 1] = c[1]; t[#t + 1] = c[2] end
    t.bev = r.bev
    rs[i] = t
  end
  return {box = {box[1], box[2], box[3], box[4]}, regions = rs}
end
-- the wall (set back k) left in the box around the obstacles (loops of any shape), as strips between the
-- corners' x
local function field(obstacles, box, k, out)
  out = out or {}
  local xs = {box[1], box[2]}
  for _, o in ipairs(obstacles) do
    for _, p in ipairs(o) do
      if p[1] > box[1] and p[1] < box[2] then xs[#xs + 1] = p[1] end
    end
  end
  table.sort(xs)
  local u = {}
  for _, x in ipairs(xs) do
    if not u[#u] or x - u[#u] > 1e-6 then u[#u + 1] = x end
  end
  -- each edge in the strips it spans
  local function first(x)  -- the first strip starting at or after x
    local lo, hi = 1, #u
    while lo < hi do
      local m = (lo + hi) // 2
      if u[m] < x - 1e-7 then lo = m + 1 else hi = m end
    end
    return lo
  end
  local bucket = {}
  for oi, o in ipairs(obstacles) do
    for i = 1, #o do
      local a, b = o[i], o[i % #o + 1]
      local lo, hi = min(a[1], b[1]), max(a[1], b[1])
      if hi - lo > 1e-9 then
        local s = first(lo)
        while s < #u and u[s + 1] <= hi + 1e-7 do
          local bk = bucket[s]
          if not bk then bk = {}; bucket[s] = bk end
          bk[#bk + 1] = {a, b, oi, oi * 65536 + i}
          s = s + 1
        end
      end
    end
  end
  -- a strip between the same two straight edges as the one left of it goes on from it (one polygon, not two)
  local open, nextOpen = {}, {}
  local function piece(xa, xb, lo, hi)
    local id = (lo[4] + 2) * 2097152 + hi[4] + 2
    local p = open[id]
    if p and p.pts[2][1] == xa then
      p.pts[2], p.pts[3] = {xb, lo[2]}, {xb, hi[2]}
    else
      p = {pts = {{xa, lo[1]}, {xb, lo[2]}, {xb, hi[2]}, {xa, hi[1]}}, k = k}
      out[#out + 1] = p
    end
    nextOpen[id] = p
  end
  local function yat(a, b, x)
    if abs(x - a[1]) < 1e-9 then return a[2] elseif abs(x - b[1]) < 1e-9 then return b[2] end
    return a[2] + (b[2] - a[2]) * (x - a[1]) / (b[1] - a[1])
  end
  local byY = function(p, q) return p[3] < q[3] end
  for s = 1, #u - 1 do
    local xa, xb = u[s], u[s + 1]
    local xm = (xa + xb) / 2
    local iv = {}
    local bk = bucket[s] or {}
    local i = 1
    while i <= #bk do  -- (the edges come by obstacle: each obstacle's crossings paired bottom to top)
      local cr, oi = {}, bk[i][3]
      while i <= #bk and bk[i][3] == oi do
        local e = bk[i]
        cr[#cr + 1] = {yat(e[1], e[2], xa), yat(e[1], e[2], xb), yat(e[1], e[2], xm), e[4]}
        i = i + 1
      end
      table.sort(cr, byY)
      for j = 1, #cr - 1, 2 do iv[#iv + 1] = {cr[j], cr[j + 1]} end
    end
    table.sort(iv, function(p, q) return p[1][3] < q[1][3] end)
    local lo = {box[3], box[3], box[3], -1}
    for _, m in ipairs(iv) do
      if m[1][3] > lo[3] + 1e-6 then piece(xa, xb, lo, m[1]) end
      if m[2][3] > lo[3] then lo = m[2] end
    end
    if box[4] > lo[3] + 1e-6 then piece(xa, xb, lo, {box[4], box[4], box[4], -2}) end
    open, nextOpen = nextOpen, {}
  end
  return out
end

-- ---------------------------------------------------------------- the ring of voussoirs
-- J: the joints from the left springing to the right, each {p = on the intrados, e = on the extrados}. opt:
--   bands = {{t0, t1, k}, ...}: the ring's face in bands from the intrados (0) to the extrados (1), each set back k
--     (an archivolt's fasciae, a Gothic arch's orders); alt = {k1, k2}: whole voussoirs set back by turns instead
--   g, kg: the joints as grooves g wide, set back kg; ends: the springing joints too (a segmental arch's skewbacks)
--   key, keyTop, kKey: voussoir `key` is the keystone, up to keyTop, set back kKey
--   c: each voussoir's face chamfered c round its edges (not where a fascia steps back), so the stones read
-- (the joints' grooves drawn darker, JOINT_DARK, as the mortar and shadow in a real joint are)
-- Gives the regions and the ring's outline from the left foot over the top to the right foot.
local JOINT_DARK = 0.45
local function ring(J, opt, R)
  local N = #J - 1
  local g, c = opt.g or 0, opt.c or 0
  for _, j in ipairs(J) do
    j.d = unit(j.e[1] - j.p[1], j.e[2] - j.p[2])
    j.t = {j.d[2], -j.d[1]}  -- (along the ring, toward the next joint)
  end
  -- the groove at joint i: from gl to gr along its t (none: gl == gr)
  local function sides(i)
    if g <= 0 then return 0, 0 end
    if i == 1 then return 0, opt.ends and g or 0 end
    if i == N + 1 then return opt.ends and -g or 0, 0 end
    return -g / 2, g / 2
  end
  local bands = opt.bands or {{0, 1, 0}}
  local env = {}
  local function keyAt(p, d)  -- along d from p up to keyTop
    return off(p, d, (opt.keyTop - p[2]) / d[2])
  end
  for i = 1, N + 1 do
    local j = J[i]
    local gl, gr = sides(i)
    if gr > gl then
      local pl, pr, el, er = off(j.p, j.t, gl), off(j.p, j.t, gr), off(j.e, j.t, gl), off(j.e, j.t, gr)
      for _, b in ipairs(bands) do
        R[#R + 1] = {pts = {lerp(pl, el, b[1]), lerp(pr, er, b[1]), lerp(pr, er, b[2]), lerp(pl, el, b[2])},
          k = opt.kg, dark = JOINT_DARK}
      end
      env[#env + 1] = el
      env[#env + 1] = er
    else
      env[#env + 1] = j.e
    end
    if i <= N then
      local a, b = j, J[i + 1]
      local _, sl = sides(i)
      local sr = sides(i + 1)
      local a0, b0 = off(a.p, a.t, sl), off(a.e, a.t, sl)
      local a1, b1 = off(b.p, b.t, sr), off(b.e, b.t, sr)
      if opt.key == i then
        local k0, k1 = keyAt(b0, a.d), keyAt(b1, b.d)
        R[#R + 1] = {pts = {a0, a1, b1, b0}, k = opt.kKey, bev = {c, c, 0, c}}
        R[#R + 1] = {pts = {b0, b1, k1, k0}, k = opt.kKey, bev = {0, c, c, c}}
        env[#env + 1] = k0
        env[#env + 1] = k1
      elseif opt.alt then
        R[#R + 1] = {pts = {a0, a1, b1, b0}, k = opt.alt[(i - 1) % 2 + 1], bev = {c, c, c, c}}
      else
        for _, bd in ipairs(bands) do
          R[#R + 1] = {pts = {lerp(a0, b0, bd[1]), lerp(a1, b1, bd[1]), lerp(a1, b1, bd[2]), lerp(a0, b0, bd[2])},
            k = bd[3], bev = {bd[1] == 0 and c or 0, c, bd[2] == 1 and c or 0, c}}
        end
      end
    end
  end
  return env
end
-- the ring and the opening under it, as one loop (for the wall around it)
local function under(env, J)
  local l = {}
  for _, p in ipairs(env) do l[#l + 1] = p end
  l[#l + 1] = J[#J].p
  l[#l + 1] = J[1].p
  return l
end
-- the joints between the voussoirs of a ring d deep, its wall set back f: each stone's face chamfered c round its
-- edges (V-jointed, as rusticated voussoirs are, so each stone reads at a distance; never past the wall's face),
-- the joint between two chamfers a groove g wide going kg deep, all growing with the ring
local function jointCut(d, f)
  local c = min(0.15 * d, max(0.75, d / 10), f)
  return min(0.15 * d, max(0.75, d / 20)), c + max(1.5, min(2, d / 16)), c
end
-- the angles of N voussoirs from a0 to a1, the middle one (the keystone) w times as wide
local function angles(a0, a1, N, w)
  local t, out = N - 1 + w, {a0}
  local mid = (N + 1) / 2
  local a = a0
  for i = 1, N do
    a = a + (a1 - a0) * (i == mid and w or 1) / t
    out[#out + 1] = a
  end
  out[#out] = a1
  return out
end

-- ---------------------------------------------------------------- the kinds
-- Each gives the regions of an arch of span S with ring depth d (both 1/16 voxel), the loops the wall must go
-- round, and the height its parts reach. f: how far its wall is set back; jr: how far a jamb's face toward the
-- opening is set back (under an impost that stands out); impost: its jambs end in an impost under the springing;
-- order: its jambs carry the inner order down (a continuous order)
local K = {}
-- Roman: a semicircle (rise half the span) of wedge-shaped voussoirs with a keystone at the crown, an archivolt of
-- two fasciae on its face, springing from imposts on the piers
K.roman = {f = 2.5, jr = 0.75, impost = true}
function K.roman.draw(S, d, R)
  local c, r = {S / 2, 0}, S / 2
  local N = odd(pi * (r + d / 2) / (0.75 * d), 5)
  local A = angles(180, 0, N, 1.5)
  local J = {}
  for i, a in ipairs(A) do J[i] = {p = polar(c, r, a), e = polar(c, r + d, a)} end
  local keyTop = r + d * 1.25
  local g, kg, ch = jointCut(d, K.roman.f)
  local env = ring(J, {bands = {{0, 0.45, 1}, {0.45, 1, 0}}, g = g, kg = kg + 1, c = ch, key = (N + 1) / 2,
    keyTop = keyTop, kKey = 0}, R)
  return {under(env, J)}, keyTop
end
-- Gothic: the equilateral pointed arch: two arcs whose radius is the span, each centred on the other springing
-- (rise 0.866 of the span), meeting at a joint at the apex (no keystone); two orders, the inner set further back;
-- a hood mould over it ending in label stops at the springing
K.gothic = {f = 0.75, jr = 0, order = 2.5}
function K.gothic.draw(S, d, R)
  local rho = S
  local CL, CR = {S, 0}, {0, 0}
  local M = max(3, floor((rho + d / 2) * pi / 3 / (0.75 * d) + 0.5))
  local J = {}
  for i = 0, M - 1 do
    local a = 180 - 60 * i / M
    J[#J + 1] = {p = polar(CL, rho, a), e = polar(CL, rho + d, a)}
  end
  J[#J + 1] = {p = {S / 2, sqrt(rho * rho - S * S / 4)}, e = {S / 2, sqrt((rho + d) ^ 2 - S * S / 4)}}
  for i = 1, M do
    local a = 60 - 60 * i / M
    J[#J + 1] = {p = polar(CR, rho, a), e = polar(CR, rho + d, a)}
  end
  local g, kg, ch = jointCut(d, 3)
  local env = ring(J, {bands = {{0, 0.5, 2.25}, {0.5, 1, 1.5}}, g = g, kg = 2.25 + kg, c = ch}, R)
  -- the hood mould: a band over the extrados (each corner out along its joint), its ends on label stops
  local w = max(2, 0.3 * d + 0.5)
  local obst = {under(env, J)}
  local dirs = {}
  for i, j in ipairs(J) do
    local gl = (i == 1 or i == #J) and 0 or 1
    for _ = 0, gl do dirs[#dirs + 1] = j.d end
  end
  local top = 0
  for i = 2, #env - 2 do
    local a, b = env[i], env[i + 1]
    local ha, hb = off(a, dirs[i], w), off(b, dirs[i + 1], w)
    R[#R + 1] = {pts = {a, b, hb, ha}, k = 0}
    obst[#obst + 1] = {a, b, hb, ha}
    top = max(top, ha[2], hb[2])
  end
  local s = 1.6 * w
  for _, e in ipairs({{env[1], env[2], -1}, {env[#env], env[#env - 1], 1}}) do
    local a, b = e[1], e[2]
    local stop = {a, b, {b[1] + e[3] * s, b[2]}, {a[1] + e[3] * s, a[2]}}
    R[#R + 1] = {pts = stop, k = 0}
    obst[#obst + 1] = stop
  end
  return obst, top
end
-- Segmental: an arc less than a half circle, rise a quarter of the span (brick and stone practice: 0.15 to 0.5),
-- springing from inclined skewbacks, with a keystone; the ring flush with the wall's face, the wall a little behind
K.segmental = {f = 2, jr = 0}
function K.segmental.draw(S, d, R)
  local h = S / 4
  local Rr = (S * S / 4 + h * h) / (2 * h)
  local c = {S / 2, h - Rr}
  local phi = deg(asin(S / 2 / Rr))
  local N = odd((Rr + d / 2) * rad(2 * phi) / (0.75 * d), 5)
  local A = angles(90 + phi, 90 - phi, N, 1.5)
  local J = {}
  for i, a in ipairs(A) do J[i] = {p = polar(c, Rr, a), e = polar(c, Rr + d, a)} end
  local keyTop = h + d * 1.25
  local g, kg, ch = jointCut(d, K.segmental.f)
  local env = ring(J, {bands = {{0, 1, 0}}, g = g, kg = kg, c = ch, ends = true, key = (N + 1) / 2, keyTop = keyTop,
    kKey = 0}, R)
  return {under(env, J)}, keyTop
end
-- Arabian: the caliphal horseshoe arch of Cordoba: a circle whose centre stands a third of its radius above the
-- springing (the springing points 0.943 of the radius either side, the rise 4/3 of it), the voussoirs set along the
-- impost line (their joints meet at its middle, not at the centre), alternating, the extrados stilted above the
-- intrados, and an alfiz (a rectangular frame) round it from the impost up
K.arabian = {f = 2.5, jr = 0.75, impost = true}
function K.arabian.draw(S, d, R)
  local r = S / (4 * sqrt(2) / 3)
  local c = {S / 2, r / 3}
  local ce, re = {S / 2, r / 3 + d / 2}, r + d
  local o = {S / 2, 0}
  local a0 = 180 + deg(asin(1 / 3))
  local N = odd((r + d / 2) * rad(2 * a0 - 180) / (0.75 * d), 7)
  local J = {}
  for i = 0, N do
    local p = polar(c, r, a0 - (2 * a0 - 180) * i / N)
    if i == 0 then p = {0, 0} elseif i == N then p = {S, 0} end
    J[#J + 1] = {p = p, e = exitCircle(o, unit(p[1] - o[1], p[2] - o[2]), ce, re)}
  end
  local g, kg, ch = jointCut(d, 1.5)
  local env = ring(J, {alt = {0, 1}, c = ch, g = g, kg = kg + 1}, R)
  local w = max(1.5, 0.3 * d)
  local xl, xr, yt = S / 2 - re, S / 2 + re, ce[2] + re
  local bands = {rect(xl - w, 0, xl, yt, 0), rect(xr, 0, xr + w, yt, 0), rect(xl - w, yt, xr + w, yt + w, 0)}
  local obst = {under(env, J)}
  for _, b in ipairs(bands) do
    R[#R + 1] = b
    obst[#obst + 1] = b.pts
  end
  return obst, yt + w
end
-- Indian: the Mughal multifoil (cusped) arch of Shah Jahan's halls: a pointed arch (here two-centred, radius two
-- thirds of the span) whose soffit is cut into nine lobes meeting in cusps, a lobe at the crown, set in a
-- rectangular frame over recessed spandrels
K.indian = {f = 0.75, jr = 0}
function K.indian.draw(S, d, R)
  local rho = 2 * S / 3
  local CL, CR = {rho, 0}, {S - rho, 0}
  local ay = sqrt(rho * rho - (rho - S / 2) ^ 2)
  local aL = deg(atan(ay, S / 2 - rho))
  local side = rho * rad(180 - aL)
  local F, steps = 9, 6
  local foil = 2 * side / F
  local sag = 0.35 * foil
  local de = d + sag
  local function base(s)  -- the pointed curve by length from the left springing: point and outward direction
    if s <= side then
      local a = 180 - deg(s / rho)
      return polar(CL, rho, a), {cos(rad(a)), sin(rad(a))}
    end
    local a = (180 - aL) - deg((s - side) / rho)
    return polar(CR, rho, a), {cos(rad(a)), sin(rad(a))}
  end
  local apexE = {S / 2, sqrt((rho + de) ^ 2 - (rho - S / 2) ^ 2)}
  local ins, outs = {}, {}
  for f = 0, F - 1 do
    local A, B = base(f * foil), base((f + 1) * foil)
    local cx, cy = B[1] - A[1], B[2] - A[2]
    local c = sqrt(cx * cx + cy * cy)
    local n = {-cy / c, cx / c}  -- (out of the opening: left of the way from the left springing)
    local Rf = (c * c / 4 + sag * sag) / (2 * sag)
    for k = (f == 0 and 0 or 1), steps do
      local u = k / steps
      local s = (f + u) * foil
      local h = sqrt(Rf * Rf - (c * (u - 0.5)) ^ 2) - (Rf - sag)
      ins[#ins + 1] = off(lerp(A, B, u), n, h)
      local p, nb = base(s)
      outs[#outs + 1] = abs(s - side) < 1e-6 and apexE or off(p, nb, de)
    end
  end
  ins[1], ins[#ins] = {0, 0}, {S, 0}
  for i = 1, #ins - 1 do R[#R + 1] = {pts = {ins[i], ins[i + 1], outs[i + 1], outs[i]}, k = 0.4} end
  local w = max(1.5, 0.25 * d)
  local xl, xr, yt = -de, S + de, apexE[2]
  local bands = {rect(xl - w, 0, xl, yt, 0), rect(xr, 0, xr + w, yt, 0), rect(xl - w, yt, xr + w, yt + w, 0)}
  local loop = {}
  for _, p in ipairs(outs) do loop[#loop + 1] = p end
  local obst = {loop}
  for _, b in ipairs(bands) do
    R[#R + 1] = b
    obst[#obst + 1] = b.pts
  end
  return obst, yt + w
end
Ar.kinds = {"roman", "gothic", "segmental", "arabian", "indian"}
Ar.K = K

-- An arch of kind `kind` over span S: its regions and box. opt: P (pier each side, default 8), L (piers down below
-- the springing), d (ring depth, default the rule of thumb for masonry arches: a twelfth of the span, at least 5,
-- the 4 inches of a brick), H (the box's top; default the parts' top rounded up to whole voxels).
-- Gives the regions, the box and the height in voxels.
function Ar.draw(kind, S, opt)
  opt = opt or {}
  local k = K[kind]
  local P, L = opt.P or 8, opt.L or 0
  local d = opt.d or max(5, S / 12)
  local R = {}
  local obst, top = k.draw(S, d, R)
  local H = opt.H or ceil(top / 16 - 1e-6) * 16
  if L > 0 then  -- the piers under the springing (an impost at their top) and the opening between them
    obst[#obst + 1] = {{0, -L}, {S, -L}, {S, 0}, {0, 0}}
    if k.impost then
      local hi = min(L, 4)
      for _, x in ipairs({{-P, 0}, {S, S + P}}) do
        R[#R + 1] = rect(x[1], -hi, x[2], 0, 0)
        obst[#obst + 1] = R[#R].pts
      end
    end
  end
  local box = {-P, S + P, -L, H}
  field(obst, box, k.f, R)
  return R, box, (H + L) / 16
end
-- a jamb (sides 1: its face toward the opening at +x; 2: both sides), with an impost on top or not
local function jamb(k, sides, impost)
  local R, hi = {}, impost and 4 or 0
  local x0, x1 = sides == 2 and k.jr or 0, 16 - k.jr
  if k.order then  -- the inner order carried down the jamb
    local o = k.order
    R[#R + 1] = rect(16 - o, 0, 16, 16 - hi, 2.25)
    x1 = 16 - o
    if sides == 2 then
      R[#R + 1] = rect(0, 0, o, 16 - hi, 2.25)
      x0 = o
    end
  end
  R[#R + 1] = rect(x0, 0, x1, 16 - hi, k.f)
  if impost then R[#R + 1] = rect(0, 16 - hi, 16, 16, 0) end
  return solid(R, {0, 16, 0, 16})
end

-- ---------------------------------------------------------------- the blocks
local function model(o)
  o.ccw, o.smooth, o.category = true, o.smooth or 40, 2
  if o.shape then o.relief, o.shape = o.shape, nil end
  return game.model(o)
end
-- the one-block arches, standing on piers 3 wide, their ring as deep as the piers
function Ar.standalone()
  local function one(name, kind, S, L)
    local P = (16 - S) / 2
    local R, box = Ar.draw(kind, S, {P = P, L = L, d = P, H = 16 - L})
    model{name = name, shape = solid(R, box)}
  end
  one("arch", "roman", 10, 6)
  one("arch_pointed", "gothic", 10, 4)
  one("arch_segmental", "segmental", 12, 8)
  -- half of a round arch two blocks wide on a pier 4 wide (mirror the second)
  local R, box = Ar.draw("roman", 24, {P = 4, d = 4, H = 16})
  model{name = "arch_quarter", shape = solid(R, {box[1], 12, box[3], box[4]})}
end
-- the arch over an opening n blocks wide and half of each leg (where two arches share a pier, their rings meet over
-- its middle, as in a real arcade); its end: the next half of the leg, over an end leg (the ring, frame or label stop
-- going on past the leg's middle; mirrored at the right end). Made when a build first needs them (game.family): any
-- span whose arch stays within the largest block (64 voxels across and high)
function Ar.span(kind, n)
  local S = 16 * n
  local R2, box2, h = Ar.draw(kind, S, {P = 16})
  if n + 1 > 64 or h > 64 then return end
  model{name = kind .. "_arch_" .. n, shape = solid(R2, {-8, S + 8, box2[3], box2[4]}), cells = {n + 1, h, 1},
    hidden = true, rule = "none", arch = {kind = kind, part = "built", span = n}}
  local E = {}
  for _, r in ipairs(R2) do
    local p, bev = clipBox(r.pts, -16, -8, box2[3], box2[4], r.bev)
    if #p >= 3 then E[#E + 1] = {pts = p, k = r.k, bev = bev} end
  end
  model{name = kind .. "_arch_" .. n .. "_end", shape = solid(E, {-16, 0, box2[3], box2[4]}), cells = {1, h, 1},
    hidden = true, rule = "none", arch = {kind = kind, part = "end", span = n}}
end
-- (game.family: "<kind>_arch_<n>" or "<kind>_arch_<n>_end")
function Ar.make(name)
  local kind, n = name:match("^(%a+)_arch_(%d+)")
  n = tonumber(n)
  if kind and K[kind] and n and n >= 1 then Ar.span(kind, n) end
end
function Ar.builders()
  for _, kind in ipairs(Ar.kinds) do
    local k = K[kind]
    -- the block you place: the kind's arch one block wide, no piers (it fits the opening), cut at the block's top
    local R, box = Ar.draw(kind, 16, {P = 0, H = 16})
    model{name = kind .. "_arch", shape = solid(R, box), arch = {kind = kind, part = "builder"}}
    game.family{prefix = kind .. "_arch_", module = "arches", fn = "make"}
    for sides = 1, 2 do
      local s = sides == 2 and "2" or ""
      model{name = kind .. "_arch_jamb" .. s, shape = jamb(k, sides, false), hidden = true, rule = "none",
        arch = {kind = kind, part = "jamb", sides = sides}}
      if k.impost then
        model{name = kind .. "_arch_impost" .. s, shape = jamb(k, sides, true), hidden = true, rule = "none",
          arch = {kind = kind, part = "impost", sides = sides}}
      end
    end
    model{name = kind .. "_arch_half", shape = solid({rect(0, 0, 8, 16, k.f)}, {0, 16, 0, 16}), hidden = true,
      rule = "none", arch = {kind = kind, part = "half"}}
  end
end

return Ar
