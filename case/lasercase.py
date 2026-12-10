"""Small helper for laser-cut cases: flat parts, sheets (SVG), collision check, preview.

All sizes in mm and nominal: no kerf compensation here, set the kerf offset in LightBurn."""
import math
import numpy as np
from PIL import Image, ImageDraw, ImageFont

BED = (358, 268)          # Creality Falcon A1 Pro


def rect(x0, y0, x1, y1, r=0):
    if r <= 0:
        return [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]
    p = []
    for cx, cy, a in ((x1 - r, y0 + r, -90), (x1 - r, y1 - r, 0), (x0 + r, y1 - r, 90), (x0 + r, y0 + r, 180)):
        for i in range(13):
            t = math.radians(a + i * 7.5)
            p.append((cx + r * math.cos(t), cy + r * math.sin(t)))
    return p


def circle(x, y, d, n=96):
    return [(x + d / 2 * math.cos(2 * math.pi * i / n), y + d / 2 * math.sin(2 * math.pi * i / n)) for i in range(n)]


def slot(x0, y0, x1, y1):
    """Long hole with round ends."""
    return rect(x0, y0, x1, y1, min(x1 - x0, y1 - y0) / 2 - 1e-4)


def edge(p0, p1, steps):
    """Straight edge p0->p1 of a counterclockwise outline (p1 itself is left out).
    steps: (a, b, d) from a to b along the edge, d > 0 a tab outwards, d < 0 a notch."""
    L = math.dist(p0, p1)
    ux, uy = (p1[0] - p0[0]) / L, (p1[1] - p0[1]) / L
    nx, ny = uy, -ux
    out = [p0]
    for a, b, d in sorted(steps):
        for t, e in ((a, 0), (a, d), (b, d), (b, 0)):
            out.append((p0[0] + ux * t + nx * e, p0[1] + uy * t + ny * e))
    clean = []
    for q in out:
        if not clean or math.dist(q, clean[-1]) > 1e-6:
            clean.append(q)
    if clean and math.dist(clean[-1], p1) < 1e-6:
        clean.pop()
    return clean


class Part:
    def __init__(self, name, outline, holes=(), at=None, t=3.0, color=(214, 178, 128), dummy=False):
        self.name, self.outline, self.holes = name, list(outline), [list(h) for h in holes]
        self.at, self.t, self.color, self.dummy = at, t, color, dummy   # at = (origin, U, V, N)

    def bbox(self):
        xs, ys = zip(*self.outline)
        return min(xs), min(ys), max(xs), max(ys)

    def mask(self, s=4):
        if not hasattr(self, '_m'):
            x0, y0, x1, y1 = self.bbox()
            im = Image.new('1', (int((x1 - x0) * s) + 3, int((y1 - y0) * s) + 3))
            d = ImageDraw.Draw(im)
            f = lambda P: [((x - x0) * s + 1, (y - y0) * s + 1) for x, y in P]
            d.polygon(f(self.outline), fill=1)
            for h in self.holes:
                d.polygon(f(h), fill=0)
            self._m = np.array(im)
        return self._m

    def contains(self, W, tol):
        """Which world points lie inside this part, at least tol below its faces."""
        O, U, V, N = (np.array(a, float) for a in self.at)
        R = W - O
        u, v, w = R @ U, R @ V, R @ N
        x0, y0, _, _ = self.bbox()
        m = self.mask()
        ok = (w > tol) & (w < self.t - tol)
        for du in (-tol, 0, tol):           # also tol away from every edge
            for dv in (-tol, 0, tol):
                i = np.round((v + dv - y0) * 4 + 1).astype(int)
                j = np.round((u + du - x0) * 4 + 1).astype(int)
                ins = (i >= 0) & (j >= 0) & (i < m.shape[0]) & (j < m.shape[1])
                r = np.zeros(len(W), bool)
                r[ins] = m[i[ins], j[ins]]
                ok &= r
        return ok

    def points(self, step=0.75, faces=False):
        x0, y0, x1, y1 = self.bbox()
        O, U, V, N = (np.array(a, float) for a in self.at)
        u, v = np.meshgrid(np.arange(x0, x1, step) + step / 2, np.arange(y0, y1, step) + step / 2)
        u, v = u.ravel(), v.ravel()
        m = self.mask()
        i = np.clip(np.round((v - y0) * 4 + 1).astype(int), 0, m.shape[0] - 1)
        j = np.clip(np.round((u - x0) * 4 + 1).astype(int), 0, m.shape[1] - 1)
        k = m[i, j]
        u, v = u[k], v[k]
        ws = np.arange(step / 2, self.t, step)
        W = [O + np.outer(u, U) + np.outer(v, V) + w * N for w in ws]
        return np.concatenate(W)


