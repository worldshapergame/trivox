-- Procedural textures: game.texture{ name, pattern, colors = "c0 c1 c2 c3", params = {0..1,...}, ... }
-- Patterns: solid noise stone speckle strata dirt grass sand gravel planks bark rings leaves bricks cobble
-- tiles metal glass ore lamp crystal water lava fire smoke fabric ice marble moss plant flower image
-- (mods can add more with game.pattern{ name=, glsl= }; a pattern can set gGlow, 0..1, to make a texel glow less).
-- Colours: most patterns shade between c0 (shadow), c1 (base) and c2 (light), and use c3 for a second material
-- (mortar, grout, cracks, veins, specks). The comment on each pattern in src/gfx/shaders.cpp says what its colours
-- and params do.
-- Surfaces: roughness (0 mirror .. 1 matte), metal (0..1), relief (how deep its height runs, 0..4 texels) and parallax
-- ("none", "bond", "grid", "boards" or "panel": an exact height shape whose joints shift with the view) on
-- game.texture; roughness, metal and relief on game.pattern are the defaults of its textures. Settings > Graphics >
-- Surface depth draws the relief: Shaded darkens crevices and lights edges facing the sky, Parallax also shifts the
-- joints of the shapes. (Roughness and metal are stored for lighting to come.)
-- Connected textures: connect = "trunk", "frame", "shore" or "none" (the pattern's own when unset: bark and rings
-- trunk; glass and lamp frame; water, lava and sand shore) says how a full block's faces join the blocks beside them.
-- trunk: log ends in a square of 2 x 2 up to 8 x 8 are cut through one thick trunk; frame: blocks side by side are
-- one pane or panel, framed only around the outside; shore: a liquid's surface knows where it meets land, and land's
-- top where it meets water. A grass or snow cover (mix "Top cover") also runs down the side of a step whose lower
-- neighbour is the same, as on a slope. Patterns read it from gConn with connKind(), connFrame(width) (in the outside
-- frame?), connL() (a joint grid's place, with no joint where blocks join), connShore() (texels to the land, or to the
-- water) and gConnPos (where in the square of logs).
-- A pattern's GLSL assigns c (rgba) from t (the texture), p (the texel), n (the face's axis), lp (the place in the
-- voxel), r (a random 0..1 per texel), prm (params), s (a seed) and fu, fv, fd (the texel across, up and into the
-- face), and may set gGlow, gRough and gMetal (they start at the texture's), gHeight (1 at the face, 0 the deepest
-- crevice) and gSlope (vec2: how much the height rises per texel along fu and fv). Setting none of them is flat.
-- Helpers for patterns: tdef(t, 2..5) the colours, tone3(t, v) (c0..c1..c2 as v goes 0..0.5..1), vn(p, size, seed)
-- value noise, noiseRelief(p, n, size, seed) (its height and slope), cellRand(cell, seed) (0..1 per integer cell),
-- cells4(fu, fv, layer, 1 / size, seed) (stones: xy from the nearest point, z how far in from the edge, w the cell's
-- random), jointHS(l, size) and setCell(a, b) (bevelled cells of a grid), grain2(bits, k) (a small random tilt),
-- leafCell(fu, fv, layer, seed, 1 / radii) (oval leaves), texelF(p) (the texel as floats), hsh3 and hf (hashes).
-- emission = N: the texture glows, showing its own colours N times brighter than lit; the light it gives
-- is its average colour (as drawn) times N, so a red lamp lights red and a pale one nearly white.
-- Behaviour (physics, density, flammability, ...) belongs to the texture: anything built from it behaves
-- like it, and a mix like the texture covering most of it (half and half: the more static one).
local function T(name, pattern, colors, opt)
  opt = opt or {}
  opt.name, opt.pattern, opt.colors = name, pattern, colors
  return game.texture(opt)
end

