# phone1: old 87675e2 vs new 2f4502e, phone path on llvmpipe

Both builds are Release, 0 warnings (old 161 s, new 190 s).

The runner is 2f4502e's `tests/bench/phone.sh` at 2400x1080, with `SCALES="1" DIST=4 LODDETAIL=1 REFLECT=1 LODCARDS=0 LIBGL_ALWAYS_SOFTWARE=1` on Xvfb :98. Runs went in the order old1, new1, new2, old2; all exit 0, 239-260 s each.

This machine is a 4-core Xeon with Mesa llvmpipe, so every number is CPU rendering. They show relative change only, not phone speed.

## phone.sh, frame ms per view (avg / p95 / GPU timer)

| view | old1 avg/p95/GPU | new1 avg/p95/GPU | new2 avg/p95/GPU | old2 avg/p95/GPU | new-old avg | new-old GPU |
|---|---|---|---|---|---|---|
| warm | 212.5 / 216.5 / 204.4 | 219.2 / 222.3 / 58.9 | 211.6 / 212.9 / 203.3 | 212.7 / 213.3 / 159.9 | +2.8 (+1%) | -51.1 (-28%) |
| wide_1 | 232.3 / 257.4 / 48.4 | 270.5 / 304.3 / 47.5 | 234.2 / 253.5 / 48.4 | 229.4 / 242.6 / 46.4 | +21.4 (+9%) | +0.6 (+1%) |
| down_1 | 101.2 / 113.9 / 0.8 | 111.2 / 134.9 / 1.2 | 97.5 / 103.4 / 0.8 | 99.4 / 109.7 / 0.8 | +4.0 (+4%) | +0.2 (+19%) |
| flat_1 | 270.7 / 304.8 / 89.7 | 284.7 / 319.0 / 76.1 | 258.0 / 296.1 / 74.9 | 280.6 / 320.8 / 86.9 | -4.3 (-2%) | -12.8 (-15%) |
| lake_1 | 322.6 / 355.1 / 101.8 | 325.9 / 356.9 / 105.5 | 309.2 / 343.0 / 97.2 | 316.7 / 333.9 / 102.3 | -2.1 (-1%) | -0.6 (-1%) |

- The last two columns compare the mean of the 2 new runs with the mean of the 2 old runs.
- `warm` covers only 3 frames, and its GPU figure jumps between 59 and 204 ms, so ignore it.
- The `wide_1` +9% comes entirely from new1 (270 ms). new2 (234) matches old1/old2 (232/229).
- Same-build runs differ by about 10 ms (old1 vs old2 flat: 271 vs 281). No view differs by more than that noise.

## ghostbench (new build only, 2 runs; framebench 8 s per label)

Frame avg / p95 / max ms, then the GPU timer. framebench does not print a median.

| label | run 1 | run 2 | GPU 1 / 2 |
|---|---|---|---|
| none | 85.1 / 100.7 / 106.4 | 88.3 / 101.5 / 118.0 | 0.72 / 0.69 |
| wall | 138.7 / 166.2 / 176.5 | 134.7 / 149.4 / 171.4 | 0.76 / 0.67 |
| box | 102.3 / 118.0 / 130.6 | 100.3 / 117.3 / 137.2 | 0.83 / 0.70 |
| float | 98.1 / 116.4 / 126.0 | 92.0 / 108.3 / 117.8 | 24.4 / 21.6 |
| float4 | 136.5 / 153.4 / 156.9 | 141.9 / 158.7 / 165.2 | 87.2 / 97.3 |
| float4_still | 141.6 / 177.8 / 187.4 | 140.8 / 158.5 / 159.2 | 87.0 / 83.4 |
| none_again | 89.5 / 110.9 / 123.7 | 91.5 / 110.7 / 123.7 | 35.5 / 37.1 |

- **wall:** the stepped wall preview adds about 50 ms of frame time, almost all of it CPU (the GPU timer is unchanged).
- **float / float4:** the floating copy costs GPU time: 1 copy about 23 ms, 4 copies about 90 ms (2048 blocks each, 8192 in all).
- **float4_still** (Reduce motion) costs the same as float4, so the moving pattern costs nothing measurable. The cost is in drawing the ghost.
- **none_again** (after `float drop`, floating 0): the GPU timer stays at about 36 ms, against 0.7 ms for `none` before. Frame time is back to about 90 ms. If `float drop` places the copies, the extra blocks explain this; if it discards them, something is still being drawn.

ghost1/float4.png shows the 4-copy float ("16 × 8 × 16 4 copies 8192 blocks"). The "Overwrite: All" button label is in a much smaller font than the other bar buttons.

## Mali offline compiler (malioc 2026.5, r51p0): old vs new dumped shaders

Shaders were dumped with `TRIVOX_DUMP_SHADERS` from the smoke test using `--gles`. Five shaders changed: world_opaque, world_opaque_shaded, world_quads, world_tris and lod_quads. In each, the only change is the `uGhostKind` uniform and its ghost pattern block, 21 lines.

**Whole shaders** (`malioc_world.txt`):
- Work registers are at the maximum (63/64) with 50% occupancy in both old and new, on G52, G57 and G610.
- Total cycles (the sum over all branches) rise by 0-6%. Example, world_opaque on G57: arithmetic 177.5 → 187.5, load/store 140 → 171.
- Spill bytes rise in most shaders: world_opaque G57 174 → 190, G610 154 → 190; world_quads G610 122 → 154.

**Per material** (`malioc_variants*.txt`): world_opaque is specialised with `tests/shaderstats/variants.py`, so these are the cost of a pixel of each material.
- Total arithmetic is +4-5% on all three GPUs. On G57 it is a flat +1.25 cycles, which looks like the ghost block's own code.
- Shortest-path arithmetic is unchanged on G57 and about +0.1 on G610, so non-ghost pixels do no extra arithmetic.
- Spill bytes go up in almost every material, for example G57: stone 0 → 6, dirt 0 → 16, leaves 0 → 16, tiles 12 → 36; G610: water 0 → 24, sand 0 → 22.
- Shortest-path load/store goes up in some: G57 gravel 0 → 5, tiles 0 → 4, bark 6 → 9; G610 lamp 0 → 3, cobble 2 → 4.

The shaders were already at the register limit. The ghost block, though only reached through a uniform branch, adds spills that ordinary world pixels then pay for in load/store.

## Files

- `old1 new1 new2 old2/`: result.txt, phone.log, load_*.txt; the view pictures are in new2/.
- `tour_ghost1.log` and `tour_ghost2.log`, plus `ghost1/float4.png`.
- `shaders_old/` and `shaders_new/`, plus the `malioc_*.txt` tables.
