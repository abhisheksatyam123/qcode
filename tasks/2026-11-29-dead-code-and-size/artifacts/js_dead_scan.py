#!/usr/bin/env python3
"""List exports / top-level functions in apps/webui/src that nothing in src/ uses.

A name counts as used if it appears as a whole word anywhere in src/*.js or
index.html other than its own definition line (tests are reported separately,
because a test-only use is still dead in the product).
"""
import os, re, sys, collections
SRC = sys.argv[1] if len(sys.argv) > 1 else 'src'
TEST = os.path.join(os.path.dirname(SRC.rstrip('/')) or '.', 'test')
mods = sorted(f for f in os.listdir(SRC) if f.endswith('.js') and not f.startswith('vendor-'))
text = {f: open(os.path.join(SRC, f), encoding='utf-8').read() for f in mods}
html = open(os.path.join(SRC, 'index.html'), encoding='utf-8').read()
tests = ''.join(open(os.path.join(TEST, t), encoding='utf-8').read() for t in os.listdir(TEST) if t.endswith('.js')) if os.path.isdir(TEST) else ''
defs = []
for f, s in text.items():
    for m in re.finditer(r'^export\s+(?:async\s+)?(?:function\*?|const|let|class)\s+([A-Za-z_$][\w$]*)', s, re.M):
        defs.append((f, m.group(1), 'export', s.count('\n', 0, m.start()) + 1))
    for m in re.finditer(r'^(?:async\s+)?function\s+([A-Za-z_$][\w$]*)', s, re.M):
        defs.append((f, m.group(1), 'function', s.count('\n', 0, m.start()) + 1))
out = collections.defaultdict(list)
for f, name, kind, line in defs:
    w = re.compile(r'(?<![\w$.])' + re.escape(name) + r'(?![\w$])')
    own = len(w.findall(text[f])) - 1
    other = sum(len(w.findall(s)) for g, s in text.items() if g != f) + len(w.findall(html))
    # also object-member references like `.name` (handlers wired via objects)
    member = sum(len(re.findall(r'\.' + re.escape(name) + r'\b', s)) for s in text.values())
    t = len(w.findall(tests))
    if own + other + member == 0:
        out[f].append((line, kind, name, t))
for f in mods:
    if out[f]:
        print(f'== {f} ==')
        for line, kind, name, t in sorted(out[f]):
            print(f'  {f}:{line} {kind} {name}' + (f'  (tests: {t})' if t else ''))
print('total unused:', sum(len(v) for v in out.values()))
