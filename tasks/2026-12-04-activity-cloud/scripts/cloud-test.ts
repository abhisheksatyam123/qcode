import { open } from './harness';
const OUT = '/home/abhi/projects/qcode/tasks/2026-12-04-activity-cloud/artifacts';
const { browser, page, errs } = await open();
const THEME = process.argv[2] || 'qcode';
await page.evaluate((t) => localStorage.setItem('qcode-theme', t), THEME); await page.reload(); await page.waitForTimeout(1000);
const ev = (e: any) => page.evaluate((e) => { const q = (window as any).__qc; const s = q.state.openSessions.find((x: any) => x.id === q.state.sessionId); q.handleEvent(e, s.stream.msg, s); }, e);
const wait = (ms: number) => page.waitForTimeout(ms);
const shot = async (name: string) => { await wait(350); await page.locator('#messages').screenshot({ path: OUT + '/' + THEME + '-' + name + '.png' }); };
const cloudInfo = () => page.evaluate(() => { const c = document.querySelector('.activity-cloud'); return c ? { cls: c.className, ticker: c.querySelector('.cloud-ticker-text')?.textContent || null, glow: getComputedStyle(c).getPropertyValue('--cloud-glow').trim(), pill: c.querySelector('.cloud-pill')?.textContent || null } : null; });
const check: Record<string, any> = {};

