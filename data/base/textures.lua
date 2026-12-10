-- Procedural textures: game.texture{ name, pattern, colors = "c0 c1 c2 c3", params = {0..1,...}, ... }
-- Patterns: solid noise stone speckle strata dirt grass sand gravel planks bark rings leaves bricks cobble
-- tiles metal glass ore lamp crystal water lava fire smoke fabric ice marble moss plant flower image
-- (mods can add more with game.pattern{ name=, glsl= }; a pattern can set gGlow, 0..1, to make a texel glow less).
-- Colours: most patterns shade between c0 (shadow), c1 (base) and c2 (light), and use c3 for a second material
-- (mortar, grout, cracks, veins, specks). The comment on each pattern in src/gfx/shaders.cpp says what its colours
-- and params do.
-- Surfaces: roughness (0 mirror .. 1 matte), metal (0..1), relief (how deep its height runs, 0..4 texels) and parallax
-- ("none", "bond", "grid", "boards" or "panel": an exact height shape, boxes between joints a texel wide, that
-- stands out as deep as relief says) on game.texture; roughness, metal and relief on game.pattern are the defaults of
-- its textures. Settings > Graphics > Surface depth: Flat draws plain colours; Shaded lights each texel by its own
-- normal and reflects physically, Parallax also makes the shapes stand out of their joints for real.
-- Optics (Shaded and Parallax): ior, the index of refraction (default by pattern: 1.5; glass 1.52, water 1.33, ice
-- 1.31, quartz 1.54, calcite 1.6, leaves 1.45), gives a non-metal its reflectance (4% at 1.5); a metal's colours ARE
-- its reflectance, so give real ones (iron 0.56, gold 1.0 0.78 0.34: see the metals below). film (nm, 0..1020) and
-- film_ior (default 1.4) put a thin transparent film on the surface, an oxide or a coat, whose interference colours
-- change with the angle and the thickness (iridescence). The surface reflects the sun (only where it reaches), moving
-- lights and the sky (only where the sky is in view, else its surroundings) by its roughness, with energy conserved;
-- nothing is painted on: do not paint highlights or reflections into a texture's colours.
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
-- crevice), gSlope (vec2: how much the height rises per texel along fu and fv), gIor (another material's index for
-- this texel; 0, the start, is the texture's own) and gFilm (scales the film's thickness, 1 at the start). Setting
-- none of them is flat.
-- Helpers for patterns: tdef(t, 2..5) the colours, tone3(t, v) (c0..c1..c2 as v goes 0..0.5..1), vn(p, size, seed)
-- value noise, noiseRelief(p, n, size, seed) (its height and slope), cellRand(cell, seed) (0..1 per integer cell),
-- cells4(fu, fv, layer, 1 / size, seed) (stones: xy from the nearest point, z how far in from the edge, w the cell's
-- random), jointHS(l, size) and setCell(a, b) (bevelled cells of a grid), grain2(bits, k) (a small random tilt),
-- leafCell(fu, fv, layer, seed, 1 / radii) (oval leaves), texelF(p) (the texel as floats), hsh3 and hf (hashes).
-- emission = N: the texture glows, showing its own colours N times brighter than lit (times gGlow, which a
-- pattern can vary per texel); the light it gives is the average of what it draws glowing, times N (a texel
-- counts by its gGlow, so a dark frame gives none), so a red lamp lights red and a pale one nearly white.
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
T("stone", "stone", "4f4e4c 676562 817e79 34332f", C(S, {params = {0.5}}))
T("deepstone", "stone", "353537 414143 4e4e50 232324", C(S, {params = {0.8}, resist = 1.4}))
T("granite", "speckle", "6e5a50 82695e a08b7e 2f2724", C(S, {params = {0.6}}))
T("diorite", "speckle", "7b7973 8a887f 9e9b94 54524e", C(S, {params = {0.7}}))
T("andesite", "speckle", "5f605d 6d6e6a 858680 3e3f3c", C(S, {params = {0.4}}))
T("slate", "strata", "3a3d42 454850 52565d 5e6168", C(S, {params = {0.05, 0.4}}))
T("calcite", "noise", "89887f 949288 9e9d93 a7a59b", C(S, {params = {0.3, 0.3}}))
T("limestone", "strata", "8b8270 978f7b a59d88 afa692", C(S, {params = {0.3, 0.5}}))
T("sandstone", "strata", "97825e a6906a b29e79 bba884", C(S, {params = {0.25, 0.3}}))
T("red_sandstone", "strata", "76503e 845a46 92664f 9c7258", C(S, {params = {0.25, 0.3}}))
T("terracotta", "strata", "6a4436 7a5040 8a6050 5e4c46", C(S, {params = {0.35, 0.2}}))
T("basalt", "stone", "29292a 323233 3c3c3d 19191a", C(S, {params = {0.9}, resist = 1.4}))
T("obsidian", "noise", "0e0c10 17141b 252029 37303e", C(S, {params = {0.2, 0.25}, roughness = 0.08, relief = 0.6, resist = 6.0, ior = 1.49}))
T("marble", "marble", "97948d a4a099 b0aca5 5d5c5a", C(S, {params = {0.3}}))
T("tuff", "speckle", "5f5d51 6b695c 7a786a 403f35", C(S, {params = {0.5}}))
T("bedrock", "stone", "222221 2d2d2b 393936 10100f", C(S, {params = {1.0}, hidden = true, resist = 1000000}))