-- ---------------------------------------------------------------- stone (category 0)
local S = {category = 0}
local function C(t, extra) local r = {} for k, v in pairs(t) do r[k] = v end for k, v in pairs(extra or {}) do r[k] = v end return r end
T("stone", "stone", "66666b 828287 9f9fa5 4a4a4f", C(S, {params = {0.5}}))
T("deepstone", "stone", "42434b 4f5059 5d5e69 2d2d33", C(S, {params = {0.8}, resist = 1.4}))
T("granite", "speckle", "9a6b5a b07f6c c99e8c 5d3b33", C(S, {params = {0.6}}))
T("diorite", "speckle", "b9b9b6 cfcfcc e4e4e0 6c6c6c", C(S, {params = {0.7}}))
T("andesite", "speckle", "7c7d7b 8b8c8a 9c9d9b 5b5c5a", C(S, {params = {0.4}}))
T("slate", "strata", "454b54 505862 5d656f 676f79", C(S, {params = {0.05, 0.4}}))
T("calcite", "noise", "d8d8d0 e2e2da ececE4 f6f6ee", C(S, {params = {0.3, 0.3}}))
T("limestone", "strata", "c1b9a2 cec6ae dad2bb e4ddc6", C(S, {params = {0.3, 0.5}}))
T("sandstone", "strata", "d5bc83 e2cb92 edd7a1 f6e2b0", C(S, {params = {0.25, 0.3}}))
T("red_sandstone", "strata", "b65b30 c76b3f d47e4e e18f5b", C(S, {params = {0.25, 0.3}}))
T("terracotta", "strata", "a6563a cc7b4d eab37b 8e695f", C(S, {params = {0.35, 0.2}}))
T("basalt", "stone", "2f2f33 39393e 434349 1e1e22", C(S, {params = {0.9}, resist = 1.4}))
T("obsidian", "noise", "110b1a 1c1429 2e2141 3f2e59", C(S, {params = {0.2, 0.25}, roughness = 0.1, relief = 0.6, resist = 6.0}))
T("marble", "marble", "dedcd8 eeece8 fcfaf6 8a8a92", C(S, {params = {0.3}}))
T("tuff", "speckle", "6e6c5e 7a786a 8a8878 4e4c40", C(S, {params = {0.5}}))
T("bedrock", "stone", "25252a 323238 3f3f46 111114", C(S, {params = {1.0}, hidden = true, resist = 1000000}))

-- ---------------------------------------------------------------- ores (category 1)
local O = {category = 1}
T("ore_coal", "ore", "6a6a6e 7b7b80 202022 2e2e30", C(O, {params = {0.4, 0.0}}))
T("ore_copper", "ore", "6a6a6e 7b7b80 c26b3a 4f9e86", C(O, {params = {0.4, 0.7}}))
T("ore_iron", "ore", "757579 87878d edc19e b08461", C(O, {params = {0.35, 0.8}}))
T("ore_gold", "ore", "757579 88888d ffe640 ddb123", C(O, {params = {0.3, 1.0}}))
T("ore_gem", "ore", "76767a 88888e 57fbf9 2fbad5", C(O, {params = {0.25, 0.0}, emission = 1.1}))
T("ore_ruby", "ore", "505159 5e5f69 f13450 ac1a34", C(O, {params = {0.25, 0.0}, emission = 1.0}))

