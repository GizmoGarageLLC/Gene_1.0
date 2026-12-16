# Eye harness for an all-in-one round display board in its case: the Waveshare ESP32-S3-Touch-AMOLED-1.75 "with case"
# (466 x 466 AMOLED, touch, ESP32-S3, one USB-C for power + data; sold on Amazon as "ESP32-S3 1.75inch AMOLED Round Touch
# Display ... with Speaker and Case", ordered 2026-11-10). ALTERNATIVE to the 2.1" TekGroAml LCD + separate driver board: no
# LCD flex, no driver board, no HDMI. One part per eye replaces the carrier + cradle pair; same part both eyes.
#
# The board stays in its case. Waveshare's outline drawing (ESP32-S3-Touch-AMOLED-1.75-details-size2.jpg):
#   case dia 51.00, 12.10 deep (11.70 body), lit area dia 43.76; PWR and BOOT buttons and the microSD slot on one side wall
#   (buttons 34 deg either side of the slot), the USB-C in the side wall opposite them (radial, NOT on the back), on the
#   board's centre line; SPK / BAT sockets and the 8-pin header on the back. Bare board (details-size.jpg): USB-C 2.6 thick,
#   centre 8.4 behind the glass front.
# The bore round the eye is r 30.3 from the glass plane back to the barrel's end, so a plug pointing down or sideways has
# 4.8 mm and no 90 deg USB-C cable fits. The top of the bore has the ledge relief (r 32.0..33.1 over 60..120 deg) all the way
# back, so the case is turned to put its USB-C straight UP (USB_ANG) and takes a slim 90 deg USB-C FPC ribbon plug (head
# <= 6 mm above the case wall). The panel's native top edge then faces the viewer's right: the eye firmware has to draw the
# image turned 90 deg counter-clockwise (both eyes the same).
#
# Front to back (eye axis along Y, axis at X 0, Z 0 in this file; parts.py places it like the carrier):
#   front lip   Y -96.10..-94.10, aperture AP (masks the black border round the lit area); its front face bears on the
#               barrel ridge like the old carrier, the case's front face on its rear face (Y -94.10, the old glass plane)
#   outer tube  r 28.65..30.25 (front) / ..29.90 behind the old carrier's back face (Y -84.10): slip fit in the bore, CA
#   seat        bore SEAT for the case, back past the case; 6 radial ribs tie it to the tube
#   snaps       two fingers at +/-X click over the case's back edge, so it presses in from behind and stays without glue
#   USB window  top, open to the back, through every wall: the FPC plug goes in radially through it once the case is seated
#   buttons     the seat sleeve is cut away over PWR and BOOT (open to the back, so they slide in), so neither is held down
#   tongue      on top behind the case: the ribbon is laid back over it and zip-tied (2.5 mm ties) through a pair of slots,
#               so a tug stops at the harness, not at the board's socket
# CHECK against the unit in hand before printing (all parameters below): case dia and depth, the USB-C's depth behind the
# front face (USB_DY), button angle and depth. Print in black PETG, lip down, no supports.
import trimesh, numpy as np, os, manifold3d as mf
OUT=os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

CASE_D, CASE_T = 51.00, 12.10        # case outer dia, front face to back face
ACTIVE = 43.76                       # lit area dia
AP = 44.50                           # lip aperture: lit area + 0.37 a side
SEAT = CASE_D+0.44                   # 0.22 a side, as the eased LCD seat
Y_FRONT, Y_LIP = -96.10, -94.10      # harness front face / lip rear face = case front face
Y_OLD_BACK = -84.10                  # the old carrier's back face
Y_MOD_BACK = Y_LIP+CASE_T            # -82.00
Y_BACK = Y_MOD_BACK+2.40             # -79.60: snap barbs sit just behind the case
R_OUT_F, R_OUT_B, T_OUT = 30.25, 29.90, 1.6
R_SEAT = SEAT/2
T_SLEEVE = 1.4
USB_ANG = 90.0                       # deg round the axis (0 = +X, 90 = up): the case's USB-C points into the top relief
USB_DY = 8.4                         # USB-C centre behind the case's front face (bare board figure; ASSUMED the same cased)
Y_USB = Y_LIP+USB_DY                 # -85.70
WIN_HALF = 7.0                       # USB window half width (tangential); FPC heads are ~10.5..12 wide
BTN_OFF, BTN_DY, BTN_HALF = 34.0, 7.6, 3.5   # buttons 34 deg either side of the side opposite the USB-C, 7.6 behind the
                                             # front face (scaled off the drawing); relief half width

