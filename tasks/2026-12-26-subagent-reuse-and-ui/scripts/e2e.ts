import { chromium } from '/home/abhi/projects/singulariy/node_modules/playwright-core';
import { readFileSync } from 'fs';
const U = 'http://127.0.0.1:9192', out = process.env.OUT!;
let bad = 0; const ok = (n: string, c: any, d = '') => { console.log((c ? 'PASS ' : 'FAIL ') + n + (c ? '' : '  ' + d)); if (!c) bad++; };
const post = (p: string, b: any) => fetch(U + p, { method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify(b) });
const s: any = await (await post('/sessions', { provider: 'fake', model: 'fake-model', workspace: process.env.WS, title: 'Reuse test' })).json();
const id = s.id || s.session_id; console.log('session', JSON.stringify(s).slice(0, 200));
await post('/session/' + id + '/mode', { agent_mode: 'orchestrator' });
const browser = await chromium.launch({ executablePath: process.env.HOME_REAL + '/.cache/ms-playwright/chromium-1255/chrome-linux64/chrome' });
const page = await browser.newPage({ viewport: { width: 1280, height: 900 } });
const errs: string[] = []; page.on('pageerror', e => errs.push(String(e)));
const g = await post('/session/' + id + '/generate', { text: 'go', prompt: 'go' });
const stream = await g.text(); console.log('generate', g.status, stream.length);
const running: any = await (await fetch(U + '/tasks?parent_session_id=' + id)).json();
await Bun.write(out + '/stream.ndjson', stream);
const log = readFileSync(process.env.LLM_LOG!, 'utf8').trim().split('\n').map(l => JSON.parse(l));
const leads = log.filter(l => l.lead), subs = log.filter(l => l.sub);
ok('second spawn refused with list', leads.some(l => (l.last || '').includes('Not started.') && l.last.includes('Map session code')));
ok('refused job never ran', !subs.some(l => l.users.some((u: string) => u.includes('Second job about'))));
ok('resumed subagent saw both instructions', subs.some(l => l.users.length === 2 && l.users[0].includes('FIRST') && l.users[1].includes('SECOND')), JSON.stringify(subs));
ok('three child sessions, not four', running.metadata.tasks.length === 3, JSON.stringify(running.metadata.tasks));
await page.route('**/app.js', async (route) => {
  const r = await route.fetch(); const body = (await r.text()) + '\nwindow.__qc = { state, loadSessionById, renderToolBlock, noteTaskStatus };\n';
  await route.fulfill({ response: r, body, headers: { ...r.headers(), 'content-encoding': '', 'content-length': String(Buffer.byteLength(body)) } });
});
await page.goto(U); await page.waitForTimeout(1500);
await page.evaluate((i) => (window as any).__qc.loadSessionById(i), id); await page.waitForTimeout(1500);
const cards = page.locator('.task-block:visible');
if (!(await cards.count())) {
  console.log('cloud markup:', (await page.locator('.message.assistant').last().innerHTML()).slice(0, 500));
  await page.locator('.message.assistant [aria-expanded="false"]').first().click(); await page.waitForTimeout(800);
}
const rows = await cards.evaluateAll((els: any[]) => els.map(e => ({ kind: e.querySelector('.task-kind')?.textContent, name: e.querySelector('.tool-title')?.textContent, status: e.querySelector('.task-status')?.textContent, cls: e.className })));
console.log(JSON.stringify(rows, null, 1));
ok('labels', rows.map(r => r.kind).join() === 'New,Reuse check,Continued,New,New', rows.map(r => r.kind).join());
ok('resumed card has the name', rows[2]?.name === 'Map session code');
ok('failed run shows Failed', rows[3]?.status === 'Failed');
if (rows.length) { await cards.nth(2).locator('.tool-header').click(); await page.waitForTimeout(200); }
await page.screenshot({ path: out + '/desktop.png' });
await page.setViewportSize({ width: 390, height: 844 }); await page.waitForTimeout(500);
await page.screenshot({ path: out + '/mobile.png' });
const titleW = await page.locator('.task-block .tool-title').evaluateAll((e: any[]) => e.map(x => [x.clientWidth, x.scrollWidth])); console.log('phone titles visible/full px', JSON.stringify(titleW));
ok('phone titles readable', titleW.every(([c]: number[]) => c >= 70));
ok('no horizontal overflow on phone', await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
ok('no page errors', !errs.length, errs.join());
await page.setViewportSize({ width: 1280, height: 900 });
// A background card follows live status events.
const live = await page.evaluate(() => { const q = (window as any).__qc; const el = q.renderToolBlock({ tool_name: 'task', status: 'success', arguments: '{"prompt":"x","background":true}', result: { output: 'Started', metadata: { sessionId: 'ses_live1', status: 'running', background: true, description: 'Bg' } } }); document.body.appendChild(el); const chip = el.querySelector('.task-status'); const before = chip.textContent; q.noteTaskStatus('ses_live1', 'done'); const r = [before, chip.textContent]; el.remove(); return r.join(); });
ok('background status updates live', live === 'In background,Done', live);
await browser.close(); console.log(bad ? bad + ' failures' : 'all passed'); process.exit(bad ? 1 : 0);
