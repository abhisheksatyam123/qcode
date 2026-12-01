# Remove all tests

- Status: done
- Created: 2026-11-30
- Goal: "I want you to remove all tests also as its a bloat"

## Tasks
- [x] T1 [sub haiku] C++ side: tests/ (unit, utils, bench), googletest submodule + third_party/googletest-cmake, BUILD_TESTS option, test presets / host-debug-asan, scripts/build.py --tests, CI ctest/test jobs (keep build jobs)
- [x] T2 [sub haiku] WebUI + scripts + docs: apps/webui/test, apps/webui/package.json, smoke/perf scripts (orchestrator_smoke, interrupt_smoke, tui_orchestrator_smoke, subagent_memory_smoke, webui_stop_smoke.{py,js}, perf_guard, perf_baseline.json, route_robustness), docs/README/CONTRIBUTING testing sections
- [x] T3 [lead] verify: configure+build qcode (debug+release), grep for leftovers; no commit/deploy

## Systems
- Test inventory: tests/ 39 tracked files (unit/, utils/, bench/tui_render_bench.cpp, CMakeLists.txt); apps/webui/test 17 files; package.json only holds the `test` script.
- CMake: CMakeLists.txt:66 option(BUILD_TESTS), :176-178 enable_testing/add_subdirectory(tests), :251 summary; third_party/CMakeLists.txt:12-13 googletest-cmake.
- Presets: host-debug-asan (BUILD_TESTS ON) + testPresets host-debug/host-release/host-debug-asan.
- CI: .github/workflows/ci.yml webui node --test job (:21-29), ctest (:77-83), asan job (:87-114); release.yml passes -DBUILD_TESTS=OFF.
- Local build dir build/host-debug-tests (untracked) will be stale after this.

## Result
- Commits: none (not asked). Removed: tests/ (39 files), apps/webui/test (17), apps/webui/package.json, 9 smoke/perf/robustness scripts, googletest submodule + googletest-cmake, BUILD_TESTS option, host-debug-asan preset + testPresets, build.py --tests, CI test/asan/webui-test jobs (CI now builds only), testing docs; 9 test-only exports in utils.js un-exported; docs/webui.md stale Vite line fixed.
- Verification: CMake configure (fresh dir) OK; debug build of qcode + webui assets OK (no qcode_tests target); release build OK; orchestrator + interrupt smoke run once from a temp copy outside the repo on both binaries: pass; WebUI loads in headless Chromium with 0 errors (artifacts/webui-check).
- Build dirs deleted except /home/abhi/project/qcode/build/host-release (deploy BIN). compile_commands.json symlink now dangling.
- Note: user's global ~/.config/qcode/AGENTS.md still says to run `bun test` for WebUI work; no longer applicable.

## Log
- 2026-11-30 21:48 [lead] created; launching T1,T2 in parallel on anthropic:claude-haiku-5-5
- 2026-11-30 21:54 [sub] T1: removed tests/ (39 files), googletest submodule untracked + googletest-cmake, BUILD_TESTS from CMakeLists/third_party, test/asan presets, build.py --tests, ci.yml test/asan jobs, release.yml -DBUILD_TESTS, .gitignore test entries; configure Release OK in temp dir; not committed
- 2026-11-30 21:55 [sub] done (anthropic:claude-haiku-5-5): Remove C++ tests and test build wiring
- 2026-11-30 22:01 [sub] T2: removed apps/webui/test + package.json, 9 smoke/perf/robustness scripts + perf_baseline, scripts/__pycache__; dropped 9 test-only 'export' keywords in apps/webui/src/utils.js; edited README, CONTRIBUTING, docs/building|architecture|webui; WebUI browser probe OK (server stopped); strict grep clean
- 2026-11-30 22:02 [sub] done (anthropic:claude-haiku-5-5): Remove WebUI tests, smoke scripts, docs
- 2026-11-30 23:40 [lead] verified builds + one-off smoke from temp copy; deleted untracked old gtest_run.txt artifact; task done, uncommitted
- 2026-12-01 07:58 [lead] user 'clear build': deleted build/ (host-debug 5.1G, host-debug-tests 3.7G, host-release 2.3G stale, tests 2.2G, agent-image, agent-webui, apps, Testing), build_test/, /home/abhi/project/qcode/build/host-debug-tests; kept /home/abhi/project/qcode/build/host-release (deploy BIN). Freed ~13 GB.
- 2026-12-01 08:09 [lead] cleanup A + .env: deleted scratchpad/ (283M), repo logs/ (62M; live server logs to /home/abhi/project/qcode/logs, untouched), todo/ (+ dangling symlink in project/qcode), .wrangler/, third_party/{googletest,clickhouse-cpp}, .git/modules/third_party/{googletest,clickhouse-cpp} + their .git/config sections + exclude lines, 5 stale webui .gz; removed kSchemaVersion + test comments in utils.js; removed RAZORPAY_* from .env (OPENROUTER_API_KEY kept). Release build OK; binary serves WebUI (gzip) and migrates a DB copy to v13.
