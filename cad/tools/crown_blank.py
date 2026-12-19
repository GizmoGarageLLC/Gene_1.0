# Plain crown insert (no GPIO), rebuilt with crown.py's own construction. crown.py needs the v4 skull, which is no longer
# in the repo, so the flush-top surface is recovered from the current crown_insert.stl (sampled along two lines clear of
# the GPIO opening and solved for crown.py's ztop model). Import blank() / ztop() / zin(); run it to check the rebuild.
import numpy as np, trimesh, json, os
from trimesh.creation import box, cylinder, icosphere
HERE = os.path.dirname(os.path.abspath(__file__)); OUT = os.path.dirname(HERE)
U = lambda ms: trimesh.boolean.union(ms, engine='manifold')
D = lambda a, b: trimesh.boolean.difference([a, b], engine='manifold')
I = lambda a, b: trimesh.boolean.intersection([a, b], engine='manifold')

inner = json.load(open(os.path.join(HERE, "sphere_inner.json"))); IC, IR = np.array(inner["c"]), inner["r"]
XL, XR, CX = -12.26, 14.76, 1.25
XA, XB = XL - 0.25, XR + 0.25
K = 1 / (2 * 88.4)
LEDGE_W, LEDGE_T, CLR = 4.0, 3.0, 0.20
SCREWS = [(XL + LEDGE_W / 2, -90.0), (XR - LEDGE_W / 2, -90.0), (XL + LEDGE_W / 2, -6.0), (XR - LEDGE_W / 2, -6.0)]
CUR = trimesh.load(os.path.join(OUT, "crown_insert.stl"))


def zin(x, y): return IC[2] + np.sqrt(IR ** 2 - (x - IC[0]) ** 2 - (y - IC[1]) ** 2)


def _top(m, x, ys):
    O = np.c_[np.full(len(ys), x), ys, np.full(len(ys), 200.0)]
    loc, idx, _ = m.ray.intersects_location(O, np.tile([0, 0, -1.0], (len(O), 1)), multiple_hits=False)
    z = np.full(len(ys), np.nan); z[idx] = loc[:, 2]; return z


# ztop = a + (b-a) t + K (x-XA)(XB-x): two sample columns give a(y), b(y)
YS = np.arange(-104.5, 9.01, 0.5); X1, X2 = -5.5, 8.0        # clear of the GPIO opening (CX +/- 3.2) and the countersinks (to -6.56 / 9.06)
z1 = _top(CUR, X1, YS); z2 = _top(CUR, X2, YS); ok = ~np.isnan(z1) & ~np.isnan(z2); YS, z1, z2 = YS[ok], z1[ok], z2[ok]
q = lambda x: K * (x - XA) * (XB - x)
t1, t2 = (X1 - XA) / (XB - XA), (X2 - XA) / (XB - XA)
M = np.array([[1 - t1, t1], [1 - t2, t2]]); AB = np.linalg.solve(M, np.vstack([z1 - q(X1), z2 - q(X2)]))
ZA, ZB = AB


def ztop(x, y):
    fa = np.interp(y, YS, ZA, left=np.nan, right=np.nan)
    fb = np.interp(y, YS, ZB, left=np.nan, right=np.nan)
    # linear extrapolation past the sampled ends (the outline's arcs run ~1.5 mm further)
    for f, Z in ((fa, ZA), (fb, ZB)):
        lo, hi = np.asarray(y) < YS[0], np.asarray(y) > YS[-1]
        if np.any(lo): f[lo] = Z[0] + (np.asarray(y)[lo] - YS[0]) * (Z[1] - Z[0]) / (YS[1] - YS[0])
        if np.any(hi): f[hi] = Z[-1] + (np.asarray(y)[hi] - YS[-1]) * (Z[-1] - Z[-2]) / (YS[-1] - YS[-2])
    t = (x - XA) / (XB - XA)
    return fa + (fb - fa) * t + K * (x - XA) * (XB - x)


def end_y(x, front):
    w = (XR - XL) / 2; u = (x - CX) / w
    return (-103.75 - 1.45 * (1 - u * u)) if front else (8.25 + 1.45 * (1 - u * u))


def outline(inset):
    xs = np.linspace(XL + inset, XR - inset, 41)
    return np.array([(x, end_y(x, True) + inset) for x in xs] + [(x, end_y(x, False) - inset) for x in xs[::-1]])


def prism(poly, z0, z1):
    pts = np.vstack([np.c_[poly, np.full(len(poly), z0)], np.c_[poly, np.full(len(poly), z1)]])
    return trimesh.convex.convex_hull(pts)


