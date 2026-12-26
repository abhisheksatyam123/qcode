# Prompt reminder removal, single paper theme, scrolling paper texture
- Status: done (binary install pending user approval)
- Created: 2026-12-18
- Goal: (1) remove the "per-turn" part of the system prompt that costs context every request; (2) keep only one paper theme; (3) paper texture/flecks must scroll with the chat.

## Tasks
- [x] T1 drop orchestrator-reminder (turn_prefix.cpp, prompt lists, route, docs); relabel viewer section
- [x] T2 remove ink-paper theme (themes.json -> gen_themes.py, CSS extras), map saved ink-paper -> qcode-light
- [x] T3 paper texture on #chat-container with background-attachment: local
- [x] T4 build, gen --check, verify prompt via isolated server, screenshot scroll test

## Systems
- Per-turn text = build_turn_system_prompt(): orchestrator-reminder.md (~103 tok, restates orchestrator.md) + model catalog + env block, appended to system prompt once per request.
- Themes: qcode-light (QCode Paper, from user mock-up, OS-light default) and ink-paper share html[data-ui="paper"] base. Keep qcode-light.
- Texture: style.css `html[data-ui="paper"] #main-area { background: var(--paper-layers) }`; scroller is #chat-container.

## Result
- Prompt: orchestrator-reminder removed (~103 tok/request); viewer section relabelled "Runtime context (end of system prompt)". artifacts/prompt-check.txt
- Themes: ink-paper removed (gen_themes --check: 3 themes); saved ink-paper -> qcode-light.
- Texture: #chat-container paper layers, attachment local. artifacts/scroll-texture.out (OLD fixed, NEW scrolls; Chromium+Firefox, 1180 and 412 wide).
- Build: cmake --build build/host-release --target qcode OK, no compiler warnings (artifacts/build.log).
- WebUI deployed to ~/.local/bin/webui (backup artifacts/webui-backup). Binary NOT installed: prompt change needs scripts/deploy_server.sh (restarts qcode-server). No commit.

## Log
- 2026-12-18 [lead] implemented T1-T3, verified, webui deployed; binary deploy awaits approval
