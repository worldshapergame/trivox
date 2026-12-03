# Specialise the world fragment shader (as dumped with TRIVOX_DUMP_SHADERS) to one texture pattern and mixing
# path, so a compiler's statistics for it are the cost of a pixel of that material: the other patterns are
# compiled out. usage: python3 variants.py world_opaque.frag outdir
import sys, os
src = open(sys.argv[1]).read(); out = sys.argv[2]
def must(s, a, b):
    assert a in s, "not in the shader any more: " + a[:60]
    return s.replace(a, b, 1)
cases = {
  # name: (pattern, mix mode, which texture the pixel shows: a or b)
  "stone": (2, 0, "a"), "dirt": (5, 0, "a"), "sand": (7, 0, "a"), "cobble": (14, 0, "a"), "leaves": (12, 0, "a"),
  "planks": (9, 0, "a"), "water": (21, 0, "a"), "grass_top": (6, 8, "b"), "grass_side": (5, 8, "a"),
  "stone_noise_mix": (2, 1, "a"),
}
os.makedirs(out, exist_ok=True)
for name, (pat, mode, path) in cases.items():
    s = must(src, "int pat = int(h0.r * 255.0 + 0.5);", "int pat = %d;" % pat)
    s = must(s, "uint mode = m.g & 255u;", "uint mode = %du;" % mode)
    # the texture is still chosen at run time (the other way never happens), so the mixing weight is not compiled out
    s = must(s, "bool useB = mode == 12u || (soft ? hf(wt, seed * 31u + 0x2c1b3c6du) < w : w >= 0.5);",
             "bool useB = %s; if (w < -1.0) useB = !useB;" % ("false" if path == "a" else "true"))
    open(os.path.join(out, name + ".frag"), "w").write(s)