-- ---------------------------------------------------------------- ores (category 1)
local O = {category = 1}
-- (lodes: coal's lustre n 1.9; malachite 1.85; hematite and limonite about 2.5; native gold a metal (its colours its
-- reflectance); beryl 1.58; ruby 1.77, both smooth crystal faces)
T("ore_coal", "ore", "4f4e4c 625f5b 1c1b1a 2a2826", C(O, {params = {0.4, 0.0, 0.45, 0.35}}))
T("ore_copper", "ore", "4f4e4c 625f5b 8a5a3a 4f7a68", C(O, {params = {0.4, 0.0, 0.425}}))
T("ore_iron", "ore", "524f4c 66625d a8826a 7a5a44", C(O, {params = {0.35, 0.0, 0.75, 0.5}}))
T("ore_gold", "ore", "524f4c 66625d ffe09a e6c27a", C(O, {params = {0.3, 1.0, 0.0, 0.3}}))
T("ore_gem", "ore", "53524f 67655f 4a8a86 2e6670", C(O, {params = {0.25, 0.0, 0.29, 0.12}, emission = 0.7}))
T("ore_ruby", "ore", "45444a 54535a 8a3440 5e1e2a", C(O, {params = {0.25, 0.0, 0.385, 0.12}, emission = 0.6}))

-- ---------------------------------------------------------------- soil (category 2)
local G = {category = 2, resist = 0.6}
T("dirt", "dirt", "3a2c21 4d3b2c 64503d 6e665a", C(G, {params = {0.5, 0.4}}))
T("grass", "grass", "38431e 4f5c29 67733a 8d8752", C(G, {params = {0.5, 0.5}}))
T("grass_forest", "grass", "2c3a1c 3e4f26 526432 7a7a48", C(G, {params = {0.5, 0.5}}))
T("grass_dry", "grass", "6a6436 827a44 9a9154 b0a46a", C(G, {params = {0.5, 0.5}}))
T("grass_lush", "grass", "2f4a22 40602c 55773a 7e8a4c", C(G, {params = {0.5, 0.6}}))
T("grass_cold", "grass", "44524a 56665b 6c7c6e 9aa59a", C(G, {params = {0.5, 0.4}}))
T("podzol", "dirt", "35251a 4a3322 5f4530 6e6236", C(G, {params = {0.8, 0.4}}))
T("mud", "dirt", "2c241f 3d322b 4f433a 5f574e", C(G, {params = {0.15, 0.95}, roughness = 0.6}))
T("clay", "noise", "686a6d 75777a 818487 8e9092", C(G, {params = {0.4, 0.3}}))
T("sand", "sand", "938468 a39478 b1a488 605542", C(G, {physics = "powder", density = 1.5}))
T("red_sand", "sand", "865238 9a6242 ac7452 5a3424", C(G, {physics = "powder", density = 1.5}))
T("gravel", "gravel", "5a5550 6e6862 847d76 9a948c", C(G, {physics = "powder", density = 1.7}))
T("snow", "noise", "bac1c9 cbd0d6 d8dbdf e3e5e7", C(G, {params = {0.5, 0.15}, physics = "powder", density = 0.4}))
T("ice", "ice", "6e8898 829cac a2b8c4 5c7484", C(G, {params = {0.75}, alpha = "translucent", resist = 0.5}))
T("packed_ice", "ice", "667e94 7890a4 96acbc 566e84", C(G, {params = {1.0}}))
T("moss", "moss", "2e3b1e 3e4e26 52632f 6f7a3c", C(G, {flammability = 0.2}))
T("ash", "noise", "464442 55534f 66635e 77746e", C(G, {params = {0.3, 0.6}, physics = "powder", density = 0.6}))
T("peat", "dirt", "211812 33271c 453627 54452f", C(G, {params = {0.3, 0.65}, flammability = 0.1}))

