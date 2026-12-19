# Crown inserts with a USB port for a thumb drive (2026-12-18):
#   crown_insert_usb.stl       the plain crown (crown_blank.py) with the USB socket in the middle, no GPIO
#   crown_insert_gpio_usb.stl  GPIO plug socket (same snap design as crown_idc_snap.py) + the USB socket at the rear
#   usb_fit_coupon.stl         flat 2 mm test plate with three cut-out sizes, to check the snap fit before printing a crown
# The USB part is the BATIGE square single-port USB 3.0 flush mount with buckle, 1 ft (Amazon B0BDWV1BCV), the snap-in
# car-dash type. Listing drawing: bezel 1-1/10" x 7/10" (28 x 18), 1" from the bezel top to the body bottom, body 2/5"
# (10.2) thick, sprung clips on the two long ends. The listing gives no cut-out size and no bezel thickness: CUT_L, CUT_W
# and BEZ_T below are estimates. Print the coupon, find the hole it snaps into firmly, and set CUT_* to it.
# The bezel sits in a recess, flush with the crown at the middle of the port; the panel under it is PANEL thick (where
# the clips catch), and the clips spring out into a pocket open to the underside.
# Combo: the GPIO plug needs the high middle of the crown and the USB needs 28 mm of length, so the GPIO socket moves
# forward and down (computed below, keeps >= 1.2 mm of crown over the plug and the fingers), and the USB sits at the rear
# on a plane tilted with the crown. The two rear screws sit under the USB bezel: fit them, then snap the USB in; to take
# the insert out, lever the USB out first (notch at the bezel's front end). The optional handle, GPIO flashlight and GPIO
# cover fit the original insert only (they expect the plug in its old place).
import numpy as np, trimesh, os, io, json, manifold3d as mf
import crown_blank as cb
HERE = os.path.dirname(os.path.abspath(__file__)); OUT = os.path.dirname(HERE)
CX = cb.CX

# ---- USB part (BATIGE B0BDWV1BCV) ----
BEZ_L, BEZ_W, BEZ_R = 27.9, 17.8, 2.0       # bezel, from the listing; corner radius estimated
BEZ_T = 3.0                                 # bezel thickness (estimate)
TOTAL = 25.4                                # bezel top to body bottom (listing)
BODY_L, BODY_W = 19.0, 10.2                 # body below the bezel (10.2 from the listing, 19 estimated)
BOOT_D, BOOT_L = 7.5, 12.0                  # cable strain relief below the body (estimate)
CUT_L, CUT_W = 21.0, 11.4                   # panel cut-out (ESTIMATE: check with the coupon)
PANEL = 2.0                                 # panel thickness the clips catch under
CLR, CLIP_ROOM, CLIP_SIDE = 0.3, 3.0, 1.0
Y_MID = -90.5                               # USB-only insert: port centre (2026-12-19: was -64; front end, backed off 1 mm from the -91.5 limit, ~2.7 mm wall left)
# CLR: recess clearance; CLIP_ROOM / CLIP_SIDE: pocket room past each short end / each side

# ---- GPIO plug (crown_idc_snap.py) ----
PL_L, PL_W, PL_H = 61.10, 8.40, 13.0
CAV_D = 6.30
GCLR = 0.2
OP_L, OP_W = 56.2, 6.45
F_W, F_T, F_GAP, F_SIDE = 7.2, 1.6, 1.4, 1.0
HOOK, HOOK_FLAT, LEAD = 0.8, 0.3, 1.4


def to_mf(t): return mf.Manifold(mf.Mesh(vert_properties=np.asarray(t.vertices, np.float32), tri_verts=np.asarray(t.faces, np.uint32)))
def to_tm(m): g = m.to_mesh(); return trimesh.Trimesh(g.vert_properties[:, :3], g.tri_verts)
def bx(x0, x1, y0, y1, z0, z1): return mf.Manifold.cube([x1 - x0, y1 - y0, z1 - z0]).translate([x0, y0, z0])
def zt(x, y): return float(cb.ztop(np.array([float(x)]), np.array([float(y)]))[0])


