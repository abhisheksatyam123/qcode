import re,sys,collections
P16=['000000','cd0000','00cd00','cdcd00','0000ee','cd00cd','00cdcd','e5e5e5','7f7f7f','ff0000','00ff00','ffff00','5c5cff','ff00ff','00ffff','ffffff']
def lum(c):
    def ch(v):
        v/=255; return v/12.92 if v<=0.03928 else ((v+0.055)/1.055)**2.4
    r,g,b=c; return 0.2126*ch(r)+0.7152*ch(g)+0.0722*ch(b)
def cr(a,b):
    x,y=sorted((lum(a),lum(b)),reverse=True); return (x+.05)/(y+.05)
hx=lambda h:tuple(int(h[i:i+2],16) for i in (0,2,4))
DFG,DBG=(0xD0,0xD0,0xD0),(0x1C,0x1C,0x1C)
def cells(path):
    out=[]
    fg=bg=None; dim=False   # tmux capture-pane -e carries attributes across lines
    for y,line in enumerate(open(path,encoding='utf-8').read().split('\n')):
        x=0
        for part in re.split(r'(\x1b\[[0-9;]*m)',line):
            m=re.fullmatch(r'\x1b\[([0-9;]*)m',part)
            if m:
                a=[int(v) for v in m.group(1).split(';')] if m.group(1) else [0]; i=0
                while i<len(a):
                    v=a[i]
                    if v==0: fg=bg=None; dim=False
                    elif v==2: dim=True
                    elif v==22: dim=False
                    elif v==39: fg=None
                    elif v==49: bg=None
                    elif 30<=v<=37: fg=hx(P16[v-30])
                    elif 90<=v<=97: fg=hx(P16[v-82])
                    elif 40<=v<=47: bg=hx(P16[v-40])
                    elif v in(38,48) and i+1<len(a) and a[i+1]==2:
                        c=tuple(a[i+2:i+5]); fg=c if v==38 else fg; bg=c if v==48 else bg; i+=4
                    i+=1
                continue
            for chx in part:
                out.append((y,x,chx,fg,bg,dim)); x+=1
    return out
for path in sys.argv[1:]:
    cs=cells(path)
    holes=[c for c in cs if c[4] is None]
    low=collections.Counter()
    for y,x,ch,fg,bg,dim in cs:
        if ch.isspace(): continue
        f=fg or DFG; b=bg or DBG
        if cr(f,b)<3.0: low[('%02X%02X%02X'%f,'%02X%02X%02X'%b, 'dim' if dim else '')]+=1
    print(path.split('/')[-1], 'cells', len(cs), '| unpainted bg cells', len(holes), '| text <3:1:', dict(low.most_common(6)) or 'none')
