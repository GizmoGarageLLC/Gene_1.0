# Fully printable neck base: the two 6808-2RS ball bearings are replaced by one printed, flanged plain-bearing sleeve.
# Fits the current neck.stl unchanged: tube OD 44 down to the step at Z -106, OD 39.95 from -106 to -139.
#   - neck_base_printed.stl: same outside, flange, M4 body holes, slip-ring holes and side window as neck_base.stl;
#     the two bearing seats become one 52.3 bore (Z -133..-108) with two key slots, and a 58.5 x 2 counterbore on top.
#   - neck_bushing.stl: the sleeve, OD 52 / ID 40.4, 27 long, 58 x 2 flange on top, two keys, three grease grooves.
#     The neck's step (Z -106) rides on the flange (thrust, the head's weight); the tube turns in the bore (radial);
#     the existing clamp collar (neck_collar.stl) rides under the sleeve's bottom face and stops the head lifting off.
# Print the sleeve in PETG or nylon (not PLA on a PLA neck), flange down, no supports; grease it (PTFE or lithium).
# The slip ring and the collar's M3 set screw are still bought parts: a slip ring cannot be printed.
import numpy as np, trimesh, os
from trimesh.creation import box, cylinder
OUT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
U = lambda ms: trimesh.boolean.union(ms, engine='manifold')
D = lambda a, b: trimesh.boolean.difference([a, b], engine='manifold')
I = lambda a, b: trimesh.boolean.intersection([a, b], engine='manifold')


def zcyl(d, z0, z1, x=0.0, y=0.0, sec=128):
    c = cylinder(radius=d / 2, height=z1 - z0, sections=sec); c.apply_translation([x, y, (z0 + z1) / 2]); return c


def bx(x0, x1, y0, y1, z0, z1):
    b = box(extents=[x1 - x0, y1 - y0, z1 - z0]); b.apply_translation([(x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2]); return b


NX, NY = 0.0, 20.0                     # neck axis (neck.py)
H_TOP, TUBE_D = -106.0, 39.95          # neck step / top of the base; measured tube OD below the step
CAV_BOT, PLATE_T, FL_D = -150.0, 5.0, 100.0
SL_BOT, SL_FL = -133.0, 2.0            # sleeve bottom (= old bottom bearing face, so the collar is unchanged), flange thickness
SL_OD, SL_ID, SL_FD = 52.0, 40.4, 58.0
SEAT, CB = SL_OD + 0.3, SL_FD + 0.5    # bore and counterbore in the base
KEY_W, KEY_H, KEY_CLR = 4.0, 1.2, 0.2

# ---- base: outside exactly as neck.py ----
body = zcyl(66.0, CAV_BOT - PLATE_T, H_TOP, NX, NY)
flange = I(zcyl(FL_D, CAV_BOT - PLATE_T, CAV_BOT, NX, NY), bx(-60, 60, NY - 33.0, NY + 60, CAV_BOT - PLATE_T - 1, CAV_BOT + 1))
base = U([body, flange])
bc = [zcyl(SEAT, SL_BOT, H_TOP + 1, NX, NY),                                   # sleeve bore
      zcyl(CB, H_TOP - SL_FL, H_TOP + 1, NX, NY),                              # flange counterbore
      zcyl(50.0, CAV_BOT, SL_BOT + 0.01, NX, NY),                              # collar + slip ring cavity; its 1.15 rim is the sleeve's floor
      zcyl(12.0, CAV_BOT - PLATE_T - 1, CAV_BOT + 1, NX, NY)]                  # stator wire exit
for s in (-1, 1):                                                              # key slots at +/-X
    r0 = SEAT / 2 - 0.5; r1 = SL_OD / 2 + KEY_H + KEY_CLR
    x0, x1 = sorted((NX + s * r0, NX + s * r1))
    bc.append(bx(x0, x1, NY - KEY_W / 2 - KEY_CLR, NY + KEY_W / 2 + KEY_CLR, SL_BOT, H_TOP + 1))
SR_PCD = 35.0
for k in range(3):
    a = np.radians(90 + k * 120)
    bc.append(zcyl(2.5, CAV_BOT - PLATE_T - 1, CAV_BOT + 1, NX + SR_PCD / 2 * np.cos(a), NY + SR_PCD / 2 * np.sin(a), 32))
for bx_, by_ in ((-38.0, 5.0), (38.0, 5.0), (-38.0, 50.0), (38.0, 50.0)):
    bc.append(zcyl(4.5, CAV_BOT - PLATE_T - 1, CAV_BOT + 1, NX + bx_, by_, 32))
bc.append(bx(NX - 8, NX + 8, NY - 40, NY, CAV_BOT + 1, SL_BOT - 2))          # side window: collar screw + slip-ring wires
base = D(base, U(bc))

# ---- sleeve ----
sl = U([zcyl(SL_OD, SL_BOT, H_TOP - SL_FL + 0.01, NX, NY), zcyl(SL_FD, H_TOP - SL_FL, H_TOP, NX, NY)])
for s in (-1, 1):
    x0, x1 = sorted((NX + s * (SL_OD / 2 - 0.5), NX + s * (SL_OD / 2 + KEY_H)))
    sl = U([sl, bx(x0, x1, NY - KEY_W / 2, NY + KEY_W / 2, SL_BOT, H_TOP - SL_FL + 0.01)])
cuts = [zcyl(SL_ID, SL_BOT - 1, H_TOP + 1, NX, NY)]
for k in range(3):                                                             # grease grooves, 2 x 0.8, full length
    a = np.radians(30 + k * 120); g = bx(-1.0, 1.0, -0.5, 0.8 + 0.5, SL_BOT - 1, H_TOP + 1)
    g.apply_translation([0, SL_ID / 2, 0]); g.apply_transform(trimesh.transformations.rotation_matrix(a, [0, 0, 1]))
    g.apply_translation([NX, NY, 0]); cuts.append(g)
for k in range(3):                                                             # same grooves across the thrust face
    a = np.radians(30 + k * 120); g = bx(-1.0, 1.0, SL_ID / 2 - 1, SL_FD / 2 - 2.5, H_TOP - 0.6, H_TOP + 1)
    g.apply_transform(trimesh.transformations.rotation_matrix(a, [0, 0, 1])); g.apply_translation([NX, NY, 0]); cuts.append(g)
sl = D(sl, U(cuts))

for m, fn in ((base, "neck_base_printed.stl"), (sl, "neck_bushing.stl")):
    m.export(os.path.join(OUT, fn))
    print(f"{fn}: watertight={m.is_watertight} bodies={m.body_count} vol={m.volume / 1000:.1f} cm3 bounds {np.round(m.bounds, 2).tolist()}")

# ---- fit checks against the current neck, collar and slip ring ----
neck = trimesh.load(os.path.join(OUT, "neck.stl")); col = trimesh.load(os.path.join(OUT, "neck_collar.stl"))
sr = trimesh.load(os.path.join(OUT, "mocks/slip_ring.stl"))
for a, an in ((neck, "neck"), (col, "collar"), (sr, "slip ring")):
    for b, bn in ((base, "base"), (sl, "sleeve")):
        v = I(a, b).volume if a.bounds[1][2] > b.bounds[0][2] else 0.0
        print(f"   overlap {an:9s} x {bn:6s}: {v:.3f} mm3")
print(f"   sleeve x base overlap: {I(sl, base).volume:.3f} mm3")
print(f"   running clearance on the tube: {(SL_ID - TUBE_D) / 2:.3f} mm a side; seat {(SEAT - SL_OD) / 2:.2f} a side")
