"""Builds the paper texture layers as inline SVG data URIs (CSS custom properties).
Technique (see research.md): feTurbulence + stitchTiles for seamless noise, feDiffuseLighting for fibre relief,
feColorMatrix to turn noise into low-alpha brown 'paper' marks that sit over the paper colour."""
import sys, urllib.parse

def svg(w, h, body):
    s = (f"<svg xmlns='http://www.w3.org/2000/svg' width='{w}' height='{h}'>"
         f"<filter id='f' x='0' y='0' width='100%' height='100%'>{body}</filter>"
         f"<rect width='100%' height='100%' filter='url(#f)'/></svg>")
    return "url(\"data:image/svg+xml," + urllib.parse.quote(s, safe="/:=' ,.()-") + "\")"

def layers(k):
    # k: dict of tunables
    fibres = svg(k['fw'], k['fw'],
        f"<feTurbulence type='fractalNoise' baseFrequency='{k['ff']}' numOctaves='4' seed='7' stitchTiles='stitch'/>"
        f"<feDiffuseLighting surfaceScale='{k['fs']}' lighting-color='#fff'><feDistantLight azimuth='45' elevation='{k['fe']}'/></feDiffuseLighting>"
        # shadows of the relief -> brown with alpha; lit areas -> transparent
        f"<feColorMatrix values='0 0 0 0 .36  0 0 0 0 .27  0 0 0 0 .16  {-k['fa']} 0 0 0 {k['fb']}'/>")
    grain = svg(k['gw'], k['gw'],
        f"<feTurbulence type='fractalNoise' baseFrequency='{k['gf']}' numOctaves='2' seed='3' stitchTiles='stitch'/>"
        f"<feColorMatrix values='0 0 0 0 .30  0 0 0 0 .22  0 0 0 0 .13  {k['ga']} 0 0 0 {k['gb']}'/>")
    mottle = svg(k['mw'], k['mw'],
        f"<feTurbulence type='fractalNoise' baseFrequency='{k['mf']}' numOctaves='3' seed='11' stitchTiles='stitch'/>"
        f"<feColorMatrix values='0 0 0 0 .55  0 0 0 0 .42  0 0 0 0 .22  {k['ma']} 0 0 0 {k['mb']}'/>")
    return {'fibres': fibres, 'grain': grain, 'mottle': mottle}

# Tuned with texture-stats.mjs: blank paper mean darkening ~2%, 99% of pixels within 7%, no tile seams.
DEFAULT = dict(fw=256, ff=0.045, fs=1.4, fe=62, fa=1.5, fb=1.31,
               gw=180, gf=0.85, ga=0.5, gb=-0.28,
               mw=640, mf=0.006, ma=0.36, mb=-0.15)

if __name__ == '__main__':
    import json
    k = dict(DEFAULT); k.update(json.loads(sys.argv[1]) if len(sys.argv) > 1 else {})
    print(json.dumps(layers(k)))
