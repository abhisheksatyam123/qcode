# Tests & docs gaps — qcode (audit G3, 2026-11-29, as of HEAD 80cb20ab)

## Summary

The C++ suite is healthy and fast — 320 gtest cases, **247 pass / 73 skip / 0 fail in 8.46 s**
wall (`artifacts/gtest_run.txt`), half of it one 4.27 s image test — and the areas recent work
touched are genuinely covered (prompt goldens, runtime overrides, per-turn env block,
system-prompt route, Antigravity envelope, queue *listing*). The gaps are structural. First, the
WebUI's 248 tests never touch a browser or a DOM: 69 of them only regex `app.js`/`style.css` text
and 9 more extract a function body with `new Function(...)` against stub objects, so CSS/layout/
theme, streaming render and the new queue bubbles have no behavioural check anywhere. Second, the
plumbing that decides what reaches the model is untested: `token_budget.cpp` (prune/calibrate),
`http_request_handler.cpp` (retry/backoff/abort), `StreamAccumulator` + `generation_controller.cpp`,
and the OAuth/token code (`anthropic_oauth.cpp` 476 LOC, `config.cpp` 1075 LOC) all have zero
direct tests, while 71 of the 73 skips are real-provider tests, so a hermetic CI run never sees a
tool-call round trip and never emits the `backend.user.message.injected` event the queue reconcile
depends on. Third, docs lag the 8ed8e28e prompt work: `core-rules.md` and the per-turn
`### Environment` block appear in no doc page although the route emits both and a unit test pins
both; the queue UI and the WebUI test command are undocumented too. Note: while this audit ran,
commit 80cb20ab fixed the WebUI CI job (it previously ran `npm ci`/`npm run build`, neither of which
exists) — that item is therefore *not* listed as an open gap below.

### Skip groups (73, from the run's summary block)

| n | group | guard | what stays unverified |
|---|-------|-------|-----------------------|
| 26 | `ProviderTests/ToolCallingIntegrationTest.*/{openai,anthropic}` | `use_real_api_` from `OPENAI_API_KEY`/`ANTHROPIC_API_KEY` (`tests/integration/tool_calling_integration_test.cpp:330-334`, `:652-655`) | tool-schema round trip and tool-call parsing against a live model |
| 20 / 18 | `AnthropicIntegrationTest.*`, `OpenAIIntegrationTest.*` | no API key (`tests/integration/anthropic_integration_test.cpp:44`, `:161`) | real streaming / error / rate-limit behaviour |
| 3 | `RegistryTest.OpenCode*E2E` | `QCODE_RUN_LIVE_TESTS` (`tests/unit/registry_test.cpp:205,223,265`) | provider config → client resolution against a real gateway |
| 2 + 1 | `EnvironmentConfigTest.*`, `AnthropicEnvironmentConfigTest.*` | no API key (`tests/integration/openai_integration_test.cpp:408-419`, `anthropic_integration_test.cpp:410`) | **nothing network-dependent — these only construct a client** |
| 1 + 1 | `OpenAISpecificToolTest.ToolChoiceNoneSupport`, `AnthropicSpecificToolTest.*` | real API | provider-specific `tool_choice` handling |
| 1 | `SessionStore.ConcurrentChildWriter` | re-exec helper (`tests/unit/session_store_test.cpp:425`, spawned at `:382`) | by design; its parent test runs |

`GTEST_SKIP` in `bash_tool_scope_test.cpp:161,251,285,359` (`process_scope_available()`) and
`environment_info_test.cpp:131,145` (`git --version`) exist but **did not fire here** (systemd user
scope and git are present), so they are environment-dependent guards, not part of the 73.

## Gaps

