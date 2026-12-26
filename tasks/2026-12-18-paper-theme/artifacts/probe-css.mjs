import { chromium, firefox } from '/home/abhi/projects/singulariy/node_modules/playwright/index.mjs';
for (const [e, n] of [[chromium, 'chromium'], [firefox, 'firefox']]) {
  const b = await e.launch(); const p = await b.newPage();
  await p.setContent('<div id="a" style="color:#1F2537;text-shadow:0 0 .6px color-mix(in srgb, currentColor 40%, transparent)">ink <span id="s" style="color:#A8231C">red</span></div>'
    + '<pre id="r" style="font:12.75px/1.6 monospace;padding:14px;background-image:linear-gradient(to bottom, transparent calc(1lh - 1px), #00f calc(1lh - 1px));background-size:100% 1lh;background-position:0 14px">a\nb</pre>');
  const r = await p.evaluate(() => ({ parent: getComputedStyle(document.getElementById('a')).textShadow, child: getComputedStyle(document.getElementById('s')).textShadow,
    lhSize: getComputedStyle(document.getElementById('r')).backgroundSize, lhImage: getComputedStyle(document.getElementById('r')).backgroundImage.slice(0, 90) }));
  console.log(n, JSON.stringify(r)); await b.close();
}
