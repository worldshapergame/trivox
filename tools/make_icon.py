#!/usr/bin/env python3
# Trivox icon, drawn procedurally: "TRI" over "VOX" in chunky extruded voxel letters, procedural stone faces
# with a moss top layer (like the engine's top-overlay texture mixing), on a sky gradient.
# usage: tools/make_icon.py android/app/src/main/res res/icon.png res/trivox.ico   (needs Pillow and numpy)
import os, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

S = 1024
FONT = {
 'T': ["######", "######", "..##..", "..##..", "..##..", "..##..", "..##.."],
 'R': ["#####.", "######", "##..##", "#####.", "####..", "##.##.", "##..##"],
 'I': ["##", "##", "##", "##", "##", "##", "##"],
 'V': ["##..##", "##..##", "##..##", "##..##", ".####.", ".####.", "..##.."],
 'O': [".####.", "######", "##..##", "##..##", "##..##", "######", ".####."],
 'X': ["##..##", "##..##", ".####.", "..##..", ".####.", "##..##", "##..##"],
}
LINES = ["TRI", "VOX"]

def line_cells(word):
    cols = []
    for k, ch in enumerate(word):
        g = FONT[ch]
        if k:
            cols.append([False] * 7)
        for x in range(len(g[0])):
            cols.append([g[y][x] == '#' for y in range(7)])
    return cols

lines = [line_cells(w) for w in LINES]
GW = max(len(c) for c in lines)
GH = 7 * len(lines) + 2 * (len(lines) - 1)
grid = np.zeros((GH, GW), bool)
for li, cols in enumerate(lines):
    x0 = (GW - len(cols)) // 2
    for x, col in enumerate(cols):
        for y, on in enumerate(col):
            grid[li * 9 + y, x0 + x] = on

depth = 0.8                                  # extrusion, in voxels (down and to the right)
vs = int(S * 0.80 / (GW + depth))             # voxel size in pixels
ox = (S - vs * (GW + depth)) / 2
oy = (S - vs * (GH + depth)) / 2 - vs * 0.15
rng = np.random.default_rng(7)

def noise(scale, octaves=4):
    # value noise, summed octaves (procedural, never repeating within the icon)
    out = np.zeros((S, S))
    amp, tot = 1.0, 0.0
    for o in range(octaves):
        n = int(S / scale * (2 ** o)) + 2
        g = rng.random((n, n))
        img = Image.fromarray((g * 255).astype(np.uint8)).resize((S, S), Image.BICUBIC)
        out += np.asarray(img, float) / 255 * amp
        tot += amp
        amp *= 0.5
    return out / tot

yy, xx = np.mgrid[0:S, 0:S]
# --- background: sky gradient with a soft sun glow
t = yy / S
bg = np.zeros((S, S, 3))
for c, (a, b) in enumerate([(70, 150), (120, 200), (200, 240)]):
    bg[..., c] = a + (b - a) * t
r = np.hypot(xx - S * 0.82, yy - S * 0.12) / S
bg += np.exp(-r * 6)[..., None] * np.array([110, 90, 40])

# --- letter masks at pixel resolution
def mask_at(dx, dy):
    m = Image.new('L', (S, S), 0)
    d = ImageDraw.Draw(m)
    for y in range(GH):
        for x in range(GW):
            if grid[y, x]:
                X, Y = ox + x * vs + dx, oy + y * vs + dy
                d.rectangle([X, Y, X + vs - 1, Y + vs - 1], fill=255)
    return np.asarray(m) > 0

front = mask_at(0, 0)
ext = np.zeros((S, S), bool)
steps = int(vs * depth)
for k in range(1, steps + 1):
    ext |= mask_at(k * 0.45, k)
ext &= ~front
silhouette = front | ext
# outline and drop shadow
sil_img = Image.fromarray((silhouette * 255).astype(np.uint8))
outline = np.asarray(sil_img.filter(ImageFilter.MaxFilter(int(vs * 0.22) | 1))) > 0
shadow = np.asarray(sil_img.filter(ImageFilter.MaxFilter(int(vs * 0.3) | 1)).filter(ImageFilter.GaussianBlur(vs * 0.5)), float) / 255
shadow = np.roll(np.roll(shadow, int(vs * 0.35), 0), int(vs * 0.2), 1)
col = bg * (1 - 0.45 * shadow[..., None])

