# Find gaps to minimize the app

- Status: done
- Created: 2026-11-30
- Goal: "Do you find any gaps which can minimalize this app ?"

## Tasks
- [x] T1 [lead] measure binary symbols, deps, WebUI assets, Android assets, DB schema
- [x] T2 [lead] scope: user said "do 1-6 in parallel" -> items 1-3 (T3-T5) + Cursor, BoringSSL, payments (T7-T9)
- [x] T3 [sub haiku] drop unused study_* schema from session_store.cpp migration v4 (keep user_version bump; no DROP of existing tables)
- [x] T4 [sub haiku] Android: replace stale assets/webui fork with build-time copy of apps/webui/src (exclude *.gz), recursive asset copy in QCodeServerService
- [x] T5 [lead] unregister unused third_party/clickhouse-cpp submodule (git rm --cached + .gitmodules; files left on disk)
- [x] T7 [sub haiku] remove Cursor provider + libcurl dependency
- [x] T8 [sub haiku] (KEPT, gate failed) replace BoringSSL Zen transport with the normal OpenSSL httplib client, only if a live opencode-go/zen request works over OpenSSL; drop boringssl submodule
- [x] T9 [sub haiku] remove Razorpay payments route, checkout page, tests, docs, CI env
- [x] T6 [lead] verify: build, qcode_tests, smoke; no commit/deploy unless asked

- [x] T10 [sub haiku] DB migration v12 DROP study_* tables (0 rows; user: "remove studdy database tables entierly"); remove Android study tools/samples (notes_tools curriculum/quiz scripts, notes_sample, NotesVaultBootstrap seeding)
- [x] T11 [sub haiku] remove Spiddy mascot + 5 spiddy themes + Mirage bridge from WebUI, tools, scripts, docs, tests
- [x] T12 [sub haiku] remove Gemini-web bridge (tools/gemini_web_*, provider json, doc)
- [x] T13 [lead] verify build/tests/smoke/Playwright; no commit/deploy
- Pending user approval (not done): drop subagent_runs(9 rows)/subagent_arms(10)/benchmark_definitions(8); remove whole Android app; file browser/editor, mermaid, frontmatter nav.

- [x] T14 [sub haiku] migration v13: DROP subagent_runs, subagent_arms, benchmark_definitions (user approved data loss); drop their creation in v10; remove benchmark_definitions from scripts/db_model_capabilities.py
- [x] T15 [sub haiku] remove the whole Android app (apps/android, fetch_android_python.py, build.py android platform, CMake/presets, __ANDROID__ code paths, CI, docs)
- [x] T16 [lead] verify; no commit/deploy
- User kept: file browser/editor, mermaid, frontmatter nav (do not remove).

## Systems
- Release binary 10.5 MB; sized symbols: qcode 2257 KB, BoringSSL 923 KB (zen transport only, alongside system OpenSSL), httplib 673, nlohmann 631, sqlite 438, ftxui 416, brotli 235, stb_image 146, md4c 75.
- libcurl used only by `libqcode/src/providers/cursor/cursor_http2.cpp`; pulls ~15 conda libs (krb5, ssh2, idn2, nghttp2...). Cursor provider 3270 lines; last cursor session 2026-09-08 (2 sessions total in ~/.qcode.db).
- Repo: third_party/boringssl 258 MB (140 MB wycheproof test vectors), brotli 64 MB (29 MB js/), clickhouse-cpp submodule unused.
- DB: study_courses/chapters/topics/questions/attempts tables created in session_store.cpp:295-330, no code reads/writes them, 0 rows. benchmark_definitions (8 rows) not referenced in code.
- Android: assets/webui is a stale fork (app.js 118 KB, last touched b7dc1a1b 2026-11-11) + pdf.js 1.4 MB loaded only by index.html; desktop WebUI is apps/webui/src.
- WebUI: SymbolsNerdFontMono.woff2 1.18 MB (unicode-range lazy); mascot code hero3d/hero/roam/mirage/personality 2731 lines + three.js 603 KB; Razorpay payments route (route_payments.cpp 223 lines + checkout.html/js) not configured on this server (no RAZORPAY env).

- Evidence for T8: `curl`/python (OpenSSL 3) GET https://opencode.ai/zen/v1/models and /zen/go/v1/models -> HTTP 200. opencode-go = most used provider (46 sessions); zen path chosen in libqcode/src/core/http_request_handler.cpp:104 via is_opencode_zen_url (host contains opencode.ai).
- Payments: .env (gitignored) has RAZORPAY test keys but server never loads them; live /api/payments/config -> "payments are not configured". Leave .env untouched.
- Migration check (artifacts/migration_check.txt): fresh DB user_version 11, no study_* tables; copy of real DB keeps 5 empty study tables, version 11.
- qcode_tests after T3-T5: 265 pass / 3 skip / 0 fail.

