import json, os, subprocess, sys, tempfile
from pathlib import Path
REPO = Path('/home/abhi/projects/qcode')
sys.path.insert(0, str(REPO / 'scripts'))
from orchestrator_smoke import Stub
from perf_guard import MODEL, base_env, free_port, wait_ready, write_config
from webui_stop_smoke import post_json
binary = sys.argv[1] if len(sys.argv) > 1 else str(REPO / 'build/host-debug-tests/apps/qcode/qcode')
out = Path(__file__).resolve().parent
stub = Stub(); stub.start(); port = free_port(); base = f'http://127.0.0.1:{port}'
with tempfile.TemporaryDirectory(prefix='qcode-t11-') as tmp:
    home = Path(tmp)/'home'; logs = Path(tmp)/'logs'; home.mkdir(); logs.mkdir()
    env = base_env(home, write_config(home, stub.port))
    proc = subprocess.Popen([binary, 'serve', '--port', str(port), '--log-dir', str(logs)], env=env,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        wait_ready(base, proc, 20)
        st, body = post_json(base + '/sessions', {'workspace': str(home), 'provider': 'openai', 'model': MODEL})
        sid = json.loads(body)['id']
        r = subprocess.run(['node', str(out/'t11_probe.js')], env=dict(os.environ, QCODE_BASE=base,
            QCODE_SID=sid, OUT_DIR=str(out), NODE_PATH='/home/abhi/tmp/e2e/node_modules',
            CHROME_PATH='/home/abhi/.cache/ms-playwright/chromium_headless_shell-1194/chrome-linux/headless_shell'),
            timeout=180)
        sys.exit(r.returncode)
    finally:
        proc.terminate(); proc.wait(10)
