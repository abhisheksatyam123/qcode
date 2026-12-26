# Subagent reuse first + clearer delegation UI (2026-12-26)
Goal: orchestrator gives follow-up work to existing subagent sessions before starting new ones; delegation is clear in the UI.
- [x] task tool: new spawn needs `fresh: true` when finished subagents exist; otherwise returns the reusable list
- [x] results carry resumed/description metadata; prompts + schema say reuse first
- [x] web UI: task card (New/Continued/Message/..., name, model, real status, instructions + report)
- [x] TUI: same labels, failed tasks not shown as success
- [x] docs, build, end-to-end check with fake model + screenshots
- result: artifacts/e2e.txt (isolated server + fake model), artifacts/tui.txt, artifacts/desktop.png, artifacts/mobile.png
- deploy: scripts/deploy_when_idle.py installs the pinned build (~/tmp/qcode-reuse-ui-pinned) when all sessions are idle; outcome in artifacts/deploy.txt; RESULT: ok 2026-12-26
