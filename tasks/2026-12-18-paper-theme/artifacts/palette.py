# Contrast of each ink on the paper colour and on paper darkened 10% (worst grain spot).
def lum(h):
    def ch(v):
        v /= 255
        return v / 12.92 if v <= 0.03928 else ((v + 0.055) / 1.055) ** 2.4
    r, g, b = (int(h[i:i + 2], 16) for i in (1, 3, 5))
    return 0.2126 * ch(r) + 0.7152 * ch(g) + 0.0722 * ch(b)
def contrast(a, b):
    x, y = sorted((lum(a), lum(b)), reverse=True); return (x + 0.05) / (y + 0.05)
def darken(h, f):
    return '#' + ''.join(f'{int(int(h[i:i+2],16)*(1-f)):02X}' for i in (1, 3, 5))
paper = {"bg": "#F4ECD8", "surface": "#FAF5E8", "raised": "#EBE1C8"}
inks = {
 "text (iron-gall blue-black)": ("#1F2537", 4.5), "muted (faded ink)": ("#5C5546", 4.5),
 "prussian (headings)": ("#003153", 3.0), "royal blue": ("#1F4E9C", 3.0), "red ink": ("#A8231C", 3.0),
 "green ink": ("#2B6A3E", 3.0), "sepia": ("#704214", 3.0), "violet": ("#5E3A8C", 3.0),
 "pencil (comments)": ("#67645C", 4.5), "teal ink": ("#1C6470", 3.0), "ochre (warning)": ("#8A5A00", 3.0),
}
worst = darken(paper["bg"], 0.10)
print(f"paper bg {paper['bg']}  surface {paper['surface']}  raised {paper['raised']}  worst-grain {worst}")
for name, (c, need) in inks.items():
    vals = [contrast(c, p) for p in (*paper.values(), worst)]
    ok = "OK " if min(vals) >= need else "LOW"
    print(f"{ok} {name:28s} {c}  bg {vals[0]:5.2f}  surface {vals[1]:5.2f}  raised {vals[2]:5.2f}  worst {vals[3]:5.2f}  (need {need})")
