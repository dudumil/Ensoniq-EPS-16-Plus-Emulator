#!/usr/bin/env python3
"""Renders the 3.5" floppy disk pictures of the Floppy page (src/floppy_art.h).

  python3 tools/make_floppy_art.py            (FLOPPY_PREVIEW=<dir> also saves the PNGs there)

A clean, flat drawing with a little depth (soft edges, a slight light from the top left): dark
grey case with the cut corner, light grey shutter with its window, the recess behind the
shutter, the insertion arrow, the label (white paper, dotted lines, red band at the bottom) in
its dark recess, and the holes (see-through: transparent). Two pictures: double density (DD,
only the write-protect hole) and high density (HD, both holes). The emulator writes the disk ID
and the files on the label (the places are in FLOPPY_* below, in picture pixels).
All coordinates are in a 1000 x 1000 frame (the case spans 68..932) and scaled to the output.
"""
import io, os, numpy as np
from PIL import Image
from scipy import ndimage

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '..', 'src', 'floppy_art.h')

X0, X1 = 64, 936                      # the picture's crop of the frame (a little margin for the edge)
OUT_W = 560                           # output pixels
SS = 3
K = OUT_W / (X1 - X0)                 # output pixels per frame unit
w = h = OUT_W * SS
yy, xx = (np.mgrid[0:h, 0:w].astype(np.float32) / (K * SS)) + X0

def rrect(x0, y0, x1, y1, r):
    cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
    hx, hy = (x1 - x0) / 2 - r, (y1 - y0) / 2 - r
    qx, qy = np.abs(xx - cx) - hx, np.abs(yy - cy) - hy
    return np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) + np.minimum(np.maximum(qx, qy), 0) - r

AA = 0.6 / K                          # anti-aliasing width (frame units)
def cover(d):
    return np.clip(0.5 - d / AA, 0, 1)

def over(img, colour, a):
    a = a[..., None]
    img[..., :3] = img[..., :3] * (1 - a) + np.array(colour, np.float32) / 255 * a
    return img

def render(hd):
    img = np.zeros((h, w, 4), np.float32)
    # case: rounded rectangle with the cut top-right corner
    case = rrect(68, 68, 932, 932, 8)
    case = np.maximum(case, (xx - yy - (932 - 68 - 52)) / np.sqrt(2))
    holes = rrect(88, 843, 138, 881, 5)
    if hd:
        holes = np.minimum(holes, rrect(862, 843, 912, 881, 5))
    alpha = cover(case) * (1 - cover(holes))
    img[..., 3] = alpha
    img = over(img, (0x35, 0x35, 0x36), np.ones_like(alpha))
    # a soft light from the top left on the case, darker towards the bottom right
    shade = 1.0 + 0.05 * (1 - (xx + yy - 136) / 1728) - 0.02
    img[..., :3] *= shade[..., None]
    # edge: a thin lighter rim inside the outline, and a darker line at the very edge
    rim = cover(case + 3) * (1 - cover(case + 7))
    img = over(img, (0x4a, 0x4a, 0x4c), rim * 0.8)
    edge = cover(case) * (1 - cover(case + 2.2))
    img = over(img, (0x22, 0x22, 0x23), edge)
    # the hole edges (the slider of the write-protect hole is behind: not drawn, it is open)
    hrim = cover(holes - 4) * (1 - cover(holes))
    img = over(img, (0x1c, 0x1c, 0x1d), hrim)
    # recess behind the shutter (where it slides), left part
    rec = rrect(160, 66, 330, 360, 18)
    img = over(img, (0x2c, 0x2c, 0x2d), cover(rec))
    img = over(img, (0x26, 0x26, 0x27), cover(rec) * (1 - cover(rec + 3)))
    # shutter: light grey, rounded, with a faint vertical sheen, its window and edge
    sh = rrect(300, 66, 736, 360, 16)
    sheen = 0.99 + 0.015 * np.cos((xx - 300) / 436 * np.pi * 1.2)
    sc = np.dstack([np.full_like(xx, 0xd8 / 255), np.full_like(xx, 0xd8 / 255), np.full_like(xx, 0xda / 255)]) * sheen[..., None]
    a = cover(sh)[..., None]
    img[..., :3] = img[..., :3] * (1 - a) + sc * a
    img = over(img, (0xb8, 0xb8, 0xbb), cover(sh) * (1 - cover(sh + 3)))      # its edge
    img = over(img, (0xee, 0xee, 0xf0), cover(rrect(306, 66, 730, 74, 4)) * cover(sh) * 0.7)   # top highlight
    win = rrect(553, 110, 663, 340, 2)
    img = over(img, (0x33, 0x33, 0x35), cover(win))
    img = over(img, (0x22, 0x22, 0x24), cover(win) * (1 - cover(win + 3)))
    # shadow of the shutter on the case below it
    shd = ndimage.gaussian_filter(cover(rrect(300, 70, 736, 366, 16)), 4 * K * SS) * (1 - cover(sh)) * cover(rec + 1e3)
    img[..., :3] *= (1 - 0.25 * shd)[..., None]
    # insertion arrow: an outlined up arrow
    head = np.maximum((np.abs(xx - 112) * 2.9 - (yy - 103)) / 3.07, yy - 158)   # triangle 103..158, 19 wide each side
    stem = np.maximum(np.abs(xx - 114) - 4, np.maximum(158 - yy, yy - 184))
    arrow = np.minimum(head, stem)
    img = over(img, (0x1a, 0x1a, 0x1b), np.clip(1 - np.abs(arrow) / 1.6, 0, 1))
    # label recess and the label
    lrec = rrect(160, 425, 846, 932, 26)
    img = over(img, (0x1e, 0x1e, 0x1f), cover(lrec))
    lab = rrect(180, 437, 828, 928, 12)
    img = over(img, (0xff, 0xff, 0xff), cover(lab))
    # the paper's own shading: grey at the left and top edges (it is curled into the recess)
    img = over(img, (0xe4, 0xe4, 0xe6), cover(lab) * (1 - cover(rrect(190, 446, 828, 928, 8))) * 0.9)
    img = over(img, (0xf1, 0xf1, 0xf2), cover(lab) * (1 - cover(rrect(186, 441, 828, 928, 10))) * 0.6)
    # dotted red lines
    for ly in (604, 663, 722, 781):
        dash = ((xx - 237) % 12 < 7) & (xx >= 237) & (xx <= 775)
        line = cover(np.abs(yy - ly) - 1.2) * dash
        img = over(img, (0xe0, 0x10, 0x10), line.astype(np.float32))
    # red band at the bottom of the label
    band = np.maximum(lab, 853 - yy)
    img = over(img, (0xff, 0x00, 0x00), cover(band))
    img[..., :3] = np.clip(img[..., :3], 0, 1)
    out = img.reshape(OUT_W, SS, OUT_W, SS, 4)
    # average premultiplied
    rgb = (out[..., :3] * out[..., 3:]).mean((1, 3)); al = out[..., 3].mean((1, 3))
    rgb = rgb / np.maximum(al[..., None], 1e-6)
    res = np.dstack([rgb, al[..., None]])
    return Image.fromarray((np.clip(res, 0, 1) * 255 + 0.5).astype(np.uint8), 'RGBA')