def to_tm(m): g=m.to_mesh(); return trimesh.Trimesh(g.vert_properties[:,:3],g.tri_verts)
def at_y(m,y0): return m.transform([[1,0,0,0],[0,0,1,y0],[0,1,0,0]])
def tube(r0,r1,y0,y1,n=192):
    return at_y(mf.Manifold.cylinder(y1-y0,r1,r1,n)-mf.Manifold.cylinder(y1-y0,r0,r0,n),y0)
def cone(ra,rb,y0,y1,n=192): return at_y(mf.Manifold.cylinder(y1-y0,ra,rb,n),y0)
def box(x0,x1,y0,y1,z0,z1): return mf.Manifold.cube([x1-x0,y1-y0,z1-z0]).translate([x0,y0,z0])
def turn(m,deg):
    # turn about the eye axis (Y) so that +Z (up) goes to angle deg (0 = +X, 90 = +Z)
    a=np.radians(deg-90.0); c,s=np.cos(a),np.sin(a)
    return m.transform([[c,0,-s,0],[0,1,0,0],[s,0,c,0]])
def radial_box(deg,half,r0,r1,y0,y1): return turn(box(-half,half,y0,y1,r0,r1),deg)
BTN_ANGS=(USB_ANG+180-BTN_OFF, USB_ANG+180+BTN_OFF)

def harness():
    c=tube(AP/2,R_OUT_F,Y_FRONT,Y_LIP)                                   # front lip
    c+=tube(R_OUT_F-T_OUT,R_OUT_F,Y_LIP,Y_OLD_BACK)                       # outer tube, old carrier's OD
    c+=tube(R_OUT_B-T_OUT,R_OUT_B,Y_OLD_BACK,Y_BACK)                      # behind it, the cradle cage's OD
    c+=tube(R_SEAT,R_SEAT+T_SLEEVE,Y_LIP,Y_BACK)                          # seat sleeve
    for a in np.arange(30,360,60):                                        # 6 ribs at 30, 90, ... (90 is cut by the window)
        r0,r1=R_SEAT+T_SLEEVE-0.3,R_OUT_B-T_OUT+0.3
        rib=mf.Manifold.cube([r1-r0,1.6,Y_BACK-Y_LIP]).translate([r0,-0.8,0]).rotate([0,0,float(a)])
        c+=at_y(rib,Y_LIP)                                                # local z = eye axis
    # snap fingers at +/-X
    FW,SL=8.0,0.7
    for sx in (1,-1):
        x0,x1=(R_SEAT-0.1,R_OUT_F+1) if sx>0 else (-R_OUT_F-1,-R_SEAT+0.1)
        for z0 in (FW/2,-FW/2-SL):
            c-=box(x0,x1,Y_OLD_BACK-3.0,Y_BACK+1,z0,z0+SL)               # slits in both sleeves
        f=box(x0,x1,Y_OLD_BACK-3.0,Y_BACK+1,-FW/2,FW/2)
        c-=f^tube(R_SEAT+T_SLEEVE,R_OUT_B+1,Y_OLD_BACK-3.0,Y_BACK+1)      # finger = inner sleeve only, free of the tube
        barb=(cone(R_SEAT+0.1,R_SEAT+0.1,Y_MOD_BACK+0.1,Y_BACK)-cone(R_SEAT-0.6,R_SEAT,Y_MOD_BACK+0.1,Y_BACK))^f
        c+=barb                                                            # 0.6 catch, ramped on the way in
    c-=cone(R_SEAT,R_SEAT+0.5,Y_BACK-0.5,Y_BACK+0.01)                     # lead-in at the mouth
    c-=at_y(mf.Manifold.cylinder(0.61,40,40,192),Y_FRONT-0.01)-cone(R_OUT_F-0.6,R_OUT_F,Y_FRONT-0.01,Y_FRONT+0.6)  # 0.6 chamfer
    # USB window: from 3 mm ahead of the plug to the back, every wall
    c-=radial_box(USB_ANG,WIN_HALF,R_SEAT-0.5,40,Y_USB-3.0,Y_BACK+1)
    # button reliefs: seat sleeve cut away over PWR and BOOT, 2.5 mm behind the lip to the back
    for a in BTN_ANGS:
        c-=radial_box(a,BTN_HALF,R_SEAT-0.5,R_SEAT+T_SLEEVE+0.3,Y_LIP+2.5,Y_BACK+1)
    # tie tongue on top behind the case, flat top at r 28.4 (the ribbon lies on it), a pair of slots either side of a 10 mm
    # ribbon at two places. Rooted in the outer tube either side of the window
    TY0,TY1=Y_USB+1.5,Y_BACK+9.0
    tab=(box(-11,11,Y_BACK-3.0,TY1,26.4,28.4)+box(-11,11,Y_BACK-3.0,Y_BACK+3.0,26.4,R_OUT_B))^cone(R_OUT_B,R_OUT_B,TY0-1,TY1+1)
    tab-=box(-WIN_HALF,WIN_HALF,TY0-1,Y_BACK,26.39,40)                    # the window stays clear ahead of the tongue
    tab-=box(-WIN_HALF,WIN_HALF,Y_BACK-1,TY1+1,28.4,40)                   # and the ribbon's path over it
    for y in (Y_BACK+2.5,Y_BACK+6.0):
        tab-=box(-9.4,-6.2,y-0.8,y+0.8,0,40)+box(6.2,9.4,y-0.8,y+0.8,0,40)
    c+=turn(tab,USB_ANG)
    comps=sorted(c.decompose(),key=lambda k:-k.volume())
    assert all(k.volume()<1 for k in comps[1:]), [k.volume() for k in comps]
    return to_tm(comps[0])