- T8 decision: keep BoringSSL. scratchpad/status.md:22-27 (2026-10-28): opencode.ai fingerprints TLS — Bun/BoringSSL -> 200, OpenSSL -> 429 FreeUsageLimitError; cipher/ALPN tuning did not help. Today's probes 429 on both stacks (quota), so no evidence it can go.
- T7: unknown "cursor" entries in opencode.json skipped by is_supported_provider (libqcode/src/config/config.cpp:680-684).

## Result
- Commits: none (not asked). Uncommitted in /home/abhi/projects/qcode: 77 files, +137 / -10401 lines.
- Removed: study_* schema creation, stale Android WebUI fork (now synced from apps/webui/src by Gradle), clickhouse-cpp submodule, Cursor provider + libcurl, Razorpay payments. Kept: BoringSSL (needed for opencode.ai TLS fingerprint).
- Release binary 10,554,248 -> 10,241,992 bytes; libcurl no longer NEEDED; miniconda runtime libs 19 -> 4.
- Verification: debug build clean; qcode_tests 258 ran / 255 pass / 3 env-gated skip / 0 fail; node --test 221/221; smoke 5/5; orchestrator + interrupt smoke on release binary pass; migration check on fresh + copied real DB.
- Not verified: Android gradle build (no SDK); javac + copy-driver check of QCodeServerService only (artifacts/t4-javac).
- Round 2: study tables dropped by migration v12 (checked on a copy of the real DB: v11 -> v12, 5 study tables gone, sessions/messages unchanged); Android study scripts, samples and seeding removed; Spiddy mascot + 5 themes + Mirage removed; Gemini-web bridge removed.
- Round 2 verification: debug build clean; qcode_tests 259 ran / 256 pass / 3 skip / 0 fail (incl. DropsStudyTablesOnUpgradeToV12); node --test 195/195; smoke 5/5; Playwright on built binary: no errors, no removed-asset requests, stale 'spiddy' theme falls back; release build OK, orchestrator/interrupt smoke pass.
- Round 3 (user approved): migration v13 drops subagent_runs, subagent_arms, benchmark_definitions (+ index); scripts/db_model_capabilities.py no longer creates benchmark_definitions. Whole Android app removed: apps/android, libqcode/drivers/android symlink, fetch_android_python.py, build.py android platform, android presets, __ANDROID__ code paths, docs. User then said "delete android": deleted on-disk apps/android (moved to /home/abhi/tmp backup, then deleted), /home/abhi/tmp/t8-backup-*.tar, android-stubs artifacts, /home/abhi/tmp/{android-pay.png,fetch_android_python.py.orig}.
- Round 3 verification: debug build clean; qcode_tests 260 ran / 257 pass / 3 skip / 0 fail (DropsUnusedTablesOnUpgradeToV13 OK); node --test 195/195; smoke 5/5 pass (WebuiStop via local chromium earlier round); release build OK; orchestrator/interrupt smoke pass.
- Kept per user: file browser/editor, mermaid, frontmatter nav.
- Deploy: none (user: no deploy for now). Deploying will migrate the live ~/.qcode.db to v13 (drops study_* and the 3 unused tables).

