// Probe: three.js / hero3d.js must load only on hero (spiddy) themes.
const { chromium } = require('playwright');
const base = process.env.QCODE_BASE, sid = process.env.QCODE_SID, out = process.env.OUT_DIR;
(async () => {
  const browser = await chromium.launch({ headless: true, executablePath: process.env.CHROME_PATH,
    args: ['--no-sandbox', '--use-gl=angle', '--use-angle=swiftshader', '--enable-unsafe-swiftshader'] });
  let ok = true;
  for (const theme of ['spiddy', 'qcode']) {
    const ctx = await browser.newContext({ viewport: { width: 1400, height: 850 } });
    await ctx.addInitScript(t => { try { localStorage.setItem('qcode-theme', t); } catch (_) {} }, theme);
    const page = await ctx.newPage();
    const reqs = [], errors = [];
    page.on('request', r => reqs.push(new URL(r.url()).pathname));
    page.on('pageerror', e => errors.push(String(e)));
    page.on('console', m => { if (m.type() === 'error' || m.type() === 'warning') errors.push('console.' + m.type() + ': ' + m.text()); });
    await page.goto(base + '/#/session/' + sid, { waitUntil: 'domcontentloaded' });
    await page.waitForTimeout(5000);
    const info = await page.evaluate(() => ({
      hero: document.documentElement.dataset.hero || null,
      THREE: typeof globalThis.THREE,
      roam: !!document.getElementById('spiddy-roam'),
      canvases: document.querySelectorAll('#spiddy-roam canvas, canvas').length,
      eagerScript: !!document.querySelector('script[src="/vendor-three.min.js"]') ,
    }));
    const three = reqs.filter(p => p.includes('vendor-three')).length;
    const h3d = reqs.filter(p => p.endsWith('/hero3d.js')).length;
    console.log(JSON.stringify({ theme, ...info, threeRequests: three, hero3dRequests: h3d, errors }));
    await page.screenshot({ path: `${out}/t9_webui_${theme}.png` });
    if (theme === 'spiddy' && !(three === 1 && h3d === 1 && info.THREE === 'object')) ok = false;
    if (theme === 'qcode' && (three !== 0 || h3d !== 0 || info.THREE !== 'undefined')) ok = false;
    await ctx.close();
  }
  await browser.close();
  console.log(ok ? 'LAZY_THREE_OK' : 'LAZY_THREE_FAIL');
  process.exit(ok ? 0 : 1);
})().catch(e => { console.error(e); process.exit(2); });
