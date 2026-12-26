// Realistic paper: real WebUI on the isolated server (:19083, temp HOME, seeded demo session).
import { chromium, firefox } from '/home/abhi/projects/singulariy/node_modules/playwright/index.mjs';
import { readFileSync } from 'node:fs';
const dir = new URL('./', import.meta.url).pathname;
const SID = readFileSync('/tmp/qcode-paper-test/sid.txt', 'utf8').trim();
const URL_ = 'http://127.0.0.1:19083/#/session/' + SID;
const OLD_CSS = readFileSync('/home/abhi/.local/bin/webui/style.css', 'utf8');
// Panel colours sampled from the user's mock-up (sample_ref.py)
const REF = { rail: '#E7D7BB', sidebar: '#EBDDC3', main: '#F4F0E5', note: '#E3D1AE', input: '#F5F1E6' };

async function open(browser, vw, vh, theme, oldCss) {
  const page = await browser.newPage({ viewport: { width: vw, height: vh }, deviceScaleFactor: 1 });
  const errs = []; page.on('pageerror', (e) => errs.push(String(e)));
  await page.addInitScript((t) => { try { localStorage.setItem('qcode-theme', t); } catch (_) {} }, theme);
  if (oldCss) await page.route('**/style.css', (r) => r.fulfill({ status: 200, contentType: 'text/css', body: OLD_CSS }));
  await page.goto(URL_);
  await page.waitForSelector('.message.assistant .md-content h2', { timeout: 20000 });
  await page.waitForTimeout(900);
  if (vw >= 1000 && !(await page.locator('#sidebar').isVisible())) { await page.click('#card-sessions-btn'); await page.waitForTimeout(700); }
  return { page, errs };
}
// In-page analysis of two screenshots (normal + text hidden).
async function analyse(page) {
  await page.evaluate(() => { const u = document.querySelector('.message.user'); if (u) u.scrollIntoView({ block: 'center' }); });
  await page.waitForTimeout(300);
  const runs = await page.evaluate(() => { const out = []; const seen = new Set();
    const w = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT);
    while (w.nextNode()) { const t = w.currentNode; if (!t.textContent.trim()) continue; const el = t.parentElement; if (!el || seen.has(el)) continue; seen.add(el);
      const cs = getComputedStyle(el); if (cs.visibility === 'hidden' || +cs.opacity === 0) continue;
      const rg = document.createRange(); rg.selectNodeContents(t);
      const q = [...rg.getClientRects()].find((q) => q.width > 2 && q.height > 4 && q.bottom > 0 && q.top < innerHeight && q.right > 0 && q.left < innerWidth); if (!q) continue;
      const cx = (q.left + q.right) / 2, cy = (q.top + q.bottom) / 2, hit = document.elementFromPoint(cx, cy); if (!hit || !(el.contains(hit) || hit.contains(el))) continue; // covered by another element
      out.push({ name: (el.id ? '#' + el.id : el.tagName.toLowerCase() + '.' + [...el.classList].slice(0, 2).join('.')) + ' "' + t.textContent.trim().slice(0, 24) + '"',
        color: cs.color, fs: parseFloat(cs.fontSize), bold: +cs.fontWeight >= 600, r: [q.left, q.top, q.right, q.bottom] }); }
    return out; });
  const shot = (await page.screenshot()).toString('base64');
  await page.addStyleTag({ content: '*{color:transparent!important;text-shadow:none!important;caret-color:transparent!important} *::placeholder{color:transparent!important} svg{visibility:hidden!important}' });
  await page.waitForTimeout(150);
  const bare = (await page.screenshot()).toString('base64');
  await page.addStyleTag({ content: '#messages{visibility:hidden!important}' });
  await page.waitForTimeout(100);
  const blank = (await page.screenshot()).toString('base64');
  const r = await page.evaluate(async ({ shot, bare, blank, runs, REF }) => {
    const load = async (b) => { const i = new Image(); i.src = 'data:image/png;base64,' + b; await i.decode(); const c = document.createElement('canvas'); c.width = i.width; c.height = i.height; const g = c.getContext('2d'); g.drawImage(i, 0, 0); return g.getImageData(0, 0, c.width, c.height); };
    const A = await load(shot), B = await load(bare), C = await load(blank), W = B.width;
    const px = (D, x, y) => { const k = 4 * (Math.round(y) * W + Math.round(x)); return [D.data[k], D.data[k + 1], D.data[k + 2]]; };
    const lin = (v) => { v /= 255; return v <= 0.03928 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4; };
    const lum = (c) => 0.2126 * lin(c[0]) + 0.7152 * lin(c[1]) + 0.0722 * lin(c[2]);
    const cr = (a, b) => { const x = lum(a), y = lum(b); return (Math.max(x, y) + 0.05) / (Math.min(x, y) + 0.05); };
    const hex = (c) => '#' + c.map((v) => Math.round(v).toString(16).padStart(2, '0')).join('').toUpperCase();
    const fromHex = (h) => [1, 3, 5].map((i) => parseInt(h.slice(i, i + 2), 16));
    const region = (D, x0, y0, x1, y1) => { const s = [0, 0, 0], L = []; let n = 0;
      for (let y = Math.max(0, y0 | 0); y < Math.min(D.height, y1); y++) for (let x = Math.max(0, x0 | 0); x < Math.min(W, x1); x++) { const c = px(D, x, y); s[0] += c[0]; s[1] += c[1]; s[2] += c[2]; L.push(0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]); n++; }
      const m = L.reduce((a, b) => a + b, 0) / n; const sd = Math.sqrt(L.reduce((a, b) => a + (b - m) ** 2, 0) / n);
      return { mean: s.map((v) => v / n), sd }; };
    const box = (sel) => { const e = document.querySelector(sel); if (!e) return null; const r = e.getBoundingClientRect(); return r.width ? r : null; };
    const out = { panels: {}, ui: document.documentElement.dataset.ui };
    const add = (name, r, ref, D0) => { if (!r) return; const g = region(D0 || B, r.x0, r.y0, r.x1, r.y1); const d = ref ? Math.max(...g.mean.map((v, i) => Math.abs(v - fromHex(ref)[i]))) : null;
      out.panels[name] = hex(g.mean) + ' sd ' + g.sd.toFixed(2) + (ref ? ' vs ref ' + ref + ' maxΔ ' + d.toFixed(0) : ''); };
    const rb = box('#card-rail'), sb = (() => { const r = box('#sidebar'); return r && r.x >= 0 && r.right <= innerWidth ? r : null; })(), mb = box('#chat-container'), nb = box('.message.user .md-content'), ib = box('.input-wrapper');
    if (rb) add('rail', { x0: rb.x + 6, y0: rb.y + rb.height * 0.45, x1: rb.right - 12, y1: rb.y + rb.height * 0.7 }, REF.rail);
    if (sb) add('sidebar', { x0: sb.x + 12, y0: sb.y + sb.height * 0.55, x1: sb.right - 14, y1: sb.y + sb.height * 0.85 }, REF.sidebar);
    if (mb) add('main', { x0: mb.x + mb.width * 0.2, y0: mb.y + mb.height * 0.3, x1: mb.x + mb.width * 0.8, y1: mb.y + mb.height * 0.7 }, REF.main, C);
    if (nb) add('note', { x0: nb.x + nb.width * 0.3, y0: nb.y + nb.height * 0.4, x1: nb.x + nb.width * 0.7, y1: nb.y + nb.height * 0.6 }, REF.note);
    if (ib) add('input', { x0: ib.x + ib.width * 0.5, y0: ib.y + 8, x1: ib.x + ib.width * 0.7, y1: ib.y + 14 }, REF.input);
    // torn edge: for columns across the note, first row from the top whose colour is close to the note interior
    if (nb) { const inner = region(B, nb.x + nb.width * 0.4, nb.y + nb.height * 0.45, nb.x + nb.width * 0.6, nb.y + nb.height * 0.55).mean; const tops = [];
      for (let x = nb.x + 30; x < nb.right - 30; x += 3) { let y = nb.y - 6; while (y < nb.y + 20) { const c = px(B, x, y); if (Math.max(...c.map((v, i) => Math.abs(v - inner[i]))) < 22) break; y++; } tops.push(y - nb.y); }
      const m = tops.reduce((a, b) => a + b, 0) / tops.length; out.tornTop = { meanPx: m.toFixed(1), sdPx: Math.sqrt(tops.reduce((a, b) => a + (b - m) ** 2, 0) / tops.length).toFixed(2), min: Math.min(...tops), max: Math.max(...tops) }; }
    // text contrast: the text colour collected before hiding, against the pixels behind it
    const bad = []; let n = 0;
    for (const t of runs) { const m = t.color.match(/[\d.]+/g).map(Number); const a = m.length > 3 ? m[3] : 1; if (a < 0.05) continue;
      const bg = region(B, t.r[0], t.r[1], t.r[2], t.r[3]).mean; const ink = [0, 1, 2].map((i) => m[i] * a + bg[i] * (1 - a));
      const need = (t.fs >= 24 || (t.fs >= 18.66 && t.bold)) ? 3 : 4.5; const c = cr(ink, bg); n++;
      if (c < need) bad.push(t.name + ' ' + c.toFixed(2) + ' (need ' + need + ', ink ' + hex(ink) + ' on ' + hex(bg) + ')'); }
    out.contrast = { checked: n, failing: bad.length, worst: bad.slice(0, 8) };
    const bi = (sel) => { const e = document.querySelector(sel); return e ? getComputedStyle(e).borderImageSource.slice(0, 22) : 'MISSING'; };
    out.sketch = { input: bi('.input-wrapper'), agentPill: bi('#agent-mode-btn'), stats: bi('#header-stats-btn') };
    const nbEl = document.querySelector('.message.user .md-content');
    if (nbEl) { const bs = getComputedStyle(nbEl, '::before'); out.note = { maskLayers: ((bs.maskImage || bs.webkitMaskImage || '').match(/url\(|gradient\(/g) || []).length, filter: getComputedStyle(nbEl).filter.slice(0, 40) }; }
    const inp = document.getElementById('prompt-input'); const ir = inp.getBoundingClientRect(); out.clickThrough = document.elementFromPoint(ir.left + ir.width / 2, ir.top + ir.height / 2) === inp;
    out.hOverflow = document.documentElement.scrollWidth > innerWidth + 1;
    return out;
  }, { shot, bare, blank, runs, REF });
  return r;
}
const which = process.argv[2] || 'all';
for (const [engine, eng] of [[chromium, 'chromium'], [firefox, 'firefox']]) {
  const browser = await engine.launch();
  for (const theme of ['qcode-light', 'ink-paper']) {
    for (const [vw, vh, tag] of [[1180, 820, 'ipad'], [412, 860, 'phone']]) {
      const { page, errs } = await open(browser, vw, vh, theme, false);
      await page.screenshot({ path: dir + 'artifacts/' + theme + '-' + eng + '-' + tag + '.png' });
      const r = await analyse(page);
      console.log('== ' + eng + ' ' + theme + ' ' + tag + ': ui=' + r.ui + ' pageErrors=' + errs.length + ' clickThrough=' + r.clickThrough + ' hOverflow=' + r.hOverflow);
      for (const [k, v] of Object.entries(r.panels)) console.log('   panel ' + k.padEnd(8) + v);
      console.log('   torn top edge ' + JSON.stringify(r.tornTop) + '  note ' + JSON.stringify(r.note));
      console.log('   sketch ' + JSON.stringify(r.sketch));
      console.log('   contrast: ' + r.contrast.checked + ' text runs, failing ' + r.contrast.failing);
      for (const w of r.contrast.worst) console.log('     ' + w);
      await page.close();
    }
  }
  if (eng === 'chromium') {
    for (const theme of ['qcode', 'opencode']) {
      const shots = [];
      for (const oldCss of [true, false]) { const { page } = await open(browser, 1280, 860, theme, oldCss); await page.evaluate(() => document.activeElement && document.activeElement.blur()); shots.push(await page.screenshot({ animations: 'disabled', caret: 'hide' })); await page.close(); }
      console.log('regression ' + theme + ': screenshot identical with old vs new CSS = ' + (Buffer.compare(shots[0], shots[1]) === 0));
    }
  }
  await browser.close();
}
