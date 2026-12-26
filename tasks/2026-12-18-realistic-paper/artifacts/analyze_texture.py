# Statistics of a paper texture photo: colour, grain strength by scale, flecks (dark specks) and fibres.
import sys, statistics as st
from PIL import Image, ImageFilter
path = sys.argv[1]; crop = tuple(map(int, sys.argv[2].split(','))) if len(sys.argv) > 2 else None
img = Image.open(path).convert('RGB')
W, H = img.size
# 1) bottom credit strip / watermark: per-row mean luminance outliers
g = img.convert('L')
rows = [st.mean(g.crop((0, y, W, y + 1)).get_flattened_data()) for y in range(H)]
med = st.median(rows)
odd = [y for y, v in enumerate(rows) if abs(v - med) > 25]
print(f'size {W}x{H}; row-luminance median {med:.1f}; rows deviating >25: {len(odd)}' + (f' (y {odd[0]}..{odd[-1]})' if odd else ''))
if crop: img = img.crop(crop); g = img.convert('L'); W, H = img.size; print('analysing crop', crop)
px = list(img.get_flattened_data()); L = list(g.get_flattened_data())
mean_rgb = tuple(st.mean(p[i] for p in px) for i in range(3))
print('mean colour #%02X%02X%02X' % tuple(round(v) for v in mean_rgb), f'lum mean {st.mean(L):.1f} sd {st.pstdev(L):.2f}')
# 2) grain by scale: sd of (image - blur(r)) for several radii, plus sd of blur(8) = large mottling
for r in (1, 3, 8):
    b = list(g.filter(ImageFilter.GaussianBlur(r)).get_flattened_data())
    print(f'  detail finer than r={r}: sd {st.pstdev([a - c for a, c in zip(L, b)]):.2f}')
b16 = list(g.filter(ImageFilter.GaussianBlur(16)).get_flattened_data())
print(f'  mottling (blur r=16) sd {st.pstdev(b16):.2f}')
# 3) flecks: pixels much darker than local background (blur 6), connected components
b6 = list(g.filter(ImageFilter.GaussianBlur(6)).get_flattened_data())
dark = [i for i, (a, c) in enumerate(zip(L, b6)) if a < c - 28]
light = [i for i, (a, c) in enumerate(zip(L, b6)) if a > c + 18]
print(f'  dark-fleck px {100*len(dark)/len(L):.2f}%  light-fibre px {100*len(light)/len(L):.2f}%')
ds = set(dark); seen = set(); sizes = []; elong = []
for i in dark:
    if i in seen: continue
    stack = [i]; seen.add(i); comp = []
    while stack:
        j = stack.pop(); comp.append(j); x, y = j % W, j // W
        for dx, dy in ((1,0),(-1,0),(0,1),(0,-1),(1,1),(-1,-1),(1,-1),(-1,1)):
            k = (y + dy) * W + x + dx
            if 0 <= x + dx < W and 0 <= y + dy < H and k in ds and k not in seen: seen.add(k); stack.append(k)
    xs = [j % W for j in comp]; ys = [j // W for j in comp]
    sizes.append(len(comp)); elong.append(max(max(xs) - min(xs), max(ys) - min(ys)) + 1)
area = W * H / 1e4
small = sum(1 for s in sizes if s <= 6); mid = sum(1 for s in sizes if 6 < s <= 40); big = sum(1 for s in sizes if s > 40)
fib = sum(1 for s, e in zip(sizes, elong) if e >= 8 and s / e < 3)
print(f'  dark components per 100x100px: specks(<=6px) {small/area:.1f}  flecks(7-40px) {mid/area:.1f}  big {big/area:.2f}  thin fibres(len>=8) {fib/area:.2f}')
if sizes: print(f'  component length px: median {st.median(elong)}  p90 {sorted(elong)[int(.9*len(elong))]}  max {max(elong)}')
# colour of dark flecks
if dark:
    fp = [px[i] for i in dark]; print('  fleck colour #%02X%02X%02X' % tuple(round(st.median(p[i] for p in fp)) for i in range(3)))
