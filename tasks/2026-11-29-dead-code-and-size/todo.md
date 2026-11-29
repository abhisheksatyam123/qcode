# Remove unused code; reduce binary size and RAM

- Status: done
- Created: 2026-11-29
- Goal: "Now i want your help in remove unnesesary code which is not in use , like 2d animation and suggest how can we decrese the binarry size or ram foot print if required"

## Tasks
- [x] D1 [lead] inventory: WebUI dead files/code (2D mascot leftovers), C++ dead code, binary composition, live RAM
- [x] D2 [sub] remove verified-dead WebUI code + tests/docs (webui tests 248 -> 242 pass, 0 fail)
- [x] D2b [sub] personality.js: drop riskyToolEvent/conscienceFor/voiceFor + unused VOICE keys (165 -> 39 lines; 242 pass)
- [x] D3 [sub] remove verified-dead C++ code (zen_bun_proxy, top_k) + BoringSSL -g0 in libqcode/CMakeLists.txt (qcode_tests 320/246/74/0)
- [x] D4 [lead] size/RAM measures: BoringSSL -g0 -> release 42,335,312 -> 10,485,936 bytes (.debug 52 KB, symtab kept)
- [x] D4b [sub] apps/qcode/CMakeLists.txt: `cmake -E rm -rf` the build webui/ copy before copy_directory (build copy now == src)
- [x] D5 [lead] verify (qcode_tests, webui tests, release build, Playwright, size before/after)
- [x] D6 [lead] commit + push (user asked 2026-11-29)

## Systems
- Evidence: `artifacts/js_dead_scan.{py,txt}`, `css_dead_scan.txt`, `cpp_unref_scan.txt`/`cpp_unref_filtered.txt`, `binary_sizes_before.txt`, `ram_malloc_arena.txt`.
- WebUI dead (verified, no product caller):
  - 2D-mascot sentiment pipeline: `sentiment-llm.js` (`classifySentiment`/`refineClip` never called; app.js:93-101 only exposes get/setEndpoint on `window.qcodeSpiddy`) + `emotions.js` (imported only by sentiment-llm; CATALOG = pose x emotion x intensity x motion clips of the removed CSS mascot) + `tools/spiddy_sentiment_bridge.py` + `docs/spiddy-sentiment.md`.
  - 2D pose leftovers: `roam.js roamStateFor` (tests only), `hero.js heroPoseForTool/heroPoseForToolEvents/heroEmotionForToolEvents/POSE_EMOTION` (used only by roamStateFor).
  - Unused exports: `personality.js SPIDDY/quipFor/moodFor`, `hero3d.js hero3dQuipFor/expressionForEmotion/hero3dAvailable` (tests only), `mirage.js mirageAvailable/mirageWasmReady`, `app.js formatModelDropdownLabel`.
  - `src/vendor/` (hljs-entry.js, hljs.min.js = duplicate of vendor-hljs.min.js, hljs-github-dark.min.css): unreferenced; app loads `/vendor-hljs.min.js` (app.js:4349).
  - KaTeX `.ttf`+`.woff` (40 files, ~876 KB): never fetched, `vendor-katex.min.css` lists woff2 first.
  - CSS: 2D mascot styles already gone; remaining unreferenced selectors are hljs runtime classes / dynamic names (not worth touching).
