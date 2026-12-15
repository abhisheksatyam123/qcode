// Session-local roots: switching the active session must re-root both the
// Files explorer and the Terminal at that session's workspace.
import { chromium } from 'playwright-core';
import { mkdirSync, writeFileSync } from 'node:fs';

mkdirSync('/tmp/opencode/root-a', { recursive: true });
mkdirSync('/tmp/opencode/root-b', { recursive: true });
mkdirSync('/tmp/opencode/root-c', { recursive: true });
writeFileSync('/tmp/opencode/root-a/alpha-only.txt', 'alpha\n');
writeFileSync('/tmp/opencode/root-b/beta-only.txt', 'beta\n');
writeFileSync('/tmp/opencode/root-c/gamma-only.txt', 'gamma\n');

const OUT = '/home/abhi/projects/qcode/tasks/2026-12-06-cloud-restyle/artifacts';
const THEME = process.argv[2] || 'opencode';
const browser = await chromium.launch({ executablePath: process.env.HOME + '/.cache/ms-playwright/chromium-1255/chrome-linux64/chrome' });
const page = await browser.newPage({ viewport: { width: 1400, height: 950 } });
const errs: string[] = [];
page.on('pageerror', e => errs.push(String(e)));
await page.route('**/app.js', async (route) => {
  const r = await route.fetch();
  const body = (await r.text()) + '\nwindow.__qc = { state, switchTab, switchSession, applySessionEdit, getTerm: () => termInstance };\n';
  await route.fulfill({ response: r, body, headers: { ...r.headers(), 'content-encoding': '', 'content-length': String(Buffer.byteLength(body)) } });
});
await page.addInitScript((t) => localStorage.setItem('qcode-theme', t), THEME);
await page.goto('http://127.0.0.1:9192/');
await page.waitForTimeout(1800);

const check: Record<string, any> = {};

// Two real sessions in two scratch workspaces.
const created = await page.evaluate(async () => {
  const provs = await (await fetch('/providers')).json();
  const p = provs[0];
  const model = p.models[0].id;
  const mk = async (title: string, workspace: string) => {
    const res = await fetch('/sessions', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ provider: p.id, model, workspace, title }),
    });
    const data = await res.json();
    return { status: res.status, id: data.id, workspace: data.workspace, title };
  };
  return [await mk('session-root-a', '/tmp/opencode/root-a'), await mk('session-root-b', '/tmp/opencode/root-b')];
});
const [a, b] = created;
check.created = created;

await page.evaluate((sessions) => {
  const q = (window as any).__qc;
  for (const s of sessions) {
    if (!q.state.openSessions.some((x: any) => x.id === s.id)) {
      q.state.openSessions.push({ id: s.id, title: s.title, workspace: s.workspace, messages: [], generating: false, stream: null });
    }
  }
}, created);
await page.evaluate(async (id) => { await (window as any).__qc.switchSession(id); }, a.id);
await page.waitForTimeout(700);

const listNames = () => page.evaluate(() => [...document.querySelectorAll('#fs-listing .fs-entry .fs-name')].map(el => el.textContent));
const rootLabel = () => page.evaluate(() => document.querySelector('#fs-breadcrumb .fs-crumb')?.textContent);

// Explorer roots at session A's workspace.
await page.click('#card-files-btn');
await page.waitForTimeout(900);
await page.locator('#fs-listing .fs-entry', { hasText: 'alpha-only.txt' }).click();
await page.waitForTimeout(500);
const filesA = {
  names: await listNames(),
  root: await rootLabel(),
  openTabs: await page.locator('#fs-open-tabs .open-tab').count(),
};
await page.screenshot({ path: OUT + '/' + THEME + '-session-root-a-files.png' });

// Switch to session B: explorer lists B's root and session-scoped editor state resets.
await page.evaluate(async (id) => { await (window as any).__qc.switchSession(id); }, b.id);
await page.waitForTimeout(900);
const filesB = {
  names: await listNames(),
  root: await rootLabel(),
  openTabs: await page.locator('#fs-open-tabs .open-tab').count(),
  editorPath: await page.evaluate(() => document.getElementById('fs-editor-path')?.textContent),
};
await page.screenshot({ path: OUT + '/' + THEME + '-session-root-b-files.png' });
check.files = { a: filesA, b: filesB };

