"""Case for the Waveshare ESP32-P4-NANO KIT-D, 3 mm wood: display frame + screwed-on box, two ribs that hook into a wall
plate, fold-out feet on the ribs for the table, and a bay for a Li-Po.
Run: python p4_case.py   -> sheets (SVG) and pictures in this folder.
World, seen by someone standing in front of the display: x right, y up, z towards the wall.
z = 0 is the front face of the back plate, the display lies in front of it."""
import os
from lasercase import *

# ---- measures to check before cutting -------------------------------------------------
T = 3.0                     # wood thickness (measure it!)
GLASS = (239.0, 147.0, 2)   # width, height, corner radius of the display glass
PLAY = (0.15, 0.5)          # gap around the glass: visible front frame, frames behind it (may shift a little when glued)
RINGS = 4                   # pocket depth = RINGS * T = 12; the display is 10.8 deep, washers fill the rest
BORDER = 8                  # wood around the glass
# Waveshare drawing of the 10.1 inch display, turned so that its sockets are on the left seen from the front:
# the DSI socket is then level with the LCD socket of the P4 and the flat cable runs almost straight across
DISP_HOLES = [(x, y) for x in (-111.83, 106.27) for y in (-66.5, 66.5)]        # M2.5 threads
DISP_MID = [(x, y) for x in (-41.78, 16.22) for y in (-24.5, 24.5)]            # four more studs, not used
DSI, PWR = (-71.03, 19.3), (-71.03, -24.7)                                     # sockets

# ESP32-P4-NANO-WIFI6-DB (Waveshare drawing), 2 mm wider than the plain P4-NANO
BOARD = (52, 50)
IN = (56, 55)               # inside of the box: 2 mm play in x, 2.5 mm in y where the sockets stick out
BOARD_HOLES = (47.1, 45.1)
FOOT = 5                    # spacers between box floor and board
DEPTH = 26                  # inner face of the box floor, from the front of the back plate
# ---------------------------------------------------------------------------------------

X, Y, Z = (1, 0, 0), (0, 1, 0), (0, 0, 1)
flat = lambda z: ((0, 0, z), X, Y, Z)
ix, iy = IN[0] / 2, IN[1] / 2
ow, oh = GLASS[0] / 2 + 0.3 + BORDER, GLASS[1] / 2 + 0.3 + BORDER

pins = [circle(sx * (ow - 4), sy * (oh - 4), 3.0) for sx in (-1, 1) for sy in (-1, 1)]     # 3 mm dowels while gluing
rings = []
for k in range(RINGS):                             # frame 1 is the visible one, without dowel holes
    g = PLAY[min(k, 1)]
    gx, gy = GLASS[0] / 2 + g, GLASS[1] / 2 + g
    rings.append(Part(f'frame {k + 1}', rect(-ow, -oh, ow, oh, 6),
                      [rect(-gx, -gy, gx, gy, GLASS[2])] + (pins if k else []), at=flat(-T * (RINGS - k)), t=T))

# --- the opening of back plate, dock and collar: inside of the box plus notches for the box tabs
TX, TY = [(-20, -8), (8, 20)], [(-25, -14), (14, 25)]
TB = [(12, 22)]                                    # bottom wall: only one, the LAN and USB-A plugs need the rest
GAP = (-22, 7.5)                                    # there dock and collar are open downwards


def opening(play):
    o = []
    for p0, p1, L, tabs, m in (((-ix, -iy), (ix, -iy), 2 * ix, TB, ix), ((ix, -iy), (ix, iy), 2 * iy, TY, iy),
                               ((ix, iy), (-ix, iy), 2 * ix, TX, ix), ((-ix, iy), (-ix, -iy), 2 * iy, TY, iy)):
        o += edge(p0, p1, [(a + m - play, b + m + play, T + play) for a, b in tabs])
    return o