- Live optional features (NOT dead, user decision): Mirage vision bridge (mirage.js, tools/cactus_mirage_bridge.py, scripts/fetch_mirage_wasm.sh), Razorpay checkout (route_payments.cpp + checkout.html/js), the 3D mascot (hero3d.js 107 KB + three.js 603 KB loaded eagerly at index.html:356), TUI (ftxui ~600 KB of binary).
- C++ dead: `libqcode/src/core/zen_bun_proxy.{h,cpp}` (not in any CMakeLists; only an unused #include in tests/unit/openai_client_test.cpp:13), `ProviderTransform::top_k` (provider_transform.h:50, never called). Everything else is referenced (nm scan, constructors filtered).
- Binary: 40.4 MB, of which 32 MB is DWARF from BoringSSL, which forces `-ggdb` (third_party/boringssl/CMakeLists.txt:101) and LTO carries it into the link. `objcopy --strip-debug` -> 9.9 MB (symtab kept, so the crash handler's `backtrace_symbols_fd`, server.cpp:66-72, still prints names); strip-all 8.3 MB. Debug info is not in a LOAD segment, so RAM is unaffected. BoringSSL itself (877 KiB) is live: opencode-go uses opencode.ai via zen_boringssl_transport.
- RAM: fresh server idle 15.1 MB, 20.5 MB after 30 turns (perf_guard); MALLOC_ARENA_MAX=2 identical. Live server 95 MB RSS with 11 sessions -> data, not code.
- Release binary has RPATH `/home/abhi/project/qcode/build/host-release/third_party/zlib-cmake/zlib:/home/abhi/miniconda3/lib` and links conda libssl/libcurl: deployed server depends on the build dir and conda.

## Result
- Commit `4bb621c1` chore: remove dead 2D-mascot code and unused C++, strip BoringSSL debug info (main -> github/main); 47 deletions + 25 modified files (C++: zen_bun_proxy.{h,cpp}, ProviderTransform::top_k; WebUI: sentiment-llm.js, emotions.js, src/vendor/, 40 KaTeX ttf/woff, 2D pose helpers, unused exports, personality.js 165->39 lines; tools/spiddy_sentiment_bridge.py, docs/spiddy-sentiment.md; build: BoringSSL -g0, webui copy prune).
- Size: release binary 42,335,312 -> 10,485,936 bytes; tracked WebUI src 7.93 MB -> 7.09 MB.
- Verified: webui 242/242 (was 248, 7 dead-code tests removed, 1 added), qcode_tests 320/246/74/0, release build, Playwright :9080 + :9097 clean, TLS smoke (opencode-go upstream 429 lockout, same on baseline).
- Not deployed: /usr/sbin/qcode still the 16:27 build (functionally same; only size differs).
- Follow-up suggestions: lazy-load three.js/hero3d when mascot off; RPATH/conda deps of release binary; Android duplicate .so; CPPHTTPLIB_THREAD_POOL_COUNT=64 (76 threads); prompt CLI silently falls back to gemini-web on 429 lockout and then hangs.

## Log
- 2026-11-29 17:53 [lead] task opened; inventory started (release binary 42.3 MB, of which ~32 MB .debug_*).
- 2026-11-29 18:18 [lead] inventory done (see Systems); launching D2 (WebUI) and D3 (C++/build) in parallel.
- 2026-11-29 18:25 [lead] D2/D3 on opencode-go:deepseek-v4.1-flash failed instantly (HTTP 404 not_found_error "model: deepseek-v4.1-flash"); no edits made. User: delegate only to haiku from now on -> relaunching D2/D3 on anthropic:claude-haiku-5-5.
- 2026-11-29 18:35 [D2] WebUI dead code removed: sentiment-llm/emotions/vendor/ + 40 KaTeX ttf/woff (CSS fallbacks stripped), 2D pose helpers, unused exports, spiddy bridge+doc; tests 248->242 pass; import/URL checks clean; uncommitted (deletions staged via git rm).
- 2026-11-29 18:36 [sub] done (anthropic:claude-opus-5-5): D2 remove dead WebUI code
- 2026-11-29 18:38 [D3] C++ dead code + -g0 verified: zen_bun_proxy.{h,cpp} removed (staged git rm), top_k decl/def/module export removed, openai_client_test include removed; BoringSSL -g0 snippet in libqcode/CMakeLists.txt:191-197 (flags.make: -ggdb ... -w -g0); qcode_tests 320 ran/246 pass/74 skip/0 fail; no commit.
- 2026-11-29 18:38 [sub] done (anthropic:claude-opus-5-5): D3 C++ dead code + -g0
- 2026-11-29 18:50 [lead] D2/D3 reports checked: haiku timed out on both, harness fell back to opus. Live WebUI Playwright load on :9080: 0 console errors, 0 failed/4xx requests, KaTeX woff2 200 (artifacts/d5_live_9080.png). Release rebuild running (artifacts/release_build.log); D2b launched on haiku.
- 2026-11-29 18:40 [D2b] personality.js: removed riskyToolEvent/conscienceFor/voiceFor/RISKY/CONSCIENCE/commandOf (no src callers), VOICE trimmed to look+idle, lineFor+hash kept; 165->39 lines; test 674-705 rewritten; webui tests 242 pass/0 fail; docs had no refs; uncommitted
- 2026-11-29 18:40 [sub] done (anthropic:claude-haiku-5-5): D2b personality.js leftovers
- 2026-11-29 18:43 [lead] release rebuild OK: 10,485,936 bytes (was 42,335,312), .debug_* 52 KB, .symtab present (artifacts/binary_sizes_after.txt). qcode_tests 320/246/74/0 (artifacts/d5_qcode_tests.txt; binary newer than edits, no top_k symbol).
- 2026-11-29 18:55 [lead] smoke :9097 (new) vs :9098 (/usr/sbin/qcode baseline): both start, serve WebUI (Playwright 0 errors, artifacts/d5_release_9097.png), TLS to opencode.ai works; opencode-go deepseek-v4.1-flash returns 429 with Retry-After 112751 s (quota lockout, upstream) and auto-falls back to gemini-web which hangs -> identical on baseline, not a regression. Idle RSS new 24.1 MB vs old 21.6 MB (+session data; within noise). Found build webui/ copy keeps deleted files -> D4b.
- 2026-11-29 18:53 [D4b] CMakeLists webui step now does cmake -E rm -rf of the webui out dir before copy_directory (apps/qcode/CMakeLists.txt:121); make qcode-webui-assets rebuilt: no sentiment-llm.js/emotions.js/vendor/, 0 ttf/woff, 20 woff2, tree matches apps/webui/src; uncommitted
- 2026-11-29 18:53 [sub] done (anthropic:claude-haiku-5-5): D4b prune stale webui copy
- 2026-11-29 19:10 [lead] committed 4bb621c1 (69 files, +56/-1610); task records committed separately; pushing to github/main.
