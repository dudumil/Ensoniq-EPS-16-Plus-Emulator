#!/usr/bin/env python3
"""Generates src/panel_art.h: the printed legends of the rack front panel, as 4-bit alpha
bitmaps, for the SDL front end.

Usage: python3 tools/make_panel_art.py [path/to/FreeSans.ttf]

Positions are in "panel units": the coordinates of a 1870 x 515 front panel (rack ears
included), measured on a photo of an EPS-16 Plus rack. The front end scales them to the window.
Only the functional legends are drawn (button names, numbers, section names); logos and
the model name are left out.
"""
import sys, os
from PIL import Image, ImageDraw, ImageFont

FONT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', 'third_party', 'fonts', 'CYRVETIC.TTF')
LOCAL = os.path.exists(FONT)
if not LOCAL: FONT = '/usr/share/fonts/truetype/freefont/FreeSans.ttf'   # (the local font is not distributed)
SC = 0.8              # small capitals: the first letter of each word full size, the others SC
OUT = os.path.join(os.path.dirname(__file__), '..', 'src', 'panel_art.h')
RES = 2.25            # texels per panel unit (the window shows ~0.75 px per unit, so 3x)

# colour classes
GREY, YELLOW, BLUE, SMALL = 0, 1, 2, 3
# (text, x, y, size, colour, anchor)   x/y = centre of the text (anchor 'l': x = left edge)
L = []
# positions measured in pixels on the photo of the EPS-16 Plus rack (faceplate x 12..764, y 330..557)
def PU(px): return 178 + (px - 12) * 2.237
def PV(py): return 155 + (py - 330) * 2.237
# sizes as on the panel (checked against a photo of an EPS-16 Plus rack); letter-spaced titles get
# the width they have there (wid, panel units)
WID = {}
def lab(t, x, y, size=11, col=GREY, anchor='c', wid=None):
    L.append((t, PU(x), PV(y), size, col, anchor))
    if wid: WID[len(L) - 1] = wid

lab('SCSI ACTIVITY', 709.5, 345.5, 10)   # under the SCSI activity LED, over the floppy drive
lab('POWER', 48.5, 411, 13); lab('VOLUME', 85, 411, 13); lab('PHONES', 49, 486.5, 13)
cols = (133.5, 161, 188.5)
for r, (names, ny, ty) in enumerate(((('ENV 1', 'ENV 2', 'ENV 3'), 352, 372.5), (('PITCH', 'FILTER', 'AMP'), 384, 404),
                                     (('LFO', 'WAVE', 'LAYER'), 415.5, 436.5))):
    for k, x in enumerate(cols):
        lab(str(r * 3 + k + 1), x, ny - 0.5, 15)
        lab(names[k], x, ty + 1.5, 12.5)
lab('0', 161, 447, 15)
lab('SAMPLE', 133.5, 470, 12.5); lab('TRACK', 161, 470, 12.5); lab('EFFECT', 188.5, 470, 12.5)
lab('\u2022 SELECT', 192, 476.2, 11.5); lab('\u2022 BYPASS', 192, 481.6, 11.5)
lab('\u2190  PATCH SELECT  \u2192', 161, 494.3, 12.5)
lab('P A G E', 161, 530.5, 14, wid=48)
lab('D I G I T A L   S A M P L I N G   W O R K S T A T I O N', 335, 352, 14, wid=464)
for x, t in zip((270.50, 298.00, 325.50), ('LOAD', 'CMD', 'EDIT')): lab(t, x, 448.5, 12.5)
lab('INST', 380.50, 448.5, 12.5); lab('SEQ', 408.00, 441.8, 12.5); lab('SONG', 408.00, 448.5, 12.5)
lab('SYSTEM \u2022', 435.50, 441.8, 12.5); lab('MIDI', 435.50, 448.5, 12.5); lab('EFFECTS', 463.00, 448.5, 12.5)
lab('I N S T R U M E N T S  \u2022  T R A C K S', 367, 480, 12.5, wid=218)
for i in range(8): lab(str(i + 1), 270.5 + 27.5 * i, 530.5, 14)
lab('RECORD', 547.5, 351, 12.5); lab('STOP \u2022', 576, 344.2, 12.5); lab('CONT', 576, 351, 12.5); lab('PLAY', 604.5, 351, 12.5)
lab('S E Q U E N C E R', 576, 379.5, 14, wid=110)
lab('NO \u2022', 548, 490.2, 12.5); lab('CANCEL', 548, 497, 12.5)
lab('YES \u2022', 603, 490.2, 12.5); lab('ENTER', 603, 497, 12.5)
lab('D A T A   E N T R Y', 576.5, 530.5, 14, wid=115)

