# Specialise the world fragment shader (as dumped with TRIVOX_DUMP_SHADERS) to one texture pattern and mixing
# path, so a compiler's statistics for it are the cost of a pixel of that material: the other patterns are
# compiled out. usage: python3 variants.py world_opaque.frag outdir
# The surface depth (Flat, Shaded, Parallax) is the one the shader was dumped with (setting surface N).
import sys, os
src = open(sys.argv[1]).read(); out = sys.argv[2]
def must(s, a, b):
    assert a in s, "not in the shader any more: " + a[:60]
    return s.replace(a, b, 1)
def may(s, a, b):  # (lines older shaders do not have)
    return s.replace(a, b, 1)
cases = {
  # name: (pattern, mix mode, which texture the pixel shows: a or b, parallax shape)
  "stone": (2, 0, "a", 0), "dirt": (5, 0, "a", 0), "sand": (7, 0, "a", 0), "cobble": (14, 0, "a", 0),
  "leaves": (12, 0, "a", 0), "planks": (9, 0, "a", 3), "water": (21, 0, "a", 0), "grass_top": (6, 8, "b", 0),
  "grass_side": (5, 8, "a", 0), "stone_noise_mix": (2, 1, "a", 0), "bricks": (13, 0, "a", 1),
  "tiles": (15, 0, "a", 2), "metal": (16, 0, "a", 4), "gravel": (8, 0, "a", 0), "ore": (18, 0, "a", 0),
  "lamp": (19, 0, "a", 4), "bark": (10, 0, "a", 0),
}
os.makedirs(out, exist_ok=True)
for name, (pat, mode, path, rk) in cases.items():
    s = must(src, "int pat = int(h0.r * 255.0 + 0.5);", "int pat = %d;" % pat)
    s = must(s, "uint mode = m.g & 255u;", "uint mode = %du;" % mode)
    # the texture is still chosen at run time (the other way never happens), so the mixing weight is not compiled out
    s = must(s, "bool useB = mode == 12u || (soft ? hf(wt, seed * 31u + 0x2c1b3c6du) < w : w >= 0.5);",
             "bool useB = %s; if (w < -1.0) useB = !useB;" % ("false" if path == "a" else "true"))
    # parallax: the material is plain (or not), with this height shape
    s = may(s, "uint pmode = mrow.g & 255u;", "uint pmode = %du;" % mode)
    s = may(s, "int rk = int(sf.a * 255.0 + 0.5);", "int rk = %d;" % rk)
    s = may(s, "gParRk = int(sf.a * 255.0 + 0.5);", "gParRk = %d;" % rk)
    open(os.path.join(out, name + ".frag"), "w").write(s)
