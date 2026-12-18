#!/usr/bin/env python3
"""Generate the paper textures for the WebUI "paper" identity (html[data-ui="paper"]).

Writes CSS custom properties (inline SVG data URIs, no image files) into apps/webui/src/style.css
between the <generated:paper-textures> markers. Deterministic (fixed seeds).

Layers (all tile seamlessly):
  --paper-grain   fine grain            feTurbulence, high frequency
  --paper-tooth   surface relief        feTurbulence -> feDiffuseLighting (bump map)
  --paper-mottle  slow cloudiness       feTurbulence, very low frequency
  --paper-flecks  recycled-paper specks, flecks and short fibres (vector, wrapped at the tile edges)
  --torn-top / --torn-bottom            alpha masks for torn edges (repeat-x strips)
  --sketch-box / --sketch-pill          hand-drawn pencil outlines for border-image
  --pencil-v / --pencil-h               hand-drawn double pencil rules (repeat strips)
Texture statistics were matched to a photo of natural recycled paper (see tasks/2026-12-18-realistic-paper/).

  python3 scripts/gen_paper_textures.py            rewrite the block in style.css
  python3 scripts/gen_paper_textures.py --json P   print the layers as JSON (P = JSON overrides), for tuning
"""
import json, math, random, sys, urllib.parse
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CSS = ROOT / "apps" / "webui" / "src" / "style.css"
BEGIN = "/* <generated:paper-textures> from scripts/gen_paper_textures.py. Do not edit by hand. */\n"
END = "/* </generated:paper-textures> */\n"

# Tuned with tasks/2026-12-18-realistic-paper/artifacts/{render-paper.mjs,analyze_texture.py} against a recycled-paper
# photo: mean colour, grain at 1/3/8 px, mottling, speck/fleck/fibre counts and fibre lengths all within ~10%.
PARAMS = dict(
    grain_tile=180, grain_freq=0.9, grain_a=0.42, grain_b=-0.24,
    tooth_tile=256, tooth_freq=0.08, tooth_scale=1.2, tooth_a=0.9, tooth_b=0.79,
    mottle_tile=640, mottle_freq=0.007, mottle_a=0.25, mottle_b=-0.10,
    fleck_tile=420, specks=0.7, flecks=0.5, big=0.1, fibres=0.28, light_fibres=0.06,
    fibre_alpha=(0.6, 0.85), fibre_width=(0.8, 1.1), big_size=(4.5, 7.0, 2.2, 3.5), fibre_len=15,
    fleck_rgb=(120, 110, 92),
)


def data_uri(svg):
    return "url(\"data:image/svg+xml," + urllib.parse.quote(svg, safe="/:=' ,.()-#") .replace("#", "%23") + "\")"


def noise_svg(tile, body):
    return (f"<svg xmlns='http://www.w3.org/2000/svg' width='{tile}' height='{tile}'>"
            f"<filter id='f' x='0' y='0' width='100%' height='100%'>{body}</filter>"
            f"<rect width='100%' height='100%' filter='url(#f)'/></svg>")


def tint(rgb, a, b):
    r, g, bl = (c / 255 for c in rgb)
    return f"<feColorMatrix values='0 0 0 0 {r:.3f}  0 0 0 0 {g:.3f}  0 0 0 0 {bl:.3f}  {a} 0 0 0 {b}'/>"


def wrapped(tile, bbox, draw):
    """Draw an element and its copies shifted by one tile, so marks crossing an edge continue on the other side."""
    x0, y0, x1, y1 = bbox
    out = []
    for dx in (-tile, 0, tile):
        for dy in (-tile, 0, tile):
            if x1 + dx >= 0 and x0 + dx <= tile and y1 + dy >= 0 and y0 + dy <= tile:
                out.append(draw(dx, dy))
    return out


