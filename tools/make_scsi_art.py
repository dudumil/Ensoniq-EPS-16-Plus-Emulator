#!/usr/bin/env python3
"""Renders the drive / media pictures of the SCSI page (src/scsi_art.h).

  python3 tools/make_scsi_art.py            (SCSI_PREVIEW=<dir> also saves the PNGs there)

In the style of the floppies of the Floppy page (tools/make_floppy_art.py): clean drawings with
depth (soft light from the top left, rims, shadows, metal sheen). One picture per kind of medium:

  HDD      a 3.5" hard disk seen from the top: aluminium cover, screws, the motor's bump, the
           SCSI and power connectors at the back, a white label
  CD       a CD-ROM in its jewel case: black tray and spine, the silver disc with rainbow reflections,
           and the clear lid (a separate picture, drawn over the disc or over a picture of the cover)
  ZIP100   a 100 MB Zip disk (dark blue)          ZIP250   a 250 MB Zip disk (light grey-blue)
  JAZ      a Jaz cartridge (charcoal)              SYQUEST  a 5.25" SyQuest cartridge (dark, clear hub window)
  MO       a 3.5" magneto-optical disk (grey, metal shutter in the middle)

The emulator writes on the label: the medium's name and size in the coloured band, the drive
ID (the 7-character name the ASR-10 gives a disk) and the files (places in SCSI_ART below, in
picture pixels). All coordinates are in a 1000 x 1000 frame.
"""
import colorsys, io, os, numpy as np
from PIL import Image
from scipy import ndimage

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '..', 'src', 'scsi_art.h')

OUT_W = 560
SS = 3
K = OUT_W / 1000.0
w = h = OUT_W * SS
yy, xx = (np.mgrid[0:h, 0:w].astype(np.float32) / (K * SS))
AA = 0.6 / K

def rrect(x0, y0, x1, y1, r):
    cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
    hx, hy = (x1 - x0) / 2 - r, (y1 - y0) / 2 - r
    qx, qy = np.abs(xx - cx) - hx, np.abs(yy - cy) - hy
    return np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) + np.minimum(np.maximum(qx, qy), 0) - r

def circle(cx, cy, r):
    return np.hypot(xx - cx, yy - cy) - r

def cover(d):
    return np.clip(0.5 - d / AA, 0, 1)

def over(img, colour, a):
    a = np.asarray(a, np.float32)[..., None]
    c = np.asarray(colour, np.float32)
    if c.ndim == 1: c = c / 255
    img[..., :3] = img[..., :3] * (1 - a) + c * a
    return img

def body(img, d, colour, light=0.07):
    """a solid shape: colour with a light from the top left, a lighter rim inside the edge, a dark edge"""
    a = cover(d)
    img[..., 3] = np.maximum(img[..., 3], a)
    shade = 1 + light * (1 - (xx + yy) / 1000)
    c = np.dstack([np.full_like(xx, colour[i] / 255) for i in range(3)]) * shade[..., None]
    over(img, np.clip(c, 0, 1), a)
    lighter = tuple(min(255, v * 1.35 + 14) for v in colour)
    over(img, lighter, cover(d + 3) * (1 - cover(d + 8)) * 0.55)
    over(img, tuple(v * 0.55 for v in colour), a * (1 - cover(d + 2.2)))

def shadow(img, d, strength=0.35, blur=6, dx=3, dy=6):
    """shadow of a raised part (d) on what is under it"""
    m = cover(d)
    s = ndimage.shift(ndimage.gaussian_filter(m, blur * K * SS), (dy * K * SS, dx * K * SS), order=1)
    img[..., :3] *= (1 - strength * s * (1 - m))[..., None]

def recess(img, d, colour):
    """a dip in the surface: darker, shadow inside the top-left edge"""
    over(img, colour, cover(d))
    m = cover(d)
    inner = ndimage.gaussian_filter(1 - m, 5 * K * SS)
    inner = ndimage.shift(inner, (5 * K * SS, 5 * K * SS), order=1) * m
    img[..., :3] *= (1 - 0.45 * inner)[..., None]

