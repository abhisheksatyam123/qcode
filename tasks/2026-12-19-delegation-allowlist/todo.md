# Delegation allowlist (2026-12-19)
Goal: subagents only run on supported models; antigravity = neon, helium, opus-5-5, sonnet-5-5.
- [x] Root cause: task_target.cpp:123-124 passes unknown model ids through (hydrogen accepted)
- [x] gemini_transform: single list of supported antigravity families + is_supported_antigravity_model()
- [x] config.cpp is_model_working: reject unsupported antigravity ids (subagent catalog + failover)
- [x] task_target.cpp: reject ids not in catalog / not working
- [x] build qcode (release) + probe with temp server
- result: artifacts/allowlist_check.txt (0 failures); build: artifacts/build.txt (exit=0)
- [x] Also drop unsupported antigravity ids at config load (picker); README note
- [x] Rebuilt; temp server /providers with hydrogen in config -> dropped + WARN
