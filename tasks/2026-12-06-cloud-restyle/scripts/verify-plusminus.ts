// Verify: no cloud art, +/− toggle flips with state, reasoning/note/tool
// steps use normal neutral colours. Serves apps/webui/src on :9192 itself.
import { chromium } from 'playwright-core';

const ROOT = '/home/abhi/projects/qcode/apps/webui/src';
const OUT = '/home/abhi/projects/qcode/tasks/2026-12-06-cloud-restyle/artifacts';
const srv = Bun.spawn(['python3', '-m', 'http.server', '9192', '--bind', '127.0.0.1', '--directory', ROOT], { stdout: 'ignore', stderr: 'ignore' });
await new Promise(r => setTimeout(r, 800));

const browser = await chromium.launch({ executablePath: process.env.HOME + '/.cache/ms-playwright/chromium-1255/chrome-linux64/chrome' });
const page = await browser.newPage({ viewport: { width: 1400, height: 950 } });
const errs: string[] = [];
page.on('pageerror', e => errs.push(String(e)));
await page.route('**/app.js', async (route) => {
  const r = await route.fetch();
  const body = (await r.text()) + '\nwindow.__qc = { state, handleEvent, beginStream, endStream, renderMessages, switchSession };\n';
  await route.fulfill({ response: r, body, headers: { ...r.headers(), 'content-encoding': '', 'content-length': String(Buffer.byteLength(body)) } });
});
const THEME = process.argv[2] || '';
if (THEME) await page.addInitScript((t) => localStorage.setItem('qcode-theme', t), THEME);
await page.goto('http://127.0.0.1:9192/');
await page.waitForTimeout(1500);

const check: Record<string, any> = {};
const ev = (e: any) => page.evaluate((e) => { const q = (window as any).__qc; const s = q.state.openSessions.find((x: any) => x.id === q.state.sessionId); q.handleEvent(e, s.stream.msg, s); }, e);
const wait = (ms: number) => page.waitForTimeout(ms);
const shot = async (name: string) => { await wait(350); await page.locator('#messages').screenshot({ path: OUT + '/' + (THEME ? THEME + '-' : '') + name + '.png' }); };

await page.evaluate(() => {
  const q = (window as any).__qc;
  // No backend on :9192: bootstrap the session object the app itself creates
  // for a new chat (app.js new-session path), then switch to it.
  const s: any = { id: 'ses_verify', title: 'verify', workspace: '', messages: [{ role: 'user', content: 'Where is the chat width applied?', createdAt: Date.now() }], generating: false, stream: null };
  q.state.openSessions.push(s);
  q.switchSession('ses_verify');
  const msg = { role: 'assistant', content: '', toolEvents: [], timeline: [], createdAt: Date.now() };
  s.messages.push(msg); q.beginStream(s, msg); q.renderMessages();
});
await ev({ type: 'backend.reasoning.delta', text: 'The user asks where **chat width** is applied. Search the sources.' });
await ev({ type: 'backend.message.delta', text: 'Let me search the web UI for the width token.' });
await ev({ type: 'backend.tool.call.started', tool_call_id: 't1', tool_name: 'bash', arguments: JSON.stringify({ command: 'rg -n -- "--chat-max" apps/webui/src' }) });
await wait(400);

check.live = await page.evaluate(() => {
  const c = document.querySelector('.activity-cloud')!;
  const t = document.querySelector('.cloud-toggle');
  return {
    cls: c.className,
    tone: getComputedStyle(c).getPropertyValue('--cloud-tone').trim(),
    cloudArt: document.querySelectorAll('.cloud-svg,.cloud-orb,.cloud-dots,.cloud-pill-icon').length,
    toggleGlyph: t?.querySelector('.cloud-toggle-glyph')?.textContent,
    expanded: t?.getAttribute('aria-expanded'),
    ticker: document.querySelector('.cloud-ticker-text')?.textContent,
  };
});
await shot('1-live-plus-toggle');