def collisions(parts, tol=0.3, shift=None):
    """Pairs of parts that share volume. shift = {name: (dx,dy,dz)} moves parts for the check."""
    bad = []
    P = {p.name: p.points() + np.array((shift or {}).get(p.name, (0, 0, 0))) for p in parts}
    for a in parts:
        for b in parts:
            if a is b or (shift and (a.name in shift) == (b.name in shift)):
                continue
            W = P[a.name] - np.array((shift or {}).get(b.name, (0, 0, 0)))
            n = int(b.contains(W, tol).sum())
            if n:
                bad.append((a.name, b.name, n, np.round(W[b.contains(W, tol)].mean(0), 1).tolist()))
    return bad


# ---------------------------------------------------------------- sheets

def rot(P):
    return [(-y, x) for x, y in P]


class Sheet:
    def __init__(self, name):
        self.name, self.items = name, []

    def add(self, part, x, y, turn=False):
        """Put the part's lower left corner at x, y."""
        C = [part.outline] + part.holes
        if turn:
            C = [rot(c) for c in C]
        x0 = min(p[0] for p in C[0]); y0 = min(p[1] for p in C[0])
        self.items.append((part, [[(px - x0 + x, py - y0 + y) for px, py in c] for c in C]))
        return self

    def size(self):
        P = [p for _, C in self.items for p in C[0]]
        return max(p[0] for p in P), max(p[1] for p in P)

    def check(self, gap=1.5):
        """Parts must not touch each other and must fit on the bed."""
        w, h = self.size()
        assert w <= BED[0] - 2 and h <= BED[1] - 2, (self.name, w, h)
        s, W, H = 4, int(BED[0] * 4), int(BED[1] * 4)
        used = np.zeros((H, W), bool)
        from PIL import ImageFilter
        for part, C in self.items:
            im = Image.new('L', (W, H)); d = ImageDraw.Draw(im)
            d.polygon([(x * s, y * s) for x, y in C[0]], fill=255)
            for h_ in C[1:]:
                d.polygon([(x * s, y * s) for x, y in h_], fill=0)
            m = np.array(im) > 0
            fat = np.array(im.filter(ImageFilter.MaxFilter(int(gap * s) | 1))) > 0
            assert not (fat & used).any(), f'{self.name}: {part.name} too close to another part'
            used |= m

    def svg(self, path):
        w, h = self.size()
        w, h = math.ceil(w + 2), math.ceil(h + 2)
        C = [c for _, cs in self.items for c in cs]

        def inside(q, P):
            r = False
            for (x1, y1), (x2, y2) in zip(P, P[1:] + P[:1]):
                if (y1 > q[1]) != (y2 > q[1]) and q[0] < (x2 - x1) * (q[1] - y1) / (y2 - y1) + x1:
                    r = not r
            return r
        depth = [sum(inside(c[0], o) for o in C if o is not c) for c in C]
        out = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}mm" height="{h}mm" viewBox="0 0 {w} {h}">']
        for _, c in sorted(zip(depth, C), key=lambda t: -t[0]):       # innermost contours first
            d = 'M' + 'L'.join(f'{x:.3f},{h - y:.3f}' for x, y in c) + 'Z'
            out.append(f'<path d="{d}" fill="none" stroke="#ff0000" stroke-width="0.1"/>')
        out.append('</svg>')
        open(path, 'w', encoding='utf-8').write('\n'.join(out))