def metal(img, d, base=(0xc8, 0xcb, 0xd0), vertical=True, brushed=True):
    a = cover(d)
    t = (xx if vertical else yy) / 1000
    sheen = 0.92 + 0.10 * np.cos(t * np.pi * 3.2 + 0.6) + 0.05 * (1 - (xx + yy) / 2000)
    if brushed:
        rng = np.random.default_rng(3)
        n = rng.normal(0, 1, (h if vertical else w,)).astype(np.float32)
        n = ndimage.gaussian_filter1d(n, 2)
        sheen = sheen + 0.018 * (n[:, None] if vertical else n[None, :])
    c = np.dstack([np.full_like(xx, base[i] / 255) for i in range(3)]) * sheen[..., None]
    over(img, np.clip(c, 0, 1), a)
    over(img, tuple(v * 0.72 for v in base), a * (1 - cover(d + 2.5)))
    over(img, (255, 255, 255), cover(d + 2.5) * (1 - cover(d + 5)) * 0.35)

def label(img, x0, y0, x1, y1, band, band_h, ruled=None):
    lab = rrect(x0, y0, x1, y1, 10)
    recess(img, rrect(x0 - 10, y0 - 10, x1 + 10, y1 + 10, 16), (0x1c, 0x1d, 0x20))
    over(img, (0xfb, 0xfb, 0xfa), cover(lab))
    over(img, (0xe6, 0xe6, 0xe8), cover(lab) * (1 - cover(rrect(x0 + 6, y0 + 6, x1, y1, 8))) * 0.8)
    if band:
        over(img, band, cover(np.maximum(lab, yy - (y0 + band_h))))
        over(img, tuple(min(255, v + 40) for v in band), cover(np.maximum(lab, np.abs(yy - (y0 + 4)) - 2)) * 0.5)
    if ruled:
        lx0, lx1, ly0, n, dy = ruled
        for i in range(n):
            ly = ly0 + i * dy
            line = cover(np.abs(yy - ly) - 1.1) * ((xx >= lx0) & (xx <= lx1))
            over(img, (0xc4, 0xcc, 0xd8), line.astype(np.float32))

def screw(img, cx, cy, r=15):
    d = circle(cx, cy, r)
    shadow(img, d, 0.4, 2, 1, 2)
    metal(img, d, (0x9a, 0x9d, 0xa3), brushed=False)
    over(img, (0x3a, 0x3c, 0x40), cover(circle(cx, cy, r * 0.42)))       # torx recess
    for ang in range(0, 360, 60):
        a = np.radians(ang)
        over(img, (0x3a, 0x3c, 0x40), cover(circle(cx + np.cos(a) * r * 0.45, cy + np.sin(a) * r * 0.45, r * 0.16)))

def finish(img):
    img[..., :3] = np.clip(img[..., :3], 0, 1)
    out = img.reshape(OUT_W, SS, OUT_W, SS, 4)
    rgb = (out[..., :3] * out[..., 3:]).mean((1, 3)); al = out[..., 3].mean((1, 3))
    rgb = rgb / np.maximum(al[..., None], 1e-6)
    res = np.dstack([rgb, al[..., None]])
    return Image.fromarray((np.clip(res, 0, 1) * 255 + 0.5).astype(np.uint8), 'RGBA')

# label places (frame units): label (x0, y0, x1, y1), band height, ID box (x0, y0, x1, y1),
# ruled lines (x0, x1, first baseline, count, spacing); the band colour is in the picture
ART = {}

