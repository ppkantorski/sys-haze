# sys-haze notification icon: a flat blue rounded tile with a white USB symbol.
# One shade of blue, no gradient, highlight or shadow. Rendered at 8x and box-filtered to
# 128 x 128, colour from coverage (no dark fringe at the tile's edge).
import sys
from PIL import Image, ImageDraw

N = 128
S = 8
W = N * S
BLUE = (0, 122, 255)        # one shade, close to the system accent blue
WHITE = (255, 255, 255)

def p(x, y, scale=0.94, cx=256, cy=256):
    # 512-unit design grid, scaled around the centre, to the supersampled canvas
    return ((cx + (x - cx) * scale) * W / 512, (cy + (y - cy) * scale) * W / 512)

def u(v, scale=0.94):
    return v * scale * W / 512

def tile_mask():
    m = Image.new('L', (W, W), 0)
    ImageDraw.Draw(m).rounded_rectangle([0, 0, W - 1, W - 1], radius=int(W * 0.225), fill=255)
    return m

def symbol_mask():
    m = Image.new('L', (W, W), 0)
    d = ImageDraw.Draw(m)
    sw = u(26)                       # one stroke width everywhere

    def dot(x, y, r):
        X, Y = p(x, y); R = u(r)
        d.ellipse([X - R, Y - R, X + R, Y + R], fill=255)

    def seg(a, b):
        d.line([p(*a), p(*b)], fill=255, width=int(round(sw)))
        dot(*a, 13); dot(*b, 13)     # round caps and joins

    cx = 256
    # Layout, centred on the grid: arrow 74..150, base circle at 398
    # stem
    seg((cx, 140), (cx, 372))
    # arrowhead
    d.polygon([p(cx, 70), p(cx - 46, 150), p(cx + 46, 150)], fill=255)
    # left arm: from the stem, up-left, then straight up to a circle
    seg((cx, 322), (168, 262))
    seg((168, 262), (168, 214))
    dot(168, 194, 30)
    # right arm: from the stem, up-right, then straight up to a square
    seg((cx, 286), (344, 226))
    seg((344, 226), (344, 186))
    X, Y = p(344, 164); H = u(27)
    d.rectangle([X - H, Y - H, X + H, Y + H], fill=255)
    # base
    dot(cx, 396, 40)
    return m

def build():
    t = tile_mask().resize((N, N), Image.BOX)
    s = symbol_mask().resize((N, N), Image.BOX)
    out = Image.new('RGBA', (N, N))
    tp, sp, op = t.load(), s.load(), out.load()
    for y in range(N):
        for x in range(N):
            a = tp[x, y]
            if a == 0:
                op[x, y] = BLUE + (0,)
                continue
            f = min(1.0, sp[x, y] / a)
            c = tuple(int(round(BLUE[i] + (WHITE[i] - BLUE[i]) * f)) for i in range(3))
            op[x, y] = c + (a,)
    return out

def runs(img):
    px = list(img.getdata())
    out = []
    i = 0
    while i < len(px):
        j = i
        while j < len(px) and j - i < 255 and px[j] == px[i]:
            j += 1
        out.append((j - i,) + px[i])
        i = j
    return out

if __name__ == '__main__':
    outdir = sys.argv[1]
    img = build()
    img.save(f'{outdir}/sys-haze-usb-icon.png')
    with open(f'{outdir}/SysHaze.rgba', 'wb') as f:
        f.write(img.tobytes())
    # previews on a dark background: 3x, and at notification size (~50 px)
    bg = Image.new('RGBA', (N * 3 + 40, N * 3 + 40), (30, 30, 30, 255))
    bg.alpha_composite(img.resize((N * 3, N * 3), Image.NEAREST), (20, 20))
    small = img.resize((50, 50), Image.LANCZOS)
    bg2 = Image.new('RGBA', (90, 90), (30, 30, 30, 255)); bg2.alpha_composite(small, (20, 20))
    prev = Image.new('RGBA', (bg.width + 290, bg.height), (30, 30, 30, 255))
    prev.alpha_composite(bg, (0, 0)); prev.alpha_composite(bg2.resize((270, 270), Image.NEAREST), (bg.width + 10, 60))
    prev.save(f'{outdir}/preview.png')
    r = runs(img)
    flat = [v for run in r for v in run]
    lines = []
    for k in range(0, len(flat), 20):
        lines.append('        ' + ', '.join(f'0x{v:02x}' for v in flat[k:k + 20]) + ',')
    with open(f'{outdir}/runs.inc', 'w') as f:
        f.write('\n'.join(lines) + '\n')
    print(len(r), 'runs,', len(flat), 'bytes')