def font(s):
    try:
        return ImageFont.truetype('arial.ttf', s)
    except OSError:
        return ImageFont.load_default()


def sheet_overview(sheets, path, s=3):
    ims = []
    for sh in sheets:
        w, h = sh.size()
        W, H = int((w + 6) * s), int((h + 16) * s)
        im = Image.new('RGB', (W, H), 'white'); d = ImageDraw.Draw(im)
        f = lambda P: [((x + 2) * s, H - (y + 2) * s) for x, y in P]
        for part, C in sh.items:
            d.polygon(f(C[0]), fill=(238, 216, 180), outline=(170, 0, 0))
            for c in C[1:]:
                d.polygon(f(c), fill='white', outline=(170, 0, 0))
        for part, C in sh.items:
            x0 = min(p[0] for p in C[0]); x1 = max(p[0] for p in C[0])
            y0 = min(p[1] for p in C[0]); y1 = max(p[1] for p in C[0])
            big = len(C) > 1 and max((max(p[0] for p in c) - min(p[0] for p in c)) for c in C[1:]) > 0.35 * (x1 - x0) and (y1 - y0) > 100
            pos = ((x0 + x1) / 2 + 2, (y1 - 6 if big else (y0 + y1) / 2) + 2)
            d.text((pos[0] * s, H - pos[1] * s), part.name, fill=(0, 0, 90), font=font(22 if x1 - x0 > 60 else 15), anchor='mm')
        d.text((8, 6), f'{sh.name}   {w:.0f} x {h:.0f} mm', fill='black', font=font(28))
        ims.append(im)
    cols = 2
    cw = max(i.width for i in ims) + 20
    rows = [ims[i:i + cols] for i in range(0, len(ims), cols)]
    H = sum(max(i.height for i in r) + 20 for r in rows)
    out = Image.new('RGB', (cw * cols, H), 'white')
    y = 0
    for r in rows:
        for k, i in enumerate(r):
            out.paste(i, (k * cw, y))
        y += max(i.height for i in r) + 20
    out.save(path)


# ---------------------------------------------------------------- 3D preview