def c_ring(play):
    o = opening(play)
    inner = [(GAP[1], -iy)] + o[1:] + [o[0], (GAP[0], -iy)]
    return [(GAP[1], -EAR)] + rect(-EAR, -EAR, EAR, EAR, 6) + [(GAP[0], -EAR)] + inner[::-1]


BOLT = 35.5                                        # M3 screws, x and y
bolts = [(sx * BOLT, sy * BOLT) for sx in (-1, 1) for sy in (-1, 1)]
hexa = lambda x, y, sw=5.6: circle(x, y, sw / math.cos(math.pi / 6), 6)
EAR = 42

RIB_X = 102.5                                      # middle of the double ribs
RIB_TABS = [(-50, -30), (-10, 10), (30, 50)]
CH = (3, 27)                                       # channel for the flat cable, y
WX, WY = (-82, -50), (-40, 36)                     # window over the display sockets
# opening behind the box, joined with the window by the channel
back_open = [(-ix, -iy), (ix, -iy), (ix, iy), (-ix, iy), (-ix, CH[1]), (WX[1], CH[1]), (WX[1], WY[1]), (WX[0], WY[1]),
             (WX[0], WY[0]), (WX[1], WY[0]), (WX[1], CH[0]), (-ix, CH[0])]
back = Part('back plate', rect(-ow, -oh, ow, oh, 6),
            [back_open] + pins + [hexa(*b) for b in bolts]
            + [circle(x, y, 3.2) for x, y in DISP_HOLES]
            + [rect(sx * RIB_X - T - 0.1, a - 0.1, sx * RIB_X + T + 0.1, b + 0.1) for sx in (-1, 1) for a, b in RIB_TABS], at=flat(0), t=T)
dock = Part('dock', c_ring(0.15), [circle(*b, 3.4) for b in bolts], at=flat(T), t=T)
collar = Part('collar', c_ring(0), [circle(*b, 3.4) for b in bolts], at=flat(2 * T), t=T)

# --- box walls: u along the wall, v = z
z0, z1 = 3 * T, DEPTH + T
s3 = (z1 - z0) / 3
FX, FY = [(-18, -6), (6, 18)], [(-18, -6), (6, 18)]      # tabs of the box floor
FT = [(-5, 5), (10, 20)]                            # top edge: beside the microSD slot


def wall(name, h, tabs, ftabs, corner, holes, at, cut=()):
    """corner: which thirds of the height reach into the corner."""
    c = [(i * s3, (i + 1) * s3, T) for i in corner]
    cr = [(z1 - z0 - b, z1 - z0 - a, d) for a, b, d in c]
    o = edge((-h, z0), (h, z0), [(a + h, b + h, 2 * T) for a, b in tabs] + [(a + h, b + h, -d) for a, b, d in cut])
    o += edge((h, z0), (h, z1), c)
    if 2 in corner:
        o += [(h + T, z1)]
    o += edge((h, z1), (-h, z1), [(h - b, h - a, -T) for a, b in ftabs])[0 if 2 not in corner else 1:]
    o += ([(-h - T, z1)] if 2 in corner else [(-h, z1)]) + edge((-h, z1), (-h, z0), cr)[1:]
    clean = []
    for q in o:
        if not clean or math.dist(q, clean[-1]) > 1e-6:
            clean.append(q)
    return Part(name, clean, holes, at=at, t=T)