def hdd():
    img = np.zeros((h, w, 4), np.float32)
    base = rrect(150, 12, 850, 950, 22)
    body(img, base, (0x40, 0x43, 0x48))
    # back: the 50-pin SCSI connector, the jumpers and the power connector
    con = rrect(205, 935, 640, 990, 6)
    body(img, con, (0x22, 0x23, 0x26), 0.02)
    over(img, (0x0e, 0x0e, 0x10), cover(rrect(222, 948, 623, 978, 3)))
    for i in range(25):
        for j in range(2):
            over(img, (0xd4, 0xb0, 0x5c), cover(circle(236 + i * 15.6, 956 + j * 14, 3.0)))
    pw = rrect(680, 935, 800, 990, 6)
    body(img, pw, (0xe8, 0xe4, 0xd6), 0.03)
    for i in range(4): over(img, (0x50, 0x4c, 0x44), cover(rrect(694 + i * 26, 950, 708 + i * 26, 975, 2)))
    for i in range(4): over(img, (0x15, 0x15, 0x17), cover(rrect(648 + i * 0, 945 + i * 10, 672, 950 + i * 10, 1)))
    # the cover
    cov = rrect(172, 32, 828, 922, 16)
    shadow(img, cov, 0.45, 5, 2, 4)
    metal(img, cov, (0xcd, 0xd0, 0xd5))
    # the motor's bump and the head stack's recess (pressed into the cover)
    bump = circle(500, 290, 205)
    over(img, (255, 255, 255), cover(bump) * (1 - cover(bump + 6)) * 0.45 * (1 - np.clip((xx + yy - 600) / 600, 0, 1)))
    over(img, (0x70, 0x73, 0x78), cover(bump) * (1 - cover(bump + 5)) * 0.55 * np.clip((xx + yy - 600) / 600, 0, 1))
    over(img, (0xd6, 0xd9, 0xde), cover(circle(500, 290, 70)) * 0.8)
    over(img, (0x8a, 0x8d, 0x92), cover(circle(500, 290, 70)) * (1 - cover(circle(500, 290, 66))))
    for s in ((205, 66), (795, 66), (198, 888), (802, 888), (198, 470), (802, 470)):
        screw(img, *s)
    screw(img, 500, 290, 18)
    lx0, ly0, lx1, ly1 = 222, 520, 778, 862
    label(img, lx0, ly0, lx1, ly1, (0x1f, 0x3b, 0x6e), 60, (255, 745, 712, 4, 42))
    ART['HDD'] = dict(label=(lx0, ly0, lx1, ly1), band=(lx0, ly0, lx1, ly0 + 60), id=(255, 594, 745, 680),
                      lines=(255, 745, 712, 4, 42))
    return finish(img)

# the CD-ROM in its jewel case (142 x 125 mm): the spine at the left, the black tray, the disc, the
# clear lid (drawn last, over the disc or the user's cover: SCSI_CD_GLOSS)
CASE = (40, 95, 960, 905)              # the case
SPINE_X = 118                          # the spine's right edge
COVER = (128, 103, 952, 897)           # the front insert (where a picture of the cover goes)
DC, DR = (545, 500), 372               # the disc's centre and radius

