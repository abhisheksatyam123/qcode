# Aggregate per-model cache stats across all sessions on the live server (read-only).
import json, urllib.request, collections, sys
BASE = sys.argv[1] if len(sys.argv) > 1 else "http://127.0.0.1:9080"
get = lambda p: json.load(urllib.request.urlopen(BASE + p, timeout=10))
d = get("/sessions"); sessions = d.get("sessions", d) if isinstance(d, dict) else d
agg = collections.defaultdict(lambda: collections.Counter())
rows = []
for s in sessions:
    try: st = get(f"/session/{s['id']}/stats")
    except Exception as e: continue
    for part in ("usage", "subagents"):
        for m, v in (st.get(part) or {}).get("by_model", {}).items():
            a = agg[m]
            for k in ("calls", "input_tokens", "cache_read_tokens", "cache_write_tokens", "output_tokens"):
                a[k] += v.get(k, 0)
            if "hydrogen" in m:
                rows.append((s["id"][:12], part, v.get("calls"), v.get("input_tokens"), v.get("cache_read_tokens"), st.get("created_at")))
print(f"sessions scanned: {len(sessions)}")
print(f"{'model':48} {'calls':>6} {'input':>10} {'cache_read':>10} {'hit%':>6}")
for m, a in sorted(agg.items(), key=lambda x: -x[1]["calls"]):
    tot = a["input_tokens"]
    print(f"{m:48} {a['calls']:6} {tot:10} {a['cache_read_tokens']:10} {100*a['cache_read_tokens']/tot if tot else 0:6.1f}")
print("\nhydrogen rows (session, part, calls, input, cache_read, created_at):")
for r in sorted(rows, key=lambda r: r[5] or 0)[-25:]: print(" ", r)