| # | gap | evidence (file:line or command) | impact | suggested fix (1 line) |
|---|-----|--------------------------------|--------|------------------------|
| 1 | WebUI has no browser/DOM test: 69 tests only regex source text, 9 extract function bodies with `new Function`. CSS/layout/theme, streaming render and queue-bubble interaction regressions pass unnoticed. | `apps/webui/test/webui_integration.test.js:1-10` + 72 `readFileSync` calls, `test/themes.test.js:7-8`, `test/session_pin_touch.test.js:30` (exact CSS regex), `test/agent_mode.test.js:29-44` (`new Function(fnBody(...))`); no `jsdom`/`playwright` in `apps/webui`; the only committed browser check is `scripts/webui_stop_smoke.js` (Stop button), registered at `tests/CMakeLists.txt:273` with `SKIP_RETURN_CODE 77` | high | Commit 2–3 Playwright smokes (streamed text render, queue bubble add/remove, theme switch) and install Chromium in CI |
| 2 | Context pruning and auto-compaction sizing are untested pure code: `prune_context`, `calibrate_estimate`, `estimate_tokens`. | `libqcode/src/session/token_budget.cpp` (285 LOC); `grep -rn "prune_context\|estimate_tokens\|calibrate_estimate" tests/` → no hits; called from `generation_service.cpp:761,823` | high | Table-test the escalation passes + calibration clamps in a new `token_budget_test.cpp` |
| 3 | The one HTTP path every provider goes through — retry/backoff, abort during backoff, 429/5xx — has no test; all client tests set `max_retries = 0`. | `libqcode/src/core/http_request_handler.cpp` (508 LOC, `RetryPolicy` at `:291`, abort comment `:29`); `openai_client_test.cpp:357-359`, `anthropic_client_test.cpp:168,182` | high | Drive `LocalStatusServer` (`tests/utils/test_fixtures.h:31`) with 500→200 + an abort flag |
| 4 | The step loop and queue drain are untested: `StreamAccumulator` (streams → assistant message, also used for compaction summaries) and `generation_controller.cpp`. | `libqcode/src/generation/stream_step.cpp` 292 LOC (`:69 add`, `:101 take`), `generation_controller.cpp` 491 LOC; `grep -rn "StreamAccumulator\|generation_controller" tests/` → no hits; only the queue *listing* is tested (`server_routes_test.cpp:837-895`), the take path is `route_session.cpp:602-637` | high | Test the accumulator fold and `take_queued_prompts` ordering/no-loss with a stub store |
| 5 | OAuth/token handling and config parsing are untested, including pure helpers that need no network. | `libqcode/src/providers/anthropic/anthropic_oauth.cpp` 476 LOC: `generate_code_challenge:337`, `is_claude_token_expired:202`, `rewrite_claude_prompt_tags:364`, `format_billing_header:380`; `config.cpp` `get_anthropic_token:419`, `get_antigravity_token:236`; `grep -rn "oauth" tests/` → no hits; config reached only by skipped live tests (`registry_test.cpp:226`) | high | Unit-test the helpers + `load_providers_from_config()` against a temp `opencode.json` |
| 6 | Skips hide the only tool-call proof, and the live gate is inconsistent: CI exports `QCODE_LIVE_TESTS` while `registry_test` reads `QCODE_RUN_LIVE_TESTS`, so a `live-tests` dispatch still never runs the 3 registry E2E cases. | 73 skips (table above); `.github/workflows/ci.yml:101`; `tests/unit/registry_test.cpp:205,223,265`; `tests/utils/test_fixtures.h:27` reads `QCODE_LIVE_TESTS` | med | Unify on `QCODE_LIVE_TESTS`; make the 3 network-free `EnvironmentConfig` cases hermetic with a dummy key |
| 7 | The queue-injection event the "honest prompt queue" depends on has no server-side test: the codec function and its emission are unasserted; only the client reconcile helper is tested. | `apps/qcode/server/src/bus_json_codec.cpp:43` (`user_message_injected_to_json`, not in `tests/unit/bus_json_codec_test.cpp`), emitted at `apps/qcode/server/src/routes/session_runtime.cpp:183`, consumed at `apps/webui/src/app.js:4026`; client test is pure logic (`test/prompt_queue_reconcile.test.js:23-50`) | med | Add a codec round-trip test and emit it once in the server-route harness |
| 8 | `task_tool.cpp` is 1051 LOC with 2 tests; the heuristics deciding what a subagent receives are untested. | `libqcode/src/tools/task_tool.cpp:612` (`normalize_spawn_args`), `:494` (`reassemble_numbered_prompt_shards`), `:450-492` (`looks_like_model_id`/`hex_id`/`tool_call_label`); tests only `task_tool_contract_test.cpp:19,68` | med | Table-driven tests for `normalize_spawn_args` + shard reassembly |
| 9 | The Anthropic request transform is barely asserted: only `model`, `messages`, `max_tokens`; the OAuth system block, billing header, `cache_control` placement and thinking budget are not. | `libqcode/src/providers/anthropic/anthropic_request_builder.cpp` 425 LOC (system rewrite `:80`, billing header `:87`); `anthropic_client_test.cpp:237-244`; no golden body | med | Golden JSON body for 3 profiles (oauth/zen/plain) incl. thinking + cache_control |
| 10 | Prompt docs are stale: `core-rules.md` is missing from both doc tables and the per-turn `### Environment` block is documented nowhere, though the route emits both and a test pins both. | `apps/qcode/server/src/routes/route_session.cpp:1121` (`add_prompt_part("core-rules")`), pinned by `tests/unit/server_routes_test.cpp:1226`; docs omit it at `docs/user-guide.md:123-130` and `docs/server-api.md:189-191`; env block `libqcode/src/generation/turn_prefix.cpp:38-41` vs `docs/server-api.md:187-188`; `grep -rni "environment block" docs/` → none | med | Add the `core-rules` row and describe the env block (date/OS/workspace/git branch, day granularity) in user-guide + server-api |
| 11 | The new prompt-queue UI and the WebUI test command are undiscoverable from docs. | `grep -rni "queu" docs/webui.md docs/user-guide.md` → none; only `docs/architecture.md:98` (state field) and `docs/server-api.md:40,109`; `CONTRIBUTING.md:28-34` and `docs/building.md:83-93` mention only `ctest`/`qcode_tests`, never `node --test`/`bun test` | low | Document the queue bubbles in `docs/webui.md` and add the WebUI test command to CONTRIBUTING |
| 12 | Flakiness/ergonomics: half the suite's wall time is one image test, one assertion depends on the wall clock, fixtures hardcode `/tmp` instead of `$TMPDIR`, and 6 tests silently skip without systemd scope or git. | `ImageFitTest.LargePngWithinDimensionsIsReencodedAsSmallerJpeg` 4269 ms of `WALL=8.46`; `openai_client_test.cpp:172` (`EXPECT_LE(age, 5000)`); `server_routes_test.cpp:39,44` hardcode `/tmp`; `bash_tool_scope_test.cpp:161,251,285,359`, `environment_info_test.cpp:131,145` | low | Use `fs::temp_directory_path()`, shrink the image fixture, tag environment skips |

