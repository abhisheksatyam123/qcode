// Renders the fuzzy-picker markup (same template as app.js renderBody) with real
// models + the real stylesheet, before vs after, at phone and desktop widths.
import { chromium, firefox } from '/home/abhi/projects/singulariy/node_modules/playwright/index.mjs';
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
    if (variant === 'before' || variant === 'newcss-oldjs') html += `<span class="item-label">${esc(m.name)}</span>${id}${b}`;
    else html += `<span class="item-label">${esc(m.name)}</span>` + ((id || b) ? `<span class="item-meta">${id}${b}</span>` : '');
    html += `</div>`;
  });
  return html;
}
const newCss = readFileSync('/home/abhi/projects/qcode/apps/webui/src/style.css', 'utf8');
const noCq = newCss.replace(/@container picker[^{]*\{[\s\S]*?\n\}/, '');
const css = { before: new URL('./style.old.css', import.meta.url).pathname, after: '/home/abhi/projects/qcode/apps/webui/src/style.css' };
for (const engine of [chromium, firefox]) {
const browser = await engine.launch();
const eng = engine === firefox ? 'firefox' : 'chromium';
for (const [vw, vh, tag] of [[412, 860, 'pixel']]) {
  for (const variant of ['before', 'newcss-oldjs', 'newcss-nocq', 'after']) {
    const page = await browser.newPage({ viewport: { width: vw, height: vh }, deviceScaleFactor: 2.625, ...(eng === 'chromium' ? { isMobile: true, hasTouch: true } : {}) });
    const doc = '<!doctype html><html><head><meta name="viewport" content="width=device-width,initial-scale=1"><style>' + (variant === 'before' ? readFileSync(css.before, 'utf8') : variant === 'newcss-nocq' ? noCq : newCss) + '</style></head>'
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
    console.log([eng, tag, vw + 'px', variant + ':', clipped + '/' + r.length, 'names clipped; body h-overflow=' + overflowX + '; row heights=' + [...new Set(r.map((x) => x.h))].join('/')].join(' '));
    for (const x of r.slice(0, 2)) console.log('   "' + x.name + '" shown ' + x.shown + 'px of ' + x.full + 'px' + (x.clipped ? '  CLIPPED' : ''));
    await page.locator('.picker-modal').screenshot({ path: new URL('./verify-' + eng + '-' + tag + '-' + variant + '.png', import.meta.url).pathname });
    await page.close();
  }
}
await browser.close();
}
