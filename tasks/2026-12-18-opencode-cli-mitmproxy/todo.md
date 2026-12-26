# Check OpenCode CLI free models with mitmproxy
- Status: done
- Created: 2026-12-18
- Goal: Try open code in cli mode with mitmproxy. User requests delegation only; test Muse Ember and DeepSeek free.

## Tasks
- [x] T1 [sub] Run isolated keyless OpenCode CLI requests for both models through a private, ephemeral mitmproxy; keep sanitized evidence.
- [x] T2 [sub] Independently verify the evidence and assess which requests, if any, completed via the proxy.
- [x] T3 [sub] Repeat both official CLI requests as an isolated, non-proxied control.
- [x] T4 [sub] Check control evidence against the proxy run and summarize limitations.
- [x] T5 [sub] Add a reusable, opt-in qcode config example for both free models and correct the README direct-use caveat.
- [x] T6 [sub] Verify the example offline with an isolated qcode provider listing.

## Systems
- Previous catalog and HTTP checks: `tasks/2026-12-18-zen-lime-muse-ember/artifacts/zen-check.log:1-9`. Both free models are already selectable; direct HTTP returned 429. Official local CLI: `~/.opencode/bin/opencode`, `run --standalone`.
- Observe only test-process requests to the official service. No user profile, tokens, stored traffic, system trust edits, impersonation, or replay. No changes to qcode or existing services.

## Result
Delegated tests and independent review complete. In the isolated keyless CLI run, the catalog returned 200. Muse Ember (/responses) and DeepSeek (/chat/completions) each received HTTP 429 twice; Muse had one additional transport error. Both CLI invocations exited 1 without an answer. The matched unproxied CLI reported 429 for both requests as well (`artifacts/direct_control.jsonl:1-3`); the limiting condition is not established. See `artifacts/models_v2.jsonl:1-6`, `artifacts/outcomes_v2.log:1-4`. Both attempts’ test profiles cleaned up. Added an opt-in `docs/opencode-zen-free.json` and updated `README.md:96-116`. An isolated qcode server verified the example loads exactly the two zero-cost models with expected context, tools, reasoning and vision flags (`artifacts/offline_final.log:1-3`). Live configuration and service were not modified. No commit, push, or deployment.

## Log
- 2026-12-18 01:28 [lead] Created isolated CLI diagnostic handoff for delegated execution and review.
- 2026-12-18 01:35 [sub] T1 blocked: mitmproxy executables/module absent; no install or requests made; see artifacts/proxy-prerequisite.log.
- 2026-12-18 01:29 [sub] done (codex:gpt-6-luna): Test OpenCode CLI through mitmproxy
- 2026-12-18 01:29 [sub] done (antigravity:gemini-4-neon): Review CLI test controls and evidence
- 2026-12-18 01:34 [sub] T1 resumed: cached mitmdump found; isolated CLI attempts both exit 1 with no sanitized inference responses/status; inconclusive, see artifacts/proxy-test-result.log.
- 2026-12-18 01:33 [sub] done (codex:gpt-6-luna): Test OpenCode CLI through mitmproxy
- 2026-12-18 01:33 [sub] done (antigravity:gemini-4-neon): Review CLI test controls and evidence

- 2026-12-18 01:35 [sub] T1 isolated retest: catalog 200, both official CLI inference POSTs rate-limited (429); both exit 1 without OK. New proxy exited and test temp removed; older temp still exists untouched. See artifacts/models_v2.jsonl:1-6 and outcomes_v2.log:1-4.
- 2026-12-18 01:35 [sub] done (codex:gpt-6.3-astra): Fix isolated CLI harness and retest
- 2026-12-18 01:38 [sub] Corrected prior cleanup claim: confirmed /tmp/opencode-mitm-t1.Bv0lRx was my mktemp profile (script prefix, my uid, test timestamps, no symlinks/processes); removed its files and empty dirs safely; fixed old script cleanup guard. See artifacts/run_diagnostic.sh.
- 2026-12-18 01:35 [sub] done (codex:gpt-6-luna): Test OpenCode CLI through mitmproxy
- 2026-12-18 01:36 [sub] T2 verified v2 artifacts: isolated keyless CLI POSTed both exact models through mitmproxy (/responses & /chat/completions) and both failed (HTTP 429, exit 1, exact_OK false); v2 privacy/isolation/cleanup verified; see models_v2.jsonl:1-6 and outcomes_v2.log:1-4.
- 2026-12-18 01:36 [sub] done (antigravity:gemini-4-neon): Review CLI test controls and evidence
- 2026-12-18 01:36 [lead] Accepted independent verification of the v2 run and the original agent’s separate cleanup confirmation.
- 2026-12-18 01:37 [lead] Resumed for the requested continuation: delegated a matched non-proxied control and independent comparison.
- 2026-12-18 01:37 [sub] T3 direct controls: both CLI JSON outputs reported status 429, exit 1, no text or model ID fields; temporary profile removed (artifacts/direct_control.jsonl:1-3).
- 2026-12-18 01:37 [sub] done (codex:gpt-6.3-astra): Fix isolated CLI harness and retest
- 2026-12-18 01:38 [sub] T4 verified direct control vs proxied v2: matched CLI args/env without proxy/CA vars; both keyless models still failed (exit 1, exact_OK false, CLI JSON status_429), ruling out mitmproxy as sole cause of 429; limits: no wire-level endpoint/model/body proof or authenticated comparison. See direct_control.py:4-43 and direct_control.jsonl:1-3.
- 2026-12-18 01:38 [sub] done (antigravity:gemini-4-neon): Review CLI test controls and evidence
- 2026-12-18 01:39 [lead] Accepted verified control results. Delegated a portable free-model example and documentation correction, without further inference requests or changes to live settings.
- 2026-12-18 01:45 [sub] T5 added opt-in free Zen example and corrected README caveat; offline JSON syntax check passed.
- 2026-12-18 01:45 [sub] T5 example JSON parsed with node; README now documents merge/no-overwrite and observed 429 caveat.
- 2026-12-18 01:40 [sub] done (codex:gpt-6-luna): Add reusable free Zen model configuration
- 2026-12-18 01:52 [sub] T5 correction: changed plural `limits` to parser key `limit`; confirmed model fields against config parser.
- 2026-12-18 01:41 [sub] done (codex:gpt-6-luna): Add reusable free Zen model configuration
- 2026-12-18 01:42 [sub] done (codex:gpt-6-luna): Add reusable free Zen model configuration
- 2026-12-18 01:42 [sub] T6 caught ignored plural limits; corrected singular limit now passes isolated /providers verification for both free models, profile removed (artifacts/offline_final.log:1-3).
- 2026-12-18 01:42 [sub] done (codex:gpt-6.3-astra): Fix isolated CLI harness and retest
- 2026-12-18 01:42 [lead] Accepted corrected example and independent offline verification: both models marked free, correct limits, no test profile left.
