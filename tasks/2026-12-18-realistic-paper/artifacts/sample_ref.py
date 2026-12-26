# Median colour + texture stats of regions in the reference picture.
from PIL import Image, ImageStat
import statistics as st
img = Image.open('artifacts/ref/reference-0.jpg').convert('RGB')
def lum(p): return 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2]
def hexc(p): return '#%02X%02X%02X' % tuple(int(round(v)) for v in p)
def region(name, box, mode='median'):
    crop = img.crop(box); px = list(crop.getdata())
    if mode == 'dark':   # ink: mean of the darkest 3%
        px.sort(key=lum); sel = px[:max(1, len(px) * 3 // 100)]
    elif mode == 'red':  # saturated red pixels
        sel = [p for p in px if p[0] > 150 and p[0] - p[1] > 60] or px
    else:
        sel = px
    med = tuple(st.median(c[i] for c in sel) for i in range(3))
    L = [lum(p) for p in px]; mean = st.mean(L); sd = st.pstdev(L)
    dark = sum(1 for v in L if v < mean - 25) / len(L)
    print(f'{name:26s} {hexc(med)}  lum {lum(med):6.1f}  sd {sd:5.2f}  fibre-px {dark*100:5.2f}%')
    crop.save(f'artifacts/ref/crop-{name}.png')
region('main-bg', (700, 605, 1480, 665))
region('main-bg-low', (520, 860, 990, 905))
region('header-bg', (760, 170, 1220, 225))
region('sidebar-bg', (110, 460, 425, 1000))
region('rail-bg', (5, 390, 70, 840))
region('active-row', (290, 360, 350, 374))
region('note-centre', (720, 826, 1440, 842))
region('note-edge-top', (700, 680, 1480, 690))
region('input-bg', (1150, 940, 1185, 1000))
region('latest-chip', (1015, 872, 1030, 894))
region('text-ink', (490, 330, 545, 352), 'dark')
region('note-ink', (695, 705, 1100, 725), 'dark')
region('muted-path', (500, 205, 710, 220), 'dark')
region('sidebar-path', (105, 280, 325, 296), 'dark')
region('pill-ring', (1252, 176, 1356, 214), 'dark')
region('queue-btn', (1396, 1008, 1508, 1046), 'red')
region('stop-text', (1252, 1015, 1318, 1038), 'red')
region('green-dot', (108, 253, 123, 268))
region('orange-dot', (108, 324, 123, 339))
region('yellow-dot', (108, 396, 123, 411))
region('rail-sep', (74, 420, 84, 800), 'dark')
region('side-sep', (437, 420, 452, 800), 'dark')
