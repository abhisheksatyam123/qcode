// Drives the REAL WebUI (isolated qcode serve on :19082), opens /model, measures rows.
import { chromium, firefox } from '/home/abhi/projects/singulariy/node_modules/playwright/index.mjs';
const URL_ = 'http://127.0.0.1:19082/';
const out = new URL('.', import.meta.url).pathname;
for (const [engine, eng] of [[chromium, 'chromium'], [firefox, 'firefox']]) {
  const browser = await engine.launch();
  for (const [vw, vh, tag] of [[412, 860, 'phone'], [360, 760, 'phone360'], [1280, 900, 'desktop']]) {
    const mobile = eng === 'chromium' && vw < 500 ? { isMobile: true, hasTouch: true } : {};
    const page = await browser.newPage({ viewport: { width: vw, height: vh }, deviceScaleFactor: 2, ...mobile });
    const errs = []; page.on('pageerror', (e) => errs.push(String(e)));
    await page.goto(URL_);
    await page.waitForSelector('#prompt-input', { state: 'visible', timeout: 15000 });
    await page.waitForTimeout(1500);
    await page.fill('#prompt-input', '/model');
    await page.keyboard.press('Enter');
    try { await page.waitForSelector('.fuzzy-picker .picker-item', { timeout: 3000 }); }
    catch { await page.keyboard.press('Enter'); await page.waitForSelector('.fuzzy-picker .picker-item', { timeout: 5000 }); }
    await page.waitForTimeout(300);
    const rows = await page.locator('.fuzzy-picker .picker-item').evaluateAll((els) => els.map((el) => {
      const l = el.querySelector('.item-label'); const lr = l.getBoundingClientRect();
      const caps = [...el.querySelectorAll('.item-cap')];
      const capTops = caps.map((c) => c.getBoundingClientRect());
      return {
        name: l.textContent, tip: l.title,
        clipped: l.scrollWidth > l.clientWidth + 1,
        h: Math.round(el.getBoundingClientRect().height),
        idsDrawn: el.querySelectorAll('.item-id').length,
        pills: el.querySelectorAll('.item-badge').length,
        caps: caps.map((c) => c.getAttribute('aria-label')).join(', '),
        capsW: caps.length ? Math.round(capTops[capTops.length - 1].right - capTops[0].left) : 0,
        sameLine: capTops.every((r) => r.top < lr.bottom && r.bottom > lr.top),
        labelW: Math.round(lr.width),
      };
    }));
    const bad = rows.filter((r) => r.clipped || r.idsDrawn || r.pills || !r.sameLine);
    console.log(eng + ' ' + tag + ' ' + vw + 'px: rows=' + rows.length + ' clipped=' + rows.filter((r) => r.clipped).length
      + ' idsDrawn=' + rows.filter((r) => r.idsDrawn).length + ' textPills=' + rows.filter((r) => r.pills).length
      + ' capsOffNameLine=' + rows.filter((r) => !r.sameLine).length + ' heights=' + [...new Set(rows.map((r) => r.h))].join('/')
      + ' pageErrors=' + errs.length);
    if (eng === 'firefox' && tag === 'phone') for (const r of rows.slice(0, 5)) console.log('   "' + r.name + '" label ' + r.labelW + 'px, caps ' + r.capsW + 'px [' + r.caps + '] tooltip="' + r.tip + '"');
    for (const r of bad.slice(0, 3)) console.log('   BAD ' + JSON.stringify(r));
    // filtering by id + capability still works (id is hidden but searchable)
    if (tag === 'phone') {
      for (const q of ['gpt-6.3', 'vision']) {
        await page.fill('#fuzzy-input', q); await page.waitForTimeout(150);
        const n = await page.locator('.fuzzy-picker .picker-item').count();
        const first = n ? await page.locator('.fuzzy-picker .picker-item .item-label').first().textContent() : '-';
        console.log('   filter "' + q + '" -> ' + n + ' rows, first="' + first + '"');
      }
      await page.fill('#fuzzy-input', '');
      await page.waitForTimeout(150);
    }
    await page.locator('.fuzzy-picker').screenshot({ path: out + 'real-' + eng + '-' + tag + '.png' });
    await page.close();
  }
  await browser.close();
}