-- ---------------------------------------------------------------- wood & plants (category 3)
local W = {category = 3, flammability = 0.25, burns_into = "ash", resist = 0.6}
T("bark_oak", "bark", "3d3024 4d3d2e 5e4c3a 241c15", W)
T("bark_birch", "bark", "948f84 a29d91 aea99e 282623", C(W, {params = {1.0}, relief = 1.0, roughness = 0.7}))
T("bark_pine", "bark", "3e2a1e 4e3526 5f4330 24180f", W)
T("bark_jungle", "bark", "4e4630 5e5439 6e633f 2e2918", W)
T("bark_acacia", "bark", "5e5650 6d655d 7e756c 3d3733", W)
T("bark_palm", "bark", "75664f 86765d 97876c 4c4133", C(W, {params = {0.8}, relief = 2.0}))
T("planks_oak", "planks", "6e5a44 7c6750 8a745c 443628", W)
T("planks_birch", "planks", "897b67 968876 a29481 5a5140", W)
T("planks_pine", "planks", "6a4c33 7a583c 896546 3f2c1c", W)
T("planks_dark", "planks", "362a1f 433426 503f2e 1f1812", W)
T("planks_red", "planks", "623a2e 704236 7e4c3e 3e241c", W)
T("wood_rings", "rings", "80684a 917759 a18668 54412e", W)
local L = {category = 3, alpha = "cutout", flammability = 0.6}
T("leaves", "leaves", "26391c 304524 3a522b 4a6034", C(L, {params = {0.4}}))
T("leaves_birch", "leaves", "3e5324 4a612b 576f33 6b7d40", C(L, {params = {0.4}}))
T("leaves_pine", "leaves", "1c2c1f 243626 2c4030 364b38", C(L, {params = {0.6}}))
T("leaves_jungle", "leaves", "203c1c 284824 30552b 3d6535", C(L, {params = {0.5}}))
T("leaves_acacia", "leaves", "4a5524 566129 636e30 77803c", C(L, {params = {0.3}}))
T("blossom", "leaves", "a87a88 b88a98 c69ca8 d4b4bc", C(L, {params = {0.4}}))
T("palm_leaf", "leaves", "34502a 3f5f30 4a6d38 5c7d44", C(L, {params = {0.2}}))
T("vine", "leaves", "27391b 304421 384f27 445a2f", C(L, {params = {0.1}}))
local P = {category = 3, alpha = "cutout", flammability = 0.8}
T("plant_grass", "plant", "333f1d 4b5a2a 66753a 8e8a55", P)
T("plant_dry", "plant", "7a6c48 92845a ab9d6c c2b47e", P)
T("dead_bush", "plant", "5a4836 6a5642 7a6650 8a7660", P)
T("reed", "plant", "4a5a30 5e6e3c 74834a 9c9a6c", P)
T("cactus", "bark", "36522f 42603a 506e45 22361f", {category = 3, params = {0.25}, relief = 2.0, roughness = 0.5, connect = "none"})
T("lily", "moss", "2b4426 37532d 446236 56713f", {category = 3})
T("mushroom_red", "speckle", "52281f 5e2e25 7e6252 948070", {category = 3, params = {0.12}})
T("mushroom_brown", "noise", "54402e 634c37 725842 806650", {category = 3, params = {0.4, 0.4}})
T("mushroom_stem", "noise", "999180 a59d8b afa897 b8b1a2", {category = 3, params = {0.3, 0.3}})
T("leaf_litter", "leaves", "5e4128 744f30 8a5e38 9a7040", C(L, {params = {0.3}}))
local F = {category = 3, alpha = "cutout", flammability = 0.8}
T("flower_red", "flower", "8e2a2a a83a36 c8a648 34482a", F)
T("flower_yellow", "flower", "b8962e cba844 8a5a24 34482a", F)
T("flower_blue", "flower", "3a4a8a 4e60a0 d8d4c8 34482a", F)
T("flower_white", "flower", "c4c2b8 dad8ce c8a640 34482a", F)
T("flower_purple", "flower", "5e3a7a 744c90 c8b656 34482a", F)
T("flower_orange", "flower", "b05a28 c67036 5a2414 34482a", F)

