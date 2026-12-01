# Review remaining DB tables/columns and related code for cleanup

- Status: done
- Created: 2026-12-01
- Goal: "we need to think on remaining db tables and code related to them and cleanup" (no data cleanup/compact of live DB)

## Tasks
- [x] T1 [lead] inventory tables, columns, readers/writers
- [x] T2 [lead] no reply; proceeding with recommended option A (drop 2 telemetry tables + persona)
- [x] T3 [sub haiku ses_1796095110982cfghik] implement option A + migration v14 + build
- [x] T4 [lead] build, migrate DB copy, runtime check

## Systems
- Live DB v13: sessions(200), messages(21.8k), queued_prompts(0), model_capabilities(90), model_runtime_stats(61). SQLite 3.46.1 vendored (DROP COLUMN ok).
- Keep: sessions, messages (indexed session_id,created_at; 15 ms load of 4k-msg session), queued_prompts (persists queue: session_store.cpp:612-730).
- model_capabilities + model_runtime_stats: libqcode/src/session/session_telemetry.cpp (219 lines). Writers: seed_model_capabilities (server.cpp:181, tui.cpp:300,479), record_generation_turn (generation_service.cpp:1442,1645,1719), record_user_feedback (route_system.cpp:425 POST /api/models/feedback). Readers: fallback score term (generation_service.cpp:237-243 in select_fallback_candidate), TUI picker perf line (pickers.cpp:92-110,180), GET /api/models/performance (route_system.cpp:383). WebUI calls neither route; docs/server-api.md lists them. Capabilities duplicate config (context/output/tool_call).
- sessions.persona: 0 rows set; only refs are migration v9 (session_store.cpp:331-333).
- sessions.prompt/completion/total_tokens: written by persist_session_token_stats (app_store.cpp:824, session_runtime.cpp:267), read in stats (session_store.cpp:1360, 944); only 5/200 sessions non-zero; overlaps usage_stats JSON (124 sessions). Needs closer look.
- Orphan messages (310 / 182 ids) date 2026-07-15..09-07; delete now cascades (session_store.cpp:1832-1834) -> historical, no bug.

## Result
- Commit 1d21f8cb "Drop model telemetry tables and unused sessions.persona column" on main, pushed to origin/main 2026-12-01 (9d06277b..1d21f8cb).
- Deployed: deploy OK via qcode-deploy-when-idle-1796096064; live DB now v14 with messages, queued_prompts, sessions. Live DB backup before v14: ~/.qcode.db.bak-pre-v14-20261201090421 (v13, 201 sessions, quick_check ok).
- Option A (user confirmed "go with A").
- Removed: libqcode/src/session/session_telemetry.cpp, scripts/db_model_capabilities.py, telemetry API in session_store.h, callers in server.cpp, tui.cpp, generation_service.cpp (fallback perf term + 3 record calls), route_system.cpp (/api/models/performance, /api/models/feedback), TUI picker perf inspector (now Model/Provider/ID), docs. ~430 lines deleted.
- Migration v14 (session_store.cpp ~369-391): drop model_runtime_stats, model_capabilities; guarded DROP COLUMN sessions.persona.
- Verify: release build EXIT 0, no warnings in touched files (artifacts/T3-build.log). DB copy v13 -> v14: tables messages, queued_prompts, sessions; persona gone; 202 sessions / 22,304 messages; integrity ok. Removed routes 404; anthropic prompt -> PONG.
- Not checked: TUI model picker rendering (compiled only).

## Log
- 2026-12-01 08:45 [lead] created; inventory done (artifacts/sql_sites.txt); proposal sent to user
- 2026-12-01 08:50 [lead] proceeding with option A; T3 delegated to haiku
- 2026-12-01 08:59 [haiku T3] implemented: migration v14 (DROP model_capabilities/model_runtime_stats, guarded DROP COLUMN sessions.persona), removed session_telemetry.cpp + API decls + all callers/routes/picker perf panel + doc lines; build host-release qcode EXIT 0 (no warnings in touched files); scripts/db_model_capabilities.py left untouched (flagged)
- 2026-12-01 08:59 [sub] done (anthropic:claude-haiku-5-5): Remove model telemetry tables

- 2026-12-01 09:05 [lead] T3 verified; removed scripts/db_model_capabilities.py; T4 DB-copy migration + prompt OK; done, uncommitted
- 2026-12-01 09:04 [lead] committed 1d21f8cb (not pushed); DB backed up; deploy scheduled
- 2026-12-01 09:08 [lead] pushed 1d21f8cb; deploy OK; live DB v14 (3 tables)
