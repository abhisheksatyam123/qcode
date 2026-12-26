// Verify the fix against the live server, serving the repo's edited WebUI files via routing (no install needed).
import { chromium } from '/home/abhi/projects/singulariy/node_modules/playwright/index.mjs';
import { readFileSync } from 'node:fs';
const SID = '4f776433-6793-42e8-a050-7af43a1c3012';
const BASE = 'http://127.0.0.1:9080';
const SRC = '/home/abhi/projects/qcode/apps/webui/src/';
const OUT = './';
const TYPES = { 'app.js': 'application/javascript', 'utils.js': 'application/javascript', 'style.css': 'text/css' };
const browser = await chromium.launch();
async function open(vw, vh, mobile) {
  const ctx = await browser.newContext({ viewport: { width: vw, height: vh }, deviceScaleFactor: 2, hasTouch: mobile, isMobile: mobile });
  const page = await ctx.newPage();
  const errs = []; page.on('pageerror', (e) => errs.push(String(e)));
  for (const f of Object.keys(TYPES)) {
    await page.route('**/' + f, (r) => r.fulfill({ status: 200, contentType: TYPES[f], headers: { 'cache-control': 'no-store' }, body: readFileSync(SRC + f) }));
  }
  await page.goto(BASE + '/#/session/' + SID);
  await page.waitForTimeout(1200);
  return { ctx, page, errs };
}
const out = {};
// ── Phone: stats cost table ──
{
  const { ctx, page, errs } = await open(412, 915, true);
  await page.evaluate(() => { try { localStorage.removeItem('qcode.railHidden'); } catch (_) {} });
  await page.evaluate(() => document.getElementById('header-stats-btn').click());
  await page.waitForSelector('.stats-model-table', { timeout: 15000 });
  await page.waitForTimeout(700);
  out.phone = await page.evaluate(() => {
    const card = [...document.querySelectorAll('#stats-content .stat-card')].find((c) => c.querySelector('.stat-section-title')?.textContent.trim() === 'Cost');
    const tbl = card.querySelector('.stats-model-table');
    const cb = card.getBoundingClientRect(), tb = tbl.getBoundingClientRect();
    const sc = document.getElementById('stats-content');
    const rows = [...tbl.querySelectorAll('tbody tr')].map((tr) => {
      const model = tr.querySelector('td.model');
      return { modelLines: Math.round(model.getBoundingClientRect().height / parseFloat(getComputedStyle(model).lineHeight)), modelW: Math.round(model.getBoundingClientRect().width), rowW: Math.round(tr.getBoundingClientRect().width), cells: [...tr.querySelectorAll('td:not(.model)')].map((td) => td.textContent.trim()) };
    });
    return {
      cardRect: [Math.round(cb.left), Math.round(cb.right)], tableRect: [Math.round(tb.left), Math.round(tb.right)],
      tableInsideCard: tb.right <= cb.right + 0.5 && tb.left >= cb.left - 0.5,
      cardOverflowX: card.scrollWidth - card.clientWidth, statsOverflowX: sc.scrollWidth - sc.clientWidth,
      theadDisplay: getComputedStyle(tbl.querySelector('thead')).display, rows,
    };
  });
  await page.locator('#stats-content .stat-card').filter({ hasText: 'Cost' }).first().screenshot({ path: OUT + 'stats-cost-after-phone.png' });
  // Rail: a tap on the edge strip must NOT open a hidden rail.
  await page.evaluate(() => { localStorage.setItem('qcode.railHidden', '1'); });
  await page.reload(); await page.waitForTimeout(900);
  await page.evaluate(() => document.getElementById('header-stats-btn').click()).catch(() => {});
  const edge = await page.locator('#rail-edge').boundingBox();
  const hiddenStart = await page.evaluate(() => document.documentElement.classList.contains('rail-hidden'));
  for (let i = 0; i < 3; i++) { await page.touchscreen.tap(edge.x + 30, edge.y + 200 + i * 40); await page.waitForTimeout(350); }
  out.tapOnEdge = { hiddenStart, hiddenAfterThreeTaps: await page.evaluate(() => document.documentElement.classList.contains('rail-hidden')) };
  // Real swipe (CDP touch): left edge → right opens the rail.
  const cdp = await ctx.newCDPSession(page);
  const swipe = async (x0, y0, x1, y1) => {
    await cdp.send('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: [{ x: x0, y: y0 }] });
    for (let i = 1; i <= 10; i++) { await cdp.send('Input.dispatchTouchEvent', { type: 'touchMove', touchPoints: [{ x: x0 + (x1 - x0) * i / 10, y: y0 + (y1 - y0) * i / 10 }] }); await page.waitForTimeout(16); }
    await cdp.send('Input.dispatchTouchEvent', { type: 'touchEnd', touchPoints: [] });
    await page.waitForTimeout(450);
  };
  await swipe(20, 400, 220, 404);
  out.swipeRight = { hidden: await page.evaluate(() => document.documentElement.classList.contains('rail-hidden')) };
  // Swipe left on the rail hides it again.
  await swipe(200, 400, 20, 404);
  out.swipeLeftOnRail = { hidden: await page.evaluate(() => document.documentElement.classList.contains('rail-hidden')) };
  out.phone_pageErrors = errs;
  await ctx.close();
}
// ── Desktop: table still a table ──
{
  const { ctx, page, errs } = await open(1280, 860, false);
  await page.evaluate(() => document.getElementById('header-stats-btn').click());
  await page.waitForSelector('.stats-model-table', { timeout: 15000 });
  await page.waitForTimeout(600);
  out.desktop = await page.evaluate(() => {
    const t = document.querySelector('.stats-model-table');
    return { theadDisplay: getComputedStyle(t.querySelector('thead')).display, tableDisplay: getComputedStyle(t).display, tableW: Math.round(t.getBoundingClientRect().width), overflowX: document.getElementById('stats-content').scrollWidth - document.getElementById('stats-content').clientWidth };
  });
  out.desktop_pageErrors = errs;
  await ctx.close();
}
console.log(JSON.stringify(out, null, 1));
await browser.close();
