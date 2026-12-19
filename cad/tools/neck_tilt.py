# Quick-release tilt joint between the skull and the neck (2026-12-19). The skull and neck.stl are unchanged: the joint
# uses the same five M3 holes as the neck's yoke (rim pilots above, yoke counterbores below) and lifts the head by LIFT.
#   neck_tilt_skull_plate.stl  4 mm arc band under the rear rim (5 x M3 countersunk up into the rim pilots) and two
#                              knuckle fingers at the back, slotted open at the bottom. Nothing else: the opening behind
#                              the Pi shelf stays clear, so the Pi's plugs can be reached with the head off.
#   neck_tilt_neck_plate.stl   arc band on the yoke (5 x M3 up through the yoke's counterbores into nuts pressed into
#                              its top) and three knuckle fingers that interleave with the skull plate's two.
#   neck_tilt_knob.stl         knurled thumb wheel (14 mm, it turns inside the knuckle radius) with a captive M5 nut.
# One M5 x 35 hex bolt (head in a hex pocket on the left finger) runs along X through all five fingers; the knob clamps
# them, and the friction holds the head at any angle. Quick release: loosen the knob ~2 turns and lift the head straight
# up: the skull fingers' slots slide off the bolt. Put it back the same way and tighten.
import numpy as np, trimesh, os, io, json, manifold3d as mf
HERE = os.path.dirname(os.path.abspath(__file__)); OUT = os.path.dirname(HERE); PR = os.path.join(os.path.dirname(OUT), "print")

# ---- from neck.py (measured skull rim, yoke and screws) ----
SC = np.array([0.0, -48.0]); R_IN, R_OUT, RIM_Z = 84.0, 91.5, -53.35
ANG = [55.0, 72.5, 90.0, 107.5, 125.0]; RS = (R_IN + R_OUT) / 2
SCREWS = [(SC[0] + RS * np.cos(np.radians(a)), SC[1] + RS * np.sin(np.radians(a))) for a in ANG]

# ---- joint ----
B_T, A_T = 4.5, 4.0                 # neck plate / skull plate thickness
BAND_R0, BAND_R1 = 81.0, 91.0       # arc band, radii about the skull centre
BAND_A0, BAND_A1 = 47.0, 133.0      # arc band, angles (screws at 55..125)
FR, CLR = 7.0, 1.0                  # knuckle radius about the axis; clearance of a finger tip to the other plate
BOLT_D, HEX_AF, HEX_D = 5.4, 8.3, 3.0
KNOB_L, KNOB_X0 = 14.0, 14.6           # knob length; its inner face (0.2 off the right finger)
YH = 35.0                           # axis Y (the neck axis is at Y 20; the fingers sit behind its bore)
GAP = 0.2                           # between fingers
#              x0,   x1   (B = neck plate fingers, A = skull plate fingers)
B_FING = [(-14.4, -8.4), (-3.0, 3.0), (8.4, 14.4)]
A_FING = [(-8.2, -3.2), (3.2, 8.2)]
B_TOP = RIM_Z + B_T                 # neck plate sits on the yoke top (= old rim plane)
ZH = B_TOP + CLR + FR               # axis height
A_BOT = ZH + FR + CLR
A_TOP = A_BOT + A_T
LIFT = A_TOP - RIM_Z                # the head goes up by this much


def bx(x0, x1, y0, y1, z0, z1): return mf.Manifold.cube([x1 - x0, y1 - y0, z1 - z0]).translate([x0, y0, z0])
def zcyl(d, z0, z1, x, y, n=64): return mf.Manifold.cylinder(z1 - z0, d / 2, d / 2, n).translate([x, y, z0])
def xcyl(d, x0, x1, y=YH, z=None, n=64):
    z = ZH if z is None else z
    return mf.Manifold.cylinder(x1 - x0, d / 2, d / 2, n).transform([[0, 0, 1, x0], [0, 1, 0, y], [-1, 0, 0, z]])
def to_tm(m): g = m.to_mesh(); return trimesh.Trimesh(g.vert_properties[:, :3], g.tri_verts)


