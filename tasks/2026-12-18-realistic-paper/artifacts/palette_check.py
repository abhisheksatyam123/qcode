# Contrast of the proposed QCode Paper (realistic) colours, using the panel colours sampled from the reference.
def lum(h):
    def ch(v):
        v /= 255
        return v / 12.92 if v <= 0.03928 else ((v + 0.055) / 1.055) ** 2.4
    r, g, b = (int(h[i:i + 2], 16) for i in (1, 3, 5))
    return 0.2126 * ch(r) + 0.7152 * ch(g) + 0.0722 * ch(b)
def cr(a, b):
    x, y = sorted((lum(a), lum(b)), reverse=True); return (x + 0.05) / (y + 0.05)
def mix(a, b, t):  # t of b into a
    pa = [int(a[i:i+2], 16) for i in (1, 3, 5)]; pb = [int(b[i:i+2], 16) for i in (1, 3, 5)]
    return '#' + ''.join(f'{round(x + (y - x) * t):02X}' for x, y in zip(pa, pb))
panels = {'main #F4F0E5': '#F4F0E5', 'sidebar #EBDDC3': '#EBDDC3', 'rail #E7D7BB': '#E7D7BB', 'active #DBCBB1': '#DBCBB1',
          'note #E3D1AE': '#E3D1AE', 'note-edge #CFAE7B': '#CFAE7B', 'grain-worst(main-7%)': mix('#F4F0E5', '#000000', 0.07)}
texts = {'ink #1E1A15': ('#1E1A15', 4.5), 'muted #5B5A53': ('#5B5A53', 4.5), 'muted2 #57524A': ('#57524A', 4.5)}
for tn, (tc, need) in texts.items():
    print(f'{tn:16s}', '  '.join(f'{pn.split()[0]} {cr(tc, pc):5.2f}' for pn, pc in panels.items()), f'(need {need})')
print('accent candidates (white text on accent and on accent+20% white; text-on-paper):')
for a in ['#CB6C59', '#B4432F', '#A93B28', '#B23A2A']:
    print(f'  {a}: white {cr("#FFFFFF", a):4.2f} / {cr("#FFFFFF", mix(a, "#FFFFFF", 0.2)):4.2f}   on main {cr(a, "#F4F0E5"):4.2f}  on sidebar {cr(a, "#EBDDC3"):4.2f}')
for n, c in [('accent2 #2B5C94', '#2B5C94'), ('success #4A7A44', '#4A7A44'), ('warning #8A6100', '#8A6100'), ('danger #B23A2A', '#B23A2A')]:
    print(f'  {n}: on main {cr(c, "#F4F0E5"):4.2f}  on sidebar {cr(c, "#EBDDC3"):4.2f}')
