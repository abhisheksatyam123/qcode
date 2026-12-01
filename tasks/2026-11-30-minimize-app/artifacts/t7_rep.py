import sys, json
# usage: t7_rep.py FILE  (reads JSON list of [old,new] from stdin); asserts each old occurs exactly once
path = sys.argv[1]
pairs = json.load(sys.stdin)
s = open(path, encoding='utf-8').read()
for old, new in pairs:
    n = s.count(old)
    if n != 1:
        sys.exit(f"{path}: expected 1 match, got {n}: {old[:80]!r}")
    s = s.replace(old, new)
open(path, 'w', encoding='utf-8').write(s)
print("ok", path, len(pairs))
