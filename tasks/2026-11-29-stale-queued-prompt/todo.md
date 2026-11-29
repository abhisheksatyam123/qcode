# Stale queued prompt indicator in WebUI

- Status: active
- Created: 2026-11-29
- Goal: "i still see queued prompt in ttd 3 web UI can you fix that?"

## Tasks
- [x] Q1 [sub deepseek] server: expose pending prompts (snapshot + GET /session/{id}); WebUI: reconcile promptQueue with server truth on snapshot, on turn end and on refresh; tests
- [x] Q3 [sub haiku] redesign queued prompts UI (user: "and its not pretty also")
- [x] Q2 [lead] verify: qcode_tests, bun test, Playwright repro (queue prompt, drop stream, resume -> indicator clears), release; commit/deploy when user asks

## Systems
- Evidence: session ttd 3 = 278c967d-7ed9-45a0-bc9f-164808785f3a (generating since turn 1795935980542 ~12:16). Last user row id 310524 "I want you to start  working in parrelel  andkeep updating" created 14:10:27; server log qcode-server-278c967d-...log:7569 starts a generation at 14:10:27 => server consumed it; server queue table `queued_prompts` in ~/.qcode.db empty.
- Client queue: apps/webui/src/app.js `session.promptQueue` (in memory only, not persisted). Added in queuePrompt (:4178-4181) and the 202 path (:4114). Removed ONLY by applyInjectedPrompt (:3929-3931, on `backend.user.message.injected`), dropQueuedPrompt (POST failure / turn already over), cancel (:7568), queue chip removal (:2753/:2776). applyTurnEvent drops all events when `!stream.msg` (:3971). applySnapshot (:3914) and endStream (:3875) never touch promptQueue.
- Server: POST generate while generating pushes to session->pending_prompts and returns 202 (route_session.cpp:537-550); running turn takes them at next model request (take_queued_prompts :602-607); leftovers continue the turn after run_generation and publish UserMessageInjected (:625-642). Resume snapshot built route_session.cpp ~360-375 (no pending list). DELETE /session/{id}/queue :1007. Events trimmed (trim_events) -> a late resume gets only a snapshot, so injected events can be missed.
- Invariant to use: once the server turn is over (generating=false), pending_prompts is empty (drained at :627). While generating, the server's pending_prompts list is the truth for "still queued".

- Q1 done: GET /session/{id} + session.snapshot carry `queued_prompts`; utils.js reconcilePromptQueue; app.js queueInFlight, reconcile in applySnapshot/endStream/refreshSession. Normal flow verified in Playwright (artifacts/queue-desktop-{queued,after}.png): queue clears after consumption.
- UI today (artifacts/queue-desktop-queued.png): 3 redundant signals — toast "Prompt queued ×2", in-chat `.queued-block` (renderQueuedBlock app.js:2860, css style.css:1164-1179, dashed beige box, "/clear-queue to cancel" hint, no per-item remove), and `#queue-indicator` line above composer (index.html:128, style.css:1767, updateQueueIndicator app.js ~4226). Removal logic exists: handleQueueCommand rm (app.js ~2733-2760), handleClearQueueCommand.

## Result (2026-11-29)
- Commit `8ed8e28e feat(prompt,webui): friendlier prompts, visible subagent fallback, honest prompt queue` (one commit for both 2026-11-29 tasks; the WebUI files interleave), trailer `Task: tasks/2026-11-29-stale-queued-prompt`.
- Push: `main` -> `github` at 2026-11-29 15:04.
- Deploy: `qcode-deploy-when-idle-1795944895` scheduled (waits for the two generating sessions, then installs /usr/sbin/qcode and restarts the service).

## Log
- 2026-11-29 14:31 [lead] task opened; root cause: client-only promptQueue never reconciled with server (snapshot/turn end).
- 2026-11-29 14:36 [sub] Q1 done: server exposes queued_prompts (resume snapshot route_session.cpp:366-374, GET /session/{id} :1158-1171); WebUI reconcilePromptQueue (utils.js:935) wired into applySnapshot (:3949-3954), endStream (:3891-3894), refreshSession (:3294-3300), queuePrompt in-flight map (:3922-3935, :4218-4228); C++ ServerRoutesTest 17/17 + full 320 ran/247 pass/0 fail/73 skip; webui 236 pass.
- 2026-11-29 14:36 [sub] done (opencode-go:deepseek-v4.1-flash): Q1 reconcile queued prompts
- 2026-11-29 14:43 [lead] Q1 verified (320/247/0, bun 236, Playwright normal flow clears). User: 'its not pretty also' -> Q3 redesign to haiku.
- 2026-11-29 14:44 [lead] Playwright offline repro (queue, 45 s offline while server consumes it, reconnect): queued items 1 -> 0, server queued_prompts []. artifacts/queue-offline-after.png
- 2026-11-29 14:53 [sub] Q3 done: queued bubbles in chat (queuedBlockHtml utils.js), per-item x, badge on Queue button, no toast/line; bun 248 pass/0 fail; screenshots artifacts/q3-*.png
- 2026-11-29 14:53 [sub] done (anthropic:claude-haiku-5-5): Q3 queued prompts UI redesign
- 2026-11-29 15:00 [lead] Q2 verified: 320/247/0, bun 248, Playwright light/dark/mobile + remove + after-turn + offline; UI redesign live in build tree after manual webui copy.
- 2026-11-29 15:05 [lead] committed+pushed 8ed8e28e (both tasks), CMake webui-assets target verified in both trees, deploy-when-idle-1795944895 scheduled.
- 2026-11-29 21:25 [sub] done (openai:gpt-4o-mini): A
- 2026-11-29 21:26 [sub] done (openai:gpt-4o-mini): A
- 2026-11-29 21:26 [sub] done (openai:gpt-4o-mini): A
- 2026-11-29 21:28 [sub] done (openai:gpt-4o-mini): A
- 2026-11-29 21:28 [sub] done (openai:gpt-4o-mini): A
- 2026-11-29 21:29 [sub] done (openai:gpt-4o-mini): A
- 2026-11-29 21:29 [sub] done (openai:gpt-4o-mini): A
- 2026-11-29 21:29 [sub] done (openai:gpt-4o-mini): A
- 2026-11-29 21:29 [sub] done (openai:gpt-4o-mini): A
