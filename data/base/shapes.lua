-- Shape helpers for models: curved and smooth shapes as many flat polygons.
-- local S = game.require("shapes")
--   S.lathe(profile, n, opt)   a profile {{r, y}, ...} turned round an upright axis (columns, domes, vases)
--   S.extrude(loop, axis, w0, w1, opt)   a flat outline made solid along "x", "y" or "z" (arches, mouldings)
-- Every polygon they give has its corners counter-clockwise seen from outside, so a model made of them takes
-- ccw = true; smooth = degrees makes the polygons shade as one curved surface (edges sharper than that stay sharp).
local S = {}
local pi, cos, sin, abs, floor = math.pi, math.cos, math.sin, math.abs, math.floor

local function q(v) return floor(v * 4096 + 0.5) / 4096 end  -- (1/4096 steps: the same corner is the same number)
local function sub(a, b) return {a[1] - b[1], a[2] - b[2], a[3] - b[3]} end
local function cross(a, b) return {a[2] * b[3] - a[3] * b[2], a[3] * b[1] - a[1] * b[3], a[1] * b[2] - a[2] * b[1]} end
local function dot(a, b) return a[1] * b[1] + a[2] * b[2] + a[3] * b[3] end

-- a polygon without repeated corners (nil: no area left), turned to face `want`
local function poly(p, want)
  local o = {}
  for i = 1, #p do
    local c = {q(p[i][1]), q(p[i][2]), q(p[i][3])}
    local l = o[#o]
    if not l or l[1] ~= c[1] or l[2] ~= c[2] or l[3] ~= c[3] then o[#o + 1] = c end
  end
  local f = o[1]
  if #o > 1 and o[#o][1] == f[1] and o[#o][2] == f[2] and o[#o][3] == f[3] then o[#o] = nil end
  if #o < 3 then return nil end
  local n = cross(sub(o[2], o[1]), sub(o[3], o[1]))
  if #o == 4 and dot(n, n) < 1e-12 then n = cross(sub(o[3], o[1]), sub(o[4], o[1])) end
  if dot(n, n) < 1e-12 then return nil end
  if want and dot(n, want) < 0 then
    local r = {}
    for i = #o, 1, -1 do r[#r + 1] = o[i] end
    o = r
  end
  return o
end
local function add(out, p, want)
  p = poly(p, want)
  if p then out[#out + 1] = p end
end
S.add = add

-- twice the signed area of a 2D loop (above 0: counter-clockwise)
local function area2(l)
  local s = 0
  for i = 1, #l do
    local a, b = l[i], l[i % #l + 1]
    s = s + a[1] * b[2] - b[1] * a[2]
  end
  return s
end
local function turn(a, b, c) return (b[1] - a[1]) * (c[2] - a[2]) - (b[2] - a[2]) * (c[1] - a[1]) end

-- a 2D loop counter-clockwise, without repeated corners or corners on a straight line
function S.clean(loop)
  local l = {}
  for _, p in ipairs(loop) do
    local c = {q(p[1]), q(p[2])}
    local z = l[#l]
    if not z or z[1] ~= c[1] or z[2] ~= c[2] then l[#l + 1] = c end
  end
  if #l > 1 and l[1][1] == l[#l][1] and l[1][2] == l[#l][2] then l[#l] = nil end
  local changed = true
  while changed and #l > 3 do
    changed = false
    for i = 1, #l do
      local a, b, c = l[(i - 2) % #l + 1], l[i], l[i % #l + 1]
      if abs(turn(a, b, c)) < 1e-7 then
        table.remove(l, i)
        changed = true
        break
      end
    end
  end
  if area2(l) < 0 then
    local r = {}
    for i = #l, 1, -1 do r[#r + 1] = l[i] end
    l = r
  end
  return l
end

-- the triangles of a simple counter-clockwise 2D loop (ear clipping), as corner index triples
function S.earclip(l)
  local idx, tris = {}, {}
  for i = 1, #l do idx[i] = i end
  for _ = 1, #l * #l do
    if #idx <= 3 then break end
    local cut = false
    for k = 1, #idx do
      local i0, i1, i2 = idx[(k - 2) % #idx + 1], idx[k], idx[k % #idx + 1]
      local a, b, c = l[i0], l[i1], l[i2]
      if turn(a, b, c) > 1e-9 then
        local inside = false
        for _, j in ipairs(idx) do
          if j ~= i0 and j ~= i1 and j ~= i2 then
            local p = l[j]
            if turn(a, b, p) >= -1e-9 and turn(b, c, p) >= -1e-9 and turn(c, a, p) >= -1e-9 then
              inside = true
              break
            end
          end
        end
        if not inside then
          tris[#tris + 1] = {i0, i1, i2}
          table.remove(idx, k)
          cut = true
          break
        end
      end
    end
    if not cut then break end
  end
  if #idx == 3 then tris[#tris + 1] = {idx[1], idx[2], idx[3]} end
  return tris
end

-- a flat outline in 3D (the caps of extrusions and lathes): convex pieces facing `want`
local function cap(out, loop, at, want)
  local l = S.clean(loop)
  for _, t in ipairs(S.earclip(l)) do
    add(out, {at(l[t[1]]), at(l[t[2]]), at(l[t[3]])}, want)
  end
end

-- points of an arc: centre (cx, cy), radius r, from angle a0 to a1 (degrees) in n steps, as {u, v}
function S.arc(cx, cy, r, a0, a1, n, out)
  out = out or {}
  for i = 0, n do
    local a = (a0 + (a1 - a0) * i / n) * pi / 180
    out[#out + 1] = {cx + r * cos(a), cy + r * sin(a)}
  end
  return out
end
-- points along a curve from (u0, v0) to (u1, v1) shaped by f(s) (s and f from 0 to 1, f bends u; v goes straight)
function S.curve(u0, v0, u1, v1, f, n, out)
  out = out or {}
  for i = 0, n do
    local s = i / n
    out[#out + 1] = {u0 + (u1 - u0) * f(s), v0 + (v1 - v0) * s}
  end
  return out
end
S.ogee = function(s) return (1 - cos(pi * s)) / 2 end  -- (an S: leaves and arrives straight up)
-- the two S mouldings, for a profile going up and out (as a cornice's): a cyma reversa is hollow below and round
-- above (its part standing out is round: S.ogee), a cyma recta round below and hollow above (its part standing out
-- is hollow, flaring out at the top)
S.cymaReversa = S.ogee
S.cymaRecta = function(s) return s + sin(2 * pi * s) / (2 * pi) end
-- several lists of points as one
function S.join(...)
  local o = {}
  for _, l in ipairs({...}) do
    for _, p in ipairs(l) do o[#o + 1] = p end
  end
  return o
end

-- extrude: the outline `loop` ({{u, v}, ...}: any simple loop) made solid from w0 to w1 along `axis`.
-- axis "z": u, v are x, y (an arch seen from the front); "x": u, v are z, y (a moulding seen from its end);
-- "y": u, v are x, z (a floor plan)
function S.extrude(loop, axis, w0, w1, out)
  out = out or {}
  local l = S.clean(loop)
  local at
  if axis == "x" then at = function(p, w) return {w, p[2], p[1]} end
  elseif axis == "y" then at = function(p, w) return {p[1], w, p[2]} end
  else at = function(p, w) return {p[1], p[2], w} end end
  local o = at({0, 0}, 0)
  local function dir(du, dv) return sub(at({du, dv}, 0), o) end
  local wd = sub(at({0, 0}, 1), o)
  for i = 1, #l do
    local a, b = l[i], l[i % #l + 1]
    -- (outside of a counter-clockwise loop: right of each edge)
    add(out, {at(a, w0), at(b, w0), at(b, w1), at(a, w1)}, dir(b[2] - a[2], a[1] - b[1]))
  end
  cap(out, l, function(p) return at(p, w1) end, wd)
  cap(out, l, function(p) return at(p, w0) end, {-wd[1], -wd[2], -wd[3]})
  return out
end

-- lathe: the profile {{r, y}, ...} turned round the upright axis through (opt.cx, opt.cz) (8, 8) in n steps.
-- The profile goes from the bottom up with the solid on its left (out from the axis along the bottom, up the
-- outside, back to the axis on top); a point with r = 0 closes it there. opt.from, opt.to (degrees, 0 = +x,
-- 90 = -z): only part of a turn, its two sides closed flat.
function S.lathe(prof, n, opt, out)
  opt = opt or {}
  out = out or {}
  local cx, cz = opt.cx or 8, opt.cz or 8
  local a0, a1 = (opt.from or 0) * pi / 180, (opt.to or 360) * pi / 180
  local full = a1 - a0 >= 2 * pi - 1e-6
  local function ang(i) return (full and i == n) and a0 or a0 + (a1 - a0) * i / n end
  local function at(r, y, a) return {cx + r * cos(a), y, cz - r * sin(a)} end
  for k = 1, #prof - 1 do
    local r0, y0, r1, y1 = prof[k][1], prof[k][2], prof[k + 1][1], prof[k + 1][2]
    local flatEnd = full and n % 2 == 0 and y0 == y1 and (r0 == 0 or r1 == 0)
    if flatEnd then
      -- a flat end: quads of two steps each, round its middle
      local r, up = r0 + r1, r0 == 0 and -1 or 1
      for i = 0, n - 1, 2 do
        add(out, {{cx, y0, cz}, at(r, y0, ang(i)), at(r, y0, ang(i + 1)), at(r, y0, ang(i + 2))}, {0, up, 0})
      end
    else
      for i = 0, n - 1 do
        local b0, b1 = ang(i), ang(i + 1)
        local m = (b0 + b1) / 2
        -- (outside: right of the profile's way, turned to this step)
        local dr, dy = r1 - r0, y1 - y0
        add(out, {at(r0, y0, b0), at(r0, y0, b1), at(r1, y1, b1), at(r1, y1, b0)},
          {dy * cos(m), -dr, -dy * sin(m)})
      end
    end
  end
  if not full then
    local loop = {}
    for _, p in ipairs(prof) do loop[#loop + 1] = p end
    if prof[#prof][1] ~= 0 then loop[#loop + 1] = {0, prof[#prof][2]} end
    if prof[1][1] ~= 0 then loop[#loop + 1] = {0, prof[1][2]} end
    cap(out, loop, function(p) return at(p[1], p[2], a0) end, {sin(a0), 0, cos(a0)})
    cap(out, loop, function(p) return at(p[1], p[2], a1) end, {-sin(a1), 0, -cos(a1)})
  end
  return out
end

-- several lists of polygons as one
function S.merge(...)
  local o = {}
  for _, l in ipairs({...}) do
    for _, p in ipairs(l) do o[#o + 1] = p end
  end
  return o
end
-- polygons moved by (dx, dy, dz)
function S.move(polys, dx, dy, dz)
  local o = {}
  for _, p in ipairs(polys) do
    local c = {}
    for i, v in ipairs(p) do c[i] = {v[1] + dx, v[2] + dy, v[3] + dz} end
    o[#o + 1] = c
  end
  return o
end

return S