def rrect(w, l, z0, z1, r):
    """Rounded rectangle prism, w along X, l along Y, centred on the origin."""
    r = min(r, w / 2 - 0.01, l / 2 - 0.01)
    cs = mf.CrossSection.square([w - 2 * r, l - 2 * r], center=True).offset(r, mf.JoinType.Round, circular_segments=32)
    return cs.extrude(z1 - z0).translate([0, 0, z0])


def frame(yc, xc=CX, tilt=True):
    """Seat frame for the bezel: origin on the bezel's underside, Z along the fitted crown normal, Y along the crown."""
    gx, gy = np.meshgrid(np.linspace(xc - BEZ_W / 2, xc + BEZ_W / 2, 9), np.linspace(yc - BEZ_L / 2, yc + BEZ_L / 2, 15))
    z = np.array([zt(a, b) for a, b in zip(gx.ravel(), gy.ravel())])
    A = np.c_[np.ones(z.size), gy.ravel() - yc, gx.ravel() - xc]; a, b, c = np.linalg.lstsq(A, z, rcond=None)[0]
    if not tilt: b = c = 0.0
    n = np.array([-c, -b, 1.0]); n /= np.linalg.norm(n)
    ey = np.array([0, 1.0, 0]) - n[1] * n; ey /= np.linalg.norm(ey); ex = np.cross(ey, n)
    T = np.eye(4); T[:3, 0], T[:3, 1], T[:3, 2] = ex, ey, n
    T[:3, 3] = np.array([xc, yc, a]) - BEZ_T * n          # bezel top flush with the fitted crown at the port's centre
    return T


def place(m, T): return m.transform(T[:3, :].tolist())


def usb_cuts(T, grow=0.0, notch=-1):
    """notch: -1 = pry notch at the bezel's front end, +1 = at its rear end."""
    g = grow
    recess = rrect(BEZ_W + 2 * CLR + 2 * g, BEZ_L + 2 * CLR + 2 * g, 0.0, 40.0, BEZ_R + CLR + g)
    ny0, ny1 = -(BEZ_L / 2 + CLR) - 1.8 - g, -(BEZ_L / 2 + CLR) + 0.5
    if notch > 0: ny0, ny1 = -ny1, -ny0
    notch = bx(-2.5 - g, 2.5 + g, ny0, ny1, -1.2 - g, 40.0)   # pry notch
    hole = bx(-CUT_W / 2 - g, CUT_W / 2 + g, -CUT_L / 2 - g, CUT_L / 2 + g, -60.0, 0.5)
    pocket = bx(-CUT_W / 2 - CLIP_SIDE - g, CUT_W / 2 + CLIP_SIDE + g, -CUT_L / 2 - CLIP_ROOM - g, CUT_L / 2 + CLIP_ROOM + g, -60.0, -PANEL + g)
    # 2026-12-18: the clips on the two short ends hit the panel over the pocket, so the snap-in wouldn't go in. Open
    # the hole straight through at both short ends, out to the end of the pocket under the clips; the bezel still sits
    # on the panel along both long sides (and a narrow lip at each end)
    ends = sum((bx(-CUT_W / 2 - CLIP_SIDE - g, CUT_W / 2 + CLIP_SIDE + g, *sorted((s * (CUT_L / 2 - 0.01), s * (CUT_L / 2 + CLIP_ROOM + g))), -60.0, 0.5)
                for s in (-1, 1)), mf.Manifold())
    return place(recess + notch + hole + pocket + ends, T)


