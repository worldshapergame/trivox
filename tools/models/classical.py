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
import mathutils

V = mathutils.Vector

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "data", "base", "meshes")


def clear():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def lathe(prof, seg, phase=0.0):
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
            rings.append([bm.verts.new((r * math.cos(2 * math.pi * i / seg + phase), r * math.sin(2 * math.pi * i / seg + phase), z))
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


def sq_lathe(prof):
    """A moulding round a square: a profile [(h, z), ...] from the bottom up, h half the square's side (mitred)."""
    return lathe([(h * math.sqrt(2), z) for h, z in prof], 4, math.pi / 4)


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


def bounds(me):
    """A mesh's box: its lowest and highest x, y, z."""
    if not me.vertices:
        return (0, 0, 0), (0, 0, 0)
    return ([min(v.co[a] for v in me.vertices) for a in range(3)], [max(v.co[a] for v in me.vertices) for a in range(3)])


def part(name, pieces, sharp=40, loose=()):
    """The pieces joined into one solid, shaded smooth where faces meet at less than `sharp` degrees, written.
    The loose pieces (small carved ornament on the solid: leaves, scrolls, eggs) are added whole, each a closed
    solid of its own, uncut (a cut through a curved surface splits it into many polygons)."""
    clear()
    obs = [obj_of(bm, "%s_%d" % (name, i)) for i, bm in enumerate(pieces)]
    main = obs[0]
    bpy.context.view_layer.objects.active = main
    for o in obs[1:]:
        # Manifold first (fast, sound for closed pieces); where it loses the part, Exact with self-intersections
        # allowed; where that fails too, the piece is kept whole beside the rest
        before = main.data.copy()
        ok = False
        for solver in ("MANIFOLD", "EXACT"):
            mod = main.modifiers.new("join", "BOOLEAN")
            mod.operation = "UNION"
            mod.solver = solver
            if solver == "EXACT":
                mod.use_self = True
                mod.use_hole_tolerant = True
            mod.object = o
            bpy.ops.object.modifier_apply(modifier=mod.name)
            (lo, hi), (olo, ohi) = bounds(main.data), bounds(o.data)
            if (len(main.data.polygons) >= len(before.polygons) // 2 and
                    all(lo[a] <= olo[a] + 1e-3 and hi[a] >= ohi[a] - 1e-3 for a in range(3))):
                ok = True
                break
            old = main.data
            main.data = before.copy()
            bpy.data.meshes.remove(old)
        if not ok:
            print("%s: piece %s kept whole" % (name, o.name))
            bm2 = bmesh.new()
            bm2.from_mesh(main.data)
            bm2.from_mesh(o.data)
            bm2.to_mesh(main.data)
            bm2.free()
        bpy.data.meshes.remove(before)
        bpy.data.objects.remove(o)
    bm = bmesh.new()
    bm.from_mesh(main.data)
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-4)
    bmesh.ops.dissolve_degenerate(bm, edges=bm.edges, dist=1e-4)
    for i, lb in enumerate(loose):
        bmesh.ops.recalc_face_normals(lb, faces=lb.faces)
        me = bpy.data.meshes.new("%s_loose_%d" % (name, i))
        lb.to_mesh(me)
        lb.free()
        bm.from_mesh(me)
        bpy.data.meshes.remove(me)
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


# ---------------------------------------------------------------- the five orders: bases and capitals
# Each order's column is D across at its foot; its base as wide as a block (16): the Tuscan's round plinth, the
# Attic, Corinthian and Composite bases 1.5 D (III.5.1), the Ionic 1 3/8 D (III.5.3). q = D / 24 (Vignola's parts:
# half a diameter, the module, is 12 of them). Each base ends with the shaft's foot: its fillet (the cincture, q
# high, q out from the shaft) and the apophyge curving in to the shaft over q; the column's shaft starts there
# (data/base/columns.lua). Each capital starts with the astragal (a bead) that stands on the shaft's top fillet.
SEG = 64   # (round parts: as many sides as the fluted shaft has round it, near enough)
D15, D1375 = 16 / 1.5, 16 / 1.375


def foot(z, q, fillet=True):
    """The shaft's foot on a base whose mouldings end at height z: its fillet, its apophyge, the shaft's start."""
    return ([(13 * q, z), (13 * q, z + q)] if fillet else [(13 * q, z)]) + \
        arc(13 * q, z + 2 * q if fillet else z + q, q, -90, -180, 4)


def bead(r, z, h, n=4):
    """An astragal (a half round h high) standing out from r at height z."""
    return arc(r, z + h / 2, h / 2, -90, 90, n)


def tuscan_base():
    # IV.7.3: half the column's thickness high; its plinth round, half of that; the torus with its apophysis
    # (Vignola's 12 parts: plinth 6, torus 5, fillet 1)
    q = D15 / 24
    prof = [(0, 0), (8, 0), (8, 6 * q)] + arc(8 - 2.5 * q, 8.5 * q, 2.5 * q, -90, 90, 8)
    prof += [(13 * q, 11 * q)] + foot(11 * q, q)[1:]
    prof += [(0, 13 * q)]
    part("tuscan_base", [lathe(prof, SEG)])


def attic_base():
    # III.5.2 (the Doric's, as Palladio gives it): half the thickness high; the plinth a third of that; the rest in
    # four: the upper torus one; the other three halved: the lower torus, the scotia with its two fillets
    q = D15 / 24
    prof = [(0, 4 * q), (16.5 * q, 4 * q)] + arc(16.5 * q, 5.5 * q, 1.5 * q, -90, 90, 8)    # lower torus
    prof += [(16 * q, 7 * q), (16 * q, 7.5 * q)]                                              # fillet
    prof += spline([(15.8 * q, 7.5 * q), (14.6 * q, 8.1 * q), (14.2 * q, 8.8 * q), (14.6 * q, 9.3 * q), (15.2 * q, 9.5 * q)], 2)
    prof += [(15.4 * q, 9.5 * q), (15.4 * q, 10 * q)]                                         # fillet
    prof += [(14.4 * q, 10 * q)] + arc(14.4 * q, 11 * q, q, -90, 90, 6)                       # upper torus
    prof += foot(12 * q, q) + [(0, 14 * q)]
    part("doric_base", [box(-8, 8, -8, 8, 0, 4 * q), lathe(prof, SEG)])


def ionic_base():
    # III.5.3: as high as the Attic, its plinth the same; the rest in seven: the upper torus three; the other four
    # halved: the upper trochilus with its astragals and its overhang, the lower trochilus; the astragals each an
    # eighth of a trochilus; the base 1 3/8 D wide
    q = D1375 / 24
    p7 = 8 * q / 7
    z1, z2, z3 = 4 * q, 4 * q + 2 * p7, 4 * q + 4 * p7
    a = 2 * p7 / 8
    prof = [(0, z1), (16 * q, z1), (16 * q, z1 + 0.3 * q)]                                    # fillet
    prof += spline([(15.6 * q, z1 + 0.3 * q), (14.4 * q, z1 + 0.9 * q), (14.0 * q, z1 + 1.5 * q), (14.4 * q, z2 - 0.4 * q),
                    (15.0 * q, z2 - 0.3 * q)], 2)                                             # lower trochilus
    prof += [(15.2 * q, z2 - 0.3 * q), (15.2 * q, z2)]                                        # fillet
    prof += bead(15.2 * q, z2, a) + bead(15.2 * q, z2 + a, a)                                 # the two astragals
    prof += [(14.8 * q, z2 + 2 * a), (14.8 * q, z2 + 2 * a + 0.15 * q)]                       # fillet
    prof += spline([(14.5 * q, z2 + 2 * a + 0.15 * q), (13.6 * q, z2 + 2 * a + 0.6 * q), (13.3 * q, z3 - 0.6 * q),
                    (13.6 * q, z3 - 0.25 * q), (14.2 * q, z3 - 0.15 * q)], 2)                  # upper trochilus
    prof += [(14.4 * q, z3 - 0.15 * q), (14.4 * q, z3)]                                       # fillet, overhung
    tr = (12 * q - z3) / 2
    prof += [(16 * q - tr, z3)] + arc(16 * q - tr, z3 + tr, tr, -90, 90, 10)                  # the great torus
    prof += foot(12 * q, q) + [(0, 14 * q)]
    part("ionic_base", [box(-8, 8, -8, 8, 0, 4 * q), lathe(prof, SEG)])


def corinthian_base(name, astragals):
    # the Corinthian base (Vignola, Chambers): plinth, lower torus, scotia, two astragals, scotia, upper torus, with
    # their fillets; the Composite's has one astragal between its scotiae (18 parts in its half diameter)
    q = D15 / 24
    u = 12 * q / 18
    prof = [(0, 4 * q), (17 * q, 4 * q)] + arc(17 * q, 4 * q + 1.5 * u, 1.5 * u, -90, 90, 6)  # lower torus (3)
    z = 4 * q + 3 * u
    prof += [(16.5 * q, z), (16.5 * q, z + 0.5 * u)]
    z += 0.5 * u
    s1 = 2 * u if astragals == 2 else 2.25 * u                                                 # lower scotia
    prof += spline([(16.2 * q, z), (15.3 * q, z + 0.35 * s1), (15.0 * q, z + 0.7 * s1), (15.3 * q, z + 0.95 * s1),
                    (15.8 * q, z + s1)], 2)
    z += s1
    prof += [(16 * q, z), (16 * q, z + 0.5 * u)]
    z += 0.5 * u
    ah = 0.75 * u if astragals == 2 else u
    for i in range(astragals):
        prof += bead(15.9 * q - ah / 2, z, ah)
        z += ah
    prof += [(15.5 * q, z), (15.5 * q, z + 0.5 * u)]
    z += 0.5 * u
    s2 = 1.5 * u if astragals == 2 else 1.75 * u                                               # upper scotia
    prof += spline([(15.2 * q, z), (14.5 * q, z + 0.35 * s2), (14.3 * q, z + 0.7 * s2), (14.6 * q, z + 0.95 * s2),
                    (15.0 * q, z + s2)], 2)
    z += s2
    prof += [(15.2 * q, z), (15.2 * q, z + 0.5 * u)]
    z += 0.5 * u
    prof += [(14.6 * q, z)] + arc(14.6 * q, z + u, u, -90, 90, 6)                             # upper torus (2)
    prof += foot(12 * q, q) + [(0, 14 * q)]
    part(name, [box(-8, 8, -8, 8, 0, 4 * q), lathe(prof, SEG)])


def tuscan_capital():
    # IV.7.3: half the column's thickness high; the abacus as wide as the column's foot; the height in thirds: the
    # abacus, the echinus (with its annulet), the necking with its conge; under it the astragal (Vignola's 12 parts:
    # abacus 4, echinus 3, fillet 1, necking 4). The shaft's top (3/4 of its foot, IV.7.2) is 9 q from the axis.
    q = D15 / 24
    rt = 9 * q
    prof = [(0, 0), (rt + 0.5 * q, 0)] + arc(rt + 0.5 * q, 0.75 * q, 0.75 * q, -90, 90, 6)  # astragal
    prof += [(rt, 1.5 * q), (rt, 5.1 * q)] + arc(rt + 0.4 * q, 5.1 * q, 0.4 * q, 180, 90, 3)  # necking, conge
    prof += [(rt + 0.6 * q, 5.5 * q), (rt + 0.6 * q, 6.5 * q)]                               # annulet
    prof += earc(rt + 0.6 * q, 9.5 * q, 11.5 * q - rt - 0.6 * q, 3 * q, -90, 0, 6)           # echinus
    prof += [(0, 9.5 * q)]
    part("tuscan_capital", [lathe(prof, SEG), box(-12 * q, 12 * q, -12 * q, 12 * q, 9.5 * q, 13.5 * q)])


def doric_capital():
    # IV.3.4: one module (half the thickness) high, two modules and a sixth broad; the height in thirds: the abacus
    # with its cymatium, the echinus with its annulets, the necking; under it the astragal (the Roman Doric's)
    q = D15 / 24
    rt = 10.3 * q  # (the shaft's top: 5/6 to 8/9 of its foot by its height, III.3.12; the astragal covers the joint)
    prof = [(0, 0), (rt + 0.5 * q, 0)] + arc(rt + 0.5 * q, 0.75 * q, 0.75 * q, -90, 90, 6)  # astragal
    prof += [(rt, 1.5 * q), (rt, 5.5 * q)]                                                   # necking
    for i in range(3):                                                                       # three annulets
        r = rt + (0.3 + 0.2 * i) * q
        prof += [(r, (5.5 + i / 3) * q), (r, (5.5 + (i + 1) / 3) * q)]
    r = rt + 0.7 * q
    prof += earc(r, 9.5 * q, 12.8 * q - r, 3 * q, -90, 0, 6) + [(0, 9.5 * q)]               # echinus
    h = 13 * q
    cym = [(0, 12.167 * q), (h, 12.167 * q)]                                                 # the cymatium
    cym += [(h + 0.3 * q * math.sin(math.radians(a)), 12.667 * q - 0.5 * q * math.cos(math.radians(a))) for a in range(15, 91, 15)]
    cym += [(h + 0.6 * q - 0.3 * q * math.cos(math.radians(a)), 12.667 * q + 0.5 * q * math.sin(math.radians(a))) for a in range(15, 91, 15)]
    cym += [(h + 0.7 * q, 13.167 * q), (h + 0.7 * q, 13.5 * q), (0, 13.5 * q)]
    part("doric_capital", [lathe(prof, SEG), box(-h, h, -h, h, 9.5 * q, 12.167 * q), sq_lathe(cym)])

# ---------------------------------------------------------------- carved parts: leaves, scrolls, eggs, flowers
def grid_solid(front, back):
    """A closed solid between two grids of points (rows from the bottom up, each from left to right)."""
    bm = bmesh.new()
    F = [[bm.verts.new(p) for p in row] for row in front]
    B = [[bm.verts.new(p) for p in row] for row in back]
    nv, nu = len(front), len(front[0])
    for i in range(nv - 1):
        for j in range(nu - 1):
            bm.faces.new((F[i][j], F[i][j + 1], F[i + 1][j + 1], F[i + 1][j]))
            bm.faces.new((B[i][j], B[i + 1][j], B[i + 1][j + 1], B[i][j + 1]))
        bm.faces.new((F[i][0], F[i + 1][0], B[i + 1][0], B[i][0]))
        bm.faces.new((F[i][-1], B[i][-1], B[i + 1][-1], F[i + 1][-1]))
    for j in range(nu - 1):
        bm.faces.new((F[0][j], B[0][j], B[0][j + 1], F[0][j + 1]))
        bm.faces.new((F[-1][j], F[-1][j + 1], B[-1][j + 1], B[-1][j]))
    return bm


def loft(sections):
    """A closed solid through closed outlines (lists of 3D points, all as many), capped at both ends."""
    bm = bmesh.new()
    R = [[bm.verts.new(p) for p in s] for s in sections]
    m = len(sections[0])
    for a, c in zip(R, R[1:]):
        for k in range(m):
            bm.faces.new((a[k], a[(k + 1) % m], c[(k + 1) % m], c[k]))
    bm.faces.new(R[0][::-1])
    bm.faces.new(R[-1])
    return bm


def tube(path, normal, w0, w1, h0, h1):
    """A bar swept along a path of points, its section a rectangle w wide and h deep (h along `normal`), both
    tapering from the start (w0, h0) to the end (w1, h1)."""
    bm = bmesh.new()
    rings = []
    n = len(path)
    for i, p in enumerate(path):
        a, c = V(path[max(i - 1, 0)]), V(path[min(i + 1, n - 1)])
        T = (c - a).normalized()
        N = V(normal)
        N = (N - T * N.dot(T)).normalized()
        B = T.cross(N)
        f = i / (n - 1)
        w, h = (w0 + (w1 - w0) * f) / 2, (h0 + (h1 - h0) * f) / 2
        P = V(p)
        rings.append([bm.verts.new(P + B * sw * w + N * sh * h) for sw, sh in ((-1, -1), (1, -1), (1, 1), (-1, 1))])
    for a, c in zip(rings, rings[1:]):
        for k in range(4):
            bm.faces.new((a[k], a[(k + 1) % 4], c[(k + 1) % 4], c[k]))
    bm.faces.new(rings[0][::-1])
    bm.faces.new(rings[-1])
    return bm


def ellipsoid(c, ax, ay, az, seg=8, rings=4):
    """An ellipsoid round c, its three half axes the vectors ax, ay, az."""
    bm = bmesh.new()
    bmesh.ops.create_uvsphere(bm, u_segments=seg, v_segments=rings, radius=1.0)
    M = mathutils.Matrix(((ax[0], ay[0], az[0], c[0]), (ax[1], ay[1], az[1], c[1]), (ax[2], ay[2], az[2], c[2]),
                          (0, 0, 0, 1)))
    bmesh.ops.transform(bm, matrix=M, verts=bm.verts)
    return bm


def facing(bm, c, n):
    """A part made round the z axis, turned to face along n and moved to c."""
    M = V((0, 0, 1)).rotation_difference(V(n).normalized()).to_matrix().to_4x4()
    M.translation = V(c)
    bmesh.ops.transform(bm, matrix=M, verts=bm.verts)
    return bm


def horiz(phi):
    """The way out from the axis at phi degrees round it (0: +x, 90: +y, the back), and the way along (90 more)."""
    a = math.radians(phi)
    return V((math.cos(a), math.sin(a), 0)), V((-math.sin(a), math.cos(a), 0))


def eggs_and_darts(rad_z, angles, z, h, w):
    """The egg-and-dart on an echinus: an egg h high and w wide at each angle, a dart between each two."""
    out = []
    step = (angles[1] - angles[0]) if len(angles) > 1 else 20
    for i, phi in enumerate(angles):
        n, t = horiz(phi)
        r = rad_z(z)
        out.append(ellipsoid(n * r + V((0, 0, z)), n * (w * 0.28), t * (w / 2), V((0, 0, h / 2)), 12, 6))
        if i + 1 < len(angles):
            n2, t2 = horiz(phi + step / 2)
            out.append(ellipsoid(n2 * (r + 0.02) + V((0, 0, z - h * 0.1)), n2 * (w * 0.12), t2 * (w * 0.1),
                                 V((0, 0, h * 0.42)), 6, 4))
    return out


def acanthus(phi, z0, h, w, bell, lift=0.15, curl=1.3, thick=0.16):
    """An acanthus leaf at phi degrees round the axis on a bell of radius bell(z): rising from z0 against it,
    five lobes up each edge (notched between, their tips turned out), its midrib standing out of the cupped face,
    its top curling out and falling over (h high at the top of its curl, w wide)."""
    n, t = horiz(phi)
    spine = spline([(lift, z0), (lift + 0.05, z0 + 0.45 * h), (lift + 0.3, z0 + 0.8 * h), (lift + 0.75 * curl, z0 + h),
                    (lift + 1.1 * curl, z0 + 0.86 * h)], 6)
    env = [0.42, 0.7, 0.85, 0.98, 1.0, 0.9, 0.62, 0.3]
    across = 9
    front, back = [], []
    m = len(spine)
    for i, (d, z) in enumerate(spine):
        v = i / (m - 1)
        a, c = spine[max(i - 1, 0)], spine[min(i + 1, m - 1)]
        dd, dz = c[0] - a[0], c[1] - a[1]
        L = math.hypot(dd, dz) or 1
        nd, nz = dz / L, -dd / L   # (the leaf's outer face: right of the way up, out from the bell)
        k = v * (len(env) - 1)
        k0 = min(int(k), len(env) - 2)
        width = env[k0] + (env[k0 + 1] - env[k0]) * (k - k0)
        lobe = abs(math.sin(v * 5 * math.pi))          # 0 at the notches between the lobes, 1 at their tips
        wv = max(w * width * (0.72 + 0.28 * lobe) * (1 - v ** 6), 0.06)
        rf, rb = [], []
        for j in range(across):
            u = -1 + 2 * j / (across - 1)
            bulge = 0.16 * (1 - u * u) + 0.1 * math.exp(-(u / 0.15) ** 2) + 0.14 * lobe * u ** 4
            r = bell(min(z, z0 + h)) + d + bulge * nd
            P = n * r + t * (u * wv / 2) + V((0, 0, z + bulge * nz))
            rf.append(P)
            rb.append(P - n * (thick * nd) - V((0, 0, thick * nz)))
        front.append(rf)
        back.append(rb)
    return grid_solid(front, back)


def concave_outline(c, clip, sag, per, face=None):
    """The plan of a Corinthian abacus: its four faces hollowed in (sag at their middles), its corners (at c, c) cut
    off by clip; per points along each face (one face only: face k, 0 the +x face, then on round)."""
    pts = []
    for k in range(4) if face is None else (face,):
        a0 = math.radians(90 * k)
        ca, sa = math.cos(a0), math.sin(a0)
        # the face from corner (c, -c) to (c, c) as seen with this face toward +x: the arc through its ends and its
        # middle (c - sag, 0)
        yy = c - clip
        R = (yy * yy + sag * sag) / (2 * sag)
        cx = c - sag + R
        for i in range(per + 1):
            y = -yy + 2 * yy * i / per
            x = cx - math.sqrt(R * R - y * y)
            pts.append((x * ca - y * sa, x * sa + y * ca))
    return pts


def concave_abacus(c, clip, sag, levels, per=6):
    """A Corinthian abacus (see concave_outline); levels = [(z, scale), ...] from the bottom up."""
    secs = []
    for z, s in levels:
        secs.append([(x * s, y * s, z) for x, y in concave_outline(c, clip, sag, per)])
    return loft(secs)


def rosette(c, n, r, h, petals=6, seg=12):
    """A flower (a rosette) r across and h deep, its face along n."""
    bm = bmesh.new()
    prof = [(1.0, 0.0), (1.0, 0.3), (0.75, 0.6), (0.35, 0.9), (0.0, 1.0)]
    rings = []
    for k, (pr, pz) in enumerate(prof):
        if pr <= 0:
            rings.append([bm.verts.new((0, 0, pz * h))])
            continue
        ring = []
        for i in range(seg):
            a = 2 * math.pi * i / seg
            m = 1 + 0.22 * math.cos(petals * a) if k < 3 else 1
            ring.append(bm.verts.new((r * pr * m * math.cos(a), r * pr * m * math.sin(a), pz * h)))
        rings.append(ring)
    bm.faces.new(rings[0][::-1])
    for a, c2 in zip(rings, rings[1:]):
        for i in range(seg):
            j = (i + 1) % seg
            if len(c2) == 1:
                bm.faces.new((a[i], a[j], c2[0]))
            else:
                bm.faces.new((a[i], a[j], c2[j], c2[i]))
    return facing(bm, c, n)


def spiral(cs, cz, r_of, t0, t1, steps, cw=True):
    """Points (s, z) of a spiral round (cs, cz), its radius r_of(t) for turns t from t0 to t1, starting at the top
    and going clockwise (seen with s to the right) or not."""
    pts = []
    n = max(2, int(round((t1 - t0) * steps)))
    for i in range(n + 1):
        t = t0 + (t1 - t0) * i / n
        th = math.radians(90 - 360 * t) if cw else math.radians(90 + 360 * t)
        r = r_of(t)
        pts.append((cs + r * math.cos(th), cz + r * math.sin(th)))
    return pts


def round_tube(path, rads, sides=10):
    """A round bar along a path of 3D points, rads[i] its radius at each, closed at both ends (its section carried
    along the path without twisting)."""
    bm = bmesh.new()
    rings = []
    n = len(path)
    prev = None
    for i, p in enumerate(path):
        a, c = V(path[max(i - 1, 0)]), V(path[min(i + 1, n - 1)])
        T = (c - a).normalized()
        ref = prev if prev is not None else (V((0, 0, 1)) if abs(T.z) < 0.9 else V((1, 0, 0)))
        N = (ref - T * ref.dot(T)).normalized()
        prev = N
        B = T.cross(N)
        rings.append([bm.verts.new(V(p) + (N * math.cos(2 * math.pi * j / sides) + B * math.sin(2 * math.pi * j / sides)) * rads[i])
                      for j in range(sides)])
    for a, c in zip(rings, rings[1:]):
        for k in range(sides):
            bm.faces.new((a[k], a[(k + 1) % sides], c[(k + 1) % sides], c[k]))
    bm.faces.new(rings[0][::-1])
    bm.faces.new(rings[-1])
    return bm


def cut(body, cutters):
    """The body with the cutters taken out of it (a channel carved into a face). Where a cut fails the body stays as
    it was before it."""
    ob = obj_of(body, "cut_body")
    for i, cb in enumerate(cutters):
        co = obj_of(cb, "cutter_%d" % i)
        before = ob.data.copy()
        ok = False
        for solver in ("MANIFOLD", "EXACT"):
            bpy.context.view_layer.objects.active = ob
            mod = ob.modifiers.new("cut", "BOOLEAN")
            mod.operation = "DIFFERENCE"
            mod.solver = solver
            mod.object = co
            bpy.ops.object.modifier_apply(modifier=mod.name)
            (lo, hi), (blo, bhi) = bounds(ob.data), bounds(before)
            if (len(ob.data.polygons) >= len(before.polygons) // 2 and
                    all(abs(lo[a] - blo[a]) < 0.05 and abs(hi[a] - bhi[a]) < 0.05 for a in range(3))):
                ok = True
                break
            old = ob.data
            ob.data = before.copy()
            bpy.data.meshes.remove(old)
        if not ok:
            print("cut %d failed: left uncut" % i)
        bpy.data.meshes.remove(before)
        me = co.data
        bpy.data.objects.remove(co)
        bpy.data.meshes.remove(me)
    bm = bmesh.new()
    bm.from_mesh(ob.data)
    me = ob.data
    bpy.data.objects.remove(ob)
    bpy.data.meshes.remove(me)
    return bm


def volute_channel(F, N, S, Z, r, turns=3):
    """The cutter of a volute's channel: the hollow that runs round between the turns of its fillet, from the top
    (where it comes out of the capital's channel) in to the eye. F the eye's centre on the face, N the way the face
    looks, S the way the volute first rolls (out from the capital), Z up; r(t) the volute's radius t turns from the
    top."""
    pts, rads = [], []
    m = int(40 * (turns - 0.6))
    for i in range(m + 1):
        t = (turns - 0.6) * i / m
        th = math.radians(90 - 360 * t)
        rc, hw = (r(t) + r(t + 1)) / 2, 0.36 * (r(t) - r(t + 1))
        pts.append(V(F) + V(S) * (rc * math.cos(th)) + V(Z) * (rc * math.sin(th)) + V(N) * (0.45 * hw))
        rads.append(hw)
    return round_tube(pts, rads)


def ionic_r(u):
    """The Ionic volute's radius by turns from its top (III.5.6: 4.5 parts above its eye, 3.5 below; then on in to
    the eye, a part across, in three turns)."""
    def r(t):
        if t <= 0.5:
            return 4.5 * u * (3.5 / 4.5) ** (2 * t)
        return 3.5 * u * (2.5 / 3.5) ** (2 * (t - 0.5))
    return r


def ionic_capital():
    # III.5.5-8: the abacus D + D/18 square, its height with the volutes half that, in 9.5 parts: the abacus with
    # its cymatium 1.5, the volutes 8 under it; the volutes' faces set in from the abacus's edges by 1.5/18 of it
    # (the cathetus through the eye); the eye 4.5 parts under the abacus, a part across; the volute in three
    # turns from the abacus to the eye; under the channel the echinus (with its egg-and-dart) and the astragal on
    # the shaft's top, 3 parts above the volutes' foot. At the sides the cushions (pulvini) from face to face,
    # drawn in at their middles by the belt (balteus).
    D = D1375
    q = D / 24
    A = D + D / 18
    a = A / 2
    u = a / 9.5
    rt = 0.86 * D / 2
    xc = a - 1.5 / 18 * A
    ze, zab, za = 3.5 * u, 8 * u, 3 * u
    yf = a - 0.3 * u
    r = ionic_r(u)
    zc = ze + r(1)
    zb = za + 1.5 * q
    et = yf - 0.25
    pieces = []
    prof = [(0, za), (rt + 0.5 * q, za)] + arc(rt + 0.5 * q, za + 0.75 * q, 0.75 * q, -90, 90, 6)   # astragal
    prof += [(rt, zb)] + earc(rt, zc, et - rt, zc - zb, -90, 0, 6) + [(0, zc)]                     # echinus
    pieces.append(lathe(prof, SEG))
    em = (zb + zc) / 2
    rad = lambda z: rt + (et - rt) * math.cos(math.asin(max(-1.0, min(1.0, (z - zc) / (zc - zb)))))
    for face in (-90, 90):
        pieces += eggs_and_darts(rad, [face + d for d in (-36, -18, 0, 18, 36)], em, (zc - zb) * 0.8, 1.5)
    # the channel, hollowed along each face from volute to volute (it runs on into each volute's own channel)
    hw0 = 0.36 * (r(0) - r(1))
    pieces.append(cut(box(-xc, xc, -yf, yf, zc - 0.3 * u, zab + 0.01),
                      [round_tube([(-xc, fy + 0.45 * hw0 * fy / yf, ze + (r(0) + r(1)) / 2),
                                   (xc, fy + 0.45 * hw0 * fy / yf, ze + (r(0) + r(1)) / 2)], [hw0, hw0], 12) for fy in (-yf, yf)]))
    outline = spiral(xc, ze, r, 0, 1, 48)
    for sx in (-1, 1):
        secs = []
        for k in range(9):
            y = -yf + 2 * yf * k / 8
            s = 1 - 0.2 * (1 - (y / yf) ** 2)
            secs.append([(sx * (xc + (x - xc) * s), y, zab + (z - zab) * s) for x, z in outline])
        pieces.append(cut(loft(secs), [volute_channel((sx * xc, fy, ze), (0, fy / yf, 0), (sx, 0, 0), (0, 0, 1), r)
                                       for fy in (-yf, yf)]))                                       # pulvinus
        s = 0.8 + 0.07
        belt = [[(sx * (xc + (x - xc) * s), y, zab + (z - zab) * s) for x, z in outline] for y in (-0.35 * u, 0.35 * u)]
        pieces.append(loft(belt))                                                                   # balteus
        for fy in (-yf, yf):
            ridge = [(sx * x, fy, z) for x, z in spiral(xc, ze, lambda t: r(t) - 0.15 * u, 0, 3, 40)]
            pieces.append(tube(ridge, (0, 1, 0), 0.3 * u, 0.22 * u, 0.4 * u, 0.4 * u))              # the fillet
            eye = lathe([(0, 0), (0.5 * u, 0), (0.5 * u, 0.35 * u), (0, 0.35 * u)], 24)
            pieces.append(facing(eye, (sx * xc, fy - 0.1 * (1 if fy > 0 else -1), ze), (0, 1 if fy > 0 else -1, 0)))
    for fy in (-yf, yf):                                                                            # channel's fillet
        pieces.append(tube([(-xc, fy, zc - 0.15 * u), (xc, fy, zc - 0.15 * u)], (0, 1, 0), 0.3 * u, 0.3 * u, 0.4 * u, 0.4 * u))
    ab = [(0, zab), (a - 0.3 * u, zab), (a - 0.3 * u, 9 * u)] + earc(a - 0.3 * u, 9.5 * u, 0.3 * u, 0.5 * u, -90, 0, 4)
    pieces.append(sq_lathe(ab + [(0, 9.5 * u)]))                                                   # abacus
    part("ionic_capital", pieces, sharp=50)


def bell_of(z0, z1, r0, r1):
    return lambda z: r0 + (r1 - r0) * max(0.0, min(1.0, (z - z0) / (z1 - z0))) ** 1.6


def leafy_capital(name, ionic_top):
    # Corinthian (IV.1.11-12): as high as the column is thick, its abacus included; the abacus's diagonals twice
    # the thickness, its faces hollowed in a ninth of their length, its height a seventh of the capital's; the bell
    # at its foot as wide as the shaft's top; the rest in thirds: the lower leaves, the second leaves, the stalks
    # (caulicoli) with their leaves, from which the volutes run out to the abacus's corners and the smaller spirals
    # (helices) in to the flower at the middle of each face, as high as the abacus. Eight leaves in each row: the
    # lower on the axes and the diagonals, the second between them; the stalks in pairs beside the corners.
    # Composite (Vignola, Scamozzi): the Corinthian bell, abacus and two rows of leaves, and over the leaves the
    # Ionic's parts: the astragal, the echinus with its egg-and-dart, the channel and the volutes of an angular
    # (four-faced) Ionic capital, two to each corner; in the place of the Corinthian's small volutes, two flowers.
    D = D15
    q = D / 24
    rt = 0.86 * D / 2
    H = D
    ha = H / 7
    z0 = 1.5 * q
    zab = z0 + H - ha
    third = (zab - z0) / 3
    rim = 5.5
    bell = bell_of(z0, zab, rt, rim)
    pieces, loose = [], []
    prof = [(0, 0), (rt + 0.5 * q, 0)] + arc(rt + 0.5 * q, 0.75 * q, 0.75 * q, -90, 90, 6) + [(rt, z0)]  # astragal
    zs = [z0 + (zab - 0.3 - z0) * i / 6 for i in range(7)]
    prof += [(bell(z), z) for z in zs] + arc(bell(zab - 0.3) + 0.0, zab - 0.15, 0.15, -90, 90, 3) + [(0, zab)]  # bell, lip
    pieces.append(lathe(prof, SEG))
    for i in range(8):                                                                    # the lower leaves
        loose.append(acanthus(45 * i, z0, third * 1.05, 3.4, bell, lift=0.2, curl=1.1))
    for i in range(8):                                                                    # the second leaves
        loose.append(acanthus(22.5 + 45 * i, z0 + 0.4, 2 * third - 0.3, 3.2, bell, lift=0.05, curl=1.25))
    c = D / math.sqrt(2)
    levels = [(zab, 1.0), (zab + 0.55 * ha, 1.0), (zab + 0.7 * ha, 1.015), (zab + 0.82 * ha, 1.03), (zab + 0.9 * ha, 1.035),
              (zab + ha, 1.035)]
    pieces.append(concave_abacus(c, 0.35, 2 * c / 9, levels))                            # abacus
    mid = c - 2 * c / 9                                                                   # (a face's middle)
    for k in range(4):                                                                    # the flowers
        n, t = horiz(90 * k)
        loose.append(rosette(n * (mid - 0.1) + V((0, 0, zab + ha / 2)), n, ha * 0.45, 0.45, seg=24))
    if not ionic_top:
        for k in range(4):
            n, t = horiz(90 * k)
            for sd in (-1, 1):
                phi = 90 * k + sd * 35
                cn, ct = horiz(phi)
                zc0, zc1 = z0 + third * 1.1, z0 + 2 * third + 0.6
                st = []
                for i in range(7):                                                        # a stalk, fluted round
                    zz = zc0 + (zc1 - zc0) * i / 6
                    ctr = cn * (bell(zz) + 0.25 + 0.15 * (zz - zc0) / (zc1 - zc0)) + V((0, 0, zz))
                    st.append([ctr + (cn * math.cos(2 * math.pi * j / 16) + ct * math.sin(2 * math.pi * j / 16)) *
                               (0.3 if j % 2 else 0.25) for j in range(16)])
                loose.append(loft(st))
                top = cn * (bell(zc1) + 0.4) + V((0, 0, zc1))                             # its calyx: five sepals
                cup = [[top + (cn * math.cos(2 * math.pi * j / 20) + ct * math.sin(2 * math.pi * j / 20)) *
                        (rr * (1 + 0.3 * tip * math.cos(5 * 2 * math.pi * j / 20))) + V((0, 0, dz))
                        for j in range(20)] for rr, dz, tip in ((0.3, 0, 0), (0.45, 0.2, 0.4), (0.66, 0.45, 1))]
                loose.append(loft(cup))
                sc = top.dot(t) * sd
                dc = top.dot(n)
                zt = zc1 + 0.35
                # the volute to the corner: up and out, then rolled under the abacus's horn
                vc, vz, vr = 4.7, zab - 0.95, 0.85
                stem = spline([(sc, zt), (sc + 0.35, zt + 0.7), (vc + vr * math.cos(math.radians(120)) - 0.3, zab - 0.3)], 8)
                path = stem + spiral(vc, vz, lambda tt: vr * (0.3 / vr) ** (tt / 1.25), 1 / 12, 1.25, 24)[1:]
                ns = len(stem) - 1
                pts = [n * (dc + (4.6 - dc) * min(1, i / ns)) + t * (sd * s_) + V((0, 0, z_)) for i, (s_, z_) in enumerate(path)]
                loose.append(tube(pts, n, 0.45, 0.2, 0.45, 0.25))
                # the helix in to the middle, under the flower
                hc, hz, hr = 0.6, zab - 0.7, 0.42
                stem = spline([(sc, zt), (sc - 0.9, zt + 0.9), (hc + 0.6, zab - 0.25)], 8)
                path = stem + spiral(hc, hz, lambda tt: hr * (0.12 / hr) ** tt, 1 / 6, 1.0, 20, cw=False)[1:]
                ns = len(stem) - 1
                pts = [n * (dc + (5.55 - dc) * min(1, i / ns)) + t * (sd * s_) + V((0, 0, z_)) for i, (s_, z_) in enumerate(path)]
                loose.append(tube(pts, n, 0.32, 0.14, 0.3, 0.2))
    else:
        zi = z0 + 2 * third                                                               # the Ionic's astragal
        ri = bell(zi)
        pieces.append(lathe([(0, zi), (ri + 0.15, zi)] + arc(ri + 0.15, zi + 0.18, 0.18, -90, 90, 6) + [(0, zi + 0.36)], SEG))
        ze0, ze1 = zi + 0.36, zi + 0.36 + 1.0                                             # the echinus
        er0, er1 = bell(ze0), bell(ze0) + 0.65
        pieces.append(lathe([(0, ze0), (er0, ze0)] + earc(er0, ze1, er1 - er0, ze1 - ze0, -90, 0, 8) + [(0, ze1)], SEG))
        rad = lambda z: er0 + (er1 - er0) * math.cos(math.asin(max(-1.0, min(1.0, (z - ze1) / (ze1 - ze0)))))
        for k in range(4):
            loose += eggs_and_darts(rad, [90 * k + d for d in (-22, 0, 22)], (ze0 + ze1) / 2, 0.8, 1.4)
        band = len(pieces)
        pieces.append(concave_abacus(c * 0.93, 0.6, 2 * c / 9, [(ze1 - 0.05, 0.93), (zab + 0.01, 0.93)]))  # channel
        # The volutes, set as on an angular (four-faced) Ionic capital: at each corner a scroll pulled out along the
        # diagonal under the abacus's horn, lying in the diagonal's upright plane, so that its two spiral faces look
        # to the two faces of the capital it stands between (eight volutes, two to a corner, each face showing one at
        # each end, as the Ionic does). Each drawn as the Ionic's (III.5.6): 8 parts high under the abacus, the eye
        # 4.5 parts down, three turns, the astragal 3 parts above its foot; its channel hollowed between the turns of
        # its fillet, coming out of the capital's channel at its top.
        uc = (zab - zi) / 5
        rc = ionic_r(uc)
        vz = zab - 4.5 * uc
        horn = (c - 0.35 / 2) * math.sqrt(2)                                              # (the horn's tip, out along the diagonal)
        sv = horn - 0.2 - rc(0.25)
        wv = 1.3 * uc
        outline = spiral(0, 0, rc, 0, 1, 48)
        for k in range(4):
            dn, dt = horiz(45 + 90 * k)
            C = dn * sv + V((0, 0, vz))
            secs = []
            for i in range(7):
                y = -wv + 2 * wv * i / 6
                s = 1 - 0.12 * (1 - (y / wv) ** 2)
                secs.append([C + dn * (x * s) + V((0, 0, rc(0) + (z - rc(0)) * s)) + dt * y for x, z in outline])
            pieces.append(cut(loft(secs), [volute_channel(C + dt * (sd * wv), dt * sd, dn, (0, 0, 1), rc) for sd in (-1, 1)]))
            for sd in (-1, 1):
                ridge = [C + dt * (sd * wv) + dn * x + V((0, 0, z)) for x, z in spiral(0, 0, lambda tt: rc(tt) - 0.15 * uc, 0, 3, 40)]
                pieces.append(tube(ridge, dt, 0.3 * uc, 0.22 * uc, 0.4 * uc, 0.4 * uc))               # the fillet
                eye = lathe([(0, 0), (0.5 * uc, 0), (0.5 * uc, 0.35 * uc), (0, 0.35 * uc)], 24)
                pieces.append(facing(eye, C + dt * (sd * (wv - 0.1)), dt * sd))                    # the eye
        # the capital's channel, hollowed along each face from corner to corner at the height where the volutes'
        # channels begin
        zch = vz + (rc(0) + rc(1)) / 2
        hw0 = 0.36 * (rc(0) - rc(1))
        cuts = []
        for k in range(4):
            n, t = horiz(90 * k)
            pts = [p for p in concave_outline(c * 0.93, 0.6, 2 * c / 9, 24, face=k)]
            cuts.append(round_tube([V((x * 0.93, y * 0.93, zch)) + n * (0.45 * hw0) for x, y in pts], [hw0] * len(pts), 12))
        pieces[band] = cut(pieces[band], cuts)
        # Vignola: in the place of the stalks of the Corinthian's small volutes, two flowers on each face, one at each
        # end of the echinus, springing on a short stalk from under the volute beside it
        zf = (ze0 + ze1) / 2
        for k in range(4):
            for sd in (-1, 1):
                fn, ft = horiz(90 * k + sd * 36)
                bn, bt = horiz(90 * k + sd * 42)
                a, f = bn * (rad(ze0 + 0.1) + 0.1) + V((0, 0, ze0 + 0.1)), fn * (rad(zf) + 0.12) + V((0, 0, zf))
                stalk = [a + (f - a) * (i / 6) + fn * (0.25 * math.sin(math.pi * i / 6)) for i in range(7)]
                pieces.append(round_tube(stalk, [0.14 - 0.04 * i / 6 for i in range(7)], 8))
                pieces.append(rosette(f, fn, 0.5, 0.32, seg=24))
    part(name, pieces + loose, sharp=50)   # (all of it joined: one closed solid, as the light needs)


def corinthian_capital():
    leafy_capital("corinthian_capital", False)


def composite_capital():
    leafy_capital("composite_capital", True)


def main():
    only = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    parts = [("baluster", baluster), ("urn", urn), ("ball_finial", ball_finial), ("corbel", corbel),
             ("tuscan_base", tuscan_base), ("doric_base", attic_base), ("ionic_base", ionic_base),
             ("corinthian_base", lambda: corinthian_base("corinthian_base", 2)),
             ("composite_base", lambda: corinthian_base("composite_base", 1)),
             ("tuscan_capital", tuscan_capital), ("doric_capital", doric_capital), ("ionic_capital", ionic_capital),
             ("corinthian_capital", corinthian_capital), ("composite_capital", composite_capital)]
    for name, f in parts:
        if not only or name in only:
            f()


main()
