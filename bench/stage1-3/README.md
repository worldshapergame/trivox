# BENCH-RESULT stage1-3: B is not slower

GL smoke only, as in .github/workflows/build.yml: `LIBGL_ALWAYS_SOFTWARE=1 timeout 600 xvfb-run -a -s "-screen 0
1280x720x24" ./build/trivox --test tests/smoke.txt --data <fresh dir>`, run from each commit's own tree.
A = 995daf6, B = 8ecaa82 (its code is the same as faceafd's; only docs/ and phone.sh differ).
Machine: the 4-core cloud container. Log times are whole seconds from the start.

| run | shader cache | wall (s) | waitready starts (s) | every body lit (s) | exit |
|-----|--------------|----------|----------------------|--------------------|------|
| A1 | warming (cold for GL) | 143.0 | 9 | 136 | 0 |
| B1 | warming | 93.6 | 4 | 82 | 0 |
| A2 | warm | 65.9 | 1 | 54 | 0 |
| B2 | warm | 64.6 | 1 | 58 | 0 |
| A3 | off (MESA_SHADER_CACHE_DISABLE=true) | 230.6 | 11 | 220 | 0 |
| B3 | off | 208.8 | 12 | 197 | 0 |

Mesa's shader cache sets the run time. ~/.cache/mesa_shader_cache was cold for GL before A1; A1 and B1 filled it.
Warm, A and B are equal (65.9 s and 64.6 s). With the cache off, as on a fresh CI runner, B was faster (209 s against
231 s). Nowhere is B slower.

On CI, the smoke test always runs with no cache, about 3.5-4 min for each of GL and GLES on 4 cores, so run 71's
6m45 for both is normal. Run 72 hit the 600 s limit because its runner was about 2x slow (its apt install and configure
steps were slow too), not because of Stage 1.