def flecks_svg(p):
    T = p["fleck_tile"]; rng = random.Random(1907); area = (T / 100) ** 2
    R, G, B = p["fleck_rgb"]; parts = []
    col = lambda a: f"rgba({R},{G},{B},{a:.2f})"
    for _ in range(round(p["specks"] * area)):                       # specks: 1-6 px
        x, y, r, a = rng.uniform(0, T), rng.uniform(0, T), rng.uniform(0.5, 1.2), rng.uniform(0.35, 0.65)
        parts += wrapped(T, (x - r, y - r, x + r, y + r),
                         lambda dx, dy, x=x, y=y, r=r, a=a: f"<circle cx='{x+dx:.1f}' cy='{y+dy:.1f}' r='{r:.2f}' fill='{col(a)}'/>")
    bx0, bx1, by0, by1 = p["big_size"]
    for n, (lo, hi, ylo, yhi) in ((p["flecks"], (1.4, 3.2, 0.6, 1.6)), (p["big"], (bx0, bx1, by0, by1))):  # irregular flecks
        for _ in range(round(n * area)):
            x, y = rng.uniform(0, T), rng.uniform(0, T)
            rx, ry = rng.uniform(lo, hi), rng.uniform(ylo, yhi); rot = rng.uniform(0, 180); a = rng.uniform(0.35, 0.6)
            parts += wrapped(T, (x - rx, y - rx, x + rx, y + rx),
                             lambda dx, dy, x=x, y=y, rx=rx, ry=ry, rot=rot, a=a:
                             f"<ellipse cx='{x+dx:.1f}' cy='{y+dy:.1f}' rx='{rx:.2f}' ry='{ry:.2f}' transform='rotate({rot:.0f} {x+dx:.1f} {y+dy:.1f})' fill='{col(a)}'/>")
    def fibre(length, width, colour):
        x, y = rng.uniform(0, T), rng.uniform(0, T); t = rng.uniform(0, math.pi)
        x2, y2 = x + length * math.cos(t), y + length * math.sin(t)
        bend = rng.uniform(-0.35, 0.35) * length
        cx, cy = (x + x2) / 2 - bend * math.sin(t), (y + y2) / 2 + bend * math.cos(t)
        bb = (min(x, x2, cx), min(y, y2, cy), max(x, x2, cx), max(y, y2, cy))
        return wrapped(T, bb, lambda dx, dy: f"<path d='M{x+dx:.1f} {y+dy:.1f}Q{cx+dx:.1f} {cy+dy:.1f} {x2+dx:.1f} {y2+dy:.1f}' "
                                             f"stroke='{colour}' stroke-width='{width:.2f}' fill='none' stroke-linecap='round'/>")
    for _ in range(round(p["fibres"] * area)):                       # short dark fibres, mostly 6-25 px
        parts += fibre(min(35, rng.lognormvariate(math.log(p["fibre_len"]), 0.45)), rng.uniform(*p["fibre_width"]), col(rng.uniform(*p["fibre_alpha"])))
    for _ in range(round(p["light_fibres"] * area)):                 # a few pale fibres
        parts += fibre(rng.uniform(14, 40), rng.uniform(0.8, 1.4), f"rgba(255,253,246,{rng.uniform(0.6, 0.9):.2f})")
    return f"<svg xmlns='http://www.w3.org/2000/svg' width='{T}' height='{T}'>{''.join(parts)}</svg>"


def periodic(rng, length, amp, terms=4):
    """Smooth random offset function that repeats every `length` (integer harmonics)."""
    h = [(k, rng.uniform(0, 2 * math.pi), amp * rng.uniform(0.4, 1.0) / k) for k in range(1, terms + 1)]
    return lambda s: sum(a * math.sin(2 * math.pi * k * s / length + ph) for k, ph, a in h)


def torn_svg(w, h, top, seed):
    rng = random.Random(seed); pts = []; x = 0.0
    while x < w:
        pts.append((x, rng.uniform(1.0, h - 2.5) if pts else h / 2)); x += rng.uniform(1.5, 4.5)
    pts.append((w, h / 2))
    edge = " ".join(f"{x:.1f},{y:.1f}" for x, y in pts)
    poly = f"{edge} {w},{h} 0,{h}" if top else f"0,0 {w},0 " + " ".join(f"{x:.1f},{h - y:.1f}" for x, y in reversed(pts))
    return f"<svg xmlns='http://www.w3.org/2000/svg' width='{w}' height='{h}'><polygon points='{poly}' fill='black'/></svg>"


def rounded_rect_points(x0, y0, x1, y1, r, step=3.0):
    """Points along a rounded rectangle, clockwise from the top-left straight edge, with outward normals."""
    pts = []
    def line(ax, ay, bx, by, nx, ny):
        n = max(2, int(math.hypot(bx - ax, by - ay) / step))
        for i in range(n):
            t = i / n; pts.append((ax + (bx - ax) * t, ay + (by - ay) * t, nx, ny))
    def arc(cx, cy, a0):
        n = max(3, int(r * math.pi / 2 / step))
        for i in range(n):
            a = math.radians(a0 + 90 * i / n); pts.append((cx + r * math.cos(a), cy + r * math.sin(a), math.cos(a), math.sin(a)))
    line(x0 + r, y0, x1 - r, y0, 0, -1); arc(x1 - r, y0 + r, -90)
    line(x1, y0 + r, x1, y1 - r, 1, 0); arc(x1 - r, y1 - r, 0)
    line(x1 - r, y1, x0 + r, y1, 0, 1); arc(x0 + r, y1 - r, 90)
    line(x0, y1 - r, x0, y0 + r, -1, 0); arc(x0 + r, y0 + r, 180)
    return pts