pcb = DEPTH - FOOT - 1.6                            # component side of the board (faces the display)
usbc = rect(-6.5, pcb - 1.6 - 3.8, 6.5, pcb - 1.6 + 3.8, 1.5)
sdcard = rect(-19.2, pcb + 1.8, -7.6, pcb + 5.6, 1)   # the card comes out at the upper edge, under the board
buttons = [circle(12.5, pcb - 1.2, 3), circle(18.7, pcb - 1.2, 3)]
lan_usb = (-21, 6.5, pcb + 1 - z0)                  # open towards the display: RJ45 and the upright USB-A next to it
mic = circle(23.6, pcb - 1.5, 2.5)
vents = [slot(y - w, z0 + 4, y + w, z1 - 6) for y, w in ((-15, 1.25), (-10, 1.25), (-5, 1.25), (0.6, 2), (6, 1.25), (11, 1.25), (16, 1.25))]   # wide one: antenna cable
w_top = wall('box top', ix, TX, FT, (0, 2), [usbc, sdcard] + buttons, ((0, iy, 0), X, Z, Y))
w_bot = wall('box bottom', ix, TB, FX, (0, 2), [mic], ((0, -iy - T, 0), X, Z, Y), cut=[lan_usb])
w_l = wall('box L', iy, TY, FY, (1,), vents, ((-ix - T, 0, 0), Y, Z, X))
w_r = wall('box R', iy, TY, FY, (1,), vents, ((ix, 0, 0), Y, Z, X))
fl = []
for p0, p1, m, tabs in (((-ix, -iy), (ix, -iy), ix, FX), ((ix, -iy), (ix, iy), iy, FY), ((ix, iy), (-ix, iy), ix, [(-b, -a) for a, b in FT]), ((-ix, iy), (-ix, -iy), iy, FY)):
    fl += edge(p0, p1, [(a + m, b + m, T) for a, b in tabs])
bx, by = BOARD_HOLES[0] / 2, BOARD_HOLES[1] / 2
floor = Part('box floor', fl, [circle(sx * bx, sy * by, 2.8) for sx in (-1, 1) for sy in (-1, 1)]
             + [slot(-12, y - 1.25, 12, y + 1.25) for y in (-12, -6, 0, 6, 12)], at=flat(DEPTH), t=T)

def double(name, o, holes_out, holes_in, gap=0.0):
    """Two layers on each side of the case; gap: how far outside the ribs."""
    return [Part(f'{name} {n}', o, h, at=((x, 0, 0), Y, Z, X), t=T)
            for n, x, h in (('L1', -RIB_X - T - gap, holes_out), ('L2', -RIB_X - gap, holes_in), ('R1', RIB_X - T + gap, holes_in), ('R2', RIB_X + gap, holes_out))]


# --- wall: ribs with hooks, wall plate
RIB_D = 21                                          # ribs reach to z = T + RIB_D
zr = T + RIB_D
HOOKS, DROP, STEM = (30, -45), 8, 10                # lower end of the hook stems, how far it drops, stem width
PIVOT = (36, 14.5)                                  # y, z of the M3 screw that the feet turn on
rib = edge((-55, T), (55, T), [(a + 55, b + 55, T) for a, b in RIB_TABS]) + [(55, T), (55, zr)]
for a in HOOKS:
    rib += [(a + STEM, zr), (a + STEM, zr + T + 5), (a - DROP + 1.5, zr + T + 5), (a - DROP, zr + T + 3.5), (a - DROP, zr + T + 0.4), (a, zr + T + 0.4), (a, zr)]
rib += [(-55, zr)]
ribs = double('rib', rib, [circle(*PIVOT, 3.2)], [circle(*PIVOT, 6.2)])       # the screw head sinks into the inner layer
plate = []
for k, n in enumerate('ABC'):
    h = [rect(-40, -42, 40, 45, 4)]
    for sx in (-1, 1):
        for a in HOOKS:
            h.append(rect(sx * RIB_X - T - 0.3, a, sx * RIB_X + T + 0.3, a + STEM + DROP + 1) if k == 0 else
                     rect(sx * RIB_X - T - 1, a - DROP - 1.5, sx * RIB_X + T + 1, a + STEM + DROP + 1.5))
        for y in (51, -52):
            h.append(circle(-66, y, 4.5) if sx < 0 else slot(60, y - 2.25, 72, y + 2.25))
    plate.append(Part(f'wall plate {n}', rect(-114, -62, 114, 60, 6), h, at=flat(zr + T * k), t=T, color=(190, 160, 120)))

