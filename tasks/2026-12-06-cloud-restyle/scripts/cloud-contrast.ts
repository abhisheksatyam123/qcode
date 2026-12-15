import { open } from './harness';
for (const theme of ['qcode', 'qcode-light', 'opencode']) {
  const { browser, page } = await open();
  await page.evaluate((t) => localStorage.setItem('qcode-theme', t), theme); await page.reload(); await page.waitForTimeout(900);
  const r = await page.evaluate(async () => {
    const q = (window as any).__qc; const s = q.state.openSessions.find((x: any) => x.id === q.state.sessionId);
    const msg: any = { role: 'assistant', content: 'done', createdAt: Date.now() - 2000, finishedAt: Date.now(), _cloudOpen: true,
      toolEvents: [{ tool_call_id: 'a', tool_name: 'bash', arguments: '{"command":"rg x"}', status: 'success', duration_ms: 12, result: 'ok' }],
      timeline: [{ kind: 'thought', text: 'thinking hard' }, { kind: 'tool', tool_call_id: 'a' }, { kind: 'text', text: 'done' }] };
    s.messages = [{ role: 'user', content: 'hi' }, msg]; q.renderMessages();
    await new Promise(r => setTimeout(r, 400));
    const rgb = (c: string) => { const n = (c.replace(/^color\(srgb/, '').match(/[\d.]+/g) || []).map(Number); return c.startsWith('color(srgb') ? n.map(v => v * 255) : n; };
    const lum = (c: string) => { const [r, g, b] = rgb(c).slice(0, 3).map(v => { v /= 255; return v <= 0.03928 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4; }); return 0.2126 * r + 0.7152 * g + 0.0722 * b; };
    const cr = (a: string, b: string) => { const [x, y] = [lum(a), lum(b)].sort((p, q) => q - p); return +((x + 0.05) / (y + 0.05)).toFixed(2); };
    const bgOf = (el: Element | null): string => { while (el) { const c = getComputedStyle(el).backgroundColor; const a = rgb(c)[3]; if (c && !/transparent/.test(c) && !(a !== undefined && a < 0.5)) return c; el = el.parentElement; } return getComputedStyle(document.body).backgroundColor; };
    const out: any = {};
    for (const sel of ['.cloud-pill-time', '.cloud-pill-count', '.cloud-step-label', '.cloud-step-body', '.cloud-tool-hint', '.cloud-tool-ms', '.cloud-pill-fail', '.cloud-ticker-text']) {
      const el = document.querySelector(sel); if (el) out[sel] = cr(getComputedStyle(el).color, bgOf(el));
    }
    return out;
  });
  console.log(theme.padEnd(12), JSON.stringify(r));
  await browser.close();
}