-- ---------------------------------------------------------------- soil (category 2)
local G = {category = 2, resist = 0.6}
T("dirt", "dirt", "4a3222 664632 82603f 7e786c", C(G, {params = {0.5, 0.4}}))
T("grass", "grass", "458128 66ac3a 88cd4e bbdf6b", C(G, {params = {0.5, 0.5}}))
T("grass_forest", "grass", "316926 4e9433 67b043 95c45b", C(G, {params = {0.5, 0.5}}))
T("grass_dry", "grass", "83803d aaa74e c8c262 e0d37a", C(G, {params = {0.5, 0.5}}))
T("grass_lush", "grass", "2a8636 3fb34c 55d260 94ed86", C(G, {params = {0.5, 0.6}}))
T("grass_cold", "grass", "538365 6da383 87bc9a c1e3c9", C(G, {params = {0.5, 0.4}}))
T("podzol", "dirt", "432a18 613e25 7d5831 947f34", C(G, {params = {0.8, 0.4}}))
T("mud", "dirt", "322823 4a3b34 625045 736a60", C(G, {params = {0.15, 0.95}}))
T("clay", "noise", "8c929e 98a0ac a4acb8 b0b8c4", C(G, {params = {0.4, 0.3}}))
T("sand", "sand", "c4b480 dccf9c ece2b4 8e7e5a", C(G, {physics = "powder", density = 1.5}))
T("red_sand", "sand", "a65428 c26a34 d6843e 6e3418", C(G, {physics = "powder", density = 1.5}))
T("gravel", "gravel", "797572 908c89 a7a3a0 beb9b7", C(G, {physics = "powder", density = 1.7}))
T("snow", "noise", "e6eef4 eef4f8 f6fafc ffffff", C(G, {params = {0.5, 0.15}, physics = "powder", density = 0.4}))
T("ice", "ice", "9cc4ec b0d4f4 d8ecff 8ab0d8", C(G, {params = {0.75}, alpha = "translucent", resist = 0.5}))
T("packed_ice", "ice", "8ab4e0 9cc0e8 c0dcf8 7aa0d0", C(G, {params = {1.0}}))
T("moss", "moss", "32602a 4a7c30 5e943a 8aae4a", C(G, {flammability = 0.2}))
T("ash", "noise", "505050 616161 737373 848484", C(G, {params = {0.3, 0.6}, physics = "powder", density = 0.6}))
T("peat", "dirt", "241a12 3a2c1e 4e3c28 5e4c32", C(G, {params = {0.3, 0.65}, flammability = 0.1}))

-- ---------------------------------------------------------------- wood & plants (category 3)
local W = {category = 3, flammability = 0.25, burns_into = "ash", resist = 0.6}
T("bark_oak", "bark", "553d25 674c2e 7c5c39 352517", W)
T("bark_birch", "bark", "e5e0d5 f5efe4 fffff4 403c37", C(W, {params = {1.0}, relief = 1.0, roughness = 0.7}))
T("bark_pine", "bark", "422e1b 503922 5d442b 27190e", W)
T("bark_jungle", "bark", "65532f 776338 897744 41341b", W)
T("bark_acacia", "bark", "766a62 877c71 998e83 524943", W)
T("bark_palm", "bark", "967c5c a88e6b b99f7c 62513b", C(W, {params = {0.8}, relief = 2.0}))
T("planks_oak", "planks", "a97f4b ba9158 cca267 674b2c", W)
T("planks_birch", "planks", "d3be83 e0cb92 edd7a1 928154", W)
T("planks_pine", "planks", "795431 896139 986e44 4d351d", W)
T("planks_dark", "planks", "47301b 553922 62452b 291b0e", W)
T("planks_red", "planks", "99402f ab4e3a bc5b45 64261b", W)
T("wood_rings", "rings", "9a7444 b08a58 c49e6a 6a4c2c", W)
local L = {category = 3, alpha = "cutout", flammability = 0.6}
T("leaves", "leaves", "2e6321 397528 448630 549a3b", C(L, {params = {0.4}}))
T("leaves_birch", "leaves", "50842d 5d9536 6ca73f 82ba4e", C(L, {params = {0.4}}))
T("leaves_pine", "leaves", "1d4126 264e2d 2f5b33 3a693e", C(L, {params = {0.6}}))
T("leaves_jungle", "leaves", "217321 278527 309630 3faa3f", C(L, {params = {0.5}}))
T("leaves_acacia", "leaves", "5f8020 6b8526 78912e 8da43d", C(L, {params = {0.3}}))
T("blossom", "leaves", "ed92ba f8a5c9 ffbad8 ffd4e9", C(L, {params = {0.4}}))
T("palm_leaf", "leaves", "3e8325 4b952d 58a636 6cb745", C(L, {params = {0.2}}))
T("vine", "leaves", "2d611c 367120 3f8027 4e8832", C(L, {params = {0.1}}))
local P = {category = 3, alpha = "cutout", flammability = 0.8}
T("plant_grass", "plant", "366a1f 57a331 7dcd44 b5f56a", P)
T("plant_dry", "plant", "7b6931 a18e43 c6b356 ebdb7b", P)
T("dead_bush", "plant", "533b24 654a2d 775a38 896a44", P)
T("reed", "plant", "53772f 779b41 9bb453 c6cf87", P)
T("cactus", "bark", "2d722d 388434 43953c 1c501c", {category = 3, params = {0.25}, relief = 2.0, roughness = 0.5, connect = "none"})
T("lily", "moss", "245e26 3a7a32 4e9040 6aa64e", {category = 3})
T("mushroom_red", "speckle", "a8201a c02a20 f0f0e8 ffffff", {category = 3, params = {0.4}})
T("mushroom_brown", "noise", "6a4a30 7a5838 8a6644 9a7450", {category = 3, params = {0.4, 0.4}})
T("mushroom_stem", "noise", "d6ceb6 e0d8c2 e8e2ce f2eee0", {category = 3, params = {0.3, 0.3}})
T("leaf_litter", "leaves", "7f4f1c a06625 c28131 dea243", C(L, {params = {0.3}}))
local F = {category = 3, alpha = "cutout", flammability = 0.8}
T("flower_red", "flower", "d0202a e8404a f0d040 2e6a1e", F)
T("flower_yellow", "flower", "e8c020 f8d840 b07018 2e6a1e", F)
T("flower_blue", "flower", "3050d0 5070e8 f0f0f0 2e6a1e", F)
T("flower_white", "flower", "e8e8e0 ffffff e8c020 2e6a1e", F)
T("flower_purple", "flower", "8030b0 a050d0 f0e060 2e6a1e", F)
T("flower_orange", "flower", "e06a18 f08a30 702010 2e6a1e", F)