fonts = {}
def font(size):
    px = round(size * RES)
    if px not in fonts: fonts[px] = ImageFont.truetype(FONT, px)
    return fonts[px]

def pieces(t):
    """(character, scale) for small capitals. Letter-spaced legends ('P A G E') count a run of
    two or more spaces as the gap between words."""
    spaced = len(t) > 2 and all(t[i] == ' ' for i in range(1, len(t), 2) if t[i - 1] != ' ' and i + 1 < len(t) and t[i + 1] != ' ')
    out, start, run = [], True, 0
    for ch in t:
        if ch == ' ':
            run += 1
            if not spaced or run >= 2: start = True
            out.append((ch, 1.0)); continue
        run = 0
        letter = ch.isalpha()
        out.append((ch.upper(), SC if letter and not start else 1.0))
        if letter or ch.isdigit(): start = False
        else: start = True
    return out

alpha = bytearray()
entries = []
for li, (t, x, y, size, col, anchor) in enumerate(L):
    f = font(size)
    fs = ImageFont.truetype(FONT, round(size * RES * SC))
    _, rt, _, rb = f.getbbox('Ag')
    asc = f.getmetrics()[0]; asc_s = fs.getmetrics()[0]
    ps = pieces(t)
    track = None
    if li in WID:                      # letter-spaced: drop the spaces, spread the letters to the width
        words = [w.replace(' ', '') for w in t.split('  ')]
        ps = []
        for wi, w in enumerate(words):
            w = w.strip()
            if not w: continue
            if ps: ps.append(('\x00W', 0))
            for ci, (ch, k) in enumerate(pieces(w)):
                if ci: ps.append(('\x00L', 0))
                ps.append((ch, k))
        letters = sum((f if k == 1.0 else fs).getlength(ch) for ch, k in ps if not ch.startswith('\x00'))
        nl = sum(1 for ch, k in ps if ch == '\x00L'); nw = sum(1 for ch, k in ps if ch == '\x00W')
        track = max(0.0, (WID[li] * RES - letters) / max(1, nl + 3 * nw))
    total = sum((f if k == 1.0 else fs).getlength(ch) for ch, k in ps if not ch.startswith('\x00')) + size * RES * 3
    if track is not None: total = WID[li] * RES + size * RES * 3
    W0 = int(total) + 8; H0 = rb - rt + 6
    im = Image.new('L', (W0, H0), 0)
    d = ImageDraw.Draw(im)
    cx = 3.0
    for ch, k in ps:
        if ch == '\x00L': cx += track; continue
        if ch == '\x00W': cx += track * 3; continue
        ff = f if k == 1.0 else fs
        if ch == '\u2022':                 # the small square between two names (SEQ \u25aa SONG)
            q = size * RES * 0.22; yy = 3 - rt + asc * 0.55
            d.rectangle((cx + q * 0.6, yy - q / 2, cx + q * 1.6, yy + q / 2), fill=255)
            cx += q * 2.2; continue
        if ch in '\u2190\u2192':           # (arrows: not in Cyrvetica)
            ff = ImageFont.truetype('/usr/share/fonts/truetype/freefont/FreeSans.ttf', round(size * RES))
        d.text((cx, 3 - rt + (asc - (asc if k == 1.0 else asc_s))), ch, font=ff, fill=255, stroke_width=1, stroke_fill=255)
        cx += ff.getlength(ch)
    bb = im.getbbox() or (0, 0, 1, 1)
    im = im.crop((max(0, bb[0] - 1), 0, min(W0, bb[2] + 1), H0))
    w, h = im.size
    px = list(im.tobytes())
    if len(px) % 2: px.append(0)
    off = len(alpha)
    for i in range(0, len(px), 2):
        alpha.append((px[i] >> 4) | (px[i + 1] & 0xf0))
    pw, ph = w / RES, h / RES
    x0 = x - pw / 2 if anchor == 'c' else x
    y0 = y - ph / 2
    entries.append((x0, y0, pw, ph, w, h, col, off))

# the two lines under EFFECT start at its left edge, their dots one under the other
_ie = [i for i, l in enumerate(L) if l[0] == 'EFFECT'][0]
for i, l in enumerate(L):
    if l[0] in ('\u2022 SELECT', '\u2022 BYPASS'):
        x0, y0, pw, ph, w, h, col, off = entries[i]
        entries[i] = (entries[_ie][0], y0, pw, ph, w, h, col, off)

