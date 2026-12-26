// Contrast audit of dialogs (Settings, /model picker) in the paper themes.
import { chromium, firefox } from '/home/abhi/projects/singulariy/node_modules/playwright/index.mjs';
import { readFileSync } from 'node:fs';
const dir = new URL('./', import.meta.url).pathname;
const SID = readFileSync('/tmp/qcode-paper-test/sid.txt', 'utf8').trim();
async function audit(page, rootSel) {
  const runs = await page.evaluate((rootSel) => { const root = document.querySelector(rootSel); const out = []; const seen = new Set();
    const w = document.createTreeWalker(root, NodeFilter.SHOW_TEXT);
    while (w.nextNode()) { const t = w.currentNode; if (!t.textContent.trim()) continue; const el = t.parentElement; if (!el || seen.has(el)) continue; seen.add(el);
      const cs = getComputedStyle(el); if (cs.visibility === 'hidden' || +cs.opacity === 0) continue;
      const rg = document.createRange(); rg.selectNodeContents(t);
      const q = [...rg.getClientRects()].find((q) => q.width > 2 && q.height > 4 && q.bottom > 0 && q.top < innerHeight && q.right > 0 && q.left < innerWidth); if (!q) continue;
      const hit = document.elementFromPoint((q.left + q.right) / 2, (q.top + q.bottom) / 2); if (!hit || !(el.contains(hit) || hit.contains(el))) continue;
      let clipped = false; for (let a = el.parentElement; a && a !== root; a = a.parentElement) { const o = getComputedStyle(a).overflowY; if (o !== 'visible') { const ar = a.getBoundingClientRect(); if (q.bottom > ar.bottom + 1 || q.top < ar.top - 1) { clipped = true; break; } } } if (clipped) continue; // scrolled out of its box
      out.push({ name: (el.id ? '#' + el.id : el.tagName.toLowerCase() + '.' + [...el.classList].slice(0, 2).join('.')) + ' "' + t.textContent.trim().slice(0, 22) + '"', color: cs.color, fs: parseFloat(cs.fontSize), bold: +cs.fontWeight >= 600, r: [q.left, q.top, q.right, q.bottom] }); }
    return out; }, rootSel);
  await page.addStyleTag({ content: '*{color:transparent!important;text-shadow:none!important;caret-color:transparent!important} *::placeholder{color:transparent!important}' });
  await page.waitForTimeout(150);
  const bare = (await page.screenshot()).toString('base64');
  return page.evaluate(async ({ bare, runs }) => {
    const i = new Image(); i.src = 'data:image/png;base64,' + bare; await i.decode(); const c = document.createElement('canvas'); c.width = i.width; c.height = i.height; const g = c.getContext('2d'); g.drawImage(i, 0, 0); const D = g.getImageData(0, 0, c.width, c.height), W = c.width;
    const lin = (v) => { v /= 255; return v <= 0.03928 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4; }; const lum = (q) => 0.2126 * lin(q[0]) + 0.7152 * lin(q[1]) + 0.0722 * lin(q[2]);
    const cr = (a, b) => { const x = lum(a), y = lum(b); return (Math.max(x, y) + 0.05) / (Math.min(x, y) + 0.05); };
    const mean = (r) => { const s = [0, 0, 0]; let n = 0; for (let y = Math.max(0, r[1] | 0); y < Math.min(D.height, r[3]); y++) for (let x = Math.max(0, r[0] | 0); x < Math.min(W, r[2]); x++) { const k = 4 * (y * W + x); s[0] += D.data[k]; s[1] += D.data[k + 1]; s[2] += D.data[k + 2]; n++; } return s.map((v) => v / n); };
    const bad = []; let n = 0;
    for (const t of runs) { const m = t.color.match(/[\d.]+/g).map(Number); const a = m.length > 3 ? m[3] : 1; if (a < 0.05) continue; const bg = mean(t.r); const ink = [0, 1, 2].map((k) => m[k] * a + bg[k] * (1 - a));
      const need = (t.fs >= 24 || (t.fs >= 18.66 && t.bold)) ? 3 : 4.5; const c = cr(ink, bg); n++; if (c < need) bad.push(t.name + ' ' + c.toFixed(2)); }
    return { n, bad };
  }, { bare, runs });
}
for (const [engine, eng] of [[chromium, 'chromium'], [firefox, 'firefox']]) {
  const browser = await engine.launch();
  for (const theme of ['qcode-light', 'ink-paper']) {
    for (const what of ['settings', 'model']) {
      const page = await browser.newPage({ viewport: { width: 1180, height: 820 } });
      const errs = []; page.on('pageerror', (e) => errs.push(String(e)));
      await page.addInitScript((t) => localStorage.setItem('qcode-theme', t), theme);
      await page.goto('http://127.0.0.1:19083/#/session/' + SID); await page.waitForSelector('#prompt-input', { state: 'visible' }); await page.waitForTimeout(800);
      let root;
      if (what === 'settings') { await page.click('#rail-settings-btn'); await page.waitForSelector('#settings-modal:not(.hidden)'); root = '.settings-modal-card'; }
      else { await page.fill('#prompt-input', '/model'); await page.keyboard.press('Enter'); try { await page.waitForSelector('.fuzzy-picker .picker-item', { timeout: 2500 }); } catch { await page.keyboard.press('Enter'); await page.waitForSelector('.fuzzy-picker .picker-item', { timeout: 5000 }); } root = '.fuzzy-picker'; }
      await page.waitForTimeout(300);
      await page.screenshot({ path: dir + 'artifacts/' + theme + '-' + what + '-' + eng + '.png' });
      const r = await audit(page, root);
      console.log(eng + ' ' + theme + ' ' + what + ': ' + r.n + ' text runs, failing ' + r.bad.length + (r.bad.length ? ' -> ' + r.bad.slice(0, 5).join(' | ') : '') + '  pageErrors=' + errs.length);
      await page.close();
    }
  }
  await browser.close();
}