-- ---------------------------------------------------------------- building (category 4)
local B = {category = 4}
T("bricks", "bricks", "853725 aa4a34 cd654a c7bead", B)
T("stone_bricks", "bricks", "5e5e63 78787d 939398 4e4d4c", B)
T("sandstone_bricks", "bricks", "b89c66 d2b880 e6d29c 9c8c62", B)
T("dark_bricks", "bricks", "28282d 383840 4c4c55 161618", B)
T("cobble", "cobble", "5e5e62 707074 828286 3a3a3e", B)
T("mossy_cobble", "cobble", "446236 57675a 677862 363936", C(B, {params = {1.0}}))
T("tiles_white", "tiles", "cfcfcb e2e2de f4f4f0 9a9a96", C(B, {params = {0.5, 0.15}}))
T("tiles_dark", "tiles", "27272c 35353b 48484f 131315", C(B, {params = {0.5, 0.3}}))
T("tiles_terracotta", "tiles", "8e3e22 aa5232 c26840 6a3a26", C(B, {params = {0.5, 0.55}}))
T("polished_stone", "tiles", "84848a 97979c aeaeb3 646469", C(B, {params = {1.0, 0.25, 0.85}, roughness = 0.2}))
T("roof_tiles", "bricks", "451c15 612c22 7e3e2c 25120e", C(B, {params = {0.9}, parallax = "none"}))
T("plaster", "noise", "dad6cc e6e2d8 f0ece2 f6f2e8", C(B, {params = {0.6, 0.15}, relief = 0.6}))
T("concrete", "noise", "8a8a8a 969696 a2a2a2 a6a6a6", C(B, {params = {0.2, 0.25, 0.8}, relief = 0.8, resist = 1.6}))
T("thatch", "planks", "b8a050 c8b060 d8c070 8a7838", C(B, {flammability = 0.7, params = {1.0}, parallax = "none", roughness = 0.95, relief = 2.0}))

