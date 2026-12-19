# Free-standing printed-bearing neck base: neck_base_printed.stl (the two-key bushing base, neck_printed.py) with the
# bolt flange swapped for a pedestal and a dia 200 round foot, so the head stands on a table with no screws.
#   - Inside is exactly neck_base_printed: 52.3 sleeve bore with the two key slots, 58.5 x 2 flange counterbore,
#     collar + slip-ring cavity, side window, slip-ring pilots. Takes neck_bushing.stl, neck.stl and neck_collar.stl
#     unchanged.
#   - Why: the head's centre of mass is ~67 mm in front of the neck axis and circles it as the head turns; the old
#     D flange only reaches 33 mm forward, so the head falls over unless the base is bolted down.
#   - Why a pedestal: the chin swings down and back under the head as the mouth opens (to Z ~-172 at the 33 deg jaw
#     limit). A plate at the old flange level (Z -155) would put the table in the chin's way at ~21 deg, so the table is
#     now Z -186 (31 mm lower) and the whole top of the base is a solid of revolution under the chin's sweep.
#   - The slip ring's fixed wires go down the 12 mm hole into a 14 x 10 groove under the foot, out the back edge.
#     The M4 holes are gone; the slip-ring pilots are blind (10 mm).
# Writes neck_base_printed_stand.stl. Run with cwd = cad/tools.
import numpy as np, trimesh, os, json
from trimesh.creation import box, cylinder, revolve
OUT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
U = lambda ms: trimesh.boolean.union(ms, engine='manifold')
D = lambda a, b: trimesh.boolean.difference([a, b], engine='manifold')
I = lambda a, b: trimesh.boolean.intersection([a, b], engine='manifold')
NX, NY = 0.0, 20.0


def zcyl(d, z0, z1, x=NX, y=NY, sec=128):
    c = cylinder(radius=d / 2, height=z1 - z0, sections=sec); c.apply_translation([x, y, (z0 + z1) / 2]); return c