# --- fold-out feet, outside the ribs: the case then stands on the lower back edge of the frame and on the two feet
LEAN, ARM, HALF = math.radians(18), 106, 6          # how far it leans back, pivot to middle of the round foot, half width
sn, cs = math.sin(LEAN), math.cos(LEAN)
TABLE = -oh * cs - T * sn                           # table: y * cs - z * sn = TABLE
PHI = min((abs((PIVOT[0] - ARM * math.cos(a)) * cs - (PIVOT[1] + ARM * math.sin(a)) * sn - TABLE - HALF), a)
          for a in np.linspace(0.2, 1.2, 100001))[1]
STOP = PIVOT[1] - T                                 # the tail above the pivot comes to rest on the back plate
tail = lambda u: (STOP - u * math.sin(PHI)) / math.cos(PHI)
u1 = (STOP - HALF * math.cos(PHI)) / math.sin(PHI)
arm = [(-ARM - HALF * math.sin(a), -HALF * math.cos(a)) for a in np.radians(np.arange(0, 181, 7.5))]
arm += [(u1, HALF), (18, tail(18)), (18, -4), (16, -HALF)]                     # u up, w towards the display, when folded


def feet(a):
    c, s = math.cos(a), math.sin(a)
    q = [(PIVOT[0] + u * c - w * s, PIVOT[1] - u * s - w * c) for u, w in arm]
    return double('foot', q, [circle(*PIVOT, 3.2)], [circle(*PIVOT, 3.2)], gap=2 * T + 0.5)


# --- battery bay between box and right rib: for the usual 5000 mAh cells 955465, 955565, 105575, 105080; wires out between the posts
CELL = (10.2, 55, 84)                               # largest cell: thickness, width, length
BAY, BAY_Y = (43, 98.8), (-57, 27)
post_at = [(x, y) for x in (BAY[0] + 7, BAY[1] - 7) for y in (BAY_Y[0] - 5.5, BAY_Y[1] + 5.5)]
posts = [Part(f'post {k + 1}{n}', rect(x - 7, y - 5.5, x + 7, y + 5.5), [hexa(x, y) if n == 'B' else circle(x, y, 3.4)], at=flat(T * (i + 1)), t=T)
         for k, (x, y) in enumerate(post_at) for i, n in enumerate('ABCD')]
EXTRA = 20                                          # the cover reaches 20 mm further up: HW-775 (glued) and the USB-C socket board
SOCKET = [(BAY[0] + 4, y) for y in (39.5, 54.5)]    # its two M2.5 holes, 15 apart, centres 4 mm from the edge towards the box (socket set in 2 mm)
cover = Part('battery cover', rect(BAY[0], BAY_Y[0] - 11, BAY[1], BAY_Y[1] + 11 + EXTRA, 3),
             [circle(x, y, 3.4) for x, y in post_at] + [circle(x, y, 2.7) for x, y in SOCKET], at=flat(5 * T), t=T)
bay = posts + [cover]

body = rings + [back, dock, collar, w_top, w_bot, w_l, w_r, floor] + ribs + bay
folded, opened = feet(0), feet(PHI)
wood = body + folded + plate
assemblies = {'wall': body + folded + plate, 'table': body + opened}
box = [collar, w_top, w_bot, w_l, w_r, floor]

gn, mt, dk = (30, 110, 60), (170, 172, 178), (25, 25, 30)
zf = -RINGS * T          # front of the glass, flush with the frame
P = [Part('[glass]', rect(-119.5, -73.5, 119.5, 73.5, 2), at=flat(zf), t=1.1, color=dk, dummy=True),
     Part('[display]', rect(-118.1, -72.55, 112.6, 72.55, 2), at=flat(zf + 1.1), t=5.5, color=mt, dummy=True),
     Part('[DSI]', rect(DSI[0] - 3, DSI[1] - 10, DSI[0] + 3, DSI[1] + 10), at=flat(zf + 6.6), t=2, color=dk, dummy=True),
     Part('[5V]', rect(PWR[0] - 3, PWR[1] - 4, PWR[0] + 3, PWR[1] + 4), at=flat(zf + 6.6), t=2, color=(235, 225, 190), dummy=True),
     Part('[flat cable]', rect(DSI[0], 6, -15.8, 22), at=flat(0.3), t=1, color=(225, 235, 250), dummy=True)]