# The cased unit with a slim 90 deg USB-C FPC plug in its side and the ribbon laid back over the tongue. Head ASSUMED
# 11 wide x 4.6 thick, r 23.8 (socket mouth) .. 30.0; ribbon 10 wide, modelled as a 1.6 slab (covers its bend down onto the
# tongue), ending 8 mm behind the harness, where the cable route starts
def module_mock():
    m=cone(CASE_D/2,CASE_D/2,Y_LIP,Y_MOD_BACK,128)
    for a in BTN_ANGS:                                                     # button caps, 0.8 proud
        m+=turn(box(-1.75,1.75,Y_LIP+BTN_DY-1.75,Y_LIP+BTN_DY+1.75,CASE_D/2-0.5,CASE_D/2+0.8),a)
    head=box(-5.5,5.5,Y_USB-2.3,Y_USB+2.3,23.8,30.0)
    rib=box(-5.0,5.0,Y_USB-2.3,Y_BACK+8.0,28.4,30.0)
    m+=turn(head+rib,USB_ANG)
    return to_tm(m)

def write_print(h):
    # print/parts/25 (lip on the bed, as the carrier in printprep.py) and Plate 12 with the two harnesses, 8 mm apart, centred
    from threemf import write_3mf
    from trimesh.transformations import rotation_matrix as rot
    PR=os.path.join(os.path.dirname(OUT),"print")
    p=h.copy(); p.apply_transform(rot(np.radians(90),[1,0,0])); p.apply_translation(-p.bounds[0])
    assert abs(p.bounds[0][2])<1e-6 and p.is_watertight
    p.export(os.path.join(PR,"parts","25_eye_amoled_harness_x2.stl"))
    objs=[]
    for i in range(2):
        m=p.copy(); m.apply_translation([i*(p.extents[0]+8.0),0,0]); objs.append((f"amoled_harness_{i+1}",m))
    W=2*p.extents[0]+8.0; H=p.extents[1]
    for _,m in objs: m.apply_translation([-W/2,-H/2,0])
    write_3mf(os.path.join(PR,"plates","Plate12_amoled_harnesses.3mf"),objs)
    print(f"  print/parts/25_eye_amoled_harness_x2.stl and Plate12_amoled_harnesses.3mf ({W:.0f} x {H:.0f} mm, {p.extents[2]:.1f} tall) written")

if __name__=="__main__":
    h=harness(); assert h.is_watertight
    h.export(os.path.join(OUT,"eye_amoled_harness.stl"))
    m=module_mock(); m.export(os.path.join(OUT,"mocks","display_amoled175.stl"))
    print(f"harness: {h.volume/1000:.2f} cm3, bounds {np.round(h.bounds,2).tolist()}")
    print(f"module mock: {np.round(m.bounds,2).tolist()}")
    write_print(h)