## Log
- 2026-11-30 00:40 [lead] created; measurements recorded in Systems
- 2026-11-30 00:50 [lead] scope A chosen per 'continue' instruction; launching T3,T4 on anthropic:claude-haiku-5-5
- 2026-11-30 20:15 [sub] T3: v4 migration now only bumps user_version (study_* CREATEs removed, no DROP; kSchemaVersion (void) kept); docs/architecture.md:99 updated; not built
- 2026-11-30 20:15 [sub] done (anthropic:claude-haiku-5-5): Drop unused study schema
- 2026-11-30 20:17 [sub] T4: removed stale apps/android assets/webui (git rm); build.gradle Sync task syncQcodeWebui copies apps/webui/src (excl *.gz) into build assets; QCodeServerService.copyAssetFolder now recursive + cleans target; docs/building.md note; javac + fake-AssetManager driver OK (artifacts/t4-javac); not run under Gradle (no SDK); PDF viewer (pdf.js) gone on Android - desktop has none; not committed
- 2026-11-30 20:17 [sub] done (anthropic:claude-haiku-5-5): Android WebUI from desktop source
- 2026-11-30 20:25 [lead] T3-T5 verified (build clean, 265/0 fail, migration check); launching T7-T9 in parallel on haiku
- 2026-11-30 20:22 [sub] T8: evidence gate NOT met, no code changed; OpenSSL and Bun both return 429 (Go GoUsageLimitError monthly; Zen FreeUsageLimitError on 6 free models), so no OpenSSL completion proven; BoringSSL removal deferred, see artifacts/t8_openssl_probe*.txt
- 2026-11-30 20:22 [sub] done (anthropic:claude-haiku-5-5): Replace BoringSSL Zen transport
- 2026-11-30 20:22 [sub] T9: Razorpay removed (route_payments.cpp, checkout.html/js + .gz, checkout.test.js, route/header/CMake/test refs, RazorpaySignature+PaymentRoutes tests); bun test 221/0 (node absent); g++ -fsyntax-only OK for server_routes_test.cpp & route_system.cpp; .env untouched
- 2026-11-30 20:22 [sub] done (anthropic:claude-haiku-5-5): Remove Razorpay payments
- 2026-11-30 20:25 [sub] T7: Cursor provider + libcurl removed (libqcode/src/providers/cursor, cursor.h, CURL in CMake/CI/install.sh/README); unknown 'cursor' config entry skipped via is_supported_provider (config.cpp:682); 10 edited .cpp syntax-checked OK, no cmake build; not committed
- 2026-11-30 20:25 [sub] done (anthropic:claude-haiku-5-5): Remove Cursor provider and libcurl
- 2026-11-30 20:55 [lead] T7+T9 verified: debug build clean; qcode_tests 258 ran/255 pass/3 skip/0 fail; node --test 221/0; smoke 5/5 (TUI via pyte, WebuiStop via local chromium). T8 kept BoringSSL (TLS fingerprinting evidence). Release build running.
- 2026-11-30 21:10 [lead] release build OK (10.24 MB, no libcurl); orchestrator/interrupt smoke pass; task done, uncommitted
- 2026-11-30 21:30 [lead] user: remove study tables entirely, remove Android WebUI copy, remove non-essential features; 'let me know first' answered with A/B/C list; proceeding with A minus data-bearing tables; launching T10-T12 in parallel
- 2026-11-30 21:01 [sub] T12: git rm gemini-web bridge (2 tools py, provider json, docs); .gitignore .wrangler/ entry removed (dir left on disk); no C++ change (keyring commit a21bc465 is antigravity-only); gemini-4-hydrogen model ids kept
- 2026-11-30 21:01 [sub] done (anthropic:claude-haiku-5-5): Remove Gemini-web bridge
- 2026-11-30 21:02 [sub] T10: DB migration v12 drops study_* (session_store.cpp + GLOB test, v11->v12); Android study scripts/notes_sample removed, NotesVaultBootstrap seeding stripped (javac ok); architecture.md study bullet removed
- 2026-11-30 21:02 [sub] done (anthropic:claude-haiku-5-5): Drop study tables and Android study tools
- 2026-11-30 21:05 [sub] T11: removed Spiddy mascot (hero3d/hero/roam/personality), 5 spiddy themes, Mirage bridge (mirage.js, tools/cactus_mirage_bridge.py, fetch script, docs); app.js/style.css/index.html/tests/webui.md edited; node --test 195/195 pass; browser probe T11_PROBE_OK (spiddy stale->qcode-light, qcode, qcode-light); no C++ change; not committed
- 2026-11-30 21:05 [sub] done (anthropic:claude-haiku-5-5): Remove Spiddy mascot and Mirage
- 2026-11-30 22:20 [lead] T10-T12 verified (see Result); restored .wrangler/ ignore rule; task done, uncommitted
- 2026-11-30 22:30 [lead] user: 'go ahead with 1,2. dont remove 3' -> T14 (drop 3 tables), T15 (remove Android app); launching in parallel
- 2026-11-30 21:16 [sub] T14: v10 now version-bump only; v13 DROPs subagent_runs/subagent_arms/benchmark_definitions (+idx); tests user_version->13 + new DropsUnusedTablesOnUpgradeToV13; db_model_capabilities.py benchmark parts removed (also fixed missing comma after pulse-alpha tuple); syntax-checked; NOT built/run tests
- 2026-11-30 21:16 [sub] done (anthropic:claude-haiku-5-5): Drop 3 unused DB tables
- 2026-11-30 21:19 [sub] T15: removed apps/android from index (git rm --cached, 738 files; files left on disk), fetch_android_python.py git rm; build.py/lint.py/CMake/presets/.gitignore/docs/C++ __ANDROID__ branches cleaned; syntax checks 8/9 pass (cxx_modules_test needs clang modules, not in compile DB); not committed; see artifacts/t15_syntax.txt
- 2026-11-30 21:19 [sub] done (anthropic:claude-haiku-5-5): Remove the Android app
- 2026-11-30 22:55 [lead] T14/T15 verified; user 'delete android' -> deleted all Android leftovers and backups; task done, uncommitted