P += [Part(f'[stud {k}]', circle(x, y, 5), at=flat(zf + 6.6), t=4.2, color=(215, 215, 220), dummy=True) for k, (x, y) in enumerate(DISP_HOLES + DISP_MID)]
brd = [Part('[P4]', rect(-BOARD[0] / 2, -BOARD[1] / 2, BOARD[0] / 2, BOARD[1] / 2, 2), [circle(sx * bx, sy * by, 2.6) for sx in (-1, 1) for sy in (-1, 1)], at=flat(pcb), t=1.6, color=gn, dummy=True),
       Part('[PoE]', rect(-26, -4.9, 26, 25), at=flat(pcb - 14), t=6, color=(20, 80, 45), dummy=True),
       Part('[RJ45]', rect(-19.85, -26, -3.4, -5), at=flat(pcb - 13.5), t=13.4, color=mt, dummy=True),
       Part('[USB-A]', rect(-3, -27.2, 4.4, -9), at=flat(pcb - 15), t=14.9, color=mt, dummy=True),
       Part('[USB-C]', rect(-4.5, 19, 4.5, 26.9), at=flat(pcb - 3.2), t=3.1, color=mt, dummy=True)]
brd.append(Part('[SD]', rect(-19, 13.4, -7.7, 25.5), at=flat(pcb + 1.7), t=1.9, color=mt, dummy=True))
plugs = [Part('[USB plug]', rect(-3.5, -70, 5.3, -27.3), at=flat(pcb - 15.8), t=16.5, color=(120, 60, 60), dummy=True),
         Part('[LAN plug]', rect(-17.5, -75, -5.8, -26.8), at=flat(pcb - 12.5), t=10, color=(60, 90, 160), dummy=True),
         Part('[USB-C plug]', rect(-6, 27, 6, 52), at=flat(pcb - 4.8), t=6.4, color=(90, 90, 90), dummy=True)]
spk = Part('[speaker]', rect(-50, 55, -20, 75, 4), at=flat(T), t=8, color=dk, dummy=True)
batt = [Part('[Li-Po]', rect(43.2, BAY_Y[0] + 0.2, 98.2, BAY_Y[1] - 0.2, 2), at=flat(T), t=CELL[0], color=(150, 170, 190), dummy=True),
        Part('[charger]', rect(20, 46, 55, 76), at=flat(T + 1), t=10, color=(40, 60, 150), dummy=True),          # DFR0446, 35 x 30
        Part('[USB-A cable]', rect(55, 53, 92, 69), at=flat(T + 1.5), t=9, color=(90, 90, 90), dummy=True),
        Part('[charging plug]', rect(-14, 55.5, 20, 66.5), at=flat(T + 1), t=8.5, color=(120, 120, 120), dummy=True)]
bolt = lambda n, y, z, x0, L, d: Part(n, circle(y, z, d), [circle(y, z, 3.2)] if 'nut' in n else [], at=((x0, 0, 0), Y, Z, X), t=L, color=mt, dummy=True)
screws = [bolt('[pivot R]', *PIVOT, RIB_X, 16, 3), bolt('[pivot head R]', *PIVOT, RIB_X - 3, 3, 5.6), bolt('[pivot nut R]', *PIVOT, RIB_X + 10, 4, 6.3),
          bolt('[pivot L]', *PIVOT, -RIB_X - 16, 16, 3), bolt('[pivot head L]', *PIVOT, -RIB_X, 3, 5.6), bolt('[pivot nut L]', *PIVOT, -RIB_X - 14, 4, 6.3)]
