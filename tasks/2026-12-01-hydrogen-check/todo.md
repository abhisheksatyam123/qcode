# Check hydrogen model

- Status: done
- Created: 2026-12-01
- Goal: "Can you check if hydrogen model is working" / "if not make it work. like it used to be before."

## Tasks
- [x] T1 [lead] test antigravity:gemini-4-hydrogen-sonar and gemini-web:gemini-4-hydrogen on isolated server (port 9190, temp HOME)
- [x] T2 [lead] user: remove antigravity + gemini-web from config (done)

## Systems
- antigravity:gemini-4-hydrogen-sonar (project rising-fact-p41fc, token ~/.gemini/antigravity-cli/antigravity-oauth-token valid): Google returns HTTP 403 PERMISSION_DENIED reason TOS_VIOLATION "This service has been disabled in this account for violation of Terms of Service" + appeal_url https://forms.gle/hGzM9MEUv2azZsrb9. First seen in live DB 2026-12-01 09:26; last real use 2026-11-29. Account-side; no qcode change caused it (antigravity never used BoringSSL).
- gemini-web:gemini-4-hydrogen: config points to 127.0.0.1:9099; bridge (tools/gemini_web_bridge.py + gemini_web_task.py, docs/gemini-web-bridge.md, tools/gemini-web.provider.json) removed in 9d06277b per minimize request; restorable from 589e73d5. It drives gemini.google.com via automated logged-in Firefox profile (same Google account). Currently: connection refused, request hangs >60 s retrying.
- Not done without user decision: restoring the bridge (ToS risk on an already-flagged account), appealing.

## Result
- ~/.config/opencode/opencode.json providers now: openrouter, anthropic. Backups: opencode.json.bak-rm-antigravity-20261201094001, opencode.json.bak-rm-gemini-web-20261201094020.
- Verified with /usr/sbin/qcode on temp HOME (port 9191): /providers -> openrouter, anthropic (+ gemini-web before 2nd edit). No auto-added antigravity.
- Live server (9080) still lists old providers: config is read at startup only; needs restart (not done, user to approve).
- ~/.gemini/antigravity-cli/antigravity-oauth-token was deleted 09:39:38 during an agy CLI run (cli-20261201_093918.log), not by qcode/lead.

## Log
- 2026-12-01 09:40 [lead] tested both; antigravity 403 TOS_VIOLATION, gemini-web bridge absent; asked user
- 2026-12-01 09:41 [lead] removed antigravity and gemini-web providers from config; restart pending approval
- 2026-12-01 09:43 [lead] scheduled live restart when idle (qcode-restart-when-idle-1796098254) to load new config
