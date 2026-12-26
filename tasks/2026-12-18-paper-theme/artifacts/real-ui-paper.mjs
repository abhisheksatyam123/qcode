// Real WebUI (isolated :19083, temp HOME) with a seeded demo conversation.
import { chromium, firefox } from '/home/abhi/projects/singulariy/node_modules/playwright/index.mjs';
import { readFileSync } from 'node:fs';
const dir = new URL('./', import.meta.url).pathname;
const SID = readFileSync('/tmp/qcode-paper-test/sid.txt', 'utf8').trim();
const URL_ = 'http://127.0.0.1:19083/#/session/' + SID;
const OLD_CSS = readFileSync('/home/abhi/.local/bin/webui/style.css', 'utf8');
const rgb = (h) => 'rgb(' + [1, 3, 5].map((i) => parseInt(h.slice(i, i + 2), 16)).join(', ') + ')';
const want = {
  'h2 (prussian)': ['.message.assistant .md-content h2', '#003153'],
  'user msg (royal blue)': ['.message.user .md-content', '#1F4E9C'],
  'keyword (red)': ['.hljs-keyword', '#A8231C'],
  'string (green)': ['.hljs-string', '#2B6A3E'],
  'comment (pencil)': ['.hljs-comment', '#5E5B54'],
  'number (violet)': ['.hljs-number', '#5E3A8C'],
  'function (blue)': ['.hljs-title.function_', '#1F4E9C'],
  'inline code (sepia)': ['.message.assistant .md-content :not(pre) > code', '#704214'],
  'body text (blue-black)': ['.message.assistant .md-content p', '#1F2537'],
};
async function open(browser, vw, vh, theme, oldCss) {
  const page = await browser.newPage({ viewport: { width: vw, height: vh }, deviceScaleFactor: 2 });
  const errs = []; page.on('pageerror', (e) => errs.push(String(e)));
  await page.addInitScript((t) => { try { localStorage.setItem('qcode-theme', t); } catch (_) {} }, theme);
  if (oldCss) await page.route('**/style.css', (r) => r.fulfill({ status: 200, contentType: 'text/css', body: OLD_CSS }));
  await page.goto(URL_);
  await page.waitForSelector('.message.assistant .md-content h2', { timeout: 20000 });
  await page.waitForTimeout(800);
  return { page, errs };
}
for (const [engine, eng] of [[chromium, 'chromium'], [firefox, 'firefox']]) {
  const browser = await engine.launch();
  for (const [vw, vh, tag] of [[412, 860, 'phone'], [1280, 860, 'desktop']]) {
    const { page, errs } = await open(browser, vw, vh, 'ink-paper', false);
    const r = await page.evaluate((want) => {
      const root = document.documentElement, out = { ui: root.dataset.ui, theme: root.dataset.theme, colors: {} };
      for (const [k, [sel]] of Object.entries(want)) { const el = document.querySelector(sel); out.colors[k] = el ? getComputedStyle(el).color : 'MISSING'; }
      const a = getComputedStyle(document.body, '::after');
      out.overlay = { position: a.position, pe: a.pointerEvents, layers: (a.backgroundImage.match(/url\(/g) || []).length, z: a.zIndex };
      const inp = document.getElementById('prompt-input'); const ir = inp.getBoundingClientRect();
      out.clickThrough = document.elementFromPoint(ir.left + ir.width / 2, ir.top + ir.height / 2) === inp;
      out.font = getComputedStyle(document.querySelector('.message.assistant .md-content')).fontFamily.split(',')[0];
      // ruled lines: every code line must start on a rule slot (offset from padding-top is a multiple of 1lh)
      const pre = document.querySelector('pre.md-code'); const ps = getComputedStyle(pre);
      const lh = parseFloat(ps.lineHeight), padTop = parseFloat(ps.paddingTop), preTop = pre.getBoundingClientRect().top + pre.clientTop;
      const range = document.createRange(); range.selectNodeContents(pre.querySelector('code'));
      const tops = [...new Set([...range.getClientRects()].map((q) => Math.round((q.top - preTop - padTop) * 100) / 100))];
      // a line box's top vs its slot; inline rects can sit a little below the line top (half-leading), so use the bottom of the slot instead
      const slots = [...range.getClientRects()].map((q) => { const y = q.bottom - preTop - padTop; return Math.abs(y - Math.ceil(y / lh - 0.25) * lh); });
      out.rules = { lh: lh.toFixed(2), bgSize: ps.backgroundSize, lines: tops.length, worstBottomToRulePx: Math.max(...slots).toFixed(2) };
      out.hOverflow = document.documentElement.scrollWidth > innerWidth + 1;
      return out;
    }, want);
    const bad = Object.entries(want).filter(([k, [, hex]]) => r.colors[k] !== rgb(hex)).map(([k]) => k + '=' + r.colors[k]);
    console.log(eng + ' ' + tag + ': ui=' + r.ui + ' theme=' + r.theme + ' inkColoursOK=' + (bad.length === 0 ? 'all ' + Object.keys(want).length : 'NO ' + bad.join('; '))
      + ' overlay=' + JSON.stringify(r.overlay) + ' clickThrough=' + r.clickThrough + ' font=' + r.font
      + ' rules=' + JSON.stringify(r.rules) + ' hOverflow=' + r.hOverflow + ' pageErrors=' + errs.length);
    await page.screenshot({ path: dir + 'ink-paper-' + eng + '-' + tag + '.png' });
    if (eng === 'chromium') {
      await page.locator('.code-block-container').first().screenshot({ path: dir + 'ink-paper-code-card-' + tag + '.png' });
      // focus works through the overlay
      await page.click('#prompt-input'); console.log('   prompt focused after click: ' + await page.evaluate(() => document.activeElement && document.activeElement.id));
    }
    await page.close();
  }
  // Regression: other themes render pixel-identical with old vs new style.css
  if (eng === 'chromium') {
    for (const theme of ['qcode', 'qcode-light', 'opencode']) {
      const shots = [];
      for (const oldCss of [true, false]) {
        const { page } = await open(browser, 1280, 860, theme, oldCss);
        await page.evaluate(() => document.activeElement && document.activeElement.blur());
        shots.push(await page.screenshot({ animations: 'disabled', caret: 'hide' })); await page.close();
      }
      const same = Buffer.compare(shots[0], shots[1]) === 0;
      console.log('regression ' + theme + ': old vs new CSS screenshot identical=' + same);
    }
  }
  await browser.close();
}