screws += [Part(f'[disp head {k}]', circle(x, y, 5.5), at=flat(T), t=2.5, color=mt, dummy=True) for k, (x, y) in enumerate(DISP_HOLES)]
screws += [Part(f'[bay screw {k}]', circle(x, y, 3), at=flat(6 * T - 12), t=12, color=mt, dummy=True) for k, (x, y) in enumerate(post_at)]
screws += [Part(f'[bay head {k}]', circle(x, y, 5.8), at=flat(6 * T), t=3, color=mt, dummy=True) for k, (x, y) in enumerate(post_at)]

# for the paper template: the board from its component side, with the sockets
tmpl = Part('P4 board, component side', brd[0].outline, brd[0].holes + [p.outline for p in brd if p.name in ('[RJ45]', '[USB-A]', '[USB-C]')], at=flat(0))

def front_frame(tighter):
    """Frame 1 again, same outside, the opening smaller by this much on every side (the first one had too much play)."""
    gx, gy = GLASS[0] / 2 + PLAY[0] - tighter, GLASS[1] / 2 + PLAY[0] - tighter
    return Part('frame 1', rings[0].outline, [rect(-gx, -gy, gx, gy, GLASS[2])], at=rings[0].at, t=T)


def front_frames():
    for mm in (0.25, 0.5):
        Sheet(f'front-{mm:.2f}').add(front_frame(mm), 2, 2).svg(f'front-{mm:.2f}.svg')
    Sheet('cover').add(cover, 2, 2).svg('cover.svg')                 # the longer battery cover on its own