-- ---------------------------------------------------------------- colours (category 5)
local colours = {
  white = "e8e8e8 f0f0f0 dcdcdc d0d0d0", light_gray = "9a9a9a a4a4a4 8e8e8e 848484",
  gray = "4a4a4e 54545a 404044 38383c", black = "18181c 202024 121214 0c0c0e",
  red = "a8242a b82e32 982026 881a20", orange = "e06a14 ee7a20 d05e10 c0540c",
  yellow = "f0c420 f8d030 e0b418 d0a810", lime = "70c020 80d02c 64b018 58a014",
  green = "3a6a1e 447a24 346018 2e5414", cyan = "1a8a9a 22a0b0 167a8a 126c7a",
  light_blue = "3aa0e0 4ab0ee 3090d0 2a80c0", blue = "2a3c9a 3448aa 24348a 1e2c7a",
  purple = "6a2a9a 7a34aa 5e248a 521e7a", magenta = "b0309e b83eaa a02890 902282",
  pink = "e888a8 f098b4 dc7c9c d07090", brown = "6a4228 784c2e 5e3a22 52321c",
}
local order = {"white", "light_gray", "gray", "black", "red", "orange", "yellow", "lime", "green", "cyan", "light_blue", "blue", "purple", "magenta", "pink", "brown"}
for _, n in ipairs(order) do
  T("wool_" .. n, "fabric", colours[n], {category = 5, flammability = 0.5, resist = 0.3})
end
for _, n in ipairs(order) do
  T("paint_" .. n, "solid", colours[n], {category = 5, params = {0.15}, roughness = 0.45})
end