# --- extruded sides: dark stone, darker further back
side_n = noise(vs * 0.6)
side = np.array([62, 58, 66])[None, None, :] * (0.8 + 0.35 * side_n[..., None])
col[ext] = side[ext]
col[outline & ~silhouette] = (22, 20, 30)

# --- front faces: procedural stone, per-voxel variation, bevelled voxel edges
stone = noise(vs * 0.9)
cracks = noise(vs * 0.35, 3)
cx = (xx - ox) / vs
cy = (yy - oy) / vs
ix, iy = np.floor(cx).astype(int), np.floor(cy).astype(int)
fx, fy = cx - ix, cy - iy
vox_var = rng.uniform(-0.08, 0.08, (GH + 2, GW + 2))
var = vox_var[np.clip(iy, 0, GH + 1), np.clip(ix, 0, GW + 1)]
base = np.array([150, 148, 156])
val = 0.78 + 0.34 * stone + var - 0.25 * (np.abs(cracks - 0.5) < 0.03)
face = base[None, None, :] * val[..., None]
# mixed material: warm sandstone toward the bottom of each line (texture mixing by height)
lrow = (cy % 9) / 7.0
warm = np.clip((lrow - 0.45) * 1.6, 0, 1)[..., None]
face = face * (1 - 0.35 * warm) + np.array([196, 160, 112])[None, None, :] * val[..., None] * 0.35 * warm
# moss on top: voxels with nothing above get a green layer with a ragged edge
gy = np.clip(iy, 0, GH - 1)
gx = np.clip(ix, 0, GW - 1)
above_empty = np.zeros((S, S), bool)
inside = (iy >= 0) & (iy < GH) & (ix >= 0) & (ix < GW)
up = np.where(gy > 0, grid[np.maximum(gy - 1, 0), gx], False)
above_empty = inside & ~up
moss_n = noise(vs * 0.25, 3)
moss = above_empty & (fy < 0.38 + 0.3 * (moss_n - 0.5) * 2)
mcol = np.array([96, 178, 70])[None, None, :] * (0.8 + 0.4 * moss_n[..., None])
face = np.where(moss[..., None], mcol, face)
# bevel on the letter edges (light top-left, dark bottom-right); inside a letter only faint voxel seams
def cell(dy, dx):
    yy2, xx2 = gy + dy, gx + dx
    ok = (yy2 >= 0) & (yy2 < GH) & (xx2 >= 0) & (xx2 < GW)
    return np.where(ok, grid[np.clip(yy2, 0, GH - 1), np.clip(xx2, 0, GW - 1)], False)
b = 0.1
lit = ((fy < b) & ~cell(-1, 0)) | ((fx < b) & ~cell(0, -1))
dark = ((fy > 1 - b) & ~cell(1, 0)) | ((fx > 1 - b) & ~cell(0, 1))
seam = ((fx < 0.03) | (fy < 0.03)) & ~lit
face = np.where(lit[..., None], face * 1.25 + 12, face)
face = np.where(dark[..., None], face * 0.6, face)
face = np.where(seam[..., None], face * 0.88, face)
col[front] = face[front]

img = Image.fromarray(np.clip(col, 0, 255).astype(np.uint8), 'RGB').convert('RGBA')
mask = Image.new('L', (S, S), 0)
ImageDraw.Draw(mask).rounded_rectangle([0, 0, S - 1, S - 1], radius=int(S * 0.2), fill=255)
out = Image.new('RGBA', (S, S), (0, 0, 0, 0))
out.paste(img, (0, 0), mask)

res = sys.argv[1]
for name, px in [('mdpi', 48), ('hdpi', 72), ('xhdpi', 96), ('xxhdpi', 144), ('xxxhdpi', 192)]:
    dd = os.path.join(res, 'mipmap-' + name)
    os.makedirs(dd, exist_ok=True)
    out.resize((px, px), Image.LANCZOS).save(os.path.join(dd, 'ic_launcher.png'), optimize=True)
if len(sys.argv) > 2:
    out.resize((512, 512), Image.LANCZOS).save(sys.argv[2], optimize=True)
if len(sys.argv) > 3:  # Windows icon
    out.save(sys.argv[3], sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
print('ok')