if __name__ == '__main__':
    os.chdir(os.path.dirname(os.path.abspath(__file__)))
    front_frames()
    dummy = P + brd + plugs + [spk] + batt
    allp = assemblies['wall'] + dummy + screws
    desk = assemblies['table'] + dummy + screws
    print('collisions, wall:', collisions(allp) or 'none')
    print('collisions, table:', collisions(desk) or 'none')
    print('feet open %.1f degrees, rest %.0f mm behind the back plate' % (math.degrees(PHI), PIVOT[1] + ARM * math.sin(PHI) - T))
    r = []
    for a in np.linspace(0, PHI, 12):
        F = feet(a)
        r += collisions(body + F + dummy + screws, shift={p.name: (0, 0, 0) for p in F})
    print('folding the feet out:', r or 'free')
    print('feet stop there:', bool(collisions([back] + feet(PHI + 0.08))))
    r = []
    for d in range(1, 40, 3):                       # box with board off the frame (plugs and wall plate away)
        mv = {p.name: (0, 0, d) for p in box + brd}
        r += collisions(rings + [back, dock] + ribs + folded + bay + screws + batt + box + P + brd + [spk], shift=mv)
    print('box off the frame:', r or 'free')
    r = []
    W = {p.name for p in plate}
    for s in [(0, -d, 0) for d in range(1, DROP + 1)] + [(0, -DROP, d) for d in range(1, 14, 2)]:     # lift, then pull off
        r += collisions(allp, shift={n: s for n in W})
    print('hanging it up:', r or 'free')
    r = []
    for d in range(1, 40, 3):
        r += collisions(box + brd, shift={p.name: (0, 0, -d) for p in brd})
    print('board into the box:', r or 'free')
    down = collisions(allp, shift={n: (0, 1.5, 0) for n in W})
    out = collisions(allp, shift={n: (0, 0, 1.5) for n in W})
    print('hooks hold down / outwards:', bool(down), bool(out))

    s = [Sheet(f'p4-{i + 1}').add(rings[i], 2, 2) for i in range(RINGS)]
    i0 = 2 + BORDER
    for k in range(3):
        s[k].add(plate[k], i0 + 5, i0 + 12)
    wx, wy = i0 + 5 + 74, i0 + 12 + 20             # window of the wall plate
    s[0].add(w_top, wx + 10, wy + 6).add(w_bot, wx + 10, wy + 46)
    s[1].add(w_l, wx + 9, wy + 6).add(w_r, wx + 9, wy + 46)
    s[2].add(floor, wx + 10, wy + 13)
    for k, p in enumerate(ribs):
        s[3].add(p, i0 + 4 + 114 * (k % 2), i0 + 4 + 36 * (k // 2))
    for k, p in enumerate(folded):
        s[3].add(p, i0 + 4, i0 + 76 + 16 * k)
    for k, p in enumerate(posts):
        s[3].add(p, i0 + 140 + 18 * (k % 5), i0 + 76 + 15 * (k // 5))
    s5 = Sheet('p4-5').add(back, 2, 2).add(dock, 2, 177).add(collar, 90, 177).add(cover, 180, 177, turn=True)
    # fit test: two combs, a piece of wood for the nut and the dock hole
    ta = [(0, 0), (50, 0), (50, 17), (40, 17), (40, 20), (30, 20), (30, 17), (20, 17), (20, 20), (10, 20), (10, 17), (0, 17)]
    tb = [(0, 0), (50, 0), (50, 20), (40, 20), (40, 17), (30, 17), (30, 20), (20, 20), (20, 17), (10, 17), (10, 20), (0, 20)]
    tc = Part('test C', rect(0, 0, 70, 25), [hexa(8, 12.5), circle(18, 12.5, 3.4), circle(27, 12.5, 2.8), circle(37, 12.5, 7.2), circle(47, 12.5, 4.5), rect(54, 7, 57, 18), rect(60, 7, 66.2, 18)])
    st = Sheet('fit-test').add(Part('test A', ta), 2, 2).add(Part('test B', tb), 56, 2).add(tc, 2, 26)
    sheets = s + [s5, st]
    assert sorted(p.name for q in sheets[:-1] for p, _ in q.items) == sorted(p.name for p in wood)
    for q in sheets:
        q.check(); q.svg(q.name + '.svg'); print(q.name, '%.0f x %.0f' % q.size())
    sheet_overview(sheets, 'p4-sheets.png')
    paper([('Back plate, seen from the front', [(back, 16, 14)]), ('Frame: the glass must fit in', [(rings[0], 16, 14)]),
           ('Box and dock', [(floor, 12, 110), (tmpl, 205, 18), (w_top, 80, 150), (w_bot, 80, 115), (w_l, 150, 150), (w_r, 220, 150), (dock, 12, 15), (collar, 102, 15), (ribs[0], 180, 105)]), ('Battery bay, foot, rib', [(cover, 16, 20), (folded[0], 90, 20), (ribs[1], 90, 50)])], 'p4-paper.pdf')
    up = (0, 1, 0)
    nw = [p for p in allp if p.name not in W]
    render(allp, 'p4-front.png', (-0.5, 0.3, -1), up, mirror=True)
    render(nw, 'p4-below.png', (-0.5, -0.8, 1), up, mirror=True)
    render(nw, 'p4-back.png', (-0.45, 0.45, 1), up, mirror=True)
    render(desk, 'p4-table.png', (-0.9, 0.25, 0.75), (0, cs, -sn), mirror=True)
    render(desk, 'p4-table-front.png', (-0.7, 0.2, -1), (0, cs, -sn), mirror=True)
    ex = {p.name: (0, 0, 70) for p in box + brd + plugs}
    ex.update({p.name: (0, 0, 45) for p in brd})
    ex.update({cover.name: (0, 0, 60)}); ex.update({f'[bay {n} {k}]': (0, 0, 85) for k in range(4) for n in ('screw', 'head')}); ex[batt[0].name] = (0, 0, 30)
    ex.update({n: (0, 0, 150) for n in W}); ex.update({p.name: (0, 0, -60) for p in P})
    render([p for p in allp if p not in plugs], 'p4-exploded.png', (-1.0, 0.5, 0.75), up, size=(1300, 900), explode=ex, mirror=True)
