// T11 probe: the Spiddy mascot, its themes and Mirage are gone. A stale saved 'spiddy' theme
// must fall back to a valid theme; the page must load with no errors and no removed asset requests.
const { chromium } = require('playwright');
const base = process.env.QCODE_BASE, sid = process.env.QCODE_SID, out = process.env.OUT_DIR;
const REMOVED = /vendor-three|hero3d|hero\.js|roam\.js|personality\.js|mirage/;
const VALID = ['qcode', 'qcode-light', 'opencode'];
(async () => {
  const browser = await chromium.launch({ headless: true, executablePath: process.env.CHROME_PATH,
    args: ['--no-sandbox'] });
  let ok = true;
  const results = [];
  for (const theme of ['spiddy', 'qcode', 'qcode-light']) {
    const ctx = await browser.newContext({ viewport: { width: 1400, height: 850 } });
    // Stale state from an old build: a saved Spiddy theme plus every removed mascot key.
    await ctx.addInitScript(t => {
      try {
        localStorage.setItem('qcode-theme', t);
        localStorage.setItem('qcode-mascot-style', 'classic');
        localStorage.setItem('qcode-mascot-state', 'pause');
        localStorage.setItem('qcode-spiddy-still', '1');
      } catch (_) {}
    }, theme);
    const page = await ctx.newPage();
    const reqs = [], errors = [], bad = [];
    page.on('request', r => reqs.push(new URL(r.url()).pathname));
    page.on('response', r => { if (r.status() >= 400) bad.push(r.status() + ' ' + new URL(r.url()).pathname); });
    page.on('pageerror', e => errors.push('pageerror: ' + String(e)));
    page.on('console', m => { if (m.type() === 'error' || m.type() === 'warning') errors.push('console.' + m.type() + ': ' + m.text()); });
    await page.goto(base + '/#/session/' + sid, { waitUntil: 'domcontentloaded' });
    await page.waitForSelector('#input-area', { state: 'visible', timeout: 15000 });
    await page.waitForTimeout(2500);
    const info = await page.evaluate(async () => {
      const appSrc = await fetch('/app.js').then(r => r.text());
      const get = id => document.getElementById(id);
      return {
        theme: document.documentElement.dataset.theme || null,
        hero: document.documentElement.dataset.hero ?? null,
        inputVisible: !!get('input-area') && get('input-area').offsetHeight > 0,
        mainVisible: !!get('main') && get('main').offsetHeight > 0,
        headerAnimBtn: !!get('header-anim-btn'),
        mascotStateBtn: !!get('mascot-state-btn'),
        spiddyRoam: !!get('spiddy-roam'),
        servedAppHasRoam: /roamSync|roam\.js|THEMES[^]*spiddy"/.test(appSrc),
        THREE: typeof globalThis.THREE,
        storedTheme: localStorage.getItem('qcode-theme'),
        leftoverMascotKeys: ['qcode-mascot-style', 'qcode-mascot-state', 'qcode-spiddy-still'].filter(k => localStorage.getItem(k) !== null),
        messagesRendered: !!document.querySelector('#messages'),
      };
    });
    const removedReqs = reqs.filter(p => REMOVED.test(p));
    const row = { requested: theme, ...info, removedRequests: removedReqs, httpErrors: bad, errors };
    results.push(row);
    console.log(JSON.stringify(row));
    await page.screenshot({ path: `${out}/t11_webui_${theme}.png` });
    const pass = errors.length === 0 && bad.length === 0 && removedReqs.length === 0 && info.inputVisible
      && info.hero === null && !info.headerAnimBtn && !info.mascotStateBtn && !info.spiddyRoam
      && !info.servedAppHasRoam && info.THREE === 'undefined' && info.leftoverMascotKeys.length === 0
      && VALID.includes(info.theme)
      && (theme !== 'spiddy' || info.storedTheme === null);
    if (!pass) ok = false;
    console.log(theme + ': ' + (pass ? 'PASS' : 'FAIL'));
    await ctx.close();
  }
  await browser.close();
  console.log(ok ? 'T11_PROBE_OK' : 'T11_PROBE_FAIL');
  process.exit(ok ? 0 : 1);
})().catch(e => { console.error(e); process.exit(2); });
