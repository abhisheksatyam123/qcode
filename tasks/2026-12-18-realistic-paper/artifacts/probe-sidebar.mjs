import { chromium } from '/home/abhi/projects/singulariy/node_modules/playwright/index.mjs';
import { readFileSync } from 'node:fs';
const SID = readFileSync('/tmp/qcode-paper-test/sid.txt', 'utf8').trim();
const b = await chromium.launch(); const p = await b.newPage({ viewport: { width: 1180, height: 820 } });
await p.addInitScript(() => localStorage.setItem('qcode-theme', 'qcode-light'));
await p.goto('http://127.0.0.1:19083/#/session/' + SID); await p.waitForSelector('#sidebar'); await p.waitForTimeout(800);
console.log(await p.evaluate(() => {
  const sb = document.getElementById('sidebar'), r = sb.getBoundingClientRect();
  const x = r.x + r.width / 2, y = r.y + r.height * 0.7; const stack = document.elementsFromPoint(x, y).slice(0, 5);
  return JSON.stringify({ sideVar: getComputedStyle(document.documentElement).getPropertyValue('--paper-side'),
    sidebarBgColor: getComputedStyle(sb).backgroundColor, sidebarLayers: (getComputedStyle(sb).backgroundImage.match(/url\(/g) || []).length,
    stack: stack.map((e) => (e.id || e.className || e.tagName) + ' bg=' + getComputedStyle(e).backgroundColor) }, null, 1);
}));
await b.close();
