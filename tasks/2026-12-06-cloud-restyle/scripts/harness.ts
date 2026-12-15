import { chromium, type Page } from 'playwright-core';
export const URL0 = 'http://127.0.0.1:9080/';
export async function open(width = 1400, height = 950) {
  const browser = await chromium.launch({ executablePath: process.env.HOME + '/.cache/ms-playwright/chromium-1255/chrome-linux64/chrome' });
  const page = await browser.newPage({ viewport: { width, height } });
  const errs: string[] = [];
  page.on('pageerror', e => errs.push(String(e)));
  await page.route('**/app.js', async (route) => {
    const r = await route.fetch();
    const body = (await r.text()) + '\nwindow.__qc = { state, handleEvent, beginStream, endStream, renderMessages, scrollToBottom, parseMessages, carryCloudMeta };\n';
    await route.fulfill({ response: r, body, headers: { ...r.headers(), 'content-encoding': '' , 'content-length': String(Buffer.byteLength(body)) } });
  });
  const css = require('fs').readFileSync('/home/abhi/projects/qcode/apps/webui/src/style.css','utf8');
  await page.route('**/style.css', r => r.fulfill({ status: 200, contentType: 'text/css', body: css }));
  await page.goto(URL0); await page.waitForTimeout(1200);
  return { browser, page, errs };
}
