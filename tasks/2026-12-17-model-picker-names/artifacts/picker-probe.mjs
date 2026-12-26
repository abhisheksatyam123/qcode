// Renders the fuzzy-picker markup (same template as app.js renderBody) with real
// models + the real stylesheet, before vs after, at phone and desktop widths.
import { chromium } from '/home/abhi/projects/singulariy/node_modules/playwright/index.mjs';
import { modelTypeBadges } from '/home/abhi/projects/qcode/apps/webui/src/utils.js';
import { readFileSync } from 'node:fs';
const models = JSON.parse(readFileSync(new URL('./models.json', import.meta.url)));
const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
function rows(variant) {
  let html = '', last = '';
  models.forEach((m, i) => {
    if (m.provider !== last) { last = m.provider; html += `<div class="picker-category">${esc(last)}</div>`; }
    const badges = modelTypeBadges(m);
    const sub = m.id !== m.name ? m.id : '';
    html += `<div class="picker-item${i === 0 ? ' selected' : ''}"><span class="marker">${i === 0 ? '<span class="active-dot"></span>' : ''}</span>`;
    const b = badges.length ? `<span class="item-badges">` + badges.map((x) => `<span class="item-badge badge-${esc(x.type)}">${esc(x.text)}</span>`).join('') + `</span>` : '';
    const id = sub ? `<span class="item-id">${esc(sub)}</span>` : '';
    if (variant === 'before') html += `<span class="item-label">${esc(m.name)}</span>${id}${b}`;
    else html += `<span class="item-label">${esc(m.name)}</span>` + ((id || b) ? `<span class="item-meta">${id}${b}</span>` : '');
    html += `</div>`;
  });
  return html;
}
const css = { before: '/home/abhi/.local/bin/webui/style.css', after: '/home/abhi/projects/qcode/apps/webui/src/style.css' };
const browser = await chromium.launch();
for (const [vw, vh, tag] of [[412, 860, 'phone'], [1280, 900, 'desktop']]) {
  for (const variant of ['before', 'after']) {
    const page = await browser.newPage({ viewport: { width: vw, height: vh }, deviceScaleFactor: 2 });
    const doc = '<!doctype html><html><head><meta name="viewport" content="width=device-width,initial-scale=1"><style>' + readFileSync(css[variant], 'utf8') + '</style></head>'
      + '<body><div id="modal-overlay" class="active"><div class="picker-modal fuzzy-picker"><div class="picker-header">Select Model</div>'
      + '<input class="rename-input fuzzy-input" placeholder="Type a model name to filter…"><div class="picker-body" id="fuzzy-body">' + rows(variant) + '</div>'
      + '<div class="picker-footer"><span><kbd>↑</kbd><kbd>↓</kbd> navigate</span><span><kbd>Enter</kbd> select</span><span><kbd>Esc</kbd> close</span></div></div></div></body></html>';
    await page.setContent(doc);
    await page.waitForTimeout(300);
    const r = await page.locator('.picker-item').evaluateAll((els) => els.map((el) => {
      const l = el.querySelector('.item-label');
      return { name: l.textContent, shown: Math.round(l.getBoundingClientRect().width), full: Math.round(l.scrollWidth), clipped: l.scrollWidth > l.clientWidth + 1, h: Math.round(el.getBoundingClientRect().height) };
    }));
    const overflowX = await page.$eval('#fuzzy-body', (b) => b.scrollWidth > b.clientWidth + 1);
    const clipped = r.filter((x) => x.clipped).length;
    console.log([tag, vw + 'px', variant + ':', clipped + '/' + r.length, 'names clipped; body h-overflow=' + overflowX + '; row heights=' + [...new Set(r.map((x) => x.h))].join('/')].join(' '));
    for (const x of r.slice(0, 4)) console.log('   "' + x.name + '" shown ' + x.shown + 'px of ' + x.full + 'px' + (x.clipped ? '  CLIPPED' : ''));

    if (tag === 'phone' && variant === 'after') {
      const d = await page.locator('.picker-item').nth(9).evaluate((el) => {
        const cs = (q) => { const e = el.querySelector(q); const c = getComputedStyle(e); return q + ' flex=' + c.flex + ' w=' + Math.round(e.getBoundingClientRect().width) + ' top=' + Math.round(e.getBoundingClientRect().top - el.getBoundingClientRect().top) + ' maxw=' + c.maxWidth + ' disp=' + c.display; };
        return [cs('.item-meta'), cs('.item-id'), cs('.item-badges'), 'badge count=' + el.querySelectorAll('.item-badge').length].join('\n');
      });
      console.log(d);
    }
    await page.locator('.picker-modal').screenshot({ path: new URL('./picker-' + tag + '-' + variant + '.png', import.meta.url).pathname });
    await page.close();
  }
}
await browser.close();
