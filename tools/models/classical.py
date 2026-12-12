# Classical building parts for Trivox, made in Blender and written as OBJ files to data/base/meshes/.
#   blender --background --factory-startup --python tools/models/classical.py [-- name ...]
# Every part is drawn in 1/16 voxel units (the game's model units) with Blender's z up and its front toward -y
# (the game's +z), then written in voxels, y up. Turned parts are profiles {radius, height} turned round the
# upright axis; square parts (plinths, abacuses) are boxes; the pieces of a part are joined into one solid.
# The parts each has and their proportions are the real ones: see tools/models/README.md for them and the sources.
import math
import os
import sys

import bmesh
import bpy

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "data", "base", "meshes")


def clear():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def lathe(prof, seg):
    """A profile [(r, z), ...] from the bottom up turned round the z axis; r = 0 at an end closes it."""
    pts = []
    for p in prof:
        if not pts or abs(p[0] - pts[-1][0]) > 1e-4 or abs(p[1] - pts[-1][1]) > 1e-4:
            pts.append(p)
    bm = bmesh.new()
    rings = []
    for r, z in pts:
        if r <= 1e-6:
            rings.append([bm.verts.new((0.0, 0.0, z))])
        else:
            rings.append([bm.verts.new((r * math.cos(2 * math.pi * i / seg), r * math.sin(2 * math.pi * i / seg), z))
                          for i in range(seg)])
    for a, b in zip(rings, rings[1:]):
        if len(a) == 1 and len(b) == 1:
            continue
        for i in range(seg):
            j = (i + 1) % seg
            if len(a) == 1:
                bm.faces.new((a[0], b[i], b[j]))
            elif len(b) == 1:
                bm.faces.new((a[i], a[j], b[0]))
            else:
                bm.faces.new((a[i], a[j], b[j], b[i]))
    return bm


def box(x0, x1, y0, y1, z0, z1):
    bm = bmesh.new()
    v = [bm.verts.new((x, y, z)) for z in (z0, z1) for y in (y0, y1) for x in (x0, x1)]
    for f in ((0, 2, 3, 1), (4, 5, 7, 6), (0, 1, 5, 4), (2, 6, 7, 3), (0, 4, 6, 2), (1, 3, 7, 5)):
        bm.faces.new([v[i] for i in f])
    return bm


def extrude_x(loop, x0, x1):
    """A flat outline [(y, z), ...] made solid from x0 to x1."""
    bm = bmesh.new()
    a = [bm.verts.new((x0, y, z)) for y, z in loop]
    b = [bm.verts.new((x1, y, z)) for y, z in loop]
    n = len(loop)
    bm.faces.new(a)
    bm.faces.new(b)
    for i in range(n):
        bm.faces.new((a[i], a[(i + 1) % n], b[(i + 1) % n], b[i]))
    return bm


def obj_of(bm, name):
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    return ob


def part(name, pieces, sharp=40):
    """The pieces joined into one solid, shaded smooth where faces meet at less than `sharp` degrees, written."""
    clear()
    obs = [obj_of(bm, "%s_%d" % (name, i)) for i, bm in enumerate(pieces)]
    main = obs[0]
    bpy.context.view_layer.objects.active = main
    for o in obs[1:]:
        mod = main.modifiers.new("join", "BOOLEAN")
        mod.operation = "UNION"
        mod.solver = "EXACT"
        mod.object = o
        bpy.ops.object.modifier_apply(modifier=mod.name)
        bpy.data.objects.remove(o)
    bm = bmesh.new()
    bm.from_mesh(main.data)
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-4)
    bmesh.ops.dissolve_degenerate(bm, edges=bm.edges, dist=1e-4)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.to_mesh(main.data)
    bm.free()
    for p in main.data.polygons:
        p.use_smooth = True
    main.data.set_sharp_from_angle(angle=math.radians(sharp))
    bpy.ops.object.select_all(action="DESELECT")
    main.select_set(True)
    os.makedirs(OUT, exist_ok=True)
    path = os.path.join(OUT, name + ".obj")
    bpy.ops.wm.obj_export(filepath=path, export_selected_objects=True, forward_axis="NEGATIVE_Z", up_axis="Y",
                          global_scale=1.0 / 16, export_normals=True, export_uv=False, export_materials=False,
                          export_triangulated_mesh=False, apply_modifiers=True)
    lo = [min(v.co[a] for v in main.data.vertices) for a in range(3)]
    hi = [max(v.co[a] for v in main.data.vertices) for a in range(3)]
    print("wrote %s: %d faces, %d corners, x %.2f..%.2f y %.2f..%.2f z %.2f..%.2f" % (
        name, len(main.data.polygons), sum(len(p.vertices) for p in main.data.polygons),
        lo[0], hi[0], lo[1], hi[1], lo[2], hi[2]))


def earc(cx, cz, rx, rz, a0, a1, n):
    """An arc of an ellipse round (cx, cz) from angle a0 to a1 (degrees; 0 = out, 90 = up)."""
    return [(cx + rx * math.cos(math.radians(a0 + (a1 - a0) * i / n)), cz + rz * math.sin(math.radians(a0 + (a1 - a0) * i / n)))
            for i in range(n + 1)]


