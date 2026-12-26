// Renders each paper layer over the paper colour and reports luminance stats + tile-seam ratio.
// usage: bun texture-stats.mjs '<json overrides>'
import { chromium } from '/home/abhi/projects/singulariy/node_modules/playwright/index.mjs';
import { execFileSync } from 'node:child_process';
const dir = new URL('./', import.meta.url).pathname;
const over = process.argv[2] || '{}';
const L = JSON.parse(execFileSync('python3', [dir + 'paper_texture.py', over]).toString());
const K = Object.assign({ fw: 256, gw: 180, mw: 640 }, JSON.parse(over));
const browser = await chromium.launch();
const page = await browser.newPage({ viewport: { width: 1280, height: 1280 }, deviceScaleFactor: 1 });
const cases = { fibres: [L.fibres, K.fw], grain: [L.grain, K.gw], mottle: [L.mottle, K.mw], all: [[L.fibres, L.grain, L.mottle].join(','), K.fw] };
for (const [name, [bg, tile]] of Object.entries(cases)) {
  await page.setContent(`<html><body style="margin:0;background:#F4ECD8"><div id="p" style="width:1280px;height:1280px;background-image:${bg.replace(/"/g, '&quot;')}"></div></body></html>`);
  await page.waitForTimeout(300);
  const png = (await page.screenshot({ clip: { x: 0, y: 0, width: 1280, height: 1280 } })).toString('base64');
  const r = await page.evaluate(async ({ png, tile }) => {
    const img = new Image(); img.src = 'data:image/png;base64,' + png; await img.decode();
    const c = document.createElement('canvas'); c.width = img.width; c.height = img.height; const g = c.getContext('2d'); g.drawImage(img, 0, 0);
    const W = c.width, H = c.height, d = g.getImageData(0, 0, W, H).data, Lm = new Float32Array(W * H);
    for (let i = 0; i < W * H; i++) Lm[i] = 0.2126 * d[4 * i] + 0.7152 * d[4 * i + 1] + 0.0722 * d[4 * i + 2];
    const base = 0.2126 * 0xF4 + 0.7152 * 0xEC + 0.0722 * 0xD8;
    const sorted = Float32Array.from(Lm).sort();
    let sum = 0; for (const v of Lm) sum += v; const mean = sum / Lm.length;
    let vs = 0; for (const v of Lm) vs += (v - mean) ** 2; const sd = Math.sqrt(vs / Lm.length);
    const colDiff = new Float32Array(W - 1);
    for (let x = 0; x < W - 1; x++) { let s = 0; for (let y = 0; y < H; y++) s += Math.abs(Lm[y * W + x + 1] - Lm[y * W + x]); colDiff[x] = s / H; }
    const med = Float32Array.from(colDiff).sort()[colDiff.length >> 1];
    let seam = 0; for (let x = tile - 1; x < W - 1; x += tile) seam = Math.max(seam, colDiff[x] / med); const ratios = Array.from(colDiff, (v) => v / med).sort((p, q) => p - q); const p99 = ratios[Math.floor(0.99 * ratios.length)];
    return { base: base.toFixed(1), meanDrop: (base - mean).toFixed(1), sd: sd.toFixed(2), p1Drop: (base - sorted[Math.floor(0.01 * sorted.length)]).toFixed(1), minDropPct: ((base - sorted[0]) / base * 100).toFixed(1) + '%', seamRatio: seam.toFixed(2), anyColumnP99: p99.toFixed(2) };
  }, { png, tile });
  console.log(name.padEnd(7), JSON.stringify(r));
  if (name === 'all') await page.screenshot({ path: dir + 'paper-all.png', clip: { x: 0, y: 0, width: 640, height: 640 } });
}
await browser.close();
