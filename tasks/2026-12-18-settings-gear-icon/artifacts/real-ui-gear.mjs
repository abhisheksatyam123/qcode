// Real UI: screenshot the rail gear + Settings title gear, check 90deg symmetry of the rendered pixels.
import { chromium, firefox } from '/home/abhi/projects/singulariy/node_modules/playwright/index.mjs';
const dir = new URL('./', import.meta.url).pathname;
async function symmetry(page, sel) {
  // Re-render the in-page SVG (same markup, black stroke) to a canvas and compare with its 90deg rotation.
  return page.evaluate(async (sel) => {
    const el = document.querySelector(sel); if (!el) return null;
    const svg = el.cloneNode(true); svg.setAttribute('xmlns', 'http://www.w3.org/2000/svg'); svg.setAttribute('stroke', 'black');
    svg.setAttribute('width', '96'); svg.setAttribute('height', '96');
    const img = new Image(); img.src = 'data:image/svg+xml;base64,' + btoa(new XMLSerializer().serializeToString(svg)); await img.decode();
    const draw = (rot) => { const c = document.createElement('canvas'); c.width = c.height = 96; const g = c.getContext('2d');
      g.fillStyle = '#fff'; g.fillRect(0, 0, 96, 96); g.translate(48, 48); g.rotate(rot); g.drawImage(img, -48, -48, 96, 96); return g.getImageData(0, 0, 96, 96).data; };
    const a = draw(0), b = draw(Math.PI / 2); let ink = 0, diff = 0;
    for (let i = 0; i < a.length; i += 4) { const ia = a[i] < 128; if (ia) ink++; if (ia !== (b[i] < 128)) diff++; }
    const r = el.getBoundingClientRect();
    return { asym: (100 * diff / ink).toFixed(1) + '%', size: Math.round(r.width) + 'x' + Math.round(r.height) };
  }, sel);
}
for (const [engine, eng] of [[chromium, 'chromium'], [firefox, 'firefox']]) {
  const browser = await engine.launch();
  const page = await browser.newPage({ viewport: { width: 1280, height: 800 }, deviceScaleFactor: 2 });
  const errs = []; page.on('pageerror', (e) => errs.push(String(e)));
  await page.goto('http://127.0.0.1:19082/');
  await page.waitForSelector('#rail-settings-btn', { state: 'visible', timeout: 15000 });
  await page.waitForTimeout(800);
  const rail = await symmetry(page, '#rail-settings-btn svg');
  await page.locator('#rail-settings-btn').screenshot({ path: dir + eng + '-rail-gear.png' });
  await page.click('#rail-settings-btn');
  await page.waitForSelector('#settings-modal:not(.hidden)', { timeout: 5000 });
  const title = await symmetry(page, '.settings-title-icon svg');
  await page.locator('.settings-modal-header').screenshot({ path: dir + eng + '-settings-title.png' });
  console.log(eng + ': rail gear asym=' + rail.asym + ' (' + rail.size + ')  title gear asym=' + title.asym + ' (' + title.size + ')  settings opened=yes  pageErrors=' + errs.length);
  await browser.close();
}
