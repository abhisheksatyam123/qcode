# G1 — build / CI / repo-hygiene / release audit

**Scope:** read-only audit of build system, CI, repo hygiene, developer workflow, release/deploy tooling.
No builds, no repo writes except this file. Commands run are listed at the bottom.

**Summary.** The project's CI is decorative rather than load-bearing: the only WebUI job cannot succeed
(it runs `npm ci` against a package with no lockfile and `npm run build` against a package.json with no
build script), no WebUI/JS test ever runs in CI, no Android job exists, and lint is not gated. The C++
jobs do build and run gtest for `debug` and `release`, but they do so by calling `scripts/build.py`
with `BUILD_TESTS=ON` in `build/host-{debug,release}`, while `CMakePresets.json` declares
`BUILD_TESTS=OFF` for those same directories — so the presets and the docs that tell contributors to use
them (`CONTRIBUTING.md:21-31`, `docs/building.md:46-51,83-96`) yield a tree with no tests, and the tree
that actually holds the tests (`build/host-debug-tests`) is not a preset and is undocumented. Day-to-day
builds are also structurally expensive and fragile: three live build trees (two of them forked copies of
`host-release`/`host-debug-tests`), all configured against the `/home/abhi/project` symlink farm, with one
ninja tree containing 1512 references to `/home/abhi/project` and 726 to `/home/abhi/projects`; Release
builds turn on LTO for 626 compile commands including 481 in-tree BoringSSL objects, while ccache is
absent locally and deliberately disabled in the CI module path, and unity builds are off. Finally, deploy
copies only the binary to `/usr/sbin/qcode`, so the running server serves the WebUI straight out of the
live source checkout via the compile-time `QCODE_SERVER_WEBUI_DIR` fallback. During the audit the lead
committed `e5e28f32`, which added `.wrangler/` to `.gitignore:71` and started tracking `tasks/`
(33 files, incl. 20 PNGs and `j6_keyring_dump.py`); the repo state below is as of that commit.

