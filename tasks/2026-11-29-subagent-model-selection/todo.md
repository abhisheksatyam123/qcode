# Subagent model selection: no silent lead fallback, full model catalog for the lead

- Status: done
- Created: 2026-11-29
- Goal: "Canyou fix this and make sure lead agent in orchestrator mode know all models it can delegate to . with minimal overhead prompt." ("this" = subagent silently falls back to the lead model (Opus) when the requested model fails; user wants strict model choice)

## Tasks
- [x] S1 [lead] map: catalog prompt builder, task tool schema, fallback paths, deepseek 404 routing
- [x] S2 [sub] run_subagent_turn: one model per run, no automatic fallback (restore documented design); lockouts not transient in task_tool
- [x] S3 [sub] errors.h: "Timeout waiting for next event" retryable; coordinator: lockout not retried; catalog header states the no-fallback/resume policy (same length)
- [x] S4 [lead] verify: qcode_tests 327/253/74/0 (+7 new), catalog header 184 -> 265 chars (~+20 tokens), release build OK (10,461,344 B; new text present, old fallback string absent), :9097 start OK
- [x] S5 [lead] deploy (qcode-deploy-when-idle-1795961484: deploy OK 19:42:57) + commit/push

## Systems
- Catalog: `format_provider_catalog_for_prompt` (libqcode/src/config/config.cpp:~1000) lists every authenticated provider's models with `tool_call: true` (filter_working_providers/is_model_working). Injected only in orchestrator mode (turn_prefix.cpp:24-35) and in subagent prompts (generation_service.cpp:317). Live config ~/.config/opencode/opencode.json: antigravity 1, anthropic 2, cursor 1, opencode-go 1 model are listed. gemini-web (tool_call:false) and openrouter (0 models) are correctly excluded. So the catalog is complete; what is missing is the failure policy.
- Bug 1, cross-provider fallback 404: run_subagent_turn (generation_service.cpp ~335-590) retries on the lead model but reuses `sub_opts` built with the failed model's wire id. Log qcode-server-ses_1795956546618lcjly0.log: opencode-go 429 lockout -> "retrying on lead model anthropic:claude-opus-5-5" -> Anthropic request with model=deepseek-v4.1-flash -> 404 not_found_error.
- Bug 2, false label and lost work: for haiku -> "lead" the request still went to claude-haiku-5-5 (log ses_1795956690054xs3nc4: 24 haiku steps, then 30 more haiku steps from messages=1) while the banner said "ran on opus". The restart threw away the history.
- Cause of the haiku failure: anthropic_stream "Timeout waiting for next event" (150 s idle). It is not retryable in errors.h (needs "request"/"stream" next to "timeout"), so the coordinator failed the step. task_tool.cpp `is_transient_error` DOES treat "timeout" as transient and `run_subagent` resumes the same session with history (kMaxTransientRetries=2), but the run_subagent_turn fallback pre-empted it.
- Lockout: streams emit "Rate limit / quota lockout: upstream requested Retry-After of Ns". It matches "rate limit", so the coordinator retries 4x and task_tool resumes 2x, all pointless.
- Design (docs/architecture.md:113): "One model per run, no fallback: errors go back to the caller." Resume with another model works: task_run uses the `model` arg over session_model(resume_id) (task_tool.cpp ~876-925).
- The main-turn failover (generation_service.cpp ~1090-1130, select_fallback_candidate) is separate and out of scope. Follow-up: it can pick tool_call:false models (smoke switched to gemini-web and hung).

## Result
- Commit `f247c432` fix(subagents): one model per run, no silent fallback; retry stalls, fail fast on lockouts (main -> github/main). Files: generation_service.cpp (run_subagent_turn: one model, no fallback, errors prefixed provider:model), task_tool.cpp (no fallback metadata; lockout not transient), errors.h (timeout-waiting retryable, lockout not), multi_step_coordinator.cpp (lockout not retried), config.cpp (catalog header states the policy), tests (subagent_no_fallback_test.cpp replaces model_fallback_visibility_test.cpp; retryable_errors_test.cpp), docs/architecture.md.
- Deploy: qcode-deploy-when-idle-1795961484 deployed 19:42:57 (deploy OK); /usr/sbin/qcode == release build (cmp), qcode-server active since 19:42:55, :9080 /providers 200, new catalog text present in the binary.
- CI: run 46280637935 (e1ed3218) green on all 4 jobs. Previous run 46268292429 (ff7f27da) failed only OrchestratorSmokeTui, a flaky test: locally 4/6 and 1/3 passes on the same binary; when it fails the TUI hangs on "Stopping… (Esc again to force)" for more than 5 s; when it passes Esc stops in ~220 ms.
- Follow-up: fix the OrchestratorSmokeTui Esc-stop flake (intermittent slow graceful stop).
- Follow-up: main-turn failover (select_fallback_candidate) may pick tool_call:false models (gemini-web) and hang.

## Log
- 2026-11-29 19:20 [lead] task opened.
- 2026-11-29 19:35 [lead] S1 done (see Systems): the catalog is complete; the real bugs are the subagent fallback (wrong wire model -> 404; mislabelled same-model restart) and timeout/lockout retry classification. Launching S2/S3 on haiku.
- 2026-11-29 19:16 [S3] errors.h lockout/timeout-waiting, coordinator is_lockout, catalog header rewritten; tests/unit/retryable_errors_test.cpp added; build+tests running
- 2026-11-29 19:31 [sub] done (anthropic:claude-haiku-5-5): S3 retry rules + catalog header
- 2026-11-29 19:40 [S2] run_subagent_turn fallbacks removed (error returned as '<provider>:<model>: msg'); finish_task fallback metadata removed; is_transient_error false for lockout; test model_fallback_visibility replaced by subagent_no_fallback_test (3 cases); docs/architecture.md:113 resume hint; qcode_tests 327 ran / 253 pass / 74 skipped / 0 failed
- 2026-11-29 19:31 [sub] done (anthropic:claude-opus-5-5): S2 remove subagent auto-fallback
- 2026-11-29 19:45 [lead] S2 (opus fallback by old server) + S3 (haiku) verified: tests 327/253/74/0, release built, deploy queued qcode-deploy-when-idle-1795961484.
- 2026-11-29 19:55 [lead] committed f247c432; deploy confirmed (19:42:57 OK); pushing.
- 2026-11-29 21:45 [lead] CI green for e1ed3218. Logged the OrchestratorSmokeTui flake (it was the only failure on ff7f27da) as a follow-up.
