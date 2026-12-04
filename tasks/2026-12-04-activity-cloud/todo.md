# WebUI: Interactive Thinking Cloud
Facts (from code):
- Turn data: msg.timeline [{kind: thought|text|tool}], msg.toolEvents {tool_name, arguments, result, status, duration_ms}
- Live turns have msg.createdAt (app.js runGeneration/applySnapshot); history has none -> no total time for reloaded turns
- No retry event; amber = backend.error.occurred severity warn/warning (slow model, rate-limit failover)
- Tools registered: bash, task, image (libqcode/src/tools/tool_catalog.cpp)

- [ ] state.activityView ('cloud' default | 'inline'), persisted; Settings toggle
- [ ] renderMessage cloud branch: final answer = text after last tool; everything else -> drawer
- [ ] Living cloud (SVG, glow by state) + ticker; ticker hidden when answer streams
- [ ] Badge pill: time · N tools; hover tooltip (tool sequence); click -> drawer
- [ ] Drawer: reasoning steps (clamped), narration, tool pills (ms, ok/fail) -> payload toggle
- [ ] messageShape / renderSignature / streaming fast path aware of cloud mode
- [ ] Verify in headless Chromium with a simulated turn (all states), screenshots
- [ ] Commit + push
