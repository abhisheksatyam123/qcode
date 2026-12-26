import { chromium } from '/home/abhi/projects/singulariy/node_modules/playwright/index.mjs';
import { readFileSync } from 'node:fs';
const SID = readFileSync('/tmp/qcode-paper-test/sid.txt', 'utf8').trim();
const b = await chromium.launch();
for (const theme of ['qcode-light', 'qcode', 'opencode']) {
  const p = await b.newPage({ viewport: { width: 1180, height: 820 } });
  await p.addInitScript((t) => localStorage.setItem('qcode-theme', t), theme);
  await p.goto('http://127.0.0.1:19083/#/session/' + SID); await p.waitForSelector('#prompt-input', { state: 'visible' }); await p.waitForTimeout(600);
  await p.click('#rail-settings-btn'); await p.waitForSelector('#settings-modal:not(.hidden)'); await p.waitForTimeout(300);
  console.log(theme, await p.evaluate(() => ['#settings-sec-session', '#chat-width-value'].map((s) => { const e = document.querySelector(s); const r = e.getBoundingClientRect(); const cs = getComputedStyle(e);
    const sc = e.closest('.settings-content'); const sr = sc.getBoundingClientRect();
    const hit = document.elementFromPoint(r.x + r.width / 2, r.y + r.height / 2);
    return s + ' color=' + cs.color + ' bg=' + cs.backgroundColor + ' parentBg=' + getComputedStyle(e.parentElement).backgroundColor + ' top=' + Math.round(r.top) + ' bottom=' + Math.round(r.bottom) + ' scrollBox=' + Math.round(sr.top) + '..' + Math.round(sr.bottom) + ' hit=' + (hit && (hit.id || hit.className)); }).join('\n   ')));
  await p.close();
}
await b.close();
