# phone2: 8e88136 (ghost pattern only in the ghost programs), worktree P3

## Build and tests

| step | result |
|---|---|
| build (Release) | 189 s, 0 warnings |
| TRIVOX_TEST_ONLY=select | 564 passed, 0 failed |
| smoke test, PC | exit 0, 0 `[test] FAILED` (16 checks), 153 s |
| smoke test, `--gles` | exit 0, 136 s |

The `--gles` smoke run did not dump shaders: my script removed the dump folder and never created it again, and the game only writes into a folder that already exists. The shaders came instead from a 6 s `--gles` run (`wait 10`, `quit`) with `TRIVOX_DUMP_SHADERS`, which gave 32 files (`dump_mini.log`). The `upscale` pair was not compiled in that short run; no other program was missed.

## Mali offline compiler (malioc 2026.5), old 87675e2 / new 2f4502e / now 8e88136

`malioc_whole.md` and `malioc_variants.md` have every number for G52, G57 and G610. Each cell gives work registers/spill bytes, total arithmetic and load/store, and shortest-path arithmetic and load/store.

- **world_opaque, world_opaque_shaded, world_quads, world_tris and lod_quads are now identical to old (87675e2)** on all three GPUs: registers, spills, and total and shortest cycles. In the dumped source the ghost block sits inside `#ifdef GHOST`.
- **Per material** (world_opaque through variants.py): all 51 results (17 materials × 3 GPUs) equal old exactly.
- **ghost_quads / ghost_tris** (`#define GHOST 1`, flat light) against phone1-new world_quads / world_tris:

| GPU | ghost_quads (now) | world_quads (phone1 new) | ghost_tris (now) | world_tris (phone1 new) |
|---|---|---|---|---|
| G52 | 63 regs, spill 132; A 195, LS 148 | 63, spill 192; A 231.7, LS 146 | 63, spill 92; A 198.3, LS 73 | 63, spill 152; A 230, LS 90.2 |
| G57 | 64, spill 60; A 135, LS 53.8 | 64, spill 134; A 153.75, LS 98.2 | 64, spill 48; A 135, LS 35.5 | 64, spill 150; A 148.75, LS 118 |
| G610 | 64, spill 64; A 131, LS 39.8 | 64, spill 154; A 158.4, LS 64.8 | 64, spill 40; A 129.8, LS 17.2 | 64, spill 138; A 154.9, LS 52.5 |

The ghost programs spill less than half as much, with roughly 12-20% less total arithmetic. They are still at 63-64 registers.

## ghostbench2 (8e88136, 2 runs) against phone1's ghostbench (2f4502e)

Frame avg / p95 ms, then the GPU timer (ms):

| label | phone2 run 1 | phone2 run 2 | phone1 runs 1 / 2 (avg) | GPU now 1 / 2 | GPU phone1 1 / 2 |
|---|---|---|---|---|---|
| none | 85.6 / 99.1 | 85.8 / 102.1 | 85.1 / 88.3 | 0.78 / 0.74 | 0.72 / 0.69 |
| wall | 137.7 / 157.5 | 133.3 / 148.2 | 138.7 / 134.7 | 0.78 / 0.99 | 0.76 / 0.67 |
| box | 102.7 / 119.3 | 112.9 / 129.9 | 102.3 / 100.3 | 27.3 / 0.84 | 0.83 / 0.70 |
| float | 93.3 / 109.5 | 102.0 / 123.1 | 98.1 / 92.0 | 42.8 / 26.3 | 24.4 / 21.6 |
| float4 | 146.7 / 167.8 | 144.4 / 166.9 | 136.5 / 141.9 | 84.5 / 96.7 | 87.2 / 97.3 |
| float4_still | 139.8 / 159.0 | 160.3 / 190.4 | 141.6 / 140.8 | 92.1 / 101.4 | 87.0 / 83.4 |
| none_again | 98.8 / 118.7 | 103.4 / 130.3 | 89.5 / 91.5 | 33.7 / 52.2 | 35.5 / 37.1 |
| none_late (after `sleep 60`) | 97.6 / 117.0 | 96.9 / 113.6 | - | **1.00 / 6.09** | - |

- **After `float drop`, the GPU time is real but temporary.** It is 34-52 ms right after the drop, and 1-6 ms a minute later. Frame time stays about 97 ms either way, against 86 before the float.
- On llvmpipe the GPU timer jumps now and then: `box` read 27.3 ms in run 1 and 0.84 ms in run 2.
- Frame times are within run-to-run noise of phone1's. llvmpipe does not spill registers, so the Mali change does not show here.

**ghostb1/float4.png**: "Overwrite / All" is now on two lines. Its font is still visibly smaller than its two-line neighbours "How / Exact" and "Turn / 15°", which are at normal size.

## ghostlook2 (PC) and ghostlook_phone2 (touch): exit 0, 5 shots each

- **g1_place**: a see-through ghost box with a white outline and the stone texture faint inside. A lighter band shows near its bottom: row brightness rises from about 88 to 117 over the last 20 px (PC).
- **g2_break / g2_break_b**: the stone block has a dashed outline and dark diagonal stripes. The stripes moved between the two shots.
  - PC: 14,348 of 43,750 block pixels changed by more than 15, and 0 changed in the planks area.
  - Phone: 45,340 of 91,800 block pixels changed, 0 in the planks or the rest of the frame.
- **g3_stamp**: a see-through box with a double white outline on top of the planks. It is evenly bright; "breathing" cannot be judged from one still.
- **g4_selection**: the 8 × 6 × 5 box shows thick white corner brackets with thin edges between them, and the "8 × 6 × 5 = 240 blocks" tag. Both PC and phone.