-- ---------------------------------------------------------------- building (category 4)
local B = {category = 4}
T("bricks", "bricks", "5e3428 74412f 8a523c 5e574e", B)
T("stone_bricks", "bricks", "4c4b48 5f5d59 75726c 34322f", B)
T("sandstone_bricks", "bricks", "827154 938162 a59372 574e3d", B)
T("dark_bricks", "bricks", "27272a 333336 424245 141415", B)
T("cobble", "cobble", "4a4946 5c5a56 6f6c67 4a4640", B)
T("mossy_cobble", "cobble", "37442a 52564c 646859 3e3e36", C(B, {params = {1.0}}))
T("tiles_white", "tiles", "8e8b82 9b978e a7a49b 514e47", C(B, {params = {0.5, 0.15}}))
T("tiles_dark", "tiles", "27272a 333336 444447 131314", C(B, {params = {0.5, 0.3}}))
T("tiles_terracotta", "tiles", "6a4030 7a4a38 8a5642 4a3a30", C(B, {params = {0.5, 0.55}}))
T("polished_stone", "tiles", "6c6b68 7b7a76 8e8c88 4a4946", C(B, {params = {1.0, 0.25, 0.85}, roughness = 0.2}))
T("roof_tiles", "bricks", "40231c 553028 6a3e32 221410", C(B, {params = {0.9}, parallax = "none"}))
T("plaster", "noise", "9b968b a6a196 b0aba0 b8b2a8", C(B, {params = {0.6, 0.15}, relief = 0.6}))
T("concrete", "noise", "6f6d69 7c7a75 878580 908e88", C(B, {params = {0.2, 0.25, 0.8}, relief = 0.8, resist = 1.6}))
T("thatch", "planks", "807149 8f8054 9c8d61 574c32", C(B, {flammability = 0.7, params = {1.0}, parallax = "none", roughness = 0.95, relief = 2.0}))