def P(v): return int(round((v - X0) * K))

def main():
    blobs = {}
    for name, hd in (('DD', False), ('HD', True)):
        im = render(hd)
        bio = io.BytesIO(); im.save(bio, 'PNG', optimize=True)
        blobs[name] = bio.getvalue()
        if os.environ.get('FLOPPY_PREVIEW'): im.save(os.path.join(os.environ['FLOPPY_PREVIEW'], 'floppy_%s.png' % name))
    with open(OUT, 'w') as f:
        f.write('// Generated by tools/make_floppy_art.py: 3.5" floppy disk pictures (PNG), %d x %d.\n' % (OUT_W, OUT_W))
        f.write('#pragma once\n#include <cstddef>\n\n')
        f.write('constexpr int FLOPPY_W = %d, FLOPPY_H = %d;\n' % (OUT_W, OUT_W))
        f.write('// (picture pixels) the label: the whole paper (for a picture of a real label), the place of the\n')
        f.write('// disk ID, the dotted lines (baselines) and the red band\n')
        f.write('constexpr int FLOPPY_LABEL_X0 = %d, FLOPPY_LABEL_Y0 = %d, FLOPPY_LABEL_X1 = %d, FLOPPY_LABEL_Y1 = %d;\n' % (P(180), P(437), P(828), P(928)))
        f.write('constexpr int FLOPPY_ID_X0 = %d, FLOPPY_ID_Y0 = %d, FLOPPY_ID_X1 = %d, FLOPPY_ID_Y1 = %d;\n' % (P(237), P(470), P(775), P(585)))
        f.write('constexpr int FLOPPY_LINE_X0 = %d, FLOPPY_LINE_X1 = %d, FLOPPY_LINE_Y0 = %d, FLOPPY_LINE_N = 4;\n' % (P(237), P(775), P(604)))
        f.write('constexpr float FLOPPY_LINE_DY = %.3ff;\n' % (59 * K))
        f.write('constexpr int FLOPPY_BAND_Y0 = %d, FLOPPY_BAND_Y1 = %d;\n\n' % (P(853), P(928)))
        for name, b in blobs.items():
            f.write('static const unsigned char FLOPPY_%s_PNG[%d] = {\n' % (name, len(b)))
            for i in range(0, len(b), 24):
                f.write(''.join('%d,' % v for v in b[i:i + 24]) + '\n')
            f.write('};\n')
    print('wrote', OUT, {k: len(v) for k, v in blobs.items()})

if __name__ == '__main__':
    main()