def disc(img, cx, cy, R):
    """a silver disc with rainbow reflections, the clear hub and the hole; radii of a 470-radius disc, scaled"""
    sc = R / 470.0
    C = lambda rr: circle(cx, cy, rr * sc)
    d = C(470); hole = C(75)
    a = cover(d) * (1 - cover(hole))
    r = np.hypot(xx - cx, yy - cy) / sc
    ang = np.arctan2(yy - cy, xx - cx)
    base = np.dstack([np.full_like(xx, 0.86), np.full_like(xx, 0.87), np.full_like(xx, 0.89)])
    hue = (ang / (2 * np.pi) * 2 + r / 900) % 1.0
    rgb = np.zeros_like(base)
    hh = hue * 6; i = np.floor(hh).astype(int) % 6; f = hh - np.floor(hh)
    p, q, t = 1 - 0.55, 1 - 0.55 * f, 1 - 0.55 * (1 - f)
    sel = [(np.ones_like(f), t, np.full_like(f, p)), (q, np.ones_like(f), np.full_like(f, p)), (np.full_like(f, p), np.ones_like(f), t),
           (np.full_like(f, p), q, np.ones_like(f)), (t, np.full_like(f, p), np.ones_like(f)), (np.ones_like(f), np.full_like(f, p), q)]
    for k in range(6):
        m = i == k
        for c in range(3): rgb[..., c][m] = sel[k][c][m]
    streak = (0.5 + 0.5 * np.cos(ang * 2 - 0.9)) ** 3
    mix = np.clip(0.10 + 0.32 * streak * np.clip((r - 170) / 300, 0, 1), 0, 1)
    col = base * (1 - mix[..., None]) + rgb * mix[..., None]
    col *= (1 + 0.06 * (1 - (xx + yy) / 1000))[..., None]
    over(img, np.clip(col, 0, 1), a)
    over(img, (0xa8, 0xab, 0xb0), cover(d) * (1 - cover(d + 3 * sc)))
    over(img, (0xf4, 0xf5, 0xf7), cover(d + 3 * sc) * (1 - cover(d + 6 * sc)) * 0.6)
    over(img, (0xb9, 0xbc, 0xc2), cover(C(178)) * (1 - cover(C(170))))
    # the clear hub: the black tray shows through it
    over(img, (0x5a, 0x5d, 0x63), cover(C(170)) * (1 - cover(hole)) * 0.55)
    over(img, (0x8d, 0x91, 0x99), cover(C(124)) * (1 - cover(C(116))) * 0.8)
    over(img, (0x9a, 0x9e, 0xa6), cover(C(78)) * (1 - cover(hole)))
    for k in range(3):                 # the printed area: lines under the hub
        ly = cy + (726 - 500 + k * 44) * sc
        line = cover(np.abs(yy - ly) - 1.0) * (np.abs(xx - cx) <= 230 * sc)
        over(img, (0x9a, 0xa0, 0xaa), line.astype(np.float32) * 0.5)

def cd():
    img = np.zeros((h, w, 4), np.float32)
    x0, y0, x1, y1 = CASE
    case = rrect(x0, y0, x1, y1, 10)
    body(img, case, (0x1b, 0x1c, 0x1f), 0.05)
    # the spine: ribbed black plastic
    sp = np.maximum(rrect(x0, y0, SPINE_X, y1, 10), xx - SPINE_X)
    over(img, (0x10, 0x10, 0x12), cover(sp))
    for k in range(9):
        rx = x0 + 10 + k * 7.5
        over(img, (0x2c, 0x2d, 0x31), cover(np.abs(xx - rx) - 1.2) * cover(sp + 6) * 0.9)
    over(img, (0x3a, 0x3c, 0x41), cover(np.abs(xx - SPINE_X) - 1.5) * cover(case + 2))
    # the tray: the disc's well, the centre rosette, the four corner notches
    tx0, ty0, tx1, ty1 = SPINE_X + 6, y0 + 8, x1 - 8, y1 - 8
    over(img, (0x14, 0x15, 0x17), cover(rrect(tx0, ty0, tx1, ty1, 6)))
    over(img, (0x0c, 0x0c, 0x0e), cover(circle(DC[0], DC[1], DR + 14)) * 0.7)
    for (cx, cy) in ((tx0 + 30, ty0 + 26), (tx1 - 30, ty0 + 26), (tx0 + 30, ty1 - 26), (tx1 - 30, ty1 - 26)):
        over(img, (0x6a, 0x6d, 0x73), cover(rrect(cx - 24, cy - 18, cx + 24, cy + 18, 10)) * 0.55)
    disc(img, DC[0], DC[1], DR)
    sc = DR / 470.0
    T = lambda v, c: c + (v - 500) * sc
    ART['CD'] = dict(label=(DC[0] - DR, DC[1] - DR, DC[0] + DR, DC[1] + DR), band=None,
                     id=(T(250, DC[0]), T(160, DC[1]), T(750, DC[0]), T(262, DC[1])),
                     lines=(T(290, DC[0]), T(710, DC[0]), T(726, DC[1]), 3, 44 * sc))
    return finish(img)

