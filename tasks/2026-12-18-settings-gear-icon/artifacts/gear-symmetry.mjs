// Render each gear path at 96px; compare with its own 90deg rotation (a gear is 4-fold symmetric).
import { chromium } from '/home/abhi/projects/singulariy/node_modules/playwright/index.mjs';
import { readFileSync } from 'node:fs';
const dir = new URL('./', import.meta.url).pathname;
const paths = { broken: readFileSync(dir + 'gear-broken.txt', 'utf8').trim(), good: readFileSync(dir + 'gear-good.txt', 'utf8').trim() };
const browser = await chromium.launch();
const page = await browser.newPage({ viewport: { width: 400, height: 200 } });
for (const [name, d] of Object.entries(paths)) {
  const svg = '<svg xmlns="http://www.w3.org/2000/svg" width="96" height="96" viewBox="0 0 24 24" fill="none" stroke="black" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="3"/><path d="' + d + '"/></svg>';
  const r = await page.evaluate(async (svg) => {
    const img = new Image(); img.src = 'data:image/svg+xml;base64,' + btoa(svg); await img.decode();
    const draw = (rot) => { const c = document.createElement('canvas'); c.width = c.height = 96; const g = c.getContext('2d');
      g.fillStyle = '#fff'; g.fillRect(0, 0, 96, 96); g.translate(48, 48); g.rotate(rot); g.drawImage(img, -48, -48, 96, 96);
      return g.getImageData(0, 0, 96, 96).data; };
    const a = draw(0), b = draw(Math.PI / 2);
    let ink = 0, diff = 0, x0 = 96, y0 = 96, x1 = 0, y1 = 0;
    for (let i = 0; i < a.length; i += 4) { const ia = a[i] < 128, ib = b[i] < 128; if (ia) { ink++; const p = i / 4, x = p % 96, y = (p / 96) | 0; x0 = Math.min(x0, x); x1 = Math.max(x1, x); y0 = Math.min(y0, y); y1 = Math.max(y1, y); } if (ia !== ib) diff++; }
    return { ink, diff, bbox: [x0, y0, x1, y1] };
  }, svg);
  console.log(name.padEnd(7) + ' ink=' + r.ink + 'px  differs-from-90deg-rotation=' + (100 * r.diff / r.ink).toFixed(1) + '%  bbox=' + r.bbox.join(','));
}
await browser.close();
