import { chromium } from '/home/abhi/projects/singulariy/node_modules/playwright/index.mjs';
import { readFileSync } from 'node:fs';
const SRC = '/home/abhi/projects/qcode/apps/webui/src/';
const TYPES = { 'app.js': 'application/javascript', 'utils.js': 'application/javascript', 'style.css': 'text/css' };
const browser = await chromium.launch();
const ctx = await browser.newContext({ viewport: { width: 412, height: 915 }, deviceScaleFactor: 2, hasTouch: true, isMobile: true });
const page = await ctx.newPage();
const errs = []; page.on('pageerror', (e) => errs.push(String(e)));
for (const f of Object.keys(TYPES)) await page.route('**/' + f, (r) => r.fulfill({ status: 200, contentType: TYPES[f], headers: { 'cache-control': 'no-store' }, body: readFileSync(SRC + f) }));
await page.goto('http://127.0.0.1:9080/#/session/4f776433-6793-42e8-a050-7af43a1c3012');
await page.waitForTimeout(1200);
await page.evaluate(() => localStorage.removeItem('qcode.railHidden'));
await page.reload(); await page.waitForTimeout(1000);
const cdp = await ctx.newCDPSession(page);
const swipe = async (x0, y0, x1, y1) => {
  await cdp.send('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: [{ x: x0, y: y0 }] });
  for (let i = 1; i <= 10; i++) { await cdp.send('Input.dispatchTouchEvent', { type: 'touchMove', touchPoints: [{ x: x0 + (x1 - x0) * i / 10, y: y0 + (y1 - y0) * i / 10 }] }); await page.waitForTimeout(16); }
  await cdp.send('Input.dispatchTouchEvent', { type: 'touchEnd', touchPoints: [] });
  await page.waitForTimeout(450);
};
const hidden = () => page.evaluate(() => document.documentElement.classList.contains('rail-hidden'));
const r = { startShown: !(await hidden()) };
await swipe(30, 400, 10, 404);          // swipe left ON the rail
r.afterSwipeLeftOnRail_hidden = await hidden();
await swipe(20, 400, 220, 404);         // swipe right from the edge
r.afterSwipeRightFromEdge_hidden = await hidden();
await swipe(30, 400, 10, 404);          // swipe left on the rail again
r.afterSecondSwipeLeft_hidden = await hidden();
r.pageErrors = errs;
console.log(JSON.stringify(r));
await browser.close();