def cd_gloss():
    """the clear lid of the jewel case, drawn over the disc or the cover"""
    img = np.zeros((h, w, 4), np.float32)
    x0, y0, x1, y1 = CASE
    lid = rrect(SPINE_X - 4, y0, x1, y1, 10)
    inside = cover(lid + 3)
    # a soft sheen across the lid, brighter at the top left, and a sharp diagonal reflection
    g = np.clip(1 - (xx - SPINE_X + (yy - y0) * 0.8) / 900, 0, 1) ** 2
    band = np.exp(-((xx - SPINE_X) * 0.8 - (yy - y0) * 0.35 - 470) ** 2 / (2 * 55 ** 2))
    a = inside * np.clip(0.10 * g + 0.10 * band, 0, 1)
    img[..., :3] = 1.0; img[..., 3] = a
    # the lid's edges: a light line inside, a dark one outside, and the hinge at the spine
    edge = cover(lid) * (1 - cover(lid + 3))
    img[..., 3] = np.maximum(img[..., 3], edge * 0.35)
    for (ya, yb) in ((y0 + 4, y0 + 46), (y1 - 46, y1 - 4)):
        hinge = cover(rrect(SPINE_X - 6, ya, SPINE_X + 14, yb, 4))
        img[..., 3] = np.maximum(img[..., 3], hinge * 0.28)
    return finish(img)

def zip_disk(colour, name):
    img = np.zeros((h, w, 4), np.float32)
    case = rrect(80, 52, 920, 948, 46)
    case = np.maximum(case, -rrect(390, 30, 610, 74, 10))          # the notch at the top
    body(img, case, colour)
    # grip ridges on both sides
    for i in range(6):
        for sx in (104, 878):
            over(img, tuple(v * 0.7 for v in colour), cover(rrect(sx, 640 + i * 26, sx + 18, 648 + i * 26, 3)))
    # the label
    lx0, ly0, lx1, ly1 = 140, 112, 860, 560
    label(img, lx0, ly0, lx1, ly1, (0x1d, 0x4f, 0x9c), 58, (175, 825, 410, 5, 34))
    # the raised band and the shutter at the bottom edge
    ridge = rrect(150, 600, 850, 640, 14)
    shadow(img, ridge, 0.3, 4, 2, 3)
    body(img, ridge, tuple(min(255, v * 1.12) for v in colour), 0.03)
    sh = rrect(330, 868, 670, 948, 8)
    shadow(img, sh, 0.35, 4, 0, -3)
    metal(img, sh, (0xb8, 0xbc, 0xc2), vertical=True)
    over(img, (0x5a, 0x5d, 0x62), cover(rrect(360, 900, 640, 912, 4)))
    # the reflective spot (the drive reads the disk type from it)
    over(img, (0xd8, 0xdc, 0xe2), cover(rrect(735, 760, 790, 815, 6)))
    over(img, (0xff, 0xff, 0xff), cover(rrect(740, 765, 765, 790, 4)) * 0.6)
    for cx in (210, 790):
        d = circle(cx, 880, 22)
        recess(img, d, tuple(v * 0.6 for v in colour))
    ART[name] = dict(label=(lx0, ly0, lx1, ly1), band=(lx0, ly0, lx1, ly0 + 58), id=(175, 186, 825, 280),
                     lines=(175, 825, 330, 5, 34))
    return finish(img)

