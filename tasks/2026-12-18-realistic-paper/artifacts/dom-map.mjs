// Map the DOM of the main screen (qcode-light, iPad landscape) to find selectors to restyle.
import { chromium } from '/home/abhi/projects/singulariy/node_modules/playwright/index.mjs';
import { readFileSync } from 'node:fs';
const dir = new URL('./', import.meta.url).pathname;
const SID = readFileSync('/tmp/qcode-paper-test/sid.txt', 'utf8').trim();
const browser = await chromium.launch();
const page = await browser.newPage({ viewport: { width: 1180, height: 820 }, deviceScaleFactor: 2 });
await page.addInitScript(() => { localStorage.setItem('qcode-theme', 'qcode-light'); });
await page.goto('http://127.0.0.1:19083/#/session/' + SID);
await page.waitForSelector('.message.assistant .md-content h2', { timeout: 20000 });
await page.waitForTimeout(800);
const out = await page.evaluate(() => {
  const desc = (el) => { const r = el.getBoundingClientRect(); const cs = getComputedStyle(el);
    return (el.id ? '#' + el.id : el.tagName.toLowerCase()) + (el.className && typeof el.className === 'string' ? '.' + el.className.trim().split(/\s+/).join('.') : '')
      + ` [, x] bg= bd=  rad=`; };
  const pick = (sel) => [...document.querySelectorAll(sel)].filter((e) => e.getBoundingClientRect().width > 0).slice(0, 6).map(desc);
  return {
    top: [...document.querySelectorAll('#app > *')].map(desc),
    rail: pick('#rail, .rail, nav.rail, #app-rail'), railKids: pick('.rail-card, .rail-icon-btn'),
    sidebar: pick('#sidebar'), sideHeader: pick('#sidebar .sidebar-header, #sidebar header'), sessionItems: pick('#sidebar .session-item, #sidebar [class*="session-item"], #sidebar li'),
    sideFooter: pick('#sidebar .sidebar-footer, #sidebar [class*="footer"], #connection-status, .connection-status'),
    header: pick('#main-header'), headerBtns: pick('#main-header button, #main-header .header-pill, #main-header [class*="pill"]'),
    input: pick('#input-area, #input-area > *, .input-wrapper, .composer, .composer-box, #prompt-input'),
    inputBtns: pick('#input-area button'), meta: pick('.composer-meta, .composer-hints, #input-area kbd'),
    latest: pick('.scroll-bottom-btn, #scroll-bottom-btn, [class*="scroll-to"], [class*="jump"]'),
    msgActions: pick('.msg-actions, .msg-actions button'),
    userMsg: pick('.message.user .md-content'),
  };
});
for (const [k, v] of Object.entries(out)) { console.log('== ' + k); for (const l of [].concat(v)) console.log('  ' + l); }
await page.screenshot({ path: dir + 'artifacts/before-qcode-light-ipad.png' });
await browser.close();
