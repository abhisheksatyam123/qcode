import { chromium, type Page } from 'playwright-core';
export const URL0 = 'http://127.0.0.1:9192/';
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
  await page.goto(URL0); await page.waitForTimeout(1200);
  return { browser, page, errs };
}