def bx(x0, x1, y0, y1, z0, z1):
    b = box(extents=[x1 - x0, y1 - y0, z1 - z0]); b.apply_translation([(x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2]); return b


# ---- as neck_printed.py ----
H_TOP = -106.0
CAV_BOT, PLATE_T = -150.0, 5.0
SL_BOT, SL_FL = -133.0, 2.0
SL_OD, SL_FD = 52.0, 58.0
SEAT, CB = SL_OD + 0.3, SL_FD + 0.5
KEY_W, KEY_H, KEY_CLR = 4.0, 1.2, 0.2
SR_PCD = 35.0

# ---- new: pedestal + foot ----
Z_TABLE = -186.0
FOOT_R, FOOT_T, CH = 100.0, 5.0, 2.0
CONE_R0, CONE_Z0, CONE_R1 = 33.0, -152.0, 62.0
ZF = Z_TABLE + FOOT_T
WIRE_W, WIRE_H = 14.0, 10.0
prof = [(0, Z_TABLE), (FOOT_R, Z_TABLE), (FOOT_R, ZF - CH), (FOOT_R - CH, ZF), (CONE_R1, ZF), (CONE_R0, CONE_Z0),
        (CONE_R0, CONE_Z0 + 1.0), (0, CONE_Z0 + 1.0)]
ped = revolve(np.array(prof, float), sections=256); ped.apply_translation([NX, NY, 0])
if ped.volume < 0: ped.invert()
body = zcyl(66.0, CAV_BOT - PLATE_T, H_TOP)
solid = U([body, ped])

bc = [zcyl(SEAT, SL_BOT, H_TOP + 1),                                         # sleeve bore
      zcyl(CB, H_TOP - SL_FL, H_TOP + 1),                                    # flange counterbore
      zcyl(50.0, CAV_BOT, SL_BOT + 0.01),                                    # collar + slip ring cavity
      zcyl(12.0, Z_TABLE + WIRE_H - 1, CAV_BOT + 1),                         # stator wire hole, down into the groove
      bx(NX - WIRE_W / 2, NX + WIRE_W / 2, NY - 6, NY + FOOT_R + 2, Z_TABLE - 1, Z_TABLE + WIRE_H),   # groove out the back
      bx(NX - 8, NX + 8, NY - 40, NY, CAV_BOT + 1, SL_BOT - 2)]             # side window: collar screw + slip-ring wires
for s in (-1, 1):                                                            # the two key slots, at +/-X
    r0 = SEAT / 2 - 0.5; r1 = SL_OD / 2 + KEY_H + KEY_CLR
    x0, x1 = sorted((NX + s * r0, NX + s * r1))
    bc.append(bx(x0, x1, NY - KEY_W / 2 - KEY_CLR, NY + KEY_W / 2 + KEY_CLR, SL_BOT, H_TOP + 1))
for k in range(3):                                                           # slip-ring pilots, blind
    a = np.radians(90 + k * 120)
    bc.append(zcyl(2.5, CAV_BOT - 10, CAV_BOT + 1, NX + SR_PCD / 2 * np.cos(a), NY + SR_PCD / 2 * np.sin(a), 32))
base = D(solid, U(bc))
base = max(base.split(only_watertight=False), key=lambda b: b.volume)
fn = os.path.join(OUT, "neck_base_printed_stand.stl"); base.export(fn)
print(f"neck_base_printed_stand.stl: watertight={base.is_watertight} bodies={base.body_count} vol={base.volume / 1000:.1f} cm3 bounds {np.round(base.bounds, 1).tolist()}")

# ---- checks ----
L = lambda n: trimesh.load(os.path.join(OUT, n))
orig = L("neck_base_printed.stl")
band = bx(-60, 60, -40, 80, CAV_BOT, H_TOP + 1)                              # everything from the floor up must match the original
d1, d2 = D(I(orig, band), I(base, band)).volume, D(I(base, band), I(orig, band)).volume
print(f"   floor-up vs neck_base_printed: {d1:.2f} mm3 missing, {d2:.2f} mm3 extra (the old flange top is the only expected difference)")
for n in ("neck_bushing.stl", "neck.stl", "neck_collar.stl", "mocks/slip_ring.stl"):
    print(f"   overlap with {n:20s} {I(base, L(n)).volume:.3f} mm3")
from parts import load_all
from mass import printed, PRINT
jaw = load_all()["jaw"]
for lim in (33.0, 35.5):
    hit = None
    for a in np.arange(0, lim + 0.01, 0.5):
        j = jaw.copy(); j.apply_transform(trimesh.transformations.rotation_matrix(np.radians(a), [1, 0, 0]))
        if I(solid, j).volume > 1e-3: hit = a; break                         # solid of revolution: covers every head angle
    print(f"   jaw opening 0..{lim} deg, any head angle: " + ("clear" if hit is None else f"touches at {hit} deg"))
gb = printed(base, PRINT["neck_base"])
for f in ("mass.json", "mass_pb.json", "mass_am.json", "mass_pb_am.json"):
    mj = json.load(open(f)); mh, ch = mj["total_g"], np.array(mj["com_all"])
    parts = [(mh, ch), (gb, base.center_mass)]
    for n in ("neck.stl", "neck_collar.stl", "neck_bushing.stl"):
        m = L(n); parts.append((printed(m, PRINT["neck"]), m.center_mass))
    parts.append((25.0, L("mocks/slip_ring.stl").center_mass))
    m = sum(p[0] for p in parts); c = sum(p[0] * np.asarray(p[1]) for p in parts) / m
    off = np.hypot(c[0] - NX, c[1] - NY); h = c[2] - Z_TABLE
    print(f"   {f:15s} all {m:5.0f} g (base {gb:.0f}), CoM {off:4.1f} mm off the axis, {h:.0f} mm up: tips at {np.degrees(np.arctan((FOOT_R - off) / h)):.1f} deg "
          f"(head alone {np.hypot(ch[0] - NX, ch[1] - NY):.0f} mm in front; the old flange reached 33)")