## Commands run

```bash
cd /home/abhi/projects/qcode/build/host-debug-tests && ./tests/qcode_tests --gtest_list_tests
cd /home/abhi/projects/qcode/build/host-debug-tests && /usr/bin/time -f "WALL=%e" \
  systemd-run --user --scope --collect -p MemoryMax=4G ./tests/qcode_tests
cd /home/abhi/projects/qcode/apps/webui && PATH="$HOME/.bun/bin:$PATH" bun test
cd /home/abhi/projects/qcode/apps/webui && PATH="$HOME/.bun/bin:$PATH" npm test --silent

grep -rn "GTEST_SKIP\|GTEST_FAIL" tests/unit --include=*.cpp
grep -rc "GTEST_SKIP" tests/unit/*.cpp
grep -rn "GTEST_SKIP\|QCODE_RUN_LIVE_TESTS\|QCODE_TEST_" tests/integration/*.cpp
grep -rn "QCODE_RUN_LIVE_TESTS\|QCODE_LIVE_TESTS" tests/ .github/ docs/ scripts/
for f in tests/unit/*.cpp; do grep -o '#include <qcode/[^>]*>' "$f"; done
for sym in generation_controller stream_step StreamAccumulator token_budget turn_prefix \
           anthropic_oauth task_tool; do grep -rln "$sym" tests/; done
grep -rn "prune_context\|estimate_tokens\|calibrate_estimate" tests/
grep -rn "StreamAccumulator" tests/ libqcode/src apps/qcode
grep -rn "injected\|UserMessage" tests/unit/bus_json_codec_test.cpp
grep -rn "oauth\|refresh" libqcode/src/config/config.cpp libqcode/src/providers/anthropic/anthropic_oauth.cpp
for f in apps/webui/test/*.test.js; do grep -c "from '../src/" $f; grep -c readFileSync $f; done
grep -rln "jsdom\|happy-dom\|playwright\|puppeteer" apps/webui --exclude-dir=node_modules
grep -rn "core-rules\|environment block\|queu" docs/*.md README.md CONTRIBUTING.md architecture/
wc -l libqcode/src/generation/*.cpp libqcode/src/session/token_budget.cpp \
      libqcode/src/providers/anthropic/anthropic_oauth.cpp libqcode/src/config/config.cpp \
      libqcode/src/tools/task_tool.cpp libqcode/src/core/http_request_handler.cpp
find libqcode/src libqcode/include libqcode/prompts apps/qcode/server/src apps/webui/src tests \
  -newer build/host-debug-tests/tests/qcode_tests -type f
git -C /home/abhi/projects/qcode status --porcelain; git log -3 --format='%h %ci %s'
```

Raw outputs are kept in `artifacts/gtest_list.txt` and `artifacts/gtest_run.txt`.

## Not checked

- No build was performed. The prebuilt binary is from 14:34 and (after commit 80cb20ab, which
  touched only `.github/workflows/ci.yml` and one `#include` in `environment_info_test.cpp`)
  `find ... -newer qcode_tests` returns nothing, so the run reflects HEAD's behaviour.
- `ctest` is not on PATH in this shell, so the ctest-registered smoke tests (`tests/CMakeLists.txt:151-280`)
  were not executed; only their definitions were read.
- The Android app, the TUI frontend and the Checkout page were out of scope beyond test-file counts.