def arc(cx, cz, r, a0, a1, n):
    return earc(cx, cz, r, r, a0, a1, n)


def spline(knots, per=3):
    """A smooth curve through the points (Catmull-Rom), `per` steps between each two."""
    out = []
    k = [knots[0]] + list(knots) + [knots[-1]]
    for i in range(1, len(k) - 2):
        p0, p1, p2, p3 = k[i - 1], k[i], k[i + 1], k[i + 2]
        for s in range(per):
            t = s / per
            out.append(tuple(0.5 * (2 * p1[a] + (-p0[a] + p2[a]) * t + (2 * p0[a] - 5 * p1[a] + 4 * p2[a] - p3[a]) * t * t
                                    + (-p0[a] + 3 * p1[a] - 3 * p2[a] + p3[a]) * t ** 3) for a in range(2)))
    out.append(knots[-1])
    return out


# ---------------------------------------------------------------- baluster, urn, finial, corbel
def baluster():
    # a vase baluster two voxels high (two thirds of a metre, as in a balustrade): its square plinth, the base
    # moulding (torus, fillet and cavetto), the belly low and narrowing up to the neck, the collar (astragal and
    # fillet), the cap's ovolo and its square abacus; the belly as wide as the plinth and the abacus
    W = 5.5                                                              # half its width (11 across)
    prof = [(0, 2.5), (4.6, 2.5)] + arc(4.6, 3.25, 0.75, -90, 90, 6)     # the torus on the plinth
    prof += [(4.1, 4.0), (4.1, 4.4)]                                     # fillet
    prof += arc(4.1, 6.0, 1.6, -90, -180, 5)                             # the cavetto in to the foot of the belly
    prof += spline([(2.5, 6.0), (4.2, 7.6), (W, 10.5), (5.1, 13.5), (4.0, 16.5), (2.9, 19.5), (2.2, 22.2), (2.0, 24.0)], 3)
    prof += arc(2.0, 24.6, 0.6, -90, 90, 6)                              # the astragal
    prof += [(2.2, 25.2), (2.2, 25.6)]                                   # fillet
    prof += earc(2.2, 29.0, W - 0.5 - 2.2, 3.4, -90, 0, 6)              # the ovolo
    prof += [(0, 29.0)]
    part("baluster", [box(-W, W, -W, W, 0, 2.5), lathe(prof, 16), box(-W, W, -W, W, 29.0, 32.0)])


def urn():
    # a garden urn (a vase on its foot, as on pier caps and parapets): its square plinth, the round foot (torus),
    # the stem, the bowl swelling to the belly, the shoulder, the neck, the lip (a bead), the lid and its knob
    prof = [(0, 1.5), (3.4, 1.5)] + arc(3.4, 2.1, 0.6, -90, 90, 6)       # the foot's torus
    prof += [(2.4, 2.7)] + spline([(2.4, 2.7), (1.6, 3.4), (1.5, 4.2)], 2)  # the stem
    prof += spline([(1.5, 4.2), (2.8, 4.7), (4.1, 5.8), (4.8, 7.2), (5.0, 8.5), (4.6, 10.0), (3.6, 11.0), (3.0, 11.5)], 3)
    prof += [(3.0, 12.0)] + arc(3.0, 12.5, 0.5, -90, 90, 6)              # the neck; the lip
    prof += spline([(2.6, 13.0), (2.3, 13.7), (1.3, 14.3), (0.55, 14.6)], 2)  # the lid
    prof += arc(0, 15.2, 0.75, -47, 90, 6)                               # the knob
    part("urn", [box(-4, 4, -4, 4, 0, 1.5), lathe(prof, 20)])


def ball_finial():
    # a ball finial (on a gate pier or a parapet): its square plinth, a cavetto rising to the round socle, the
    # collar (an astragal) and the ball
    prof = [(0, 2.0), (4.5, 2.0)] + arc(4.5, 4.0, 2.0, -90, -180, 6)     # the cavetto up from the plinth
    prof += [(2.5, 5.0), (3.0, 5.0)] + arc(3.0, 5.5, 0.5, -90, 90, 4)    # the socle; the astragal
    r = 4.8
    prof += [(2.0, 6.0)] + arc(0, 6.0 + r, r, -65, 90, 12)               # the ball
    part("ball_finial", [box(-5, 5, -5, 5, 0, 2.0), lathe(prof, 20)])


def corbel():
    # a stone corbel standing out of a wall (its back is the wall's face, the game's z -8; it stands 12 out, 8 wide):
    # its square abacus (the top fillet), the plain face, and under it a cyma reversa (round above, hollow below)
    # curving back down into the wall
    back = 8.0
    loop = [(back, 0.0), (back, 16.0), (back - 12.0, 16.0), (back - 12.0, 14.5), (back - 11.0, 14.5), (back - 11.0, 10.0)]
    for i in range(1, 12):
        t = i / 12
        loop.append((back - 11.0 * (1 + math.cos(math.pi * t)) / 2, 10.0 - 10.0 * t))
    part("corbel", [extrude_x(loop, -4, 4)])


def main():
    only = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    for f in (baluster, urn, ball_finial, corbel):
        if not only or f.__name__ in only:
            f()


main()