def usb_mock(T, boot=True):
    m = (rrect(BEZ_W, BEZ_L, 0.0, BEZ_T, BEZ_R) + bx(-BODY_W / 2, BODY_W / 2, -BODY_L / 2, BODY_L / 2, BEZ_T - TOTAL, 0.01)
         + (mf.Manifold.cylinder(BOOT_L + 0.01, BOOT_D / 2, BOOT_D / 2, 48).translate([0, 0, BEZ_T - TOTAL - BOOT_L]) if boot else mf.Manifold()))
    return place(m, T)


def screws_under(T, B):
    """Re-cut the countersink of any screw under the recess from the seat plane (the recess removed its top)."""
    Ti = np.linalg.inv(T)
    for x, y in cb.SCREWS:
        p = Ti @ np.array([x, y, zt(x, y), 1.0])
        if abs(p[0]) < BEZ_W / 2 + CLR + 3.7 and abs(p[1]) < BEZ_L / 2 + CLR + 3.7:
            z_seat = T[2, 3] + (np.array([x, y]) - T[:2, 3]) @ (-T[:2, 2] / T[2, 2])
            cone = mf.Manifold.cylinder(2.0 + 0.01, 1.7, 3.7, 48).translate([x, y, z_seat - 2.0])
            B = B - cone                         # the 3.4 through hole is already there (crown_blank)
            print(f"   screw ({x:.2f}, {y:.1f}) is under the USB bezel: countersink re-cut from the seat (Z {z_seat:.2f})")
    return B


def gpio(GYC, PT, grow=0.0):
    """GPIO socket at (CX, GYC), shroud top PT: returns (walls to add, cut, fingers)."""
    PB = PT - PL_H; WALL_BOT = PT - 7.5; ROOT = PT - 1.2; CATCH = PB - 0.1
    hw, hl = PL_W / 2 + GCLR, PL_L / 2 + GCLR; g = grow
    he = hl + F_T + F_GAP + 1.6                 # walls round the finger slots too: the fingers root in them, under the dome
    walls = bx(CX - F_W / 2 - F_SIDE - 1.6, CX + F_W / 2 + F_SIDE + 1.6, GYC - he, GYC + he, ROOT - 0.01, 100.0) + bx(CX - hw - 1.6, CX + hw + 1.6, GYC - hl, GYC + hl, WALL_BOT, 100.0)
    cut = bx(CX - hw - g, CX + hw + g, GYC - hl - g, GYC + hl + g, 50.0, PT + g) + bx(CX - OP_W / 2 - g, CX + OP_W / 2 + g, GYC - OP_L / 2 - g, GYC + OP_L / 2 + g, PT - 0.5, 120.0)
    for s in (-1, 1):
        y0, y1 = sorted((GYC + s * hl, GYC + s * (hl + F_T + F_GAP)))
        cut += bx(CX - F_W / 2 - F_SIDE - g, CX + F_W / 2 + F_SIDE + g, y0 - g, y1 + g, 50.0, ROOT + g)
    fingers = None
    for s in (-1, 1):
        yi = GYC + s * hl; yo = yi + s * F_T; yt = yi - s * HOOK; zb = CATCH - HOOK_FLAT - LEAD
        pts = [(yo, zb), (yo, ROOT + 0.5), (yi, ROOT + 0.5), (yi, CATCH), (yt, CATCH), (yt, CATCH - HOOK_FLAT), (yi, zb)]
        if s < 0: pts = pts[::-1]
        f = mf.CrossSection([np.array(pts)]).extrude(F_W).transform([[0, 0, 1, CX - F_W / 2], [1, 0, 0, 0], [0, 1, 0, 0]])
        fingers = f if fingers is None else fingers + f
    return walls, cut, fingers