def sketch_svg(w, h, r, inset, seed, ink="#3B362F"):
    rng = random.Random(seed); strokes = []
    base = rounded_rect_points(inset, inset, w - inset, h - inset, r)
    n = len(base)
    for k, (op, sw, amp) in enumerate(((0.72, 1.15, 0.55), (0.38, 0.85, 0.9))):
        f = periodic(rng, n, amp); start = rng.randrange(n); over = rng.randint(2, 5)
        seq = [base[(start + i) % n] for i in range(n + over)]      # overshoot past the start, like a pen stroke
        d = "M" + " L".join(f"{x + nx * (f(i) + k * 0.6):.1f} {y + ny * (f(i) + k * 0.6):.1f}" for i, (x, y, nx, ny) in enumerate(seq))
        strokes.append(f"<path d='{d}' fill='none' stroke='{ink}' stroke-opacity='{op}' stroke-width='{sw}' stroke-linecap='round' stroke-linejoin='round'/>")
    return f"<svg xmlns='http://www.w3.org/2000/svg' width='{w}' height='{h}'>{''.join(strokes)}</svg>"


def pencil_svg(length, thick, vertical, seed, ink="#6E6046"):
    rng = random.Random(seed); lines = []
    for off, op, sw in ((thick * 0.38, 0.55, 0.9), (thick * 0.68, 0.32, 0.7)):
        f = periodic(rng, length, 0.35, terms=3); n = int(length / 4)
        pts = [(i * length / n, off + f(i * length / n)) for i in range(n + 1)]
        d = "M" + " L".join((f"{y:.2f} {x:.1f}" if vertical else f"{x:.1f} {y:.2f}") for x, y in pts)
        lines.append(f"<path d='{d}' fill='none' stroke='{ink}' stroke-opacity='{op}' stroke-width='{sw}'/>")
    w, h = (thick, length) if vertical else (length, thick)
    return f"<svg xmlns='http://www.w3.org/2000/svg' width='{w}' height='{h}'>{''.join(lines)}</svg>"


def layers(p):
    return {
        "paper-grain": data_uri(noise_svg(p["grain_tile"],
            f"<feTurbulence type='fractalNoise' baseFrequency='{p['grain_freq']}' numOctaves='2' seed='3' stitchTiles='stitch'/>"
            + tint((96, 84, 64), p["grain_a"], p["grain_b"]))),
        "paper-tooth": data_uri(noise_svg(p["tooth_tile"],
            f"<feTurbulence type='fractalNoise' baseFrequency='{p['tooth_freq']}' numOctaves='3' seed='7' stitchTiles='stitch'/>"
            f"<feDiffuseLighting surfaceScale='{p['tooth_scale']}' lighting-color='#fff'><feDistantLight azimuth='45' elevation='60'/></feDiffuseLighting>"
            f"<feColorMatrix values='0 0 0 0 .36  0 0 0 0 .30  0 0 0 0 .22  {-p['tooth_a']} 0 0 0 {p['tooth_b']}'/>")),
        "paper-mottle": data_uri(noise_svg(p["mottle_tile"],
            f"<feTurbulence type='fractalNoise' baseFrequency='{p['mottle_freq']}' numOctaves='3' seed='11' stitchTiles='stitch'/>"
            + tint((150, 130, 95), p["mottle_a"], p["mottle_b"]))),
        "paper-flecks": data_uri(flecks_svg(p)),
        "torn-top": data_uri(torn_svg(240, 12, True, 5)),
        "torn-bottom": data_uri(torn_svg(260, 12, False, 9)),
        "sketch-box": data_uri(sketch_svg(120, 84, 14, 2.5, 21)),
        "sketch-pill": data_uri(sketch_svg(84, 28, 12.5, 1.5, 33)),
        "pencil-v": data_uri(pencil_svg(300, 8, True, 41)),
        "pencil-h": data_uri(pencil_svg(300, 5, False, 43)),
    }


def css_block(p):
    lines = [BEGIN, 'html[data-ui="paper"] {\n']
    for k, v in layers(p).items():
        lines.append(f"  --{k}: {v};\n")
    lines += ["}\n", END]
    return "".join(lines)


def main():
    p = dict(PARAMS)
    if len(sys.argv) > 1 and sys.argv[1] == "--json":
        p.update(json.loads(sys.argv[2]) if len(sys.argv) > 2 else {})
        print(json.dumps(layers(p))); return
    css = CSS.read_text(encoding="utf-8")
    if BEGIN not in css or END not in css:
        sys.exit("style.css: no <generated:paper-textures> markers")
    a = css.index(BEGIN); b = css.index(END) + len(END)
    new = css[:a] + css_block(p) + css[b:]
    if new != css:
        CSS.write_text(new, encoding="utf-8"); print("wrote", CSS.relative_to(ROOT))
    else:
        print("paper textures up to date")


if __name__ == "__main__":
    main()
