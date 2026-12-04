// Renders a tmux `capture-pane -e` dump to PNG. Unpainted cells use a typical dark terminal
// (#D0D0D0 on #1C1C1C), so any cell a light theme forgets to paint shows up as a dark hole.
import { chromium } from 'playwright-core';
const [inp, out] = process.argv.slice(2);
const raw = await Bun.file(inp).text();
const P16 = ['#000000','#cd0000','#00cd00','#cdcd00','#0000ee','#cd00cd','#00cdcd','#e5e5e5','#7f7f7f','#ff0000','#00ff00','#ffff00','#5c5cff','#ff00ff','#00ffff','#ffffff'];
const rgb = (r: number, g: number, b: number) => 'rgb(' + r + ',' + g + ',' + b + ')';
const c256 = (n: number) => { if (n < 16) return P16[n]; if (n >= 232) { const v = 8 + (n - 232) * 10; return rgb(v, v, v); } n -= 16; const s = [0,95,135,175,215,255]; return rgb(s[Math.floor(n / 36)], s[Math.floor(n / 6) % 6], s[n % 6]); };
const escH = (t: string) => t.replace(/&/g, '&amp;').replace(/</g, '&lt;');
let html = '';
// tmux capture-pane -e carries attributes across lines, so state is not reset per line.
let fg = '', bg = '', bold = false, dim = false, italic = false, ul = false, inv = false;
for (const line of raw.split('\n')) {
  let row = '';
  for (const part of line.split(/(\x1b\[[0-9;]*m)/)) {
    const m = part.match(/^\x1b\[([0-9;]*)m$/);
    if (m) {
      const a = m[1] === '' ? [0] : m[1].split(';').map(Number);
      for (let i = 0; i < a.length; i++) {
        const x = a[i];
        if (x === 0) { fg = ''; bg = ''; bold = dim = italic = ul = inv = false; }
        else if (x === 1) bold = true; else if (x === 2) dim = true; else if (x === 3) italic = true; else if (x === 4) ul = true; else if (x === 7) inv = true;
        else if (x === 22) { bold = false; dim = false; } else if (x === 23) italic = false; else if (x === 24) ul = false; else if (x === 27) inv = false;
        else if (x === 39) fg = ''; else if (x === 49) bg = '';
        else if (x >= 30 && x <= 37) fg = P16[x - 30]; else if (x >= 90 && x <= 97) fg = P16[x - 82];
        else if (x >= 40 && x <= 47) bg = P16[x - 40]; else if (x >= 100 && x <= 107) bg = P16[x - 92];
        else if ((x === 38 || x === 48) && a[i + 1] === 2) { const c = rgb(a[i + 2], a[i + 3], a[i + 4]); if (x === 38) fg = c; else bg = c; i += 4; }
        else if ((x === 38 || x === 48) && a[i + 1] === 5) { const c = c256(a[i + 2]); if (x === 38) fg = c; else bg = c; i += 2; }
      }
      continue;
    }
    if (!part) continue;
    let f = fg || '#D0D0D0', b = bg || '#1C1C1C';
    if (inv) { const t = f; f = b; b = t; }
    const st = 'color:' + f + ';background:' + b + ';' + (bold ? 'font-weight:700;' : '') + (dim ? 'opacity:.6;' : '') + (italic ? 'font-style:italic;' : '') + (ul ? 'text-decoration:underline;' : '');
    row += '<span style="' + st + '">' + escH(part) + '</span>';
  }
  html += '<div>' + (row || ' ') + '</div>';
}
const doc = '<html><body style="margin:0;background:#1C1C1C"><pre style="margin:0;padding:6px;font:13px/1.25 monospace;color:#D0D0D0;background:#1C1C1C">' + html + '</pre></body></html>';
const browser = await chromium.launch({ executablePath: process.env.HOME + '/.cache/ms-playwright/chromium-1255/chrome-linux64/chrome' });
const pg = await browser.newPage({ viewport: { width: 900, height: 640 } });
await pg.setContent(doc); await pg.screenshot({ path: out, fullPage: true }); await browser.close();
