import { chromium } from '/home/abhi/projects/singulariy/node_modules/playwright-core';
import { readFileSync, writeFileSync } from 'fs';
const U = 'http://127.0.0.1:9194', out = process.env.OUT!, ws = process.env.WS!;
let bad = 0; const ok = (n: string, c: any, d: any = '') => { console.log((c ? 'PASS ' : 'FAIL ') + n + '  ' + d); if (!c) bad++; };
let md = '---\ntitle: Demo\ntags: [a, b]\n---\n# Main title\n\nIntro with **bold**, *italic*, `code` and a [link](https://example.com).\n\n- first item\n- second item\n  - nested item\n- [ ] open task\n- [x] done task\n\n1. one\n2. two\n\n> A quoted line\n\n---\n\n```js\nconst a = 1;\n```\n\n| A | B |\n|---|---|\n| 1 | 2 |\n';
for (let i = 1; i <= 60; i++) md += '\n## Section ' + i + '\n\nParagraph number ' + i + ' with **strong words** and enough additional text that the line wraps in the column at least once, so heights differ between the source and the preview.\n\n- bullet ' + i + ' a\n- bullet ' + i + ' b\n';
writeFileSync(ws + '/demo.md', md); writeFileSync(ws + '/plain.txt', 'plain\n'); writeFileSync(ws + '/two.md', '# Two\n\nshort\n');
const s: any = await (await fetch(U + '/sessions', { method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ provider: 'fake', model: 'fake-model', workspace: ws, title: 'md' }) })).json();
const id = s.id || s.session_id;
const browser = await chromium.launch({ executablePath: process.env.HOME_REAL + '/.cache/ms-playwright/chromium-1255/chrome-linux64/chrome' });
const page = await browser.newPage({ viewport: { width: 1280, height: 900 } });
const errs: string[] = []; page.on('pageerror', e => errs.push(String(e))); page.on('console', m => { if (m.type() === 'error') errs.push(m.text()); });
page.on('dialog', d => d.accept());
await page.route('**/app.js', async (route) => {
  const r = await route.fetch(); const body = (await r.text()) + '\nwindow.__qc = { state, loadSessionById, openFsFile, switchTab, ed: () => fsMdEditor };\n';
  await route.fulfill({ response: r, body, headers: { ...r.headers(), 'content-encoding': '', 'content-length': String(Buffer.byteLength(body)) } });
});
const q = (f: any, a?: any) => page.evaluate(f, a);
await page.goto(U); await page.waitForTimeout(1200);
await q((i: string) => (window as any).__qc.loadSessionById(i), id); await page.waitForTimeout(800);
await q(() => (window as any).__qc.switchTab('files')); await q(() => (window as any).__qc.openFsFile('demo.md')); await page.waitForTimeout(700);
const mode = () => q(() => (window as any).__qc.state.fsViewMode);
const toggle = async () => { await page.keyboard.press('Control+e'); await page.waitForTimeout(350); };
// Screen offset of the heading for section n in whichever view is shown.
const yOf = (n: number) => q((n: number) => { const box = document.getElementById('fs-view-body')!.getBoundingClientRect(); const e = [...document.querySelectorAll('#fs-view-markdown h2, #fs-view-md-editor .mdl-h2')].filter(x => (x as any).offsetParent && x.textContent!.replace(/^#+ /, '') === 'Section ' + n)[0]; return e ? Math.round(e.getBoundingClientRect().top - box.top) : null; }, n);
const style = (sel: string) => q((sel: string) => { const e = document.querySelector(sel)!; const c = getComputedStyle(e), r = e.getBoundingClientRect(); return { font: c.fontFamily.slice(0, 20), size: c.fontSize, weight: c.fontWeight, x: Math.round(r.left), w: Math.round(r.width) }; }, sel);
ok('opens in preview', await mode() === 'markdown');
await page.screenshot({ path: out + '/preview-top.png' });
const h = await style('#fs-view-markdown h1'), p = await style('#fs-view-markdown p');
if (process.env.PROBE) {
  await toggle(); await page.waitForTimeout(300);
  console.log(JSON.stringify(await q(() => [...document.querySelectorAll('#fs-view-body, #fs-view-md-editor, #fs-view-md-editor .cm-editor, #fs-view-md-editor .cm-scroller, #fs-view-md-editor .cm-scroller > *')].map(e => { const r = e.getBoundingClientRect(), c = getComputedStyle(e); return [e.className, r.left, r.width, c.padding, c.margin, c.display]; })), null, 0));
  await toggle(); console.log(await q(() => { const v = document.getElementById('fs-view-markdown')!, r = v.getBoundingClientRect(); return [r.left, r.width, v.clientWidth, document.documentElement.dataset.ui, v.querySelector('h1')!.outerHTML, v.querySelectorAll('h2').length, v.querySelector('h2')?.outerHTML].join(' ~ '); })); console.log(errs.join('|')); process.exit(0);
}
await toggle();
ok('Ctrl+E edits', await mode() === 'editor' && await page.locator('#fs-view-md-editor').isVisible() && !(await page.locator('#fs-view-editor').isVisible()));
const h2 = await style('#fs-view-md-editor .mdl-h1'), p2 = await style('#fs-view-md-editor .cm-line:not([class*=mdl-])');
ok('heading looks the same', JSON.stringify(h) === JSON.stringify(h2), JSON.stringify([h, h2]));
ok('text looks the same', JSON.stringify(p) === JSON.stringify(p2), JSON.stringify([p, p2]));
ok('editor focused', await q(() => document.activeElement!.classList.contains('cm-content')));
await page.screenshot({ path: out + '/edit-top.png' });
const text = () => page.locator('#fs-view-md-editor .cm-content').innerText();
ok('markup hidden away from cursor', !(await text()).includes('**bold**') && !(await text()).includes('# Main'));
await page.locator('#fs-view-md-editor .mdl-strong').first().click(); await page.waitForTimeout(100);
ok('markup shown at cursor', (await text()).includes('**bold**') && !(await text()).includes('`code`'));
await page.locator('#fs-view-md-editor input[type=checkbox]').first().click(); await page.waitForTimeout(100);
ok('checkbox edits source', await q(() => (document.getElementById('fs-editor') as any).value.includes('- [x] open task')) && await q(() => (window as any).__qc.state.fsDirty));
await page.keyboard.press('Control+z'); await page.waitForTimeout(100);
ok('undo makes it clean', !(await q(() => (window as any).__qc.state.fsDirty)));
await toggle(); ok('Ctrl+E previews', await mode() === 'markdown');
// Scroll position kept in both directions.
for (const n of [12, 31, 52]) {
  await q((n: number) => { const e = [...document.querySelectorAll('#fs-view-markdown h2')].find(x => x.textContent === 'Section ' + n)!; const v = document.getElementById('fs-view-markdown')!; v.scrollTop += e.getBoundingClientRect().top - v.getBoundingClientRect().top - 40; }, n); await page.waitForTimeout(100);
  const a = await yOf(n); if (n === 31) await page.screenshot({ path: out + '/preview-mid.png' });
  await toggle(); const b = await yOf(n); if (n === 31) await page.screenshot({ path: out + '/edit-mid.png' });
  await toggle(); const c = await yOf(n);
  ok('section ' + n + ' stays put', a != null && b != null && Math.abs(a - b) <= 25 && a === c, [a, b, c]);
}
await toggle(); await page.mouse.move(800, 500); await page.mouse.wheel(0, -2500); await page.waitForTimeout(400);
const vis = await q(() => { const b = document.getElementById('fs-view-body')!.getBoundingClientRect(); const e = [...document.querySelectorAll('#fs-view-md-editor .mdl-h2')].find(x => x.getBoundingClientRect().top > b.top + 5)!; return +e.textContent!.replace(/\D/g, ''); });
const e1 = await yOf(vis); await toggle(); const e2 = await yOf(vis);
ok('position kept after scrolling the editor', e2 != null && Math.abs(e1! - e2) <= 40, [vis, e1, e2]);
// Type, preview unsaved text, return, undo survives, save.
await toggle(); await page.keyboard.type('XYZZY '); await page.waitForTimeout(100);
await toggle(); ok('preview shows unsaved text', (await page.locator('#fs-view-markdown').innerText()).includes('XYZZY'));
await toggle(); await page.keyboard.press('Control+z'); await page.waitForTimeout(100);
ok('undo survives switching', !(await q(() => (document.getElementById('fs-editor') as any).value.includes('XYZZY'))));
await page.keyboard.press('Control+Home'); await page.keyboard.press('Control+End'); await page.waitForTimeout(200);
await page.keyboard.press('Enter'); await page.keyboard.type('- alpha'); await page.keyboard.press('Enter'); await page.keyboard.type('beta'); await page.keyboard.press('Control+s'); await page.waitForTimeout(500);
const disk = readFileSync(ws + '/demo.md', 'utf8'); ok('Ctrl+S saves; Enter continues the list', disk.endsWith('- alpha\n- beta'), JSON.stringify(disk.slice(-40)));
ok('rest of the file untouched', disk.startsWith(md.trimEnd()));
await q(() => (window as any).__qc.openFsFile('two.md')); await page.waitForTimeout(400); await toggle();
ok('second file has its own text', (await text()).includes('Two') && !(await text()).includes('Main title'));
await q(() => (window as any).__qc.openFsFile('plain.txt')); await page.waitForTimeout(400);
ok('text files keep the source editor', await page.locator('#fs-view-editor').isVisible() && !(await page.locator('#fs-view-md-editor').isVisible()));
await toggle(); ok('Ctrl+E ignored for text files', await mode() === 'editor');
await page.setViewportSize({ width: 390, height: 844 }); await q(() => (window as any).__qc.openFsFile('demo.md')); await page.waitForTimeout(500);
await page.locator('#fs-edit-btn').click(); await page.waitForTimeout(400); await page.screenshot({ path: out + '/edit-phone.png' });
ok('phone: Edit button works, no sideways overflow', await page.locator('#fs-view-md-editor').isVisible() && await q(() => { const s = document.querySelector('#fs-view-md-editor .cm-scroller')!; return s.scrollWidth <= s.clientWidth && document.documentElement.scrollWidth <= innerWidth; }));
// Editor script missing: plain editor still opens.
const p3 = await browser.newPage(); await p3.route('**/vendor-codemirror*', r => r.abort()); await p3.route('**/app.js', async (route) => { const r = await route.fetch(); const body = (await r.text()) + '\nwindow.__qc = { state, loadSessionById, openFsFile, switchTab };\n'; await route.fulfill({ response: r, body, headers: { ...r.headers(), 'content-encoding': '', 'content-length': String(Buffer.byteLength(body)) } }); });
await p3.goto(U); await p3.waitForTimeout(1000); await p3.evaluate(async (i) => { const q = (window as any).__qc; await q.loadSessionById(i); q.switchTab('files'); await q.openFsFile('two.md'); }, id); await p3.waitForTimeout(500);
await p3.keyboard.press('Control+e'); await p3.waitForTimeout(400); ok('falls back to the plain editor', await p3.locator('#fs-view-editor').isVisible());
ok('no page errors', !errs.length, errs.join(' | '));
await browser.close(); console.log(bad ? bad + ' failures' : 'all passed'); process.exit(bad ? 1 : 0);
