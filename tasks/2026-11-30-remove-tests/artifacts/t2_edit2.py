import sys
sys.path.insert(0, "/home/abhi/project/qcode/tasks/2026-11-30-remove-tests/artifacts")
from importlib.machinery import SourceFileLoader
exec(open("/home/abhi/project/qcode/tasks/2026-11-30-remove-tests/artifacts/t2_edit.py").read().split("B = ")[0])
edit("docs/webui.md", [
 ("Tests: `npm test --prefix apps/webui` (32 tests: 16 integration + 16 unit).\n", ""),
 ("  `app.js` imports these utilities; unit tests import `utils.js` directly.\n", "  `app.js` imports these utilities.\n"),
])
edit("docs/architecture.md", [
 ("- `tests/`: Google Test suite (`unit/`, `utils/`)\n", ""),
 ("vendored httplib, nlohmann_json, sqlite, googletest, zlib", "vendored httplib, nlohmann_json, sqlite, zlib"),
])
edit("README.md", [
 ("For presets, tests, and compile commands, see", "For presets and compile commands, see"),
])