await page.evaluate(() => {
  const q = (window as any).__qc; const s = q.state.openSessions.find((x: any) => x.id === q.state.sessionId);
  s.messages = [{ role: 'user', content: 'Where is the chat width applied?', createdAt: Date.now() }];
  const msg = { role: 'assistant', content: '', toolEvents: [], timeline: [], createdAt: Date.now() };
  s.messages.push(msg); q.beginStream(s, msg); q.renderMessages();
});
await wait(300); check.t0_waiting = await cloudInfo(); await shot('1-live-thinking');
await ev({ type: 'backend.reasoning.delta', text: 'The user asks where **chat width** is applied. I should search the web UI sources for `--chat-max` and check both the messages column and the composer.' });
await ev({ type: 'backend.message.delta', text: 'Let me search the web UI for the width token.' });
await ev({ type: 'backend.tool.call.started', tool_call_id: 't1', tool_name: 'bash', arguments: JSON.stringify({ command: 'rg -n -- "--chat-max" apps/webui/src' }) });
await wait(300); check.t1_tool = await cloudInfo();
check.svg = await page.evaluate(() => { const p = document.querySelector('.cloud-svg path') as SVGPathElement; const b = p.getBBox(); const o = document.querySelector('.cloud-orb')!.getBoundingClientRect(); return { bbox: [b.x, b.y, b.width, b.height].map(v => +v.toFixed(1)), orb: [Math.round(o.width), Math.round(o.height)] }; }); await shot('2-live-tool');
await ev({ type: 'backend.tool.call.completed', tool_call_id: 't1', is_error: false, duration_ms: 132, result: JSON.stringify({ output: 'style.css:125:  --chat-max: 800px;\nstyle.css:861:  max-width: calc(var(--chat-max) + 2 * var(--gutter));' }) });
await ev({ type: 'backend.error.occurred', severity: 'warn', message: "Rate limit reached on 'fake-model'. Automatically switching turn to 'dummy:fake-model' and continuing..." });
await wait(300); check.t2_retry = await cloudInfo(); await shot('3-live-retry');
await ev({ type: 'backend.reasoning.delta', text: 'Found it. Now read the composer rule and confirm.' });
await wait(250); check.t3_alert_cleared = await cloudInfo();
await ev({ type: 'backend.tool.call.started', tool_call_id: 't2', tool_name: 'bash', arguments: JSON.stringify({ command: 'sed -n 1580,1595p apps/webui/src/style.css' }) });
await ev({ type: 'backend.tool.call.completed', tool_call_id: 't2', is_error: true, duration_ms: 48, result: 'sed: can\'t read apps/webui/src/style.css: No such file' });
await ev({ type: 'backend.tool.call.started', tool_call_id: 't3', tool_name: 'task', arguments: JSON.stringify({ description: 'Review composer CSS', prompt: 'check #input-area' }) });
await wait(200); check.t4_task_ticker = (await cloudInfo())?.ticker;
await ev({ type: 'backend.tool.call.completed', tool_call_id: 't3', is_error: false, duration_ms: 2140, result: JSON.stringify({ output: '#input-area uses the same max-width.' }) });
await ev({ type: 'backend.message.delta', text: 'The width comes from **`--chat-max`** in `style.css`, applied to both `#messages` and `#input-area`.' });
await wait(300); check.t5_answering = await cloudInfo(); await shot('4-live-answer');
await wait(900);
await ev({ type: 'generation.complete' });
await page.evaluate(() => { const q = (window as any).__qc; const s = q.state.openSessions.find((x: any) => x.id === q.state.sessionId); s.refreshing = true; /* simulated turn: keep the server's empty history out */ q.endStream(s, s.stream); });
await wait(400); check.t6_done = await cloudInfo(); await shot('5-done-badge');
check.main_stream = await page.evaluate(() => {
  const m = document.querySelector('#messages .message.assistant:last-child') || [...document.querySelectorAll('#messages .message.assistant')].pop()!;
  const outside = (sel: string) => [...m.querySelectorAll(sel)].filter(e => !e.closest('.activity-cloud')).length;
  return { reasoningBlocks: outside('.reasoning-block'), toolBlocks: outside('.tool-block'), mdBlocks: outside('.md-content'), shownText: [...m.querySelectorAll('.md-content')].map(e => e.textContent).join(' | ') };
});
await page.hover('.cloud-pill'); await wait(600);
check.tooltip = await page.evaluate(() => { const t = document.querySelector('.cloud-tip')!; const r = t.getBoundingClientRect(); const box = document.getElementById('chat-container') || document.getElementById('messages')!.parentElement!; const b = box.getBoundingClientRect(); return { rect: [Math.round(r.left), Math.round(r.top), Math.round(r.right), Math.round(r.bottom)], insideScrollBox: r.bottom <= b.bottom && r.top >= b.top,  visible: getComputedStyle(t).visibility, lines: [...t.querySelectorAll('li')].map(l => l.textContent) }; });
await shot('6-hover-tooltip');
await page.click('.cloud-pill'); await wait(500);
check.drawer = await page.evaluate(() => { const d = document.querySelector('.cloud-drawer')!; return { open: d.classList.contains('open'), height: Math.round(d.getBoundingClientRect().height), steps: [...d.querySelectorAll('.cloud-step')].map(s => s.className.replace('cloud-step ', '') + ':' + (s.querySelector('.cloud-step-label')?.textContent || '')) }; });
await page.locator('.cloud-tool-pill').nth(1).click(); await wait(200);
await page.locator('.cloud-step.reasoning .cloud-step-body').first().click(); await wait(200);
check.payload = await page.evaluate(() => [...document.querySelectorAll('.cloud-payload')].map(p => p.className + ' :: ' + p.querySelector('.cloud-payload-pre')!.textContent));
await shot('7-drawer-open');
// Close again: drawer collapses
await page.click('.cloud-pill'); await wait(500);
check.drawer_closed_h = await page.evaluate(() => Math.round(document.querySelector('.cloud-drawer')!.getBoundingClientRect().height));
// Inline view via Settings
await page.click('#settings-btn'); await wait(200);
await page.click('.settings-seg-btn[data-activity-view="inline"]'); await wait(200);
await page.click('#settings-modal-close'); await wait(300);
check.inline = await page.evaluate(() => ({ cloud: document.querySelectorAll('.activity-cloud').length, toolBlocks: document.querySelectorAll('.tool-block').length, reasoning: document.querySelectorAll('.reasoning-block').length }));
await shot('8-inline-view');
await page.click('#settings-btn'); await wait(200);
await page.click('.settings-seg-btn[data-activity-view="cloud"]'); await page.click('#settings-modal-close'); await wait(200);
check.back_to_cloud = await page.evaluate(() => document.querySelectorAll('.activity-cloud').length);
check.carry = await page.evaluate(() => {
  const q = (window as any).__qc; const s = q.state.openSessions.find((x: any) => x.id === q.state.sessionId);
  const live = s.messages[s.messages.length - 1];
  const fresh = { messages: [] as any[] };
  q.parseMessages([{ role: 'User', content: 'Where is the chat width applied?' },
    { role: 'ToolCall', content: JSON.stringify({ id: 't1', name: 'bash', arguments: '{}' }) },
    { role: 'ToolResult', content: JSON.stringify({ tool_call_id: 't1', result: 'x', duration_ms: 132 }) },
    { role: 'Assistant', content: 'answer' }], fresh);
  const before = fresh.messages[1].createdAt;
  q.carryCloudMeta(s.messages, fresh.messages);
  return { before: before ?? null, after_ok: fresh.messages[1].createdAt === live.createdAt && fresh.messages[1].finishedAt === live.finishedAt };
});
console.log(JSON.stringify(check, null, 1));
console.log('page errors:', errs);
await browser.close();
