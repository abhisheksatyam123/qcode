import { open } from './harness';
const { browser, page, errs } = await open();
const r = await page.evaluate(async () => {
  const q = (window as any).__qc; const s = q.state.openSessions.find((x: any) => x.id === q.state.sessionId);
  const hist = { messages: [] as any[] };
  q.parseMessages([{ role: 'User', content: 'a' }, { role: 'Assistant', content: 'plain answer' },
    { role: 'User', content: 'b' },
    { role: 'ToolCall', content: JSON.stringify({ id: 'h1', name: 'bash', arguments: '{"command":"ls"}' }) },
    { role: 'ToolResult', content: JSON.stringify({ tool_call_id: 'h1', result: 'x', duration_ms: 5 }) },
    { role: 'Assistant', content: 'after tools' }], hist);
  s.messages = hist.messages; q.renderMessages();
  await new Promise(r => setTimeout(r, 300));
  const as = [...document.querySelectorAll('#messages .message.assistant')];
  return as.map(m => ({ cloud: !!m.querySelector('.activity-cloud'), pill: m.querySelector('.cloud-pill')?.textContent || null, text: [...m.querySelectorAll('.md-content')].map(e => e.textContent!.trim()).join('|') }));
});
console.log(JSON.stringify(r)); console.log('errors', errs);
await browser.close();
