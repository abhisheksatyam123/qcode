# Project gaps audit

- Status: open
- Created: 2026-11-29
- Goal: "ANy other gaps you find which might be complicating this project" — find the structural gaps (build/CI, runtime robustness, tests/docs) that keep slowing this project down, with file:line evidence, ranked by impact.

## Tasks
- [ ] G1 [sub deepseek] build/CI/repo hygiene audit -> artifacts/gaps-build.md
- [ ] G2 [sub deepseek] runtime robustness audit -> artifacts/gaps-runtime.md
- [ ] G3 [sub haiku] tests/docs/onboarding audit -> artifacts/gaps-tests-docs.md
- [ ] G4 [lead] merge into one ranked list, verify the top claims, answer the user

## Systems
- Repo /home/abhi/projects/qcode (C++ libqcode + apps/qcode server/cli + apps/webui Bun/JS + apps/android). Two parallel build trees: /home/abhi/project/qcode/build (Makefile, host-release) and /home/abhi/projects/qcode/build/host-debug-tests (ninja). CI: .github/workflows/{ci,release}.yml. Tests: tests/unit (gtest), apps/webui (bun test), Playwright ad hoc scripts in ~/tmp/e2e.
- Gap reports are advisory only: no source changes in this task.

## Result

## Log
- 2026-11-29 15:20 [lead] task opened; three parallel audits launched.