def render(parts, path, eye, up, size=(1100, 850), step=0.3, explode=None, mirror=False):
    """Orthographic picture: dense surface points into a z-buffer, shaded by the face normal.
    mirror: for a left-handed world (x right, y up, z away from the viewer)."""
    eye = np.array(eye, float); eye /= np.linalg.norm(eye)
    r = np.cross(up, eye); r /= np.linalg.norm(r)
    u = np.cross(eye, r)
    light = eye + 0.5 * u - 0.5 * r; light /= np.linalg.norm(light)
    if mirror:
        r = -r
    Pts, Col = [], []
    for p in parts:
        O, U, V, N = (np.array(a, float) for a in p.at)
        O = O + np.array((explode or {}).get(p.name, (0, 0, 0)), float)
        x0, y0, x1, y1 = p.bbox(); m = p.mask()
        a, b = np.meshgrid(np.arange(x0, x1, step), np.arange(y0, y1, step)); a, b = a.ravel(), b.ravel()
        i = np.clip(np.round((b - y0) * 4 + 1).astype(int), 0, m.shape[0] - 1)
        j = np.clip(np.round((a - x0) * 4 + 1).astype(int), 0, m.shape[1] - 1)
        k = m[i, j]; a, b = a[k], b[k]
        for w, n in ((0, -N), (p.t, N)):
            if n @ eye > 0:
                Pts.append(O + np.outer(a, U) + np.outer(b, V) + w * N)
                Col.append(np.tile(np.array(p.color) * (0.45 + 0.55 * max(0, n @ light)), (len(a), 1)))
        for c in [p.outline] + p.holes:
            hole = c is not p.outline
            area = sum(x1_ * y2_ - x2_ * y1_ for (x1_, y1_), (x2_, y2_) in zip(c, c[1:] + c[:1]))
            for (ax, ay), (bx, by) in zip(c, c[1:] + c[:1]):
                L = math.hypot(bx - ax, by - ay)
                if L < 1e-9:
                    continue
                sg = (1 if area > 0 else -1) * (-1 if hole else 1)
                n = sg * ((by - ay) / L * U - (bx - ax) / L * V)
                if n @ eye <= 0:
                    continue
                t = np.arange(0, L, step) / L; ws = np.arange(0, p.t, step)
                T, WW = np.meshgrid(t, ws); T, WW = T.ravel(), WW.ravel()
                Pts.append(O + np.outer(ax + T * (bx - ax), U) + np.outer(ay + T * (by - ay), V) + np.outer(WW, N))
                base = np.array(p.color) * (1 if p.dummy else 0.62)       # burnt edges
                Col.append(np.tile(base * (0.45 + 0.55 * max(0, n @ light)), (len(T), 1)))
    P = np.concatenate(Pts); C = np.concatenate(Col)
    X, Y, D = P @ r, P @ u, P @ eye
    sc = min((size[0] - 60) / np.ptp(X), (size[1] - 60) / np.ptp(Y), 0.95 * 2 / step)
    ix = ((X - (X.max() + X.min()) / 2) * sc + size[0] / 2).astype(int)
    iy = (size[1] / 2 - (Y - (Y.max() + Y.min()) / 2) * sc).astype(int)
    img = np.full((size[1] + 4, size[0] + 4, 3), 248, float); z = np.full(img.shape[:2], -1e9)
    o = np.argsort(D, kind='stable')
    n = int(math.ceil(sc * step)) + 1
    for dx in range(n):
        for dy in range(n):
            zz = np.full(z.shape, -1e9); cc = np.zeros_like(img)
            yy, xx = np.clip(iy[o] + dy, 0, size[1] + 3), np.clip(ix[o] + dx, 0, size[0] + 3)
            zz[yy, xx] = D[o]; cc[yy, xx] = C[o]
            k = zz > z + 0.01
            z[k] = zz[k]; img[k] = cc[k]
    e = (np.abs(np.diff(z, axis=0, prepend=z[:1])) > 2.2) | (np.abs(np.diff(z, axis=1, prepend=z[:, :1])) > 2.2)
    img[e] *= 0.55
    Image.fromarray(np.clip(img, 0, 255).astype('uint8')[:size[1], :size[0]]).save(path)


# ---------------------------------------------------------------- paper templates

def paper(pages, path, dpi=300):
    """A4 landscape PDF at 1:1 to lay the real parts on. pages: [(title, [(part, x, y), ...]), ...] in mm."""
    s = dpi / 25.4
    ims = []
    for title, items in pages:
        W, H = round(297 * s), round(210 * s)
        im = Image.new('L', (W, H), 255); d = ImageDraw.Draw(im)
        for part, x, y in items:
            x0, y0, _, _ = part.bbox()
            for c in [part.outline] + part.holes:
                P = [((px - x0 + x) * s, H - (py - y0 + y) * s) for px, py in c]
                d.line(P + P[:1], fill=0, width=2)
            bx = part.bbox()
            d.text(((x + 2) * s, H - (y + 1) * s), part.name, fill=110, font=font(26), anchor='lb')
        d.text((10 * s, 4 * s), title + '   1:1, print at 100 % ("actual size"); the bar must be 100 mm long', fill=0, font=font(34))
        bx, by = 180 * s, 12 * s
        d.line([(bx, by), (bx + 100 * s, by)], fill=0, width=3)
        for k in range(11):
            d.line([(bx + k * 10 * s, by - (12 if k % 10 else 24)), (bx + k * 10 * s, by + 12)], fill=0, width=2)
        ims.append(im)
    try:
        ims[0].save(path, save_all=True, append_images=ims[1:], resolution=dpi)
    except PermissionError:                        # still open in a viewer
        path = path.replace('.pdf', '-new.pdf')
        ims[0].save(path, save_all=True, append_images=ims[1:], resolution=dpi)
    print('paper template:', path)
