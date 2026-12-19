# Print files and one plate for the 2026-12-18 parts: the two USB crown inserts (crown_usb.py), the printed neck base and
# its bearing sleeve (neck_printed.py), the clamp collar (unchanged, so the printed neck is a complete set) and the
# USB fit coupon. Writes print/parts/26..30 and print/plates/Plate13_usb_crowns_printed_neck.3mf.
import numpy as np, trimesh, os, sys
from trimesh.transformations import rotation_matrix as rot
from threemf import write_3mf
HERE = os.path.dirname(os.path.abspath(__file__)); OUT = os.path.dirname(HERE); PR = os.path.join(os.path.dirname(OUT), "print")
X, Y = [1, 0, 0], [0, 1, 0]
PARTS = [  # name, source, rotation (deg, axis), print file
    ("crown_insert_usb", "crown_insert_usb.stl", [(-90, Y)], "26_crown_insert_USB_x1.stl"),
    ("crown_insert_gpio_usb", "crown_insert_gpio_usb.stl", [(-90, Y)], "27_crown_insert_GPIO_USB_x1.stl"),
    ("neck_base_printed", "neck_base_printed.stl", [], "28_neck_base_PRINTED_BEARING_x1.stl"),
    ("neck_bushing", "neck_bushing.stl", [(180, X)], "29_neck_bushing_x1.stl"),
    ("neck_collar", "neck_collar.stl", [], None),
    ("usb_fit_coupon", "usb_fit_coupon.stl", [(90, [0, 0, 1])], "30_usb_fit_coupon_x1.stl"),
]
ms = {}
for name, src, rots, pf in PARTS:
    m = trimesh.load(os.path.join(OUT, src))
    for a, ax in rots: m.apply_transform(rot(np.radians(a), ax))
    m.apply_translation(-m.bounds[0]); ms[name] = m
    if pf: m.export(os.path.join(PR, "parts", pf))
    print(f"{name:22s} {np.round(m.extents, 1).tolist()}")
# layout (mm, 5 mm gaps): the two crowns standing side by side, the base beside them, sleeve, collar and coupon in front
G = 5.0; pos = {}
pos["crown_insert_usb"] = (0, 0)
pos["crown_insert_gpio_usb"] = (ms["crown_insert_usb"].extents[0] + G, 0)
xb = pos["crown_insert_gpio_usb"][0] + ms["crown_insert_gpio_usb"].extents[0] + G
pos["neck_base_printed"] = (xb, 0)
yb = ms["neck_base_printed"].extents[1] + G
pos["neck_bushing"] = (xb, yb)
pos["neck_collar"] = (xb + ms["neck_bushing"].extents[0] + G, yb)
yc = max(ms["crown_insert_usb"].extents[1], ms["crown_insert_gpio_usb"].extents[1]) + G
pos["usb_fit_coupon"] = (0, yc)
objs = []
for name, *_ in PARTS:
    m = ms[name].copy(); m.apply_translation([pos[name][0], pos[name][1], 0]); objs.append((name, m))
allb = np.vstack([m.bounds for _, m in objs]); ext = allb.max(0) - allb.min(0)
for i, (n1, a) in enumerate(objs):           # no two footprints overlap
    for n2, b in objs[i + 1:]:
        assert (a.bounds[1][:2] <= b.bounds[0][:2] + 1e-6).any() or (b.bounds[1][:2] <= a.bounds[0][:2] + 1e-6).any(), (n1, n2)
fn = os.path.join(PR, "plates", "Plate13_usb_crowns_printed_neck.3mf")
write_3mf(fn, objs); print(f"plate {ext[0]:.0f} x {ext[1]:.0f} mm, {ext[2]:.0f} mm tall -> {fn}")