def gpio_place(GYC):
    """Highest shroud top PT (<= the original 84.7) that keeps 1.2 mm of crown over the pocket and the finger slots."""
    hl = PL_L / 2 + GCLR; xs = np.linspace(CX - PL_W / 2 - 0.2, CX + PL_W / 2 + 0.2, 7)
    pocket = min(zt(x, y) for x in xs for y in np.linspace(GYC - hl, GYC + hl, 61)) - 1.2
    xs = np.linspace(CX - F_W / 2 - F_SIDE, CX + F_W / 2 + F_SIDE, 7); fs = []
    for s in (-1, 1):
        fs += [zt(x, y) for x in xs for y in np.linspace(GYC + s * hl, GYC + s * (hl + F_T + F_GAP), 9)]
    fingers = min(fs)                     # ROOT = PT - 1.2 must be 1.2 under the crown
    return np.floor(min(84.7, pocket, fingers) * 10) / 10


def finish(M, name):
    comps = sorted([c for c in M.decompose() if c.volume() > 0.01], key=lambda c: -c.volume())
    assert len(comps) == 1, (name, [round(c.volume(), 2) for c in comps])
    for tol in (0, 0.002, 0.005, 0.01, 0.02, 0.03, 0.05, 0.08, 0.1):
        t = to_tm(comps[0] if tol == 0 else comps[0].simplify(tol))
        b = io.BytesIO(); t.export(b, file_type="stl"); b.seek(0); r = trimesh.load(b, file_type="stl")
        if r.is_watertight and r.body_count == 1: break
        parts = sorted(r.split(only_watertight=False), key=lambda m: -abs(m.volume))   # drop zero-volume sliver pairs
        if parts[0].is_watertight and all(abs(m.volume) < 1e-3 for m in parts[1:]): t = parts[0]; break
    else: raise AssertionError(name + " does not reload watertight")
    t.export(os.path.join(OUT, name)); print(f"{name}: {t.volume / 1000:.2f} cm3, bounds {np.round(t.bounds, 2).tolist()}")
    return t


def panel_report(t, T, label):
    """Material left round the cut-out (the panel the clips catch on) and above the pocket."""
    Ti = np.linalg.inv(T); P = []
    for u, v in [(0, -CUT_L / 2 - 1.5), (0, CUT_L / 2 + 1.5), (-CUT_W / 2 - 0.5, 0), (CUT_W / 2 + 0.5, 0)]:
        o = T @ np.array([u, v, 5.0, 1]); d = -T[:3, 2]
        loc, _, _ = t.ray.intersects_location([o[:3]], [d], multiple_hits=True)
        hs = sorted(((Ti @ np.r_[p, 1])[2] for p in loc), reverse=True)
        P.append(round(hs[0] - hs[1], 2) if len(hs) >= 2 else None)
    print(f"   {label}: panel round the cut-out (end, end, side, side) {P} mm (designed {PANEL}); seat normal tilt {np.degrees(np.arccos(T[2, 2])):.1f} deg")