| # | gap | evidence (file:line) | impact | suggested fix (1 line) |
|---|-----|----------------------|--------|------------------------|
| 1 | CI's only WebUI job is structurally guaranteed to fail, and no WebUI/JS test runs anywhere in CI | `ci.yml:18-23` caches `apps/webui/package-lock.json`, `ci.yml:25-29` runs `npm ci` + `npm run build`; no lockfile exists (`ls apps/webui` = package.json, src, test) and `apps/webui/package.json:5-7` defines only `test`, no `build`; verified `npm ci` → `EUSAGE: can only install with an existing package-lock.json`; `grep -n "node --test\|bun" ci.yml` empty | high | Replace job with `node --test apps/webui/test/*.test.js` (or add lockfile + a real build script) and make it a required check |
| 2 | Deployed server serves WebUI from the live dev checkout, not from what was built/deployed | `apps/qcode/server/src/server.cpp:217-226` tries `<bindir>/webui`, then compile-time `QCODE_SERVER_WEBUI_DIR`, then relative `apps/webui/src`; `apps/qcode/CMakeLists.txt:65` bakes `QCODE_SERVER_WEBUI_DIR="${CMAKE_SOURCE_DIR}/apps/webui/src"`; `scripts/deploy_server.sh:35,136-138` installs only the binary to `/usr/sbin/qcode` and `/usr/sbin/webui` does not exist (verified `ls`); unit `WorkingDirectory=/home/abhi/project/qcode` (`scripts/systemd/qcode-server.service:9`) | high | Ship/refresh `/usr/sbin/webui` on deploy (CMake `install(DIRECTORY apps/webui/src/)` already exists, `CMakeLists.txt:218-220`) and fail hard when the fallback is taken in a release build |
| 3 | Three forked build trees + symlink farm: same preset name in two real directories, and one tree mixes both source paths | `stat` shows `/home/abhi/project/qcode/build` (inode 25438752) ≠ `/home/abhi/projects/qcode/build` (22286732); every cache says `CMAKE_HOME_DIRECTORY=/home/abhi/project/qcode` (`build/host-debug-tests/CMakeCache.txt`); farm `host-release` is `CMAKE_GENERATOR=Unix Makefiles` while projects' is `Ninja`; `grep -c` in `build/host-debug-tests/build.ninja` → 1512 `/home/abhi/project/qcode`, 726 `/home/abhi/projects/qcode`; docs claim one root (`docs/building.md:10-12`) | high | Reconfigure all trees from one canonical absolute path (the real repo, not the farm), delete the duplicate/farm trees, add a `CMAKE_SOURCE_DIR` sanity check |
| 4 | The documented test workflow produces a tree with zero tests; the real test tree is not a preset | `CMakePresets.json:18` `host-debug` = `BUILD_TESTS:OFF` (+ `:112` `noTestsAction:error`); `CONTRIBUTING.md:21-31` and `docs/building.md:46-51,83-96` prescribe `cmake --preset host-debug` / `ctest --preset host-debug` / `./build/host-debug/tests/qcode_tests`; that binary does not exist (verified `ls`), the tests live in `build/host-debug-tests`, which appears in no preset (`grep -n host-debug-tests CMakePresets.json` empty) | high | Add a `host-debug-tests` configure/build/test preset (BUILD_TESTS=ON) and update docs+CI to use it |
| 5 | Unbounded parallelism is the documented default, on TUs that need ~1 GB each — the exact OOM trigger | Build presets set no `jobs` (`CMakePresets.json:82-103`); `docs/building.md:47,51` and `README.md:56` recommend `cmake --build --preset ... --parallel`; only `scripts/build.py:64-81` caps jobs by `MemAvailable/1.5`; scale: 777 TUs in `build/host-debug-tests/compile_commands.json`, 626 `-flto` commands in `build/host-release/build.ninja`, largest `.o` 15 MB (`server_routes_test.cpp.o`, `cli.cpp.o`) | high | Add `"jobs": 2` to every build preset (and `CMAKE_BUILD_PARALLEL_LEVEL` in configure `environment`) so presets match the memory limit |
| 6 | Release builds pay LTO on 481 in-tree BoringSSL objects, with no ccache anywhere and unity builds off | `CMakeLists.txt:119` sets `CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON` (global, before deps are added); `libqcode/CMakeLists.txt:174` `add_subdirectory(third_party/boringssl ...)` (540 `.cc`); `find build/host-release/third_party -name '*.o'` = 481; `CMakeLists.txt:58-64` skips ccache when C++20 modules are on, and locally `CCACHE_PROGRAM:FILEPATH=CCACHE_PROGRAM-NOTFOUND` in `build/host-debug-tests/CMakeCache.txt`; no `UNITY_BUILD` anywhere; local compiler is GCC (`CMAKE_CXX_COMPILER=/usr/bin/c++`) while CI pins clang-18 (`ci.yml:84-85`), so local builds never exercise CI's module path | med | Put BoringSSL/LTO behind an option for dev builds, install ccache locally, and add one local clang-18 preset |
| 7 | Test binary recompiles server + TUI sources instead of linking the existing static lib | `tests/CMakeLists.txt:31-42` lists 8 `apps/qcode/server/src/*.cpp` + 2 tui sources that are already in `apps/qcode/CMakeLists.txt:44-53` (`qcode-frontend-server`) and `:15-40` (tui); duplicate TUs are the biggest objects (`route_session.cpp.o` 13 MB, `server_routes_test.cpp.o` 15 MB) | med | Link `qcode-frontend-server`/tui libs into `qcode_tests` instead of recompiling the sources |
| 8 | Generated `*.gz` assets live inside the source tree, hidden by a broad ignore rule, and are copied into builds/tarballs | 43 files under `apps/webui/src/**.gz` (all mtime 2026-11-29 15:16); producer is `cmake/compress_webui.cmake:15-21`; hidden by `.gitignore:68` `*.gz` (verified with `git check-ignore -v`); `apps/qcode/CMakeLists.txt:121-127` unconditionally `copy_directory` from `apps/webui/src` into `build/…/webui`, so stale `.gz` ride along into `package_release.sh:44` | med | Generate `.gz` only in the build dir (never in `src`), add `apps/webui/src/**/*.gz` cleanup to the asset target, narrow the ignore rule |
| 9 | Release cut is not documented or reproducible from the repo: it needs a hand-written notes file and three manual version bumps | `release.yml:105` `body_path: docs/release-notes/${{ github.ref_name }}.md` but only `docs/release-notes/v0.2.0.md` exists; `git grep -ln "release-notes\|git tag\|cut a release" -- docs README.md CONTRIBUTING.md` returns nothing; versions hand-maintained at `CMakeLists.txt:4` and `apps/webui/package.json:3` (both `0.2.0`); release jobs build with `BUILD_TESTS=OFF` (`release.yml:36,66`) | med | Add `docs/releasing.md` with the tag/notes/version-bump checklist (or a `scripts/release.py` that bumps + writes the stub) |
| 10 | Repo carries duplicated binary assets and per-agent task output; workspace is 13 GB | tracked `apps/android` = 62.7 MB, of which the same `libpython3.14.so` is committed twice with identical sha256 (`jniLibs/arm64-v8a/` + `assets/python/lib/`); `.git` = 386 MB, 1385 tracked files; build trees 5.1 GB + 3.3 GB + 2.3 GB; `tasks/` now tracked (33 files, 20 PNGs, 1.9 MB) incl. one-off `j6_keyring_dump.py` | med | Store Android prebuilts once (symlink or fetch script), keep task screenshots out of the product repo or in a separate branch |
| 11 | CI coverage holes beyond WebUI: no Android job, no lint, no timeouts/concurrency, release builds ignore the presets | `grep -n android .github/workflows/*` → nothing while `apps/android/gradlew` exists; `scripts/lint.py` is never invoked (only `format.py`, and with `continue-on-error`, `ci.yml:65-67`); no `timeout-minutes`/`concurrency` in `ci.yml`; `release.yml:66-69` configures ad-hoc `cmake -S . -B build/release` instead of `--preset host-release`, and its comment "CI never builds macOS" is inside the macOS CI job | low | Add an Android `./gradlew assembleDebug` job, run `lint.py`, set `timeout-minutes` + concurrency, and drive release from the preset |
| 12 | `third_party/clickhouse-cpp` submodule is unreadable (directory mode 0644), so clickhouse tests cannot build locally | `stat -c '%a' third_party/clickhouse-cpp` → `644`; every read fails (`cat third_party/clickhouse-cpp/CMakeLists.txt` → Permission denied), and `du` reports it unreadable; `tests/CMakeLists.txt:141-149` gates those tests behind `BUILD_CLICKHOUSE_TESTS` | low | `chmod -R u+rwX` the submodule and re-add it (`git submodule update --init third_party/clickhouse-cpp`) |

