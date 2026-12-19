# Plate 15: the tilt joint's three parts (neck_tilt.py print files 32-34) on one plate, as they print: both plates band
# down with the fingers up, the knob nut side down. 5 mm gaps.
import numpy as np, trimesh, os
from threemf import write_3mf
HERE = os.path.dirname(os.path.abspath(__file__)); PR = os.path.join(os.path.dirname(os.path.dirname(HERE)), "print")
G = 5.0
names = [("neck_tilt_neck_plate", "32_neck_tilt_NECK_PLATE_x1.stl"), ("neck_tilt_skull_plate", "33_neck_tilt_SKULL_PLATE_x1.stl"),
         ("neck_tilt_knob", "34_neck_tilt_KNOB_x1.stl")]
ms = {n: trimesh.load(os.path.join(PR, "parts", f)) for n, f in names}
for m in ms.values(): m.apply_translation(-m.bounds[0])
a, b, k = (ms[n] for n, _ in names)
pos = {"neck_tilt_neck_plate": (0, 0), "neck_tilt_skull_plate": (0, a.extents[1] + G),
       "neck_tilt_knob": (max(a.extents[0], b.extents[0]) + G, 0)}
objs = []
for n, _ in names:
    m = ms[n].copy(); m.apply_translation([pos[n][0], pos[n][1], 0]); objs.append((n, m))
for i, (n1, p) in enumerate(objs):           # no two footprints overlap
    for n2, q in objs[i + 1:]:
        assert (p.bounds[1][:2] <= q.bounds[0][:2] + 1e-6).any() or (q.bounds[1][:2] <= p.bounds[0][:2] + 1e-6).any(), (n1, n2)
allb = np.vstack([m.bounds for _, m in objs]); ext = allb.max(0) - allb.min(0)
fn = os.path.join(PR, "plates", "Plate15_tilt_joint.3mf")
write_3mf(fn, objs); print(f"plate {ext[0]:.0f} x {ext[1]:.0f} mm, {ext[2]:.0f} mm tall -> {fn}")
