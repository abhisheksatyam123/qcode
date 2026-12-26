# OpenCode Go subscription limits in stats

- [x] Map Antigravity limits flow: `provider_limits.cpp` -> `GET /providers/limits` -> WebUI `utils.js` stats card
- [x] Probe live Go usage endpoint with configured key (UA must be `opencode/latest/2.4.4/cli` or Cloudflare 403)
  - `GET https://opencode.ai/inference/go/v1/usage` -> `{usage:{rolling,weekly,monthly:{status,percent,resetsAt}}}`
- [x] Backend: add `fetch_opencode_go()` in `libqcode/src/providers/provider_limits.cpp`, wire into `collect_provider_limits()`
- [x] WebUI: add Go card (skeleton, label fallbacks, subtitle, provider color)
- [x] Docs/header comment updates
- [x] Build + verify `/providers/limits` returns live Go windows; node-render check of stats HTML

## Verification (2026-12-20)
- `uv run scripts/build.py` — successful, no errors in provider_limits.
- Throwaway `qcode serve` on :19080: `/providers/limits?refresh=1` returned 5 providers;
  `opencode-go` status ok, plan Go, rolling 1% (resets 2026-12-20T12:21:51Z),
  weekly 0% (2026-12-21T00:00:00Z), monthly 0% (2027-01-20T07:12:03Z) — matches raw probe.
- No-key config (:19081): `opencode-go unauthenticated "No Go API key configured"`.
- Bad key via `OPENCODE_GO_API_KEY` (:19082): `opencode-go error "Authentication failed (HTTP 401)"`.
- Node render of `renderProviderLimitsSection` with live-shaped Go data: card, bars, reset text OK.
- Live server on :9080 untouched (old binary still serving; restart picks up Go card).
- DEPLOYED 2026-12-20 13:53: release build -> ~/.local/bin/qcode via deploy_server.sh (backup in ~/tmp/qcode-deploy.5ip1tx/). New binary alone was not enough: server prefers <argv0-dir>/webui (~/.local/bin/webui, stale Dec 18) over the built-in source path, and deploy_server.sh only copies the binary. Synced utils.js/style.css(+gz) from build/host-release/.../webui to ~/.local/bin/webui (old backed up to /tmp/opencode/webui-backup-20261220/). Live :9080 now serves Go in both /providers/limits and utils.js. NOTE: future deploys must also sync webui/ next to the installed binary.
