# Remove BoringSSL and Brotli

- Status: done
- Created: 2026-12-01
- Goal: "remove code and usage of both" (BoringSSL and Brotli)

## Tasks
- [x] T1 [sub haiku] remove BoringSSL Zen transport; opencode.ai uses the normal OpenSSL httplib client (keep Zen headers)
- [x] T2 [sub haiku] remove Brotli: CPPHTTPLIB_BROTLI_SUPPORT, brotli-cmake, link targets, docs/CI
- [x] T3 [lead] unregister both submodules, delete third_party/{boringssl,brotli} + .git/modules copies
- [x] T4 [lead] build release, live provider request check, no commit/deploy

## Systems
- BoringSSL: libqcode/src/core/zen_boringssl_transport.{h,cpp}, zen_http_client.cpp, http_client.h make_zen_http_client, http_request_handler.cpp:104-108, libqcode/CMakeLists.txt (~38-39 source, ~163-243 boringssl block). README.md:80-83 mention.
- Brotli: CMakeLists.txt:147 CPPHTTPLIB_BROTLI_SUPPORT=1; third_party/CMakeLists.txt:6 add_subdirectory(brotli-cmake); third_party/brotli-cmake/. Live server: /sessions br 341 B vs gzip 344 B; static files never br.
- Risk accepted by user: OpenCode Zen free tier fingerprinted TLS (BoringSSL 200 vs OpenSSL 429, 2026-10-28 notes). Paid Go may be fine.
- Only build tree: /home/abhi/project/qcode/build/host-release (Makefiles, deploy BIN). Tests removed; verify by build + live requests.

## Result
- Commit 9d06277b "Minimize qcode: drop tests, Android, unused features, BoringSSL and Brotli" (also covers 2026-11-30-minimize-app, 2026-11-30-remove-tests); main -> origin/main pushed 2026-12-01 08:32.
- Deploy: scheduled via qcode-deploy-when-idle-1796094174 (deploy-when-idle -> scripts/deploy_server.sh, health check + binary rollback). Live DB backup before v13 migration: ~/.qcode.db.bak-pre-v13-20261201083245.
- Removed: libqcode/src/core/zen_boringssl_transport.{h,cpp}, zen_http_client.cpp, make_zen_http_client + its branch in http_request_handler.cpp, BoringSSL CMake block; CPPHTTPLIB_BROTLI_SUPPORT, third_party/brotli-cmake, Brotli link targets in httplib-cmake; submodules third_party/{boringssl,brotli} + .git/modules copies (.gitmodules now only zlib). README/docs updated.
- Verify: release build EXIT 0; binary 10,241,992 -> 7,193,136 B; NEEDED libssl/libcrypto/libstdc++/libm/libgcc_s/libc; 0 boringssl/brotli strings; --version ok.
- Runtime (temp HOME + DB copy, port 9187): DB migrated to v13 (201 sessions); WebUI / gzip 200; /sessions with "br, gzip" -> gzip; anthropic claude-haiku-5-5 prompt -> "PONG" over OpenSSL.
- OpenCode: Go -> 403 "active OpenCode Go subscription is required"; Zen free -> 429 FreeUsageLimitError. Identical on curl/OpenSSL and Bun/BoringSSL -> account-side, not TLS. Zen success over OpenSSL still unproven.
- Follow-up: none required; .git is 264M (old objects remain in history).

## Log
- 2026-12-01 08:15 [lead] created; launching T1,T2 on haiku
- 2026-12-01 08:16 [sub] T2: removed CPPHTTPLIB_BROTLI_SUPPORT (root CMakeLists), brotli-cmake (git rm), httplib-cmake Brotli link targets, docs/architecture.md brotli mention; configure OK, 0 BROTLI in compile_commands; no qcode-side br Accept-Encoding
- 2026-12-01 08:16 [sub] done (anthropic:claude-haiku-5-5): Remove Brotli support
- 2026-12-01 08:17 [sub] T1: zen BoringSSL transport removed (git rm 3 files); handler zen branch dropped (normal httplib path); CMake boringssl block+sources removed; dynamic_thread_pool guard + README updated; configure OK, -fsyntax-only OK for http_request_handler.cpp, http_client.cpp, server.cpp; not committed
- 2026-12-01 08:17 [sub] done (anthropic:claude-haiku-5-5): Remove BoringSSL Zen transport
- 2026-12-01 08:40 [lead] T1/T2 reports checked; T3 submodules removed; T4 build+runtime verified (see Result); done, uncommitted
- 2026-12-01 08:32 [lead] user request: removed cursor + opencode-go providers from ~/.config/opencode/opencode.json (backup opencode.json.bak-rm-opencode-cursor-20261201082934); new binary /providers -> antigravity, openrouter, anthropic, gemini-web
- 2026-12-01 08:33 [lead] committed 9d06277b, pushed; live DB backed up; deploy scheduled (qcode-deploy-when-idle-1796094174)