-- the command block: a dark brushed-metal panel with a bevelled rim, engraved circuit traces and a small screen set into
-- it showing an amber `>_` prompt. It is alive: the prompt pulses and its cursor blinks, a faint scanline rolls down
-- the screen, pulses of signal run along the traces and the pads blink like LEDs, each face at its own pace. Only what is lit glows (gGlow
-- masks a texel's glow: 1 glows fully, 0 not at all). (uTime wraps every hour: every rate here repeats within it.)
game.pattern{name = "command", roughness = 0.45, metal = 1.0, relief = 1.5, glsl = [[
    uint lx = fu & 15u, ly = fv & 15u;
    // read the same way from every side: faces whose u runs right-to-left as seen from outside are flipped
    if (n.z < 0 || n.x > 0) lx = 15u - lx;
    if (n.y > 0) ly = 15u - ly;
    uvec3 face = uvec3(fu >> 4, fv >> 4, fd * 6u + uint(n.x + 2 * n.y + 3 * n.z + 3));
    float ph = float(hsh3(face, s + 11u) & 1023u) / 1024.0;  // this face's own pace
    // brushed metal: fine streaks along the face
    float streak = hf(uvec3(fv, fd, fu >> 3), s) * 0.5 + hf(uvec3(fv, fd, 7u), s + 3u) * 0.3 + r * 0.2;
    c = mix(tdef(t, 2), tdef(t, 3), streak * 0.7);
    gGlow = 0.0;
    // the panel's rim bevelled (the slope in the face's own u and v; lx and ly may run the other way)
    uint eu = fu & 15u, ev = fv & 15u;
    float su = (n.z < 0 || n.x > 0) ? -1.0 : 1.0, sv = n.y > 0 ? -1.0 : 1.0;
    if (eu == 0u || eu == 15u || ev == 0u || ev == 15u) {
      gHeight = 0.65;
      gSlope = vec2(eu == 0u ? 0.5 : (eu == 15u ? -0.5 : 0.0), ev == 0u ? 0.5 : (ev == 15u ? -0.5 : 0.0));
    }
    else if ((lx == 1u || lx == 14u) && (ly == 1u || ly == 14u)) { c = mix(tdef(t, 3), vec4(0.8, 0.8, 0.82, 1.0), 0.35); gRough = 0.3; }  // rivets
    else if (lx >= 2u && lx <= 13u && ly >= 2u && ly <= 8u) {
      // the screen, set into the panel: a dark glass down inside a frame whose walls slope into it
      if (lx == 2u || lx == 13u || ly == 2u || ly == 8u) {
        c = mix(tdef(t, 3), tdef(t, 4), 0.3);
        gHeight = 0.8;
        gSlope = vec2((lx == 2u ? -0.5 : (lx == 13u ? 0.5 : 0.0)) * su, (ly == 2u ? -0.5 : (ly == 8u ? 0.5 : 0.0)) * sv);
      } else {
        gHeight = 0.55; gMetal = 0.0; gRough = 0.1;
        c = mix(tdef(t, 4) * 0.55, tdef(t, 5), 0.06 + r * 0.03);
        gGlow = 0.06;
        // a scanline rolls down the screen every 4 s
        float scan = 7.0 - fract(uTime * 0.25 + ph) * 6.0;
        float sd = abs(float(ly) - scan);
        if (sd < 1.0) { c = mix(c, tdef(t, 5), 0.1 * (1.0 - sd)); gGlow = 0.06 + 0.2 * (1.0 - sd); }
        int x = int(lx) - 4, y = int(ly) - 5;  // the chevron's tip at (6, 5)
        bool chevron = x >= 0 && x <= 2 && abs(y) == 2 - x;
        bool cursor = ly == 3u && lx >= 8u && lx <= 11u && fract(uTime * 0.9 + ph) < 0.6;
        if (chevron || cursor) {
          float pulse = chevron ? 0.8 + 0.2 * (0.5 + 0.5 * sin((uTime + ph * 2.0) * 3.14159265)) : 1.0;
          c = tdef(t, 5) * (0.92 + r * 0.08) * pulse;
          gGlow = pulse;
        }
      }
    } else if (lx >= 2u && lx <= 13u && ly >= 10u && ly <= 13u) {
      // circuit traces between nodes two texels apart, different on every face; a trace's lone end is a pad
      uint i = (lx - 2u) / 2u, j = (ly - 10u) / 2u;
      bool nx = ((lx - 2u) & 1u) == 0u, ny = ((ly - 10u) & 1u) == 0u;
      #define EDGE_R(a, b) (a < 5u && hsh3(uvec3(a, b, 1u) + face * 16u, s) % 3u != 0u)
      #define EDGE_U(a, b) (b < 1u && hsh3(uvec3(a, b, 2u) + face * 16u, s) % 4u == 0u)
      bool on = false, pad = false;
      if (nx && ny) {
        int k = int(EDGE_R(i, j)) + int(EDGE_U(i, j)) + int(i > 0u && EDGE_R(i - 1u, j)) + int(j > 0u && EDGE_U(i, j - 1u));
        on = k > 0; pad = k == 1;
      } else if (ny) on = EDGE_R(i, j);
      else if (nx) on = EDGE_U(i, j);
      #undef EDGE_R
      #undef EDGE_U
      if (pad) {  // an LED: dim, lit now and then (each at its own pace)
        c = mix(tdef(t, 3), tdef(t, 5), 0.3) * 1.2;
        if (fract(uTime * 0.25 + hf(uvec3(lx, ly, 9u) + face, s)) < 0.15) { c = tdef(t, 5) * 1.1; gGlow = 1.0; }
      } else if (on) {  // engraved
        c = mix(tdef(t, 4), c, 0.25); gHeight = 0.6;
      }
      if (on) {  // signal running along the traces, left to right
        float q = fract(uTime * 0.5 - (float(lx) + float(ly - 10u) * 3.0) / 16.0 + ph);
        if (q < 0.12) { float k = 1.0 - q / 0.12; c = mix(c, tdef(t, 5), 0.8 * k); gGlow = max(gGlow, 0.7 * k); }
      }
    }
    c.a = 1.0;
]]}
-- ---------------------------------------------------------------- metal & glass (category 6)
local M = {category = 6, resist = 3.0}
T("iron", "metal", "b8bcc0 c8ccd0 8a8e92 7a7e82", M)
T("steel", "metal", "6a7078 7a8088 4a5058 3a4048", M)
T("copper", "metal", "c06a3a d07a48 8a4a28 7a3e20", M)
T("copper_aged", "metal", "4f9e86 5aae94 3a7a66 2e6a58", M)
T("gold", "metal", "e8c030 f8d848 b89020 a88018", M)
T("command", "command", "2a2d33 3a3e46 15171b ffb020", C(M, {emission = 3.0}))
T("glass", "glass", "c8e0ec e8f4fa", C(M, {params = {0.18}, alpha = "translucent", resist = 0.2}))
T("glass_blue", "glass", "3a6ad0 5a8ae8", C(M, {params = {0.45}, alpha = "translucent", resist = 0.2}))
T("glass_green", "glass", "3aa04a 5ac06a", C(M, {params = {0.45}, alpha = "translucent", resist = 0.2}))
T("glass_red", "glass", "c03a3a e05a5a", C(M, {params = {0.45}, alpha = "translucent", resist = 0.2}))
T("glass_amber", "glass", "d0901a e8b040", C(M, {params = {0.45}, alpha = "translucent", resist = 0.2}))

-- ---------------------------------------------------------------- lights (category 7)
local LI = {category = 7, resist = 0.5}
T("lamp_warm", "lamp", "ffd890 ffe8b0 5a4a3a fff0d0", C(LI, {emission = 9.5}))
T("lamp_white", "lamp", "e8f0ff f4f8ff 4a4e56 ffffff", C(LI, {emission = 9.2}))
T("lamp_blue", "lamp", "6ab0ff 9ad0ff 2a3a5a d0e8ff", C(LI, {emission = 8.3}))
T("lamp_red", "lamp", "ff5a4a ff8a7a 5a2a2a ffd0c8", C(LI, {emission = 8.8}))
T("lamp_green", "lamp", "6aff7a 9affaa 2a5a32 d0ffd8", C(LI, {emission = 9.5}))
T("glowstone", "crystal", "e2a743 fbc864 ffea96 fffbc8", C(LI, {emission = 4.5}))
T("crystal", "crystal", "3cc6d6 5ddfef 8ef7ff ceffff", C(LI, {emission = 3.3, alpha = "translucent"}))
T("amethyst", "crystal", "713eaa 9360cc b582ee ddbbff", C(LI, {emission = 3.3, alpha = "translucent"}))
T("ember", "lava", "3d0b04 811c08 cb4411 fe8822", C(LI, {emission = 6.8}))

-- ---------------------------------------------------------------- fluids & effects (category 8)
local FX = {category = 8}
T("water", "water", "1e4a8a 2a5aa0 6a9ad0 ffffff", C(FX, {params = {0.62}, alpha = "translucent", physics = "liquid", density = 1.0, speed = 1}))
T("lava", "lava", "911b04 db4308 fd9119 ffdb43", C(FX, {physics = "liquid", density = 3.0, speed = 4, emission = 8.8}))
T("fire", "fire", "a01a04 e05010 f8a020 fff060", C(FX, {alpha = "cutout", physics = "fire", emission = 7.6, decay = 0.08}))
T("smoke", "smoke", "3a3a3e 5a5a60", C(FX, {params = {0.55}, alpha = "translucent", physics = "gas", density = 0.1, decay = 0.02}))
T("steam", "smoke", "d8dce0 f4f6f8", C(FX, {params = {0.45}, alpha = "translucent", physics = "gas", density = 0.05, decay = 0.03}))
T("toxic_gas", "smoke", "6a9a2a 9ad04a", C(FX, {params = {0.4}, alpha = "translucent", physics = "gas", density = 0.12, decay = 0.005}))
T("oil", "water", "141210 201c18 3a3630 5a5248", C(FX, {params = {0.95}, alpha = "translucent", physics = "liquid", density = 0.8, speed = 2, flammability = 0.9}))

-- ---------------------------------------------------------------- explosives (category 9)
-- `explosive` is the energy one voxel sets free (TNT 1): a connected lump goes off as one, as strong as its volume.
-- Fire, lava or another blast sets it off. `blast_fire` sets what the blast reaches on fire.
game.pattern{name = "dynamite", roughness = 0.8, relief = 2.0, glsl = [[
    // a bundle of paper-wrapped sticks along model Y, 4 texels thick (round: each curves away to its sides), tied
    // with a band (c3) in the middle of each voxel; on the ends, the sticks' cut faces
    if (n.y == 0) {
      uint x = fu & 3u, st = fu >> 2u;
      gHeight = x == 0u || x == 3u ? 0.6 : 1.0;
      gSlope = vec2(x == 0u ? 0.7 : (x == 1u ? 0.25 : (x == 2u ? -0.25 : -0.7)), 0.0);
      float paper = vn(p, 3u, s) * 0.18 + r * 0.08;
      c = ramp(t, clamp(0.3 + paper, 0.0, 0.66));
      uint ly = p.y & 15u;
      if (ly >= 6u && ly <= 9u) c = tdef(t, 5) * (0.88 + 0.12 * float((fu + p.y) & 1u));
      uint off = hsh3(uvec3(st, fd, 3u), s) & 31u;
      if (((p.y + off) & 31u) == 0u) { c *= 0.6; gHeight = 0.0; }  // where one stick ends and the next begins
    } else {
      uint cx = fu & 3u, cz = fv & 3u;
      vec2 d = vec2(float(cx) - 1.5, float(cz) - 1.5);
      float r2 = dot(d, d);
      gSlope = -d * 0.3;
      if (r2 > 4.0) { c = tdef(t, 2) * 0.5; gHeight = 0.0; gSlope = vec2(0.0); }
      else if (r2 > 1.0) { c = ramp(t, 0.42 + r * 0.2); gHeight = 0.8; }
      else {
        c = mix(tdef(t, 5), vec4(0.92, 0.9, 0.85, 1.0), 0.45) * (0.85 + r * 0.15);
        if (hf(uvec3(fu / 4u, fv / 4u, fd), s) > 0.82) c = vec4(0.08, 0.07, 0.06, 1.0);  // a cap with its fuse
      }
    }
    c.a = 1.0;
]]}
game.pattern{name = "trefoil", roughness = 0.5, relief = 0.5, glsl = [[
    // warning paint: the radiation trefoil stamped once per voxel face in a staggered grid. Along each row a logo,
    // then a gap; the rows above and below are shifted by one, so their logos sit over this row's gaps. Black on
    // yellow (upright on the sides), the paint a little uneven.
    c = mix(tdef(t, 2), tdef(t, 3), vn(p, 4u, s) * 0.55 + r * 0.25);
    if ((((fu >> 4) + (fv >> 4)) & 1u) == 0u) {
      // from the logo's centre, in texels (half a texel above the face's: the two upper blades reach less far up
      // than the lower one reaches down)
      vec2 q = vec2(float(fu & 15u), float(fv & 15u)) + vec2(0.5 - 8.0, 0.5 - 8.5);
      float d = length(q);
      // a dot in the middle and, past a ring of yellow, three blades 60 degrees wide: one pointing down and two up
      // at either side (the angle from |x|, so both sides come out the same texel for texel)
      bool blade = d > 3.0 && d < 7.5 && mod(atan(q.y, abs(q.x)), 2.0943951) < 1.0471976;
      if (d < 1.8 || blade) c = mix(tdef(t, 4), tdef(t, 5), r * 0.6);
    }
    gSlope = grain2(uint(r * 16777216.0), 0.1);  // the paint's brushed surface
    c.a = 1.0;
]]}
local EX = {category = 9}
T("tnt", "dynamite", "6e120c b8241a e8503c d6b886", C(EX, {explosive = 1, resist = 0.5}))
T("nuclear", "trefoil", "e8b000 f6c81a 141414 2a2722", C(EX, {explosive = 216, blast_fire = true, resist = 2.0}))
-- what a blast leaves on the surfaces it scorches (mixed into them): charcoal, split into small blocks by deep cracks
game.pattern{name = "charcoal", roughness = 0.6, relief = 2.0, glsl = [[
    // charred blocks about 3.5 texels across (cells4) split by deep cracks (c3), bevelled, each its own shade
    // between c0 and c1, the edges catching a silvery sheen (c2)
    vec4 w = cells4(fu, fv, fd >> 4u, 0.2857, s);
    c = mix(tdef(t, 2), tdef(t, 3), w.w * 0.6 + r * 0.3);
    if (w.z < 0.13) { c = tdef(t, 5); gHeight = 0.0; }
    else if (w.z < 0.32) {
      gHeight = 0.65; gSlope = normalize(w.xy + 1e-4) * -0.5;
      if (r > 0.55) c = mix(c, tdef(t, 4), 0.55);
    }
    c.a = 1.0;
]]}
T("char", "charcoal", "1a1613 2a2420 5a524a 050404", C(EX, {resist = 0.8}))