def main():
    blank = to_mf(cb.blank())
    mocks = {}
    # ---- 1. USB only, at the front end of the crown (2026-12-19, "forward like a horn"; was Y -64): as far forward as
    #      the insert's front end allows. The pry notch moves to the bezel's rear end so the front keeps ~1.7 mm of wall;
    #      the two front screws end up under the bezel (fit them, then snap the USB in). The body, boot and 15 mm of
    #      straight cable clear every part in all four setups (pack/power bank x LCD/AMOLED) ----
    T1 = frame(Y_MID)
    a = finish(screws_under(T1, blank - usb_cuts(T1, notch=+1)), "crown_insert_usb.stl"); panel_report(a, T1, "USB only")
    mocks["usb_mid"] = to_tm(usb_mock(T1))
    # ---- 2. GPIO + USB: USB at the rear, GPIO moved forward until 1.2 mm of material separates them ----
    YU = -5.0
    T2 = frame(YU)
    usb_g = usb_cuts(T2, grow=1.2)
    env = to_mf(trimesh.boolean.intersection([cb.prism(cb.outline(cb.CLR), 40, 100), cb.heightfield(cb.ztop, cb.XL - 3.0, cb.XR + 3.0, -108, 13, 40.0)], engine='manifold'))
    for GYC in np.arange(-47.5, -62.01, -0.5):
        PT = gpio_place(GYC); w, c, _ = gpio(GYC, PT)
        mat = blank + (w ^ env)                      # only where there is material: below the insert both cuts are open air
        ov = (c ^ usb_g ^ mat).volume()
        if ov < 1e-3: break
        print(f"   GYC {GYC:.1f} PT {PT:.1f}: {ov:.1f} mm3 within 1.2 mm of the USB cut-outs")
    else: raise AssertionError("no room for the GPIO socket")
    walls, cut, fingers = gpio(GYC, PT)
    B = (blank + (walls ^ env)) - cut + fingers
    B = B - usb_cuts(T2)
    b = finish(B, "crown_insert_gpio_usb.stl"); panel_report(b, T2, "combo")
    print(f"   combo GPIO: plug centre Y {GYC:.1f} (was -47.5), shroud top Z {PT:.1f} (was 84.7): {GYC + 47.5:+.1f} mm along Y, {PT - 84.7:+.1f} mm in Z")
    top = lambda y: b.ray.intersects_location([[CX, y, 200.0]], [[0, 0, -1.0]], multiple_hits=False)[0][0][2]
    hl = PL_L / 2 + GCLR
    for s in (-1, 1):
        print(f"   {'front' if s < 0 else 'rear '} end: crown over the pocket end {top(GYC + s * (hl - 0.3)) - PT:.2f} mm, over the finger slot {top(GYC + s * (hl + F_T + F_GAP - 0.3)) - (PT - 1.2):.2f} mm")
    for u in np.linspace(-BEZ_W / 2, BEZ_W / 2, 7):              # wall left behind the recess's rear end
        p = T2 @ np.array([u, BEZ_L / 2 + CLR + 0.8, 0.5, 1.0]); h = b.ray.intersects_location([[p[0], p[1], 200.0]], [[0, 0, -1.0]], multiple_hits=False)[0]
        assert len(h) and h[0][2] > p[2], ("recess breaks through the rear end", u)
    print("   recess keeps >= 0.8 mm of wall at the insert's rear end")
    mocks["usb_rear"] = to_tm(usb_mock(T2)); mocks["usb_rear_noboot"] = to_tm(usb_mock(T2, False))
    plug = trimesh.load(os.path.join(OUT, "mocks/gpio_plug.stl")); plug.apply_translation([0, GYC + 47.5, PT - 84.7]); mocks["gpio_plug_combo"] = plug
    json.dump({"GYC": float(GYC), "PLUG_TOP": float(PT), "USB_T_combo": T2.tolist(), "USB_T_mid": T1.tolist(), "Y_MID": Y_MID, "CUT": [CUT_L, CUT_W], "PANEL": PANEL},
              open(os.path.join(HERE, "crown_usb_meta.json"), "w"), indent=1)
    for k, m in mocks.items(): m.export(os.path.join(OUT, "mocks", f"{k}.stl"))
    # ---- 3. fit coupon: 2 mm plate, three cut-outs (numbers = cut-out length; small dots = which width) ----
    sizes = [(CUT_L - 1.0, CUT_W - 0.6), (CUT_L, CUT_W), (CUT_L + 1.0, CUT_W + 0.6)]
    C = bx(0, 3 * 26 + 4, 0, 34, 0, PANEL)
    for i, (l, w) in enumerate(sizes):
        x = 4 + 13 + i * 26
        C = C - bx(x - w / 2, x + w / 2, 17 - l / 2, 17 + l / 2, -1, PANEL + 1)
        for k in range(i + 1):                                       # 1, 2, 3 dimples = small, nominal, large
            C = C - mf.Manifold.cylinder(1, 0.8, 0.8, 24).translate([x - 3 + 3 * k, 2.2, PANEL - 0.5])
    finish(C, "usb_fit_coupon.stl"); print("   coupon cut-outs (L x W):", sizes, "- 1, 2, 3 dimples")
    return a, b


if __name__ == "__main__":
    main()
