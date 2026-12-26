// Does the paper texture move with the chat when it scrolls?
// Text hidden, chat scrolled by D px: compare the chat region before/after.
//   diff_same  = |after(y) - before(y)|      (small => texture fixed, old bug)
//   diff_shift = |after(y) - before(y + D)|  (small => texture scrolls with chat)
import { chromium, firefox } from '/home/abhi/projects/singulariy/node_modules/playwright/index.mjs';
import { readFileSync } from 'node:fs';
const PORT = process.env.PORT || '19084';
const SID = readFileSync('/tmp/qcode-paper-test/sid.txt', 'utf8').trim();
const URL_ = 'http://127.0.0.1:' + PORT + '/#/session/' + SID;
const OLD_CSS = readFileSync('/home/abhi/.local/bin/webui/style.css', 'utf8');
const out = new URL('./', import.meta.url).pathname;
const D = 120;

async function run(bt, name, vw, vh, old) {
  const browser = await bt.launch();
  const page = await browser.newPage({ viewport: { width: vw, height: vh }, deviceScaleFactor: 1 });
  const errs = []; page.on('pageerror', (e) => errs.push(String(e)));
  await page.addInitScript(() => { try { localStorage.setItem('qcode-theme', 'ink-paper'); } catch (_) {} });
  if (old) await page.route('**/style.css', (r) => r.fulfill({ status: 200, contentType: 'text/css', body: OLD_CSS }));
  await page.goto(URL_);
  await page.waitForSelector('.message.assistant .md-content', { timeout: 20000 });
  await page.waitForTimeout(800);
  const theme = await page.evaluate(() => [document.documentElement.dataset.theme, localStorage.getItem('qcode-theme')]);
  await page.addStyleTag({ content: '#messages{visibility:hidden!important;padding-bottom:3000px!important} body::after{display:none!important}' });
  const box = await page.evaluate(() => { const c = document.getElementById('chat-container'); c.scrollTop = 0; const r = c.getBoundingClientRect(); return { x: r.left, y: r.top, w: r.width, h: r.height }; });
  await page.waitForTimeout(200);
  const clip = { x: Math.round(box.x), y: Math.round(box.y), width: Math.round(box.w), height: Math.round(box.h) };
  const a = (await page.screenshot({ clip })).toString('base64');
  await page.evaluate((d) => { document.getElementById('chat-container').scrollTop = d; }, D);
  await page.waitForTimeout(200);
  const b = (await page.screenshot({ clip })).toString('base64');
  const r = await page.evaluate(async ({ a, b, D }) => {
    const load = async (s) => { const i = new Image(); i.src = 'data:image/png;base64,' + s; await i.decode(); const c = document.createElement('canvas'); c.width = i.width; c.height = i.height; const x = c.getContext('2d'); x.drawImage(i, 0, 0); return x.getImageData(0, 0, i.width, i.height); };
    const A = await load(a), B = await load(b), W = A.width, H = A.height;
    let s0 = 0, s1 = 0, n = 0;
    for (let y = 0; y < H - D; y++) for (let x = 0; x < W; x++) {
      const kb = 4 * (y * W + x), k1 = 4 * ((y + D) * W + x);
      for (let c = 0; c < 3; c++) { s0 += Math.abs(B.data[kb + c] - A.data[kb + c]); s1 += Math.abs(B.data[kb + c] - A.data[k1 + c]); }
      n += 3;
    }
    return { diff_same: +(s0 / n).toFixed(3), diff_shift: +(s1 / n).toFixed(3) };
  }, { a, b, D });
  await browser.close();
  const verdict = r.diff_shift < r.diff_same ? 'texture SCROLLS with chat' : 'texture FIXED (text floats over it)';
  console.log([old ? 'OLD' : 'NEW', name, vw + 'x' + vh, 'theme=' + theme.join('/'), JSON.stringify(r), '->', verdict, errs.length ? 'ERR ' + errs.join(';') : ''].join(' '));
}
for (const [bt, bn] of [[chromium, 'chromium'], [firefox, 'firefox']]) {
  for (const [vw, vh] of [[1180, 820], [412, 860]]) {
    await run(bt, bn, vw, vh, true);
    await run(bt, bn, vw, vh, false);
  }
}