// Open drawer from the live toggle: glyph flips to −, step colours neutral.
await page.click('.cloud-toggle'); await wait(500);
check.liveOpen = await page.evaluate(() => {
  const t = document.querySelector('.cloud-toggle')!;
  const label = (sel: string) => { const el = document.querySelector(sel); return el ? getComputedStyle(el).color : null; };
  return {
    glyph: t.querySelector('.cloud-toggle-glyph')?.textContent,
    expanded: t.getAttribute('aria-expanded'),
    drawerOpen: document.querySelector('.cloud-drawer')?.classList.contains('open'),
    stepLabels: [...document.querySelectorAll('.cloud-step')].map(s => s.className.replace('cloud-step ', '') + ':' + s.querySelector('.cloud-step-label')?.textContent),
    reasoningColor: label('.cloud-step.reasoning .cloud-step-label'),
    toolsColor: label('.cloud-step.tools .cloud-step-label'),
    noteColor: label('.cloud-step.note .cloud-step-label'),
    toolPillBorder: getComputedStyle(document.querySelector('.cloud-tool-pill')!).borderTopColor,
  };
});
await shot('2-live-drawer-open');
await page.click('.cloud-toggle'); await wait(400);
check.liveClosedAgain = await page.evaluate(() => document.querySelector('.cloud-toggle .cloud-toggle-glyph')?.textContent);

// Finish the turn: done pill carries the + glyph, no cloud svg, flips too.
await ev({ type: 'backend.tool.call.completed', tool_call_id: 't1', is_error: false, duration_ms: 132, result: JSON.stringify({ output: 'ok' }) });
await ev({ type: 'backend.message.delta', text: 'The width comes from `--chat-max` in `style.css`.' });
await wait(300);
await page.evaluate(() => { const q = (window as any).__qc; const s = q.state.openSessions.find((x: any) => x.id === q.state.sessionId); s.refreshing = true; q.endStream(s, s.stream); });
await wait(500);
check.done = await page.evaluate(() => {
  const p = document.querySelector('.cloud-pill');
  return {
    pillText: p?.textContent?.trim(),
    glyph: p?.querySelector('.cloud-toggle-glyph')?.textContent,
    svgInPill: p?.querySelectorAll('svg').length,
    expanded: p?.getAttribute('aria-expanded'),
    label: p?.getAttribute('aria-label'),
  };
});
await page.click('.cloud-pill'); await wait(500);
check.doneOpen = await page.evaluate(() => {
  const p = document.querySelector('.cloud-pill')!;
  return { glyph: p.querySelector('.cloud-toggle-glyph')?.textContent, expanded: p.getAttribute('aria-expanded'), label: p.getAttribute('aria-label'), drawerOpen: document.querySelector('.cloud-drawer')?.classList.contains('open') };
});
await shot('3-done-drawer-open');

// Pop identity: toggle gets the ink outline + hard shadow, still neutral.
await page.evaluate(() => document.documentElement.setAttribute('data-ui', 'pop'));
await wait(300);
check.pop = await page.evaluate(() => {
  const p = document.querySelector('.cloud-pill')!;
  const cs = getComputedStyle(p);
  return { borderWidth: cs.borderTopWidth, boxShadow: cs.boxShadow.slice(0, 40) };
});
await shot('4-pop');

const assert = (name: string, ok: boolean) => { check['assert_' + name] = ok ? 'PASS' : 'FAIL'; };
assert('no_cloud_art_live', check.live.cloudArt === 0);
assert('live_tone_neutral', !/blue|accent/.test(check.live.tone));
assert('live_glyph_plus_then_minus', check.live.toggleGlyph === '+' && check.liveOpen.glyph === '−' && check.liveClosedAgain === '+');
assert('live_expanded_sync', check.live.expanded === 'false' && check.liveOpen.expanded === 'true' && check.liveOpen.drawerOpen === true);
assert('step_colours_equal_neutral', check.liveOpen.reasoningColor !== null && check.liveOpen.reasoningColor === check.liveOpen.toolsColor && check.liveOpen.reasoningColor === check.liveOpen.noteColor);
assert('done_pill_plus_minus', check.done.glyph === '+' && check.done.svgInPill === 0 && check.doneOpen.glyph === '−' && /Hide timeline/.test(check.doneOpen.label));

console.log(JSON.stringify(check, null, 1));
console.log('page errors:', errs);
await browser.close();
srv.kill('SIGKILL');
const fails = Object.entries(check).filter(([k, v]) => k.startsWith('assert_') && v === 'FAIL');
if (fails.length || errs.length) { console.error('FAILED:', fails.map(f => f[0]).join(','), errs); process.exit(1); }
console.log('ALL CHECKS PASSED');