def band(z0, z1):
    ring = zcyl(2 * BAND_R1, z0, z1, *SC, n=256) - zcyl(2 * BAND_R0, z0 - 1, z1 + 1, *SC, n=256)
    a0, a1 = np.radians(BAND_A0), np.radians(BAND_A1); R = 200
    wedge = mf.CrossSection([np.array([SC, SC + R * np.array([np.cos(a0), np.sin(a0)]), SC + R * np.array([0, 1.0]) * 1.5,
                                       SC + R * np.array([np.cos(a1), np.sin(a1)])])]).extrude(z1 - z0 + 2).translate([0, 0, z0 - 1])
    return ring ^ wedge


OUTLINE = zcyl(2 * (R_OUT - 0.5), RIM_Z - 5, RIM_Z + 60, *SC, n=256)       # nothing past the back of the head


def finger(x0, x1, zr0, zr1):
    """Knuckle finger: rounded about the axis, with a straight part from the axis to zr0..zr1."""
    return xcyl(2 * FR, x0, x1) + bx(x0, x1, YH - FR, YH + FR, zr0, zr1)


def neck_plate():
    P = band(RIM_Z, B_TOP)
    for x0, x1 in B_FING: P += finger(x0, x1, B_TOP - 0.01, ZH)
    P = P ^ OUTLINE
    cut = xcyl(BOLT_D, -30, 30)
    hx = mf.CrossSection.circle(HEX_AF / np.sqrt(3), 6).extrude(HEX_D + 0.01)        # hex pocket (flats along Z)
    cut += hx.transform([[0, 0, 1, B_FING[0][0] - 0.01], [0, 1, 0, YH], [-1, 0, 0, ZH]])
    for x, y in SCREWS:
        cut += zcyl(3.4, RIM_Z - 1, B_TOP + 1, x, y, 32)
        cut += mf.CrossSection.circle(5.75 / np.sqrt(3), 6).extrude(2.6 + 0.01).translate([x, y, B_TOP - 2.6])   # M3 nut pocket from the top
    return P - cut


def skull_plate():
    P = band(A_BOT, A_TOP)
    for x0, x1 in A_FING: P += finger(x0, x1, ZH, A_BOT + 0.01)
    P = P ^ OUTLINE
    cut = xcyl(BOLT_D, -30, 30) + bx(-20, 20, YH - BOLT_D / 2, YH + BOLT_D / 2, ZH - FR - 1, ZH)     # slot open at the bottom
    for x, y in SCREWS:
        cut += zcyl(3.4, A_BOT - 1, A_TOP + 1, x, y, 32)
        cut += mf.Manifold.cylinder(1.75 + 0.01, 3.2, 1.7, 48).translate([x, y, A_BOT - 0.01])       # countersink, M3 flat head from below
    return P - cut


def knob():
    """Knurled thumb wheel: it turns on the axis, so it stays inside the knuckle radius (clears both plates by CLR)."""
    K = mf.Manifold.cylinder(KNOB_L, FR - 0.6, FR - 0.6, 96)
    for k in range(12):                                          # knurl ridges, ending 1 mm short of the knob's faces
        a = k * np.pi / 6
        K += mf.Manifold.cylinder(KNOB_L - 2, 0.9, 0.9, 24).translate([(FR - 0.6) * np.cos(a), (FR - 0.6) * np.sin(a), 1])
    K -= mf.Manifold.cylinder(KNOB_L + 2, BOLT_D / 2, BOLT_D / 2, 48).translate([0, 0, -1])
    K -= mf.CrossSection.circle(HEX_AF / np.sqrt(3), 6).extrude(4.6).translate([0, 0, -0.01])   # captive M5 nut, inner face
    K -= bx(-0.8, 0.8, -FR, FR, KNOB_L - 1.5, KNOB_L + 1)                                      # screwdriver/coin slot, outer face
    return K


def finish(m, name):
    comps = [c for c in m.decompose() if c.volume() > 0.01]
    assert len(comps) == 1, (name, [round(c.volume(), 2) for c in comps])
    t = to_tm(comps[0])
    parts = sorted(t.split(only_watertight=False), key=lambda k: -abs(k.volume)); t = parts[0]
    assert t.is_watertight, name
    t.export(os.path.join(OUT, name)); print(f"{name}: {t.volume / 1000:.2f} cm3, bounds {np.round(t.bounds, 2).tolist()}")
    return t


