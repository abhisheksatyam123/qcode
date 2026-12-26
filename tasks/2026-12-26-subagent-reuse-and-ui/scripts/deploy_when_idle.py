#!/usr/bin/env python3
"""Install the pinned build once no session on the server is working. --check only reports activity."""
import json, os, shutil, subprocess, sys, time, urllib.request
from pathlib import Path
REPO = Path('/home/abhi/projects/qcode'); BASE = 'http://127.0.0.1:9080'
BIN = Path.home() / '.local/bin'; PIN = Path.home() / 'tmp/qcode-reuse-ui-pinned'
LOG = REPO / 'tasks/2026-12-26-subagent-reuse-and-ui/artifacts/deploy.txt'
IDLE_S, LIMIT_S = 20, 1800

def get(path):
    with urllib.request.urlopen(BASE + path, timeout=5) as r: return r.read().decode()
def log(*a):
    line = time.strftime('%F %T ') + ' '.join(map(str, a)); print(line, flush=True)
    with LOG.open('a') as f: f.write(line + '\n')
def busy():
    """Titles of working sessions; any failed query counts as busy."""
    try:
        out = []
        for s in json.loads(get('/sessions?include_subagents=1')):
            d = json.loads(get('/session/' + s['id']))
            if d.get('generating') or d.get('queued_prompts'): out.append(d.get('title') or s['id'])
        for t in json.loads(get('/tasks'))['metadata']['tasks']:
            if t.get('status') == 'running': out.append('subagent ' + t.get('description', ''))
        return out
    except Exception as e: return ['query failed: %s' % e]

if '--check' in sys.argv: print('busy:', busy()); sys.exit()
log('waiting for all sessions to be idle'); start = time.time(); idle = None
while True:
    b = busy(); now = time.time()
    idle = None if b else (idle or now)
    if idle and now - idle >= IDLE_S: break
    if now - start > LIMIT_S: log('RESULT: not deployed, still busy:', b); sys.exit(1)
    time.sleep(2)
log('idle, installing')
live, new, old = BIN / 'webui', BIN / 'webui.new', PIN / 'webui.before'
shutil.copytree(PIN / 'webui', new); shutil.move(live, old); new.rename(live)
r = subprocess.run([str(REPO / 'scripts/deploy_server.sh'), '--binary', str(PIN / 'qcode'), '--install', str(BIN / 'qcode')], capture_output=True, text=True)
log(r.stdout + r.stderr)
if r.returncode:
    shutil.move(live, PIN / 'webui.failed'); shutil.move(old, live)
    log('RESULT: failed, previous web UI restored'); sys.exit(1)
ok = 'renderTaskBlock' in get('/app.js') and (BIN / 'qcode').read_bytes() == (PIN / 'qcode').read_bytes()
log('RESULT: ok' if ok else 'RESULT: server is up but the installed files do not match the build')