## Notes / limits

- Impact is judged from code and command output only; no CI run was inspected (no network/API access
  used), so "the WebUI job fails" is established from the deterministic preconditions (`npm ci` without a
  lockfile, absent `build` script), not from a workflow-run log.
- `apps/webui` uses the Node test runner (`apps/webui/package.json:6`), not Bun: `git grep -n -E
  "bun (test|install|run|x)|bunx"` over docs/scripts/.github/webui returns nothing and there is no
  `bun.lock`. Any "run bun test" instruction in task notes is not backed by the repo.
- Repo state moved during the audit: the first `git status --short` showed `?? .wrangler/` and `?? tasks/`;
  commit `e5e28f32` then added `.gitignore:71 .wrangler/` and tracked the task folders. The report table
  reflects the post-commit state.

## Verified by commands

```
git ls-files | wc -l                      # 1385
git status --short ; git status --porcelain --ignored=matching
git check-ignore -v .wrangler/cache/wrangler-account.json apps/webui/src/index.html.gz
cat -n .github/workflows/ci.yml .github/workflows/release.yml
cat -n CMakePresets.json
npm ci --dry-run        (in a throwaway copy of apps/webui/package.json under /tmp/opencode/npmcitest)
ls -la apps/webui ; cat -n apps/webui/package.json
grep -n '"BUILD_TESTS"' CMakePresets.json
stat -c '%i %n' /home/abhi/project/qcode/build /home/abhi/projects/qcode/build
grep -E '^(CMAKE_GENERATOR|CMAKE_BUILD_TYPE|CMAKE_HOME_DIRECTORY|BUILD_TESTS|CMAKE_CXX_COMPILER):' \
     build/{host-debug,host-release,host-debug-tests,tests}/CMakeCache.txt
grep -E '^(CMAKE_GENERATOR|CMAKE_HOME_DIRECTORY):' /home/abhi/project/qcode/build/host-release/CMakeCache.txt
grep -c '/home/abhi/project/qcode' build/host-debug-tests/build.ninja    # 1512
grep -c '/home/abhi/projects/qcode' build/host-debug-tests/build.ninja   # 726
grep -c '"file"' build/host-debug-tests/compile_commands.json            # 777
grep -c -- '-flto' build/host-release/build.ninja                        # 626
find build/host-release/third_party -name '*.o' | wc -l                  # 481
find third_party/boringssl -maxdepth 3 -name '*.cc' | wc -l              # 540
find build/host-debug-tests -name '*.o' -printf '%s %p\n' | sort -rn | head -5
find apps/webui/src -name '*.gz' | wc -l                                 # 43
stat -c '%a %U %n' third_party/clickhouse-cpp
sha256sum apps/android/app/src/main/jniLibs/arm64-v8a/libpython3.14.so \
          apps/android/app/src/main/assets/python/lib/libpython3.14.so    # identical
du -sh .git build/host-debug build/host-release build/host-debug-tests tasks apps/android
git grep -n -E "bun (test|install|run|x)|bunx" -- docs scripts apps/webui README.md .github
git grep -n "lint" .github/workflows/
git show --stat --oneline e5e28f32
```