def hardware():
    """M5 x 35 hex bolt (head in the left finger's pocket) and the knob, assembled, world frame (fit-check mock)."""
    x0 = B_FING[0][0] + HEX_D - 3.5                       # hex head 3.5 tall, its inner face at the pocket floor
    m = mf.CrossSection.circle(8.0 / np.sqrt(3), 6).extrude(3.5) + mf.Manifold.cylinder(35.0, 2.5, 2.5, 32).translate([0, 0, 3.5])
    m = m.transform([[0, 0, 1, x0], [0, 1, 0, YH], [-1, 0, 0, ZH]])
    m += knob().transform([[0, 0, 1, KNOB_X0], [0, 1, 0, YH], [-1, 0, 0, ZH]])
    return to_tm(m)


NOD_MIN = -30.0                     # looking up: nothing touches before this, it's just a sensible stop


def jaw_limits(A, B, hw, nods=(-30, -20, -10, 0, 5, 10, 15, 20, 25, 27)):
    """Largest clear jaw angle (0.5 deg steps, 0..33) at each nod, against everything on the neck side (all setups:
    the neck side is the same in each). None = the head itself touches the neck side at that nod."""
    import parts
    P = parts.load_all("pack", "amoled")
    tm = lambda t: mf.Manifold(mf.Mesh(vert_properties=np.asarray(t.vertices, np.float32), tri_verts=np.asarray(t.faces, np.uint32)))
    fixed = [tm(P[k]) for k in ("neck", "neck_base", "neck_collar", "bearings", "slip_ring")] + [tm(B), tm(hw)]
    jaw = tm(P["jaw"]); out = []
    for n in nods:
        T = head_T(n); best = None
        for a in np.arange(0, 33.01, 0.5):
            R = trimesh.transformations.rotation_matrix(np.radians(a), [1, 0, 0])
            j = jaw.transform((T @ R)[:3, :].tolist())
            if sum((j ^ f).volume() for f in fixed) > 0.05: break
            best = float(a)
        out.append((float(n), best)); print(f"   nod {n:+5.1f}: jaw clear to {best}")
    return out


def head_T(theta_deg):
    """Head frame -> world with the joint fitted: lift, then turn about the joint axis (+ = nod down)."""
    th = np.radians(theta_deg)
    R = trimesh.transformations.rotation_matrix(th, [1, 0, 0], [0, YH, ZH])
    L = np.eye(4); L[2, 3] = LIFT
    return R @ L


def main():
    B = finish(neck_plate(), "neck_tilt_neck_plate.stl")
    A0 = skull_plate()
    A = finish(A0.translate([0, 0, -LIFT]), "neck_tilt_skull_plate.stl")      # stored in the head frame, like the skull
    K = finish(knob(), "neck_tilt_knob.stl")
    print(f"axis Y {YH} Z {ZH:.2f} (world); head lifted {LIFT:.2f} mm; skull plate {A_BOT:.2f}..{A_TOP:.2f}, neck plate top {B_TOP:.2f}")
    hw = hardware(); hw.export(os.path.join(OUT, "mocks", "neck_tilt_hardware.stl"))
    lim = jaw_limits(A, B, hw)
    json.dump({"LIFT": LIFT, "AXIS_Y": YH, "AXIS_Z": ZH, "NOD_MIN": NOD_MIN, "NOD_MAX": max(n for n, j in lim if j is not None),
               "jaw_limit": lim}, open(os.path.join(HERE, "neck_tilt_meta.json"), "w"), indent=1)
    # print files: plates flat side down, fingers up; knob nut side up
    for t, rot, pf in ((B, None, "32_neck_tilt_NECK_PLATE_x1.stl"), (A, (np.pi, [1, 0, 0]), "33_neck_tilt_SKULL_PLATE_x1.stl"),
                       (K, None, "34_neck_tilt_KNOB_x1.stl")):
        p = t.copy()
        if rot: p.apply_transform(trimesh.transformations.rotation_matrix(rot[0], rot[1]))
        p.apply_translation(-p.bounds[0]); p.export(os.path.join(PR, "parts", pf)); print(f"   {pf}: {np.round(p.extents, 1).tolist()}")
    return A, B, K


if __name__ == "__main__":
    main()