def jaz():
    img = np.zeros((h, w, 4), np.float32)
    case = rrect(58, 70, 942, 930, 40)
    body(img, case, (0x34, 0x36, 0x3b))
    # bevelled top area and the grip lines
    over(img, (0x3e, 0x40, 0x46), cover(rrect(80, 92, 920, 580, 30)) * 0.8)
    for i in range(9):
        over(img, (0x26, 0x27, 0x2b), cover(rrect(96, 660 + i * 22, 250, 666 + i * 22, 3)))
        over(img, (0x26, 0x27, 0x2b), cover(rrect(750, 660 + i * 22, 904, 666 + i * 22, 3)))
    lx0, ly0, lx1, ly1 = 118, 128, 882, 548
    label(img, lx0, ly0, lx1, ly1, (0x0f, 0x2a, 0x5a), 58, (155, 845, 400, 4, 38))
    sh = rrect(300, 640, 700, 930, 10)
    shadow(img, sh, 0.4, 5, 2, 4)
    metal(img, sh, (0xa9, 0xad, 0xb4))
    over(img, (0x6a, 0x6d, 0x73), cover(rrect(330, 860, 670, 880, 6)))
    for i in range(5): over(img, (0x93, 0x97, 0x9d), cover(rrect(340, 690 + i * 30, 660, 698 + i * 30, 3)))
    ART['JAZ'] = dict(label=(lx0, ly0, lx1, ly1), band=(lx0, ly0, lx1, ly0 + 58), id=(155, 200, 845, 300),
                      lines=(155, 845, 330, 5, 38))
    return finish(img)

def syquest():
    img = np.zeros((h, w, 4), np.float32)
    case = rrect(30, 120, 970, 900, 24)
    body(img, case, (0x2e, 0x2a, 0x27), 0.05)
    # the clear window over the hub and the platter
    win = circle(500, 640, 210)
    recess(img, win, (0x22, 0x20, 0x1e))
    plat = circle(500, 640, 196)
    r = np.hypot(xx - 500, yy - 640); ang = np.arctan2(yy - 640, xx - 500)
    pc = 0.55 + 0.25 * (0.5 + 0.5 * np.cos(ang * 2 - 0.8)) ** 2 + 0.02 * np.sin(r * 0.7)
    over(img, np.dstack([pc * 0.92, pc * 0.83, pc * 0.70]), cover(plat) * 0.85)      # a brownish platter
    metal(img, circle(500, 640, 72), (0xc4, 0xc7, 0xcc), brushed=False)
    over(img, (0x50, 0x52, 0x56), cover(circle(500, 640, 18)))
    over(img, (255, 255, 255), cover(win) * (1 - cover(circle(470, 590, 150))) * 0.06)     # the plastic's shine
    lx0, ly0, lx1, ly1 = 80, 160, 920, 400
    label(img, lx0, ly0, lx1, ly1, (0x6e, 0x1f, 0x1f), 54, (115, 885, 345, 2, 34))
    door = rrect(140, 860, 860, 900, 8)
    metal(img, door, (0x9c, 0xa0, 0xa6), vertical=True)
    for cx in (110, 890):
        recess(img, rrect(cx - 40, 470, cx + 40, 820, 14), (0x25, 0x22, 0x20))
    ART['SYQUEST'] = dict(label=(lx0, ly0, lx1, ly1), band=(lx0, ly0, lx1, ly0 + 54), id=(115, 226, 885, 316),
                          lines=(115, 885, 350, 2, 34))
    return finish(img)

def mo():
    img = np.zeros((h, w, 4), np.float32)
    case = rrect(80, 40, 920, 960, 18)
    body(img, case, (0x4a, 0x4d, 0x53))
    rec = rrect(300, 38, 700, 548, 16)
    recess(img, rec, (0x3a, 0x3c, 0x41))
    sh = rrect(320, 38, 680, 530, 14)
    shadow(img, sh, 0.35, 5, 2, 4)
    metal(img, sh, (0xd2, 0xd5, 0xda))
    win = rrect(450, 92, 550, 470, 6)
    over(img, (0x2c, 0x2e, 0x32), cover(win))
    over(img, (0x80, 0x84, 0x8c), cover(win) * (1 - cover(win + 3)))
    for cx in (140, 860):
        over(img, (0x30, 0x32, 0x36), cover(rrect(cx - 26, 110, cx + 26, 140, 6)))
    lx0, ly0, lx1, ly1 = 150, 600, 850, 930
    label(img, lx0, ly0, lx1, ly1, (0x2b, 0x5d, 0x3e), 56, (185, 815, 790, 3, 40))
    ART['MO'] = dict(label=(lx0, ly0, lx1, ly1), band=(lx0, ly0, lx1, ly0 + 56), id=(185, 668, 815, 760),
                     lines=(185, 815, 790, 3, 40))
    return finish(img)