-- ---------------------------------------------------------------- colours (category 5)
local colours = {
  white = "c8c4ba d4d0c6 c0bcb2 b4b0a6", light_gray = "8a8884 96948f 82807b 787672",
  gray = "4a4946 55534f 42413e 3a3936", black = "1e1d1c 262523 191817 121211",
  red = "7a2a26 8a332d 6e241f 60201b", orange = "a65a2a b46832 98502a 884622",
  yellow = "b8963a c6a446 a88a32 98782a", lime = "6a7a32 788a3a 5e6c2c 525e26",
  green = "3a4a2a 445532 34422a 2e3a24", cyan = "2f6266 386f74 2a585c 244c50",
  light_blue = "5a7c96 6688a2 50708a 46647c", blue = "2e3a62 36446e 293458 222c4c",
  purple = "4e3462 5a3e70 462e58 3c284c", magenta = "7a3a6a 864476 6e3460 602c52",
  pink = "b0808a ba8c95 a4747e 966872", brown = "4e3828 5a4230 46321f 3c2c1c",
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
game.pattern{name = "command", roughness = 0.45, metal = 0.0, relief = 1.5, glsl = [[
    uint lx = fu & 15u, ly = fv & 15u;
    // read the same way from every side: faces whose u runs right-to-left as seen from outside are flipped
    if (n.z < 0 || n.x > 0) lx = 15u - lx;
    if (n.y > 0) ly = 15u - ly;
    uvec3 face = uvec3(fu >> 4, fv >> 4, fd * 6u + uint(n.x + 2 * n.y + 3 * n.z + 3));
    float ph = float(hsh3(face, s + 11u) & 1023u) / 1024.0;  // this face's own pace
    // dark anodized metal (its colour is the oxide's, not a bare metal's), brushed: fine streaks along the face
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
    else if ((lx == 1u || lx == 14u) && (ly == 1u || ly == 14u)) { c = vec4(0.75, 0.76, 0.77, 1.0); gMetal = 1.0; gRough = 0.3; }  // steel rivets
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
-- A metal's colours are its reflectance at normal incidence (F0) as measured, as sRGB-ish values (the shader squares
-- them): iron 0.56, chromium-steel 0.55..0.6, copper 0.95 0.64 0.54, gold 1.0 0.78 0.34, titanium 0.54 0.50 0.45,
-- bismuth 0.65 0.6 0.6. Their c3 is the tarnish: an oxide, not a metal (dark magnetite, cuprite, grime).
T("iron", "metal", "aeaeaf babbbd c2c3c5 3b3836", C(M, {roughness = 0.45}))
T("steel", "metal", "b4b7ba c3c6c9 cdd0d3 46494d", C(M, {roughness = 0.3}))
T("copper", "metal", "e6b5a2 f6c8b8 fad2c2 5a3428", C(M, {roughness = 0.35}))
-- verdigris: a mineral crust over the copper, not a metal
T("copper_aged", "metal", "4a6a5e 56786a 3a564c 2c4238", C(M, {metal = 0.0, roughness = 0.85}))
T("gold", "metal", "f4d68c fde098 ffe5a4 4a3c2a", C(M, {roughness = 0.35}))
T("command", "command", "2a2d33 3a3e46 15171b ffb020", C(M, {emission = 3.0}))
T("glass", "glass", "b4c4c0 5a5852", C(M, {params = {0.18}, alpha = "translucent", resist = 0.2}))
T("glass_blue", "glass", "2c4c86 4a4842", C(M, {params = {0.45}, alpha = "translucent", resist = 0.2}))
T("glass_green", "glass", "3a6e44 4a4842", C(M, {params = {0.45}, alpha = "translucent", resist = 0.2}))
T("glass_red", "glass", "8a2e2a 4a4842", C(M, {params = {0.45}, alpha = "translucent", resist = 0.2}))
T("glass_amber", "glass", "a4701e 4a4842", C(M, {params = {0.45}, alpha = "translucent", resist = 0.2}))

-- ---------------------------------------------------------------- lights (category 7)
local LI = {category = 7, resist = 0.5}
T("lamp_warm", "lamp", "ffd890 ffe8b0 6a625a fff0d0", C(LI, {emission = 11.8}))
T("lamp_white", "lamp", "e8f0ff f4f8ff 686c72 ffffff", C(LI, {emission = 11.4}))
T("lamp_blue", "lamp", "6ab0ff 9ad0ff 4e5a6c d0e8ff", C(LI, {emission = 10.4}))
T("lamp_red", "lamp", "ff5a4a ff8a7a 6c4e4a ffd0c8", C(LI, {emission = 11.2}))
T("lamp_green", "lamp", "6aff7a 9affaa 4e6a56 d0ffd8", C(LI, {emission = 11.9}))
T("glowstone", "crystal", "b08a48 c8a460 dcc088 f0e4c0", C(LI, {emission = 3.8}))
T("crystal", "crystal", "35808a 4a96a0 68aab2 a8d0d4", C(LI, {emission = 2.8, alpha = "translucent"}))
T("amethyst", "crystal", "4e3470 64468a 7e60a2 a894c4", C(LI, {emission = 2.5, alpha = "translucent"}))
T("ember", "lava", "3d0b04 811c08 cb4411 fe8822", C(LI, {emission = 7.9}))

-- ---------------------------------------------------------------- fluids & effects (category 8)
local FX = {category = 8}
T("water", "water", "1f3b4a 2a4b5c 557a88 dcdedb", C(FX, {params = {0.62}, alpha = "translucent", physics = "liquid", density = 1.0, speed = 1}))
T("lava", "lava", "6e1606 c4380a f07a16 ffc040", C(FX, {physics = "liquid", density = 3.0, speed = 4, emission = 10.7}))
T("fire", "fire", "a01a04 d84a10 f09020 ffe070", C(FX, {alpha = "cutout", physics = "fire", emission = 7.6, decay = 0.08}))
T("smoke", "smoke", "3a3a3e 5a5a60", C(FX, {params = {0.55}, alpha = "translucent", physics = "gas", density = 0.1, decay = 0.02}))
T("steam", "smoke", "d8dce0 f4f6f8", C(FX, {params = {0.45}, alpha = "translucent", physics = "gas", density = 0.05, decay = 0.03}))
T("toxic_gas", "smoke", "5a6e30 7a8c44", C(FX, {params = {0.4}, alpha = "translucent", physics = "gas", density = 0.12, decay = 0.005}))
T("oil", "water", "141210 201c18 3a3630 5a5248", C(FX, {params = {0.95}, alpha = "translucent", physics = "liquid", density = 0.8, speed = 2, flammability = 0.9, ior = 1.47}))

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
T("tnt", "dynamite", "5a1c14 7e2a1e 9a3a2a b8a27a", C(EX, {explosive = 1, resist = 0.5}))
T("nuclear", "trefoil", "b08a1c c09a2a 1a1918 2a2722", C(EX, {explosive = 216, blast_fire = true, resist = 2.0}))
-- what a blast leaves on the surfaces it scorches (mixed into them): charcoal, split into small blocks by deep cracks
game.pattern{name = "charcoal", roughness = 0.6, relief = 2.0, glsl = [[
    // charred blocks about 3.5 texels across (cells4) split by deep cracks (c3), bevelled, each its own shade
    // between c0 and c1; the bevels, glassy where the wood burned through, give charcoal its silvery sheen by
    // reflection (the texture's index of refraction is graphite-like)
    vec4 w = cells4(fu, fv, fd >> 4u, 0.2857, s);
    c = mix(tdef(t, 2), tdef(t, 3), w.w * 0.6 + r * 0.3);
    if (w.z < 0.13) { c = tdef(t, 5); gHeight = 0.0; gRough = 0.95; }
    else if (w.z < 0.32) { gHeight = 0.65; gSlope = normalize(w.xy + 1e-4) * -0.5; gRough = 0.35; }
    c.a = 1.0;
]]}
T("char", "charcoal", "1a1613 2a2420 5a524a 050404", C(EX, {resist = 0.8, ior = 2.0}))
-- ---------------------------------------------------------------- iridescent (category 6)
-- A thin transparent film on a surface (film = thickness in nm, film_ior its index) shows interference colours that
-- change with the angle of view and the film's thickness, which the patterns vary (hopper by terrace, metal with the
-- tarnish, glass with its waviness).
-- bismuth: hopper crystals, square terraces stepping down into a hollow, grown on the metal (its colours the
-- reflectance, about 0.65 0.6 0.6) under an oxide film (n 2.4) thicker on the outer terraces, 30 to 110 nm: gold,
-- magenta, blue and green. c3: the risers of the steps.
game.pattern{name = "hopper", roughness = 0.12, metal = 1.0, relief = 2.5, glsl = [[
    uint lu = fu & 15u, lv = fv & 15u;
    vec2 ctr = vec2(7.5) + (vec2(cellRand(p >> 4u, s), cellRand(p >> 4u, s + 1u)) - 0.5) * 4.0;  // off centre a little
    vec2 d = vec2(float(lu), float(lv)) - ctr;
    float m = max(abs(d.x), abs(d.y));
    float k = floor(m * 0.5 + 0.25);  // the terrace, 0 in the hollow
    c = mix(tdef(t, 2), tdef(t, 3), r * 0.6 + k * 0.08);
    gHeight = clamp(0.25 + k * 0.17, 0.0, 1.0);
    if (fract(m * 0.5 + 0.25) < 0.5 && k > 0.0) {
      // the riser up to the next terrace out, facing into the hollow
      c = tdef(t, 5);
      gSlope = abs(d.x) > abs(d.y) ? vec2(sign(d.x) * 0.6, 0.0) : vec2(0.0, sign(d.y) * 0.6);
    }
    gFilm *= 0.4 + k * 0.22 + vn(p, 9u, s + 2u) * 0.35;
    c.a = 1.0;
]]}
T("bismuth", "hopper", "cdc5c4 d6cfce e0d9d8 bfb7b6", C(M, {film = 70, film_ior = 2.4}))
-- titanium heat-tinted: its oxide (n 2.4) 25 to 80 nm thick, straw through bronze and purple to blue
T("titanium", "metal", "b4aca2 bcb4ab c4bdb5 3c3a38", C(M, {roughness = 0.3, film = 55, film_ior = 2.4}))
-- iridized glass: clear glass (n 1.52) under a tin oxide coat (n 2.0) 250 to 400 nm thick
T("glass_iridescent", "glass", "b0bcc0 5a5852", C(M, {params = {0.3}, alpha = "translucent", resist = 0.2, film = 320, film_ior = 2.0}))