with open(OUT, 'w') as o:
    o.write('// Generated by tools/make_panel_art.py - do not edit.\n')
    o.write('// Front panel legends, typeset in ' + ('Cyrvetica (local build)' if LOCAL else 'GNU FreeSans') + ' as small capitals, as 4-bit alpha.\n')
    o.write('#pragma once\n#include <cstdint>\n\n')
    o.write('struct PanelLegend { float x, y, w, h; uint16_t tw, th; uint8_t colour; uint32_t offset; };\n')
    o.write('static const PanelLegend PANEL_LEGENDS[] = {\n')
    for (x0, y0, pw, ph, w, h, col, off), item in zip(entries, L):
        o.write('    { %.1ff, %.1ff, %.2ff, %.2ff, %d, %d, %d, %d },   // %s\n' % (x0, y0, pw, ph, w, h, col, off,
                item[0].encode('ascii', 'backslashreplace').decode()))
    o.write('};\n\nstatic const uint8_t PANEL_LEGEND_ALPHA[] = {\n')
    for i in range(0, len(alpha), 24):
        o.write('    ' + ','.join('%d' % v for v in alpha[i:i + 24]) + ',\n')
    o.write('};\n')
print('%d legends, %d bytes -> %s' % (len(entries), len(alpha), OUT))

# "OUTPUT EXPANDER" for the OEX-6 page, as printed on the box: a Helvetica bold in small capitals (GNU
# FreeSans Bold, a Helvetica-like face); 8-bit alpha, at about twice the drawn size
def oex_title(text, font_path, cap, sq=1.0, gap=0.0, small=None, stroke=0.0):
    """text drawn with capitals `cap` texels high, squeezed to `sq` of its width, `gap` x cap between the
    letters; small = the size of small capitals (lower case letters of `text` set as smaller capitals);
    stroke = extra weight (x cap). Cropped from the top of the capitals down to the ink's bottom."""
    f = ImageFont.truetype(font_path, 100)
    px = round(100 * cap / (f.getbbox('H', anchor='ls')[3] - f.getbbox('H', anchor='ls')[1]))
    big = ImageFont.truetype(font_path, px)
    sm = ImageFont.truetype(font_path, round(px * small)) if small else None
    sw = round(stroke * cap)
    W0 = int(sum(big.getlength(c) for c in text) + len(text) * (gap * cap / sq + sw) + px * 2)
    im = Image.new('L', (W0, px * 2), 0)
    d = ImageDraw.Draw(im); x = px // 2; base = px
    for ch in text:
        f2, c2 = (sm, ch.upper()) if (sm and ch.islower()) else (big, ch)
        d.text((x, base), c2, font=f2, fill=255, anchor='ls', stroke_width=sw, stroke_fill=255)
        x += f2.getlength(c2) + sw + (gap * cap / sq if ch != ' ' else 0)
    bb = im.getbbox()
    top = base - cap - sw
    im = im.crop((bb[0], top, bb[2], max(bb[3], base + 1)))
    if sq != 1: im = im.resize((max(2, round(im.width * sq)), im.height), Image.LANCZOS)
    path = os.path.join(os.path.dirname(__file__), '..', 'src', 'oex_title.h')
    with open(path, 'w') as o:
        o.write('// Generated by tools/make_panel_art.py - do not edit.\n')
        o.write('// "%s" for the OEX page, %s, 8-bit alpha, from the top of the capitals (OEX_TITLE_CAP rows down to\n' % (text, FACE_NAME))
        o.write('// the baseline) to the bottom of the ink.\n')
        o.write('#pragma once\n#include <cstdint>\n\n')
        o.write('static const int OEX_TITLE_W = %d, OEX_TITLE_H = %d, OEX_TITLE_CAP = %d;\n' % (im.width, im.height, base - top))
        o.write('static const uint8_t OEX_TITLE_ALPHA[] = {\n')
        b = im.tobytes()
        for i in range(0, len(b), 32): o.write('    ' + ','.join('%d' % v for v in b[i:i + 32]) + ',\n')
        o.write('};\n')
    print('OEX title %dx%d -> %s' % (im.width, im.height, path))
FACE_NAME = 'GNU FreeSans Bold, small capitals'
oex_title('Output Expander', '/usr/share/fonts/truetype/freefont/FreeSansBold.ttf', 96, 1.0, 0.03, 0.79)