def P(v): return int(round(v * K))

def main():
    pics = [('HDD', hdd), ('CD', cd), ('ZIP100', lambda: zip_disk((0x2a, 0x3c, 0x63), 'ZIP100')),
            ('ZIP250', lambda: zip_disk((0x7f, 0x90, 0xa8), 'ZIP250')), ('JAZ', jaz), ('SYQUEST', syquest), ('MO', mo)]
    blobs = []
    gl = cd_gloss(); bio = io.BytesIO(); gl.save(bio, 'PNG', optimize=True); gloss = bio.getvalue()
    if os.environ.get('SCSI_PREVIEW'): gl.save(os.path.join(os.environ['SCSI_PREVIEW'], 'scsi_CD_GLOSS.png'))
    for name, fn in pics:
        im = fn()
        bio = io.BytesIO(); im.save(bio, 'PNG', optimize=True)
        blobs.append((name, bio.getvalue()))
        if os.environ.get('SCSI_PREVIEW'): im.save(os.path.join(os.environ['SCSI_PREVIEW'], 'scsi_%s.png' % name))
    with open(OUT, 'w') as f:
        f.write('// Generated by tools/make_scsi_art.py: pictures of the SCSI drives and media (PNG), %d x %d.\n' % (OUT_W, OUT_W))
        f.write('#pragma once\n#include <cstddef>\n\nconstexpr int SCSI_ART_W = %d, SCSI_ART_H = %d;\n\n' % (OUT_W, OUT_W))
        for name, b in blobs:
            f.write('static const unsigned char SCSI_%s_PNG[%d] = {\n' % (name, len(b)))
            for i in range(0, len(b), 24):
                f.write(''.join('%d,' % v for v in b[i:i + 24]) + '\n')
            f.write('};\n')
        f.write('\n// (picture pixels) the label (for a picture of a real one), the coloured band (x0 = -1: none),\n')
        f.write('// the place of the drive ID, the ruled lines (x0, x1, first baseline, count, spacing)\n')
        f.write('struct ScsiArt { const unsigned char *png; size_t size; int lab[4]; int band[4]; int id[4]; int lx0, lx1, ly0, ln; float ldy; bool round; };\n')
        f.write('static const ScsiArt SCSI_ART[] = {\n')
        for name, b in blobs:
            a = ART[name]
            band = a['band'] or (-1, -1, -1, -1)
            q = lambda t: ', '.join(str(P(v)) if v >= 0 else '-1' for v in t)
            lx0, lx1, ly0, n, dy = a['lines']
            f.write('    { SCSI_%s_PNG, sizeof SCSI_%s_PNG, { %s }, { %s }, { %s }, %d, %d, %d, %d, %.3ff, %s },\n'
                    % (name, name, q(a['label']), q(band), q(a['id']), P(lx0), P(lx1), P(ly0), n, dy * K, 'true' if name == 'CD' else 'false'))
        f.write('};\n')
        f.write('enum ScsiArtIndex { %s };\n' % ', '.join('SCSI_ART_%s' % n for n, _ in blobs))
        f.write('\n// the CD-ROM\'s jewel case: its clear lid (drawn over the disc or the cover), and the front insert\n')
        f.write('// (picture pixels), where a picture of the CD\'s cover goes\n')
        f.write('static const unsigned char SCSI_CD_GLOSS_PNG[%d] = {\n' % len(gloss))
        for i in range(0, len(gloss), 24): f.write(''.join('%d,' % v for v in gloss[i:i + 24]) + '\n')
        f.write('};\n')
        f.write('static const int SCSI_CD_COVER[4] = { %s };\n' % ', '.join(str(P(v)) for v in COVER))
    print('wrote', OUT, {k: len(v) for k, v in blobs})

if __name__ == '__main__':
    main()
