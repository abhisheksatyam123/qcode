#!/usr/bin/env bash
# Re-probe the Hydrogen prompt cache once the Antigravity quota resets.
# Refreshes the OAuth access token first (keyring copy, else refresh_token).
set -uo pipefail
A="$(cd "$(dirname "$0")" && pwd)"
TOK="$HOME/.gemini/antigravity-cli/antigravity-oauth-token"
LOG="$A/j6_reprobe.log"
CLIENT_ID="1071006060591-tmhssin2h21lcre235vtolojh4g403ep.apps.googleusercontent.com"
CLIENT_SECRET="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"

exec >>"$LOG" 2>&1
echo "=== re-probe $(date -Is) ==="

refresh() {
  python3 - "$TOK" "$CLIENT_ID" "$CLIENT_SECRET" <<'PY'
import json, os, sys, time, urllib.parse, urllib.request
path, cid, secret = sys.argv[1], sys.argv[2], sys.argv[3]
doc = json.load(open(path)); tok = doc.get("token", doc)
try:
    exp = time.mktime(time.strptime(tok.get("expiry", "")[:19], "%Y-%m-%dT%H:%M:%S"))
except Exception:
    exp = 0
if exp - time.time() > 600:
    print("access token still valid"); sys.exit(0)
rt = tok.get("refresh_token", "")
if not rt:
    print("no refresh_token; cannot refresh"); sys.exit(1)
body = urllib.parse.urlencode({"grant_type": "refresh_token", "refresh_token": rt,
                               "client_id": cid, "client_secret": secret}).encode()
req = urllib.request.Request("https://oauth2.googleapis.com/token", data=body)
try:
    with urllib.request.urlopen(req, timeout=30) as f:
        fresh = json.load(f)
except Exception as e:
    print("refresh failed:", e); sys.exit(1)
tok["access_token"] = fresh["access_token"]
if fresh.get("refresh_token"):
    tok["refresh_token"] = fresh["refresh_token"]
tok["expiry"] = time.strftime("%Y-%m-%dT%H:%M:%S", time.localtime(time.time() + fresh.get("expires_in", 3600)))
doc["token"] = tok
with open(path, "w") as f:
    json.dump(doc, f)
os.chmod(path, 0o600)
print("access token refreshed")
PY
}

refresh || { /usr/bin/python3 "$A/j6_keyring_dump.py" >/dev/null 2>&1; refresh; }

# The quota reset timestamp can slip, so retry until an attempt is not all-429
# (4 attempts, 8 min apart).
OUT="$A/j6_reprobe_attempt.log"
ok=0
for attempt in 1 2 3 4; do
  echo "--- probe attempt $attempt $(date -Is) ---"
  cp -f "$A/j6_probe_results.md" "$A/.j6_results_keep" 2>/dev/null || :
  python3 "$A/j6_cache_probe.py" --model gemini-4-hydrogen-sonar --write > "$OUT" 2>&1
  grep -E '^(\||# |\- run|model=)' "$OUT" | tail -30
  if ! grep -q '| 429 |' "$OUT"; then ok=1; break; fi
  # keep the results file free of unusable 429 tables
  if [ -f "$A/.j6_results_keep" ]; then cp -f "$A/.j6_results_keep" "$A/j6_probe_results.md"; fi
  echo "still 429; sleeping 480s"
  sleep 480
done
if [ "$ok" = 1 ]; then
  echo "=== probe ok $(date -Is) ==="
else
  echo "=== WARNING: every attempt hit 429 $(date -Is) ==="
fi
TODO="$A/../todo.md"
if [ -f "$TODO" ]; then
  printf -- "- %s [lead] j6 Hydrogen cache re-probe finished (attempts ok=%s); see artifacts/j6_probe_results.md + j6_reprobe.log\n" \
    "$(date '+%Y-%m-%d %H:%M')" "$ok" >> "$TODO"
fi
echo "=== done $(date -Is) ==="
