// Render the procedural paper (all layers over the paper colour) and save PNGs for analyze_texture.py.
// usage: bun render-paper.mjs '<json overrides>' outPrefix
import { chromium } from '/home/abhi/projects/singulariy/node_modules/playwright/index.mjs';
import { execFileSync } from 'node:child_process';
const over = process.argv[2] || '{}', prefix = process.argv[3] || '/tmp/paper';
const L = JSON.parse(execFileSync('python3', ['/home/abhi/projects/qcode/scripts/gen_paper_textures.py', '--json', over]).toString());
const bg = (JSON.parse(over).bg) || '#F0EDE6';
const stack = ['paper-flecks', 'paper-grain', 'paper-tooth', 'paper-mottle'].map((k) => L[k]).join(', ');
const browser = await chromium.launch();
const page = await browser.newPage({ viewport: { width: 900, height: 900 }, deviceScaleFactor: 1 });
await page.setContent('<html><body style="margin:0"><div id="p" style="width:900px;height:900px"></div></body></html>');
await page.evaluate(({ stack, bg }) => { const p = document.getElementById('p'); p.style.background = stack + ', ' + bg; }, { stack, bg });
await page.waitForTimeout(400);
await page.screenshot({ path: prefix + '.png', clip: { x: 0, y: 0, width: 900, height: 900 } });
await browser.close();
