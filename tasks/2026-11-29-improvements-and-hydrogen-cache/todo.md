# Further improvements; is prompt caching working on Gemini Hydrogen?

- Status: active
- Created: 2026-11-29
- Goal: "Do you find any other scope of improvement ? is prompt caching working with gemini hydrogen model ?"

## Tasks
- [x] H1 [lead] gather evidence: earlier Hydrogen cache probes, live per-call cache stats, request shaping for antigravity
- [ ] H2 [user] choose which improvements to implement (I1-I8 in Systems)

## Systems
- Hydrogen = `antigravity:gemini-4-hydrogen-sonar` (Gemini implicit caching, content-keyed). `gemini-web:gemini-4-hydrogen` is the web UI bridge: it reports no usage and has tool_call false, so caching is n/a there.
- Evidence of caching working:
  - Real traffic (`artifacts/hydrogen_cache_scan.txt`, all sessions on :9080): 92 calls, 1,115,330 input tokens, 901,903 cached = 80.9%.
  - Per call (`artifacts/hydrogen_per_call.txt`, 4 subagents at 12:53): first call 0% (pre-J6 unique head), then 46 -> 89% as the conversation grows.
  - Live probe on the deployed build, 21:45-21:50 (`artifacts/hydrogen_orch_probe.txt`): orchestrator prompt 3,649 tokens; session 1 turns 0/1600/1631 cached; a NEW session 2 turn 1 = 1600 cached (cross-session works, the J6 fix holds); turns 2-3 1631/1662.
  - Normal mode (`artifacts/hydrogen_live_probe.txt`): 1,837-token prompt -> 0 cached (below the backend's minimum).
  - Pattern: cached ≈ prompt − ~2,048 tokens (probe 8120/6134, live 3649/1600, 3680/1631, 3711/1662). The last ~2k tokens of every request are never cached, a backend property qcode can't change. Long prompts therefore reach 76-89%; short ones get little or nothing.
- Token-file fragility: qcode reads only `~/.gemini/antigravity-cli/antigravity-oauth-token` (config.cpp:~247-363). That file vanished twice today (before 17:05, and ~21:30; dir mtime 21:30, the `agy` CLI pid 44990 is running in that dir; nothing in the qcode repo deletes it). Restored from the keyring (service=gemini, username=antigravity) with prompt-enhancements/artifacts/j6_keyring_dump.py at 21:44.
- Improvement candidates (evidence):
  - I1 Antigravity token: read the GNOME keyring item directly as a fallback (libsecret/D-Bus) instead of depending on the plaintext copy.
  - I2 /session/<id>/generate has no session_exists check (route_session.cpp handle_generate ~322; other routes check it at 687/923/968): session bef47264 ran a ~4-min turn at 16:30-16:34 with ~104 messages dropped (SQLite FK rc=19).
  - I3 Antigravity "Individual quota reached" is retried as transient (23 coordinator retries + 30 errors today): treat it like a lockout (fail fast).
  - I4 Anthropic stall: the consumer idle limit is 150 s, but the transport detects a dead connection only at ~240 s and then retries successfully (attempt 2 status 200), so the step is abandoned just before recovery. It also logs "No stream data" ERROR on every poll: 1,121 lines today, 377 per stalled subagent.
  - I5 `small_model` `opencode-go/glm-5.3-flash` is not in opencode.json (session_title.cpp:154 warns on each session): config fix.
  - I6 Main-turn failover (select_fallback_candidate) can pick tool_call:false models (gemini-web) and hang.
  - I7 OrchestratorSmokeTui Esc-stop flake (CI ff7f27da; locally 5/9 pass).
  - I8 Earlier suggestions: lazy three.js/hero3d; CPPHTTPLIB_THREAD_POOL_COUNT 64; release RPATH/conda deps; Android duplicate .so.

## Result

## Log
- 2026-11-29 21:50 [lead] task opened.
- 2026-11-29 21:55 [lead] Hydrogen caching confirmed: 80.9% on real traffic; live probe on the deployed build shows cross-session hits (cached ≈ prompt − 2k). Token file had vanished again; restored from the keyring. Logged improvement candidates I1-I8.
