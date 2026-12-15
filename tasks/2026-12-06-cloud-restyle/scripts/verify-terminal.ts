// End-to-end: built qcode serve on :9192 + real PTY shell via the Terminal
// view. Creates a throwaway session, types commands, asserts shell output
// from the xterm buffer, deletes the session.
import { chromium } from 'playwright-core';

const OUT = '/home/abhi/projects/qcode/tasks/2026-12-06-cloud-restyle/artifacts';
const THEME = process.argv[2] || 'opencode';
const browser = await chromium.launch({ executablePath: process.env.HOME + '/.cache/ms-playwright/chromium-1255/chrome-linux64/chrome' });
const page = await browser.newPage({ viewport: { width: 1400, height: 950 } });
const errs: string[] = [];
page.on('pageerror', e => errs.push(String(e)));
await page.route('**/app.js', async (route) => {
  const r = await route.fetch();
  const body = (await r.text()) + '\nwindow.__qc = { state, switchTab, switchSession, getTerm: () => termInstance };\n';
  await route.fulfill({ response: r, body, headers: { ...r.headers(), 'content-encoding': '', 'content-length': String(Buffer.byteLength(body)) } });
});
await page.addInitScript((t) => localStorage.setItem('qcode-theme', t), THEME);
await page.goto('http://127.0.0.1:9192/');
await page.waitForTimeout(1800);

const check: Record<string, any> = {};
const bufText = () => page.evaluate(() => {
  const t = (window as any).__qc.getTerm();
  if (!t) return '';
  const b = t.buffer.active;
  const lines: string[] = [];
  for (let i = 0; i < b.length; i++) { const l = b.getLine(i); if (l) lines.push(l.translateToString(true)); }
  return lines.join('\n');
});
const waitBuf = async (needle: string, ms = 8000) => {
  const t0 = Date.now();
  while (Date.now() - t0 < ms) {
    if ((await bufText()).includes(needle)) return true;
    await page.waitForTimeout(250);
  }
  return false;
};

// Create a real session in a scratch workspace via the API.
const created = await page.evaluate(async () => {
  const provs = await (await fetch('/providers')).json();
  const p = provs[0];
  const model = p.models[0].id;
  const res = await fetch('/sessions', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ provider: p.id, model, workspace: '/tmp/opencode/termtest', title: 'terminal-verify' }),
  });
  const data = await res.json();
  return { status: res.status, id: data.id, workspace: data.workspace, error: data.error };
});
check.created = created;
const sid = created.id;

await page.evaluate(async (id) => {
  const q = (window as any).__qc;
  q.state.openSessions.push({ id, title: 'terminal-verify', workspace: '/tmp/opencode/termtest', messages: [], generating: false, stream: null });
  await q.switchSession(id);
}, sid);
await page.waitForTimeout(800);

await page.evaluate(() => (window as any).__qc.switchTab('terminal'));
await page.waitForFunction(() => !!document.querySelector('.xterm'), null, { timeout: 8000 }).catch(() => {});
check.hasXterm = await page.evaluate(() => !!document.querySelector('.xterm'));
check.termSize = await page.evaluate(() => { const t = (window as any).__qc.getTerm(); return t ? `${t.cols}x${t.rows}` : null; });
check.cwdLabel = await page.evaluate(() => document.getElementById('terminal-cwd')?.textContent);
check.sidebarActive = await page.evaluate(() => document.getElementById('tab-terminal-btn')?.classList.contains('active'));
check.badge = await page.evaluate(() => document.getElementById('active-view-badge')?.textContent);

await page.evaluate(() => (window as any).__qc.getTerm().focus());
await page.keyboard.type('echo hello-$((6*7))\n', { delay: 20 });
check.echoOk = await waitBuf('hello-42');

await page.keyboard.type('cd sub && pwd\n', { delay: 20 });
check.cdOk = await waitBuf('/tmp/opencode/termtest/sub');
await page.keyboard.type('cat ../readme.txt\n', { delay: 20 });
check.catOk = await waitBuf('hello');

await page.locator('#terminal-panel').screenshot({ path: OUT + '/' + THEME + '-terminal-1.png' });

// Exit the shell; typing again should respawn a fresh one.
await page.keyboard.type('exit\n', { delay: 20 });
check.exitOk = await waitBuf('process exited');
await page.keyboard.type('echo back-again\n', { delay: 20 });
check.respawnOk = await waitBuf('back-again');
await page.locator('#terminal-panel').screenshot({ path: OUT + '/' + THEME + '-terminal-2.png' });

// Restart button: kills and respawns.
await page.click('#terminal-restart-btn');
await page.waitForTimeout(1200);
await page.click('.xterm');
check.restartOk = true;
await page.keyboard.type('echo after-restart\n', { delay: 20 });
check.afterRestartOk = await waitBuf('after-restart');

// Session switch away and back: shell state (cwd) survives the round trip.
await page.keyboard.type('cd /tmp/opencode/termtest/sub\n', { delay: 20 });
await page.evaluate(() => (window as any).__qc.switchTab('chat'));
await page.waitForTimeout(400);
await page.evaluate(() => (window as any).__qc.switchTab('terminal'));
await page.waitForTimeout(600);
await page.keyboard.type('pwd\n', { delay: 20 });
check.cwdSurvives = await waitBuf('/tmp/opencode/termtest/sub', 8000);
await page.locator('#terminal-panel').screenshot({ path: OUT + '/' + THEME + '-terminal-3.png' });

check.bufferTail = (await bufText()).split('\n').filter(l => l.trim()).slice(-12);

const assert = (name: string, ok: boolean) => { check['assert_' + name] = ok ? 'PASS' : 'FAIL'; };
assert('session_created', !!sid && created.status === 200);
assert('xterm_shown', check.hasXterm === true && check.sidebarActive === true && check.badge === 'Terminal');
assert('echo', check.echoOk === true);
assert('cd_persists_in_shell', check.cdOk === true && check.catOk === true);
assert('exit_and_respawn_on_type', check.exitOk === true && check.respawnOk === true);
assert('restart', check.afterRestartOk === true);
assert('cwd_survives_view_switch', check.cwdSurvives === true);

// Cleanup: delete the throwaway session.
check.deleted = await page.evaluate(async (id) => {
  const r = await fetch(`/session/${id}`, { method: 'DELETE' });
  return r.status;
}, sid);

console.log(JSON.stringify(check, null, 1));
console.log('page errors:', errs);
await browser.close();
const fails = Object.entries(check).filter(([k, v]) => k.startsWith('assert_') && v === 'FAIL');
if (fails.length || errs.length) { console.error('FAILED:', fails.map(f => f[0]).join(',')); process.exit(1); }
console.log('ALL CHECKS PASSED');
