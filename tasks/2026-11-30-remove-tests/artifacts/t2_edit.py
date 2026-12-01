import sys, pathlib
def edit(path, pairs):
    p = pathlib.Path(path); s = p.read_text()
    for old, new in pairs:
        n = s.count(old)
        assert n == 1, (path, n, old[:80])
        s = s.replace(old, new)
    p.write_text(s); print("ok", path, len(pairs))

B = "docs/building.md"
start = "## Running Tests\n"
i = open(B).read()
a = i.index(start); b = i.index("## IDE & Language Server Support")
edit(B, [
 ("- Node.js 18+ & npm (for WebUI development & testing)\n", "- Node.js 18+ & npm (for WebUI development)\n"),
 ("| `host-debug-asan` | `build/host-debug-asan/` | Debug build with AddressSanitizer and UndefinedBehaviorSanitizer |\n", ""),
 ("# Release build with test suite -> build/host-release/\nuv run scripts/build.py --mode release --tests\n", "# Release build -> build/host-release/\nuv run scripts/build.py --mode release\n"),
 ("uv run scripts/build.py --mode debug --tests --clean --export-compile-commands\n", "uv run scripts/build.py --mode debug --clean --export-compile-commands\n"),
 ("uses precompiled headers for the engine, UI, frontends, and test suite, and\n", "uses precompiled headers for the engine, UI, and frontends, and\n"),
 ("- Tests run directly via Node.js built-in test runner: `node --test apps/webui/test/` (or `npm test --prefix apps/webui`).\n", ""),
])
s = open(B).read()
a = s.index("## Running Tests\n"); b = s.index("## IDE & Language Server Support")
s = s[:a] + s[b:]
open(B, "w").write(s); print("removed Running Tests section")

edit("CONTRIBUTING.md", [
 ("uv run scripts/build.py --mode debug --tests\n", "uv run scripts/build.py --mode debug\n"),
 ("### Running Tests\n\n```bash\nctest --preset host-debug --output-on-failure\n```\n\nTests require configuring with `-DBUILD_TESTS=ON` (included when using `scripts/build.py --tests`).\n\n", ""),
 ("1. Ensure all existing tests pass (`ctest --output-on-failure`).\n2. Add new unit tests for any new features or bug fixes.\n3. Keep PRs focused on a single topic or fix.\n4. Headless", "1. Keep PRs focused on a single topic or fix.\n2. Headless"),
])
