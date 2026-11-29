COMMON RULES (all jobs)
- Repo: /home/abhi/projects/qcode (C++20 + CMake/ninja; WebUI in apps/webui, plain JS). Always `cd` explicitly; the shell cwd may be a deleted dir.
- Task folder: /home/abhi/projects/qcode/tasks/2026-11-29-prompt-enhancements/ — read todo.md first. Never rewrite it; you may append ONE log line at the end with a single `>>` append: `- YYYY-MM-DD HH:MM [sub] <event>`. Put any scripts/logs you create in its artifacts/.
- Three other subagents are editing the same repo in parallel. Edit ONLY the files listed as yours. If you think another file must change, say so in your report instead.
- Do NOT edit tests/unit/fixtures/*.txt (golden prompt copies). `PromptFilesTest.DefaultAssembledPromptsMatchCapturedGoldens` (and SubagentTemplate...) may fail because of prompt edits — ignore those golden failures; the lead regenerates goldens at the end.
- Build (memory-limited, serialized with a lock, max -j2 — never run an unscoped build):
  flock /home/abhi/tmp/qcode-build.lock systemd-run --user --scope --collect -p MemoryMax=7G -p MemorySwapMax=1G /bin/bash -c 'export PATH="/home/abhi/miniconda3/lib/python3.14/site-packages/cmake/data/bin:/home/abhi/miniconda3/bin:$PATH"; cd /home/abhi/projects/qcode/build/host-debug-tests && ninja -j2 qcode_tests'
  Tests: cd /home/abhi/projects/qcode/build/host-debug-tests && systemd-run --user --scope --collect -p MemoryMax=4G ./tests/qcode_tests --gtest_filter='<your suites>'  (then the full suite once). Baseline: 297 ran / 224 pass / 0 fail / 73 skipped.
  If the build breaks in a file you do not own, another agent is mid-edit: wait ~2 minutes and retry; do not fix their files.
- Never restart/stop qcode-server (port 9080), never touch /usr/sbin/qcode, no git commit/push, no destructive commands.
- Back claims with file:line. Final report: files changed, what each change does, exact tests run + counts, anything left undone.
- RESTART NOTE: an earlier agent for your job was killed mid-way. Its partial edits are ALREADY in the working tree. Start by reading `git diff -- <your files>` and `git status` (untracked new files) and continue from there: keep good work, fix or finish the rest. Do not revert other jobs' files.
