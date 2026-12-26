// Read-only probe against the live server: phone-width stats cost table + rail tap behaviour.
import { chromium } from '/home/abhi/projects/singulariy/node_modules/playwright/index.mjs';
const SID = process.env.SID || '4f776433-6793-42e8-a050-7af43a1c3012';
const BASE = process.env.BASE || 'http://127.0.0.1:9080';
const OUT = process.env.OUT || './';
const browser = await chromium.launch();
const page = await browser.newPage({ viewport: { width: 412, height: 915 }, deviceScaleFactor: 2, hasTouch: true, isMobile: true });
const errs = []; page.on('pageerror', (e) => errs.push(String(e)));
await page.goto(BASE + '/#/session/' + SID);
await page.waitForTimeout(1500);
await page.evaluate(() => { try { localStorage.removeItem('qcode.railHidden'); } catch (_) {} });
await page.click('#header-stats-btn').catch(async () => { await page.evaluate(() => document.getElementById('header-stats-btn').click()); });
await page.waitForSelector('.stats-model-table', { timeout: 15000 }).catch(() => {});
await page.waitForTimeout(800);
const m = await page.evaluate(() => {
  const r = (el) => { if (!el) return null; const b = el.getBoundingClientRect(); return [Math.round(b.left), Math.round(b.right), Math.round(b.width)]; };
  const cards = [...document.querySelectorAll('#stats-content .stat-card')];
  const costCard = cards.find((c) => c.querySelector('.stat-section-title')?.textContent.trim() === 'Cost');
  const tbl = costCard && costCard.querySelector('.stats-model-table');
  const cells = tbl ? [...tbl.querySelectorAll('tbody tr:first-child td')].map((td) => ({ w: Math.round(td.getBoundingClientRect().width), lines: Math.round(td.getBoundingClientRect().height / parseFloat(getComputedStyle(td).lineHeight || 16)), text: td.textContent.trim().slice(0, 30) })) : [];
  const sc = document.getElementById('stats-content');
  return {
    viewport: innerWidth, statsContent: { scrollW: sc.scrollWidth, clientW: sc.clientWidth, rect: r(sc) },
    card: r(costCard), table: r(tbl), tableScrollW: tbl ? tbl.scrollWidth : null,
    cardScrollW: costCard ? costCard.scrollWidth : null, cardClientW: costCard ? costCard.clientWidth : null,
    cols: tbl ? [...tbl.querySelectorAll('thead th')].map((th) => Math.round(th.getBoundingClientRect().width)) : [],
    firstRowCells: cells,
    railHidden: document.documentElement.classList.contains('rail-hidden'),
    railRect: r(document.getElementById('card-rail')),
  };
});
console.log(JSON.stringify(m, null, 1));
await page.screenshot({ path: OUT + 'stats-cost-before-phone.png', fullPage: false });
// Tap the left edge strip (the user's complaint): does the rail open?
await page.evaluate(() => document.documentElement.classList.add('rail-hidden'));
await page.waitForTimeout(400);
const before = await page.evaluate(() => document.documentElement.classList.contains('rail-hidden'));
const edge = await page.locator('#rail-edge').boundingBox().catch(() => null);
console.log('rail-edge box', JSON.stringify(edge), 'hidden before tap', before);
if (edge) {
  await page.touchscreen.tap(edge.x + edge.width / 2, edge.y + 120).catch((e) => console.log('tap err', String(e)));
  await page.waitForTimeout(500);
  const after = await page.evaluate(() => ({ hidden: document.documentElement.classList.contains('rail-hidden'), peek: document.documentElement.classList.contains('rail-peek') }));
  console.log('after tap on edge', JSON.stringify(after));
}
console.log('pageErrors', errs.length, errs.slice(0, 3));
await browser.close();