def ball(r, sub=6):
    s = icosphere(subdivisions=sub, radius=r); s.apply_translation(IC); return s


def heightfield(fz, x0, x1, y0, y1, zb, n=(60, 240)):
    gx = np.linspace(x0, x1, n[0]); gy = np.linspace(y0, y1, n[1]); X, Y = np.meshgrid(gx, gy, indexing='ij')
    Z = np.array([fz(X[i], Y[i]) for i in range(n[0])])
    nx, ny = X.shape; idx = lambda i, j: i * ny + j
    V = np.vstack([np.c_[X.ravel(), Y.ravel(), Z.ravel()], np.c_[X.ravel(), Y.ravel(), np.full(X.size, zb)]]); off = X.size; F = []
    for i in range(nx - 1):
        for j in range(ny - 1):
            a, b, c, d = idx(i, j), idx(i + 1, j), idx(i + 1, j + 1), idx(i, j + 1)
            F += [[a, b, c], [a, c, d], [off + a, off + c, off + b], [off + a, off + d, off + c]]
    for i in range(nx - 1):
        for j in (0, ny - 1):
            a, b = idx(i, j), idx(i + 1, j)
            F += [[a, off + a, off + b], [a, off + b, b]] if j == 0 else [[a, b, off + b], [a, off + b, off + a]]
    for j in range(ny - 1):
        for i in (0, nx - 1):
            a, b = idx(i, j), idx(i, j + 1)
            F += [[a, b, off + b], [a, off + b, off + a]] if i == 0 else [[a, off + a, off + b], [a, off + b, b]]
    m = trimesh.Trimesh(V, F, process=True)
    if m.volume < 0: m.invert()
    return m


def zcyl(d, z0, z1, x, y, sec=48):
    c = cylinder(radius=d / 2, height=z1 - z0, sections=sec); c.apply_translation([x, y, (z0 + z1) / 2]); return c


def zcone(d0, d1, z0, z1, x, y, sec=48):
    th = np.linspace(0, 2 * np.pi, sec, endpoint=False)
    v = np.vstack([np.c_[x + d0 / 2 * np.cos(th), y + d0 / 2 * np.sin(th), np.full(sec, z0)],
                   np.c_[x + d1 / 2 * np.cos(th), y + d1 / 2 * np.sin(th), np.full(sec, z1)], [[x, y, z0], [x, y, z1]]])
    f = []
    for i in range(sec):
        j = (i + 1) % sec
        f += [[i, j, sec + j], [i, sec + j, sec + i], [2 * sec, j, i], [2 * sec + 1, sec + i, sec + j]]
    m = trimesh.Trimesh(v, f, process=True)
    if m.volume < 0: m.invert()
    return m


def screw_cuts():
    cuts = []
    for x, y in SCREWS:
        zt = float(ztop(np.array([x]), np.array([y]))[0])
        cuts += [zcyl(3.4, 40, 110, x, y), zcone(3.4, 7.4, zt - 2.0, zt + 0.01, x, y)]
    return cuts


def blank():
    below_top = heightfield(ztop, XL - 3.0, XR + 3.0, -108, 13, 40.0)
    upper = D(I(prism(outline(CLR), 40, 100), below_top), ball(IR + LEDGE_T))
    lower = D(I(prism(outline(LEDGE_W + CLR), 40, 100), below_top), ball(IR))
    return D(U([upper, lower]), U(screw_cuts()))


if __name__ == "__main__":
    b = blank(); b.export(os.path.join(HERE, "crown_blank_check.stl"))
    # compare with the current insert away from the GPIO zone
    keep = trimesh.creation.box(extents=[40, 200, 100]); keep.apply_translation([CX, -47.5, 80])
    gz = trimesh.creation.box(extents=[40, 72, 100]); gz.apply_translation([CX, -47.5, 80])
    a1 = D(CUR, gz); b1 = D(b, gz)
    print(f"blank watertight={b.is_watertight} vol {b.volume / 1000:.2f} cm3, bounds {np.round(b.bounds, 2).tolist()} (current {np.round(CUR.bounds, 2).tolist()})")
    print(f"outside the GPIO zone: current {a1.volume:.0f} mm3, blank {b1.volume:.0f}, sym diff {D(a1, b1).volume + D(b1, a1).volume:.1f} mm3")
    ys = np.linspace(-100, 5, 8)
    print("top check (x=1.25):", [round(float(v), 2) for v in _top(b, CX, ys)], "vs", [round(float(v), 2) for v in _top(CUR, CX, ys)])
