import { chromium } from 'playwright';
const browser = await chromium.launch({ executablePath: '/usr/bin/google-chrome', args:['--no-sandbox'] });
const ctx = await browser.newContext({ viewport:{width:480,height:800}, hasTouch:true, isMobile:true, deviceScaleFactor:2 });
const page = await ctx.newPage();
await page.goto('http://127.0.0.1:19090/', { waitUntil:'domcontentloaded', timeout:20000 });
await page.waitForTimeout(1000);
await page.evaluate(function(){
  // dismiss any boot toast (artifact of python-server test, not the bug)
  document.querySelectorAll('.toast-region').forEach(function(el){ el.remove(); });
  document.documentElement.classList.add('rail-hidden');
  if (!document.getElementById('rail-edge')) { var d=document.createElement('div'); d.id='rail-edge'; document.body.appendChild(d); }
  var m=document.getElementById('messages');
  m.innerHTML = '<div class="message assistant"><div class="message-content">'
    + '<div class="activity-cloud state-done" id="t-cloud"><button type="button" class="cloud-pill" id="t-pill"><span class="cloud-toggle-glyph">+</span><span class="cloud-pill-count">3 tools</span></button>'
    + '<div class="cloud-drawer" id="t-drawer"><div class="cloud-drawer-inner"><div id="t-drawer-body">drawer</div></div></div></div>'
    + '<div class="tool-events"><div class="tool-block" id="t-block1"><div class="tool-header" id="t-header1" role="button" tabindex="0"><span class="tool-chevron">x</span><span class="tool-title">bash</span></div><div class="tool-body collapsed" id="t-body1">out1</div></div>'
    + '<div class="tool-group-expander"><button type="button" class="tool-expand-btn" id="t-expand">Show 5 more tool calls</button></div></div></div></div>';
  var open=false;
  document.getElementById('t-pill').addEventListener('click', function(){ open=!open; window.__pill=(window.__pill||0)+1; document.getElementById('t-drawer').classList.toggle('open', open); });
  document.getElementById('t-header1').addEventListener('click', function(){ window.__hdr=(window.__hdr||0)+1; document.getElementById('t-body1').classList.toggle('collapsed'); });
  document.getElementById('t-expand').addEventListener('click', function(){ window.__exp=(window.__exp||0)+1; this.textContent='EXPANDED'; });
});
await page.waitForTimeout(500);
const info = await page.evaluate(function(){
  function rect(id){ var r=document.getElementById(id).getBoundingClientRect(); return {x:Math.round(r.left),y:Math.round(r.top),w:Math.round(r.width),h:Math.round(r.height)}; }
  var e=document.getElementById('rail-edge'); var er=e.getBoundingClientRect();
  return { edgeW:Math.round(er.width), pill:rect('t-pill'), header:rect('t-header1'), expand:rect('t-expand'),
    layersAtPill: document.elementsFromPoint(Math.round(document.getElementById('t-pill').getBoundingClientRect().left+13), Math.round(document.getElementById('t-pill').getBoundingClientRect().top+15)).slice(0,4).map(function(el){return el.tagName+(el.id?'#'+el.id:'');}) };
});
console.log('FINAL480 '+JSON.stringify(info));
async function tap(x,y,label){
  var hit = await page.evaluate(function(pt){ var el=document.elementFromPoint(pt[0],pt[1]); return el? el.tagName+(el.id?'#'+el.id:'')+'.'+((typeof el.className==='string')?el.className.split(' ')[0]:'') : 'null'; }, [x,y]);
  await page.touchscreen.tap(x,y); await page.waitForTimeout(400);
  var st = await page.evaluate(function(){ return {pill:window.__pill||0,hdr:window.__hdr||0,exp:window.__exp||0,drawerOpen:document.getElementById('t-drawer').classList.contains('open'),bodyCollapsed:document.getElementById('t-body1').classList.contains('collapsed')}; });
  console.log('TAP '+label+' hit='+hit+' -> '+JSON.stringify(st));
}
await tap(info.pill.x+13, info.pill.y+info.pill.h/2, 'pill-glyph');
await tap(info.header.x+10, info.header.y+info.header.h/2, 'tool-header');
await browser.close();