// Terminal roots at each session's workspace and switches with the session.
const bufText = () => page.evaluate(() => {
  const t = (window as any).__qc.getTerm();
  if (!t) return '';
  const buf = t.buffer.active;
  const lines: string[] = [];
  for (let i = 0; i < buf.length; i++) { const l = buf.getLine(i); if (l) lines.push(l.translateToString(true)); }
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
const cwdLabel = () => page.evaluate(() => document.getElementById('terminal-cwd')?.textContent || '');

await page.click('#rail-terminal-btn');
await page.waitForFunction(() => !!document.querySelector('.xterm'), null, { timeout: 8000 }).catch(() => {});
await page.waitForTimeout(1000);
const termB = { label: await cwdLabel(), pwd: false };
await page.evaluate(() => (window as any).__qc.getTerm()?.focus());
await page.keyboard.type('pwd\n', { delay: 20 });
termB.pwd = await waitBuf('/tmp/opencode/root-b');
await page.screenshot({ path: OUT + '/' + THEME + '-session-root-b-terminal.png' });

// Switching session while Terminal is open must reconnect to A's shell root.
await page.evaluate(async (id) => { await (window as any).__qc.switchSession(id); }, a.id);
await page.waitForTimeout(1200);
const termA = { label: await cwdLabel(), pwd: false };
await page.evaluate(() => (window as any).__qc.getTerm()?.focus());
await page.keyboard.type('pwd\n', { delay: 20 });
termA.pwd = await waitBuf('/tmp/opencode/root-a');
await page.screenshot({ path: OUT + '/' + THEME + '-session-root-a-terminal.png' });
check.terminal = { a: termA, b: termB };

// Editing the active session's workspace re-roots both the live terminal and Files.
const renameStatus = await page.evaluate(async (id) => {
  const res = await fetch('/rename', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ session_id: id, title: 'session-root-a', workspace: '/tmp/opencode/root-c' }),
  });
  return res.status;
}, a.id);
await page.evaluate((id) => (window as any).__qc.applySessionEdit(id, { title: 'session-root-a', workspace: '/tmp/opencode/root-c' }), a.id);
await page.waitForTimeout(1200);
const edited = { renameStatus, termLabel: await cwdLabel(), pwd: false, files: { names: [] as string[], root: '' } };
await page.evaluate(() => (window as any).__qc.getTerm()?.focus());
await page.keyboard.type('pwd\n', { delay: 20 });
edited.pwd = await waitBuf('/tmp/opencode/root-c');
await page.click('#card-files-btn');
await page.waitForTimeout(900);
edited.files = { names: await listNames(), root: await rootLabel() };
check.edited = edited;

const assert = (name: string, ok: boolean) => { check['assert_' + name] = ok ? 'PASS' : 'FAIL'; };
assert('sessions_created', a.status === 200 && b.status === 200 && !!a.id && !!b.id);
assert('files_root_a', filesA.names.includes('alpha-only.txt') && !filesA.names.includes('beta-only.txt'));
assert('files_root_b', filesB.names.includes('beta-only.txt') && !filesB.names.includes('alpha-only.txt'));
assert('files_label_switches', filesA.root !== filesB.root && filesB.root!.includes('root-b') && filesA.root!.includes('root-a'));
assert('open_editors_session_scoped', filesA.openTabs === 1 && filesB.openTabs === 0 && filesB.editorPath === 'No file open');
assert('terminal_root_b', termB.label.includes('/tmp/opencode/root-b') && termB.pwd === true);
assert('terminal_root_a', termA.label.includes('/tmp/opencode/root-a') && termA.pwd === true);
assert('workspace_edit_reroots_all', edited.renameStatus === 200 && edited.termLabel.includes('/tmp/opencode/root-c') && edited.pwd === true && edited.files.names.includes('gamma-only.txt') && !edited.files.names.includes('alpha-only.txt') && edited.files.root === 'root-c');

// Cleanup: delete throwaway sessions.
check.deleted = await page.evaluate(async (ids) => {
  const rs = [];
  for (const id of ids) rs.push((await fetch(`/session/${id}`, { method: 'DELETE' })).status);
  return rs;
}, [a.id, b.id]);

console.log(JSON.stringify(check, null, 1));
console.log('page errors:', errs);
await browser.close();
const fails = Object.entries(check).filter(([k, v]) => k.startsWith('assert_') && v === 'FAIL');
if (fails.length || errs.length) { console.error('FAILED:', fails.map(f => f[0]).join(',')); process.exit(1); }
console.log('ALL CHECKS PASSED');
