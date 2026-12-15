// Files view: open-file tabs must stack vertically (VS Code "Open editors").
import { chromium } from 'playwright-core';

const OUT = '/home/abhi/projects/qcode/tasks/2026-12-06-cloud-restyle/artifacts';
const THEME = process.argv[2] || 'opencode';
const browser = await chromium.launch({ executablePath: process.env.HOME + '/.cache/ms-playwright/chromium-1255/chrome-linux64/chrome' });
const page = await browser.newPage({ viewport: { width: 1400, height: 950 } });
const errs: string[] = [];
page.on('pageerror', e => errs.push(String(e)));
await page.route('**/app.js', async (route) => {
  const r = await route.fetch();
  const body = (await r.text()) + '\nwindow.__qc = { state, switchTab, switchSession, openFsFile };\n';
  await route.fulfill({ response: r, body, headers: { ...r.headers(), 'content-encoding': '', 'content-length': String(Buffer.byteLength(body)) } });
});
await page.addInitScript((t) => localStorage.setItem('qcode-theme', t), THEME);
await page.goto('http://127.0.0.1:9192/');
await page.waitForTimeout(1800);

const check: Record<string, any> = {};
const created = await page.evaluate(async () => {
  const provs = await (await fetch('/providers')).json();
  const p = provs[0];
  const res = await fetch('/sessions', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ provider: p.id, model: p.models[0].id, workspace: '/tmp/opencode/termtest', title: 'files-tabs-verify' }),
  });
  const data = await res.json();
  return { status: res.status, id: data.id };
});
const sid = created.id;
check.created = created.status;

await page.evaluate(async (id) => {
  const q = (window as any).__qc;
  q.state.openSessions.push({ id, title: 'files-tabs-verify', workspace: '/tmp/opencode/termtest', messages: [], generating: false, stream: null });
  await q.switchSession(id);
}, sid);
await page.waitForTimeout(600);
await page.evaluate(() => (window as any).__qc.switchTab('files'));
await page.waitForTimeout(1200);

// Open three files (one via the tree, two via the API the tree uses).
const entries = await page.locator('.fs-entry').allTextContents();
check.treeEntries = entries.map(s => s.trim()).slice(0, 8);
await page.locator('.fs-entry', { hasText: 'index.html' }).first().click();
await page.waitForTimeout(800);
await page.evaluate(async () => {
  const q = (window as any).__qc;
  await q.openFsFile('README.md');
  await q.openFsFile('src/app.js');
});
await page.waitForTimeout(800);

check.layout = await page.evaluate(() => {
  const bar = document.getElementById('fs-open-tabs')!;
  const cs = getComputedStyle(bar);
  const rows = [...bar.querySelectorAll('.open-tab')].map(el => {
    const r = el.getBoundingClientRect();
    return { text: el.textContent?.trim(), x: Math.round(r.x), y: Math.round(r.y), w: Math.round(r.width), h: Math.round(r.height), active: el.classList.contains('active') };
  });
  return {
    direction: cs.flexDirection,
    head: bar.querySelector('.open-tabs-head')?.textContent,
    rows,
    editorPath: document.getElementById('fs-editor-path')?.textContent,
    barVisible: bar.offsetParent !== null || bar.getClientRects().length > 0,
  };
});
await page.locator('#files-panel').screenshot({ path: OUT + '/' + THEME + '-files-tabs.png' });

// Click the first (index.html) row: editor switches to it.
await page.locator('.open-tab').first().click();
await page.waitForTimeout(700);
check.afterRowClick = await page.evaluate(() => document.getElementById('fs-editor-path')?.textContent);

// Close the README row via its ×.
const before = await page.locator('.open-tab').count();
await page.locator('.open-tab', { hasText: 'README.md' }).locator('.open-tab-x').click();
await page.waitForTimeout(400);
const after = await page.locator('.open-tab').count();
check.closeWorks = { before, after };

// Close the rest: the bar itself disappears.
for (let i = 0; i < 4; i++) {
  const x = page.locator('.open-tab-x').first();
  if ((await x.count()) === 0) break;
  await x.click();
  await page.waitForTimeout(250);
}
check.barHiddenWhenEmpty = await page.evaluate(() => {
  const bar = document.getElementById('fs-open-tabs');
  return bar ? getComputedStyle(bar).display : 'gone';
});

const rows = check.layout.rows as any[];
const stacked = rows.length === 3 &&
  rows.every((r, i) => i === 0 || (r.y > rows[i - 1].y && Math.abs(r.x - rows[0].x) <= 2));
const assert = (name: string, ok: boolean) => { check['assert_' + name] = ok ? 'PASS' : 'FAIL'; };
assert('vertical_stack', check.layout.direction === 'column' && stacked);
assert('head_and_active', check.layout.head === 'Open editors' && rows[rows.length - 1].active === true);
assert('row_click_switches', check.afterRowClick === 'index.html');
assert('close_row', check.closeWorks.before === 3 && check.closeWorks.after === 2);
assert('bar_hides_when_empty', check.barHiddenWhenEmpty === 'none');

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
