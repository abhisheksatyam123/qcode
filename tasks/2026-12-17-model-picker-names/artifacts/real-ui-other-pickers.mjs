// Regression: pickers with descriptions (/agent, /theme) on phone width, real UI.
import { firefox } from '/home/abhi/projects/singulariy/node_modules/playwright/index.mjs';
const browser = await firefox.launch();
const page = await browser.newPage({ viewport: { width: 412, height: 860 }, deviceScaleFactor: 2 });
const errs = []; page.on('pageerror', (e) => errs.push(String(e)));
await page.goto('http://127.0.0.1:19082/');
await page.waitForSelector('#prompt-input', { state: 'visible', timeout: 15000 });
await page.waitForTimeout(1200);
for (const cmd of ['/agent', '/theme']) {
  await page.fill('#prompt-input', cmd); await page.keyboard.press('Enter');
  try { await page.waitForSelector('.fuzzy-picker .picker-item', { timeout: 2500 }); }
  catch { await page.keyboard.press('Enter'); await page.waitForSelector('.fuzzy-picker .picker-item', { timeout: 5000 }); }
  await page.waitForTimeout(200);
  const r = await page.locator('.fuzzy-picker .picker-item').evaluateAll((els) => els.slice(0, 3).map((el) => {
    const l = el.querySelector('.item-label'); const id = el.querySelector('.item-id');
    return { name: l.textContent, cls: el.className, nameClipped: l.scrollWidth > l.clientWidth + 1, h: Math.round(el.getBoundingClientRect().height),
      sub: id ? (id.textContent.slice(0, 30) + ' (below name: ' + (id.getBoundingClientRect().top >= l.getBoundingClientRect().bottom - 1) + ')') : '-',
      pills: [...el.querySelectorAll('.item-badge')].map((b) => b.textContent).join(',') };
  }));
  console.log(cmd + ': ' + JSON.stringify(r));
  await page.locator('.fuzzy-picker').screenshot({ path: new URL('./real-firefox-phone-' + cmd.slice(1) + '.png', import.meta.url).pathname });
  await page.keyboard.press('Escape'); await page.waitForTimeout(200);
}
console.log('pageErrors=' + errs.length);
await browser.close();
