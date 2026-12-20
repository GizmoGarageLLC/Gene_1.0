# Plain crown insert (2026-12-19, asked by Joshua: "the crown without any inserts, just to cover the slot"): crown_blank's
# rebuild of the crown with no GPIO and no USB opening, only the four countersunk screw holes. Writes
# cad/crown_insert_plain.stl (head frame) and print/parts/35_crown_insert_PLAIN_x1.stl (on its side, like 13 and 26).
import numpy as np, trimesh, os
from trimesh.transformations import rotation_matrix as rot
import crown_blank as cb
import crown_usb as cu        # finish(): one body that reloads watertight from the STL
HERE = os.path.dirname(os.path.abspath(__file__)); OUT = os.path.dirname(HERE); PR = os.path.join(os.path.dirname(OUT), "print")

m = cu.finish(cu.to_mf(cb.blank()), "crown_insert_plain.stl")
R = rot(np.radians(-90), [0, 1, 0]); b = cb.blank(); b.apply_transform(R); b.apply_translation(-b.bounds[0])
fn = os.path.join(PR, "parts", "35_crown_insert_PLAIN_x1.stl")
p = cu.finish(cu.to_mf(b), fn)       # rotated before finishing, so the print file itself reloads watertight
r = trimesh.load(fn)
print(f"crown_insert_plain: {m.volume / 1000:.2f} cm3, watertight {r.is_watertight}, bodies {r.body_count}, "
      f"print size {np.round(p.extents, 1).tolist()} mm -> {fn}")
