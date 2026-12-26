import { chromium } from 'playwright';
const MODE = process.argv[2] || 'touch';
const VPW = Number(process.argv[3] || 1280);
const browser = await chromium.launch({ executablePath: '/usr/bin/google-chrome', args:['--no-sandbox'] });
const ctx = await browser.newContext(MODE==='touch'
  ? { viewport:{width:VPW,height:800}, hasTouch:true, isMobile:true, deviceScaleFactor:2 }
  : { viewport:{width:VPW,height:800} });
const page = await ctx.newPage();
await page.goto('http://127.0.0.1:9080/', { waitUntil:'domcontentloaded', timeout:20000 });
await page.waitForTimeout(1200);
await page.evaluate(function(){ document.documentElement.classList.add('rail-hidden'); try{localStorage.setItem('qcode.railHidden','1');}catch(e){} });
await page.waitForTimeout(500);
const info = await page.evaluate(function(){
  var messages = document.getElementById('messages');
  messages.innerHTML = '<div class="message assistant"><div class="message-content">'
    + '<div class="activity-cloud state-done" id="t-cloud"><button type="button" class="cloud-pill" id="t-pill"><span class="cloud-toggle-glyph">+</span><span class="cloud-pill-count">3 tools</span></button>'
    + '<div class="cloud-drawer" id="t-drawer"><div class="cloud-drawer-inner"><div id="t-drawer-body">drawer</div></div></div></div>'
    + '<div class="tool-events" id="t-tools"><div class="tool-block" id="t-block1"><div class="tool-header" id="t-header1" role="button" tabindex="0"><span class="tool-chevron">x</span><span class="tool-title">bash</span></div><div class="tool-body collapsed" id="t-body1">out1</div></div>'
    + '<div class="tool-group-expander"><button type="button" class="tool-expand-btn" id="t-expand">Show 5 more tool calls</button></div></div>'
    + '</div></div>';
  var open=false;
  document.getElementById('t-pill').addEventListener('click', function(){ open=!open; window.__pill=(window.__pill||0)+1; document.getElementById('t-drawer').classList.toggle('open', open); });
  document.getElementById('t-header1').addEventListener('click', function(){ window.__hdr=(window.__hdr||0)+1; document.getElementById('t-body1').classList.toggle('collapsed'); });
  document.getElementById('t-expand').addEventListener('click', function(){ window.__exp=(window.__exp||0)+1; this.textContent='EXPANDED'; });
  function rect(id){ var r=document.getElementById(id).getBoundingClientRect(); return {x:Math.round(r.left),y:Math.round(r.top),w:Math.round(r.width),h:Math.round(r.height)}; }
  var edge=document.getElementById('rail-edge'); var er=edge?edge.getBoundingClientRect():null; var cs=edge?getComputedStyle(edge):null;
  var mr=messages.getBoundingClientRect();
  return { msgX:Math.round(mr.left), msgW:Math.round(mr.width), edgeW: er?Math.round(er.width):null, edgeDisplay: cs?cs.display:null, edgeTouch: cs?cs.touchAction:null,
    pill:rect('t-pill'), header:rect('t-header1'), expand:rect('t-expand'),
    coarse: matchMedia('(pointer: coarse)').matches, hoverFine: matchMedia('(hover: hover) and (pointer: fine)').matches, iw: window.innerWidth };
});
console.log('MODE='+MODE+' VPW='+VPW+' LAYOUT '+JSON.stringify(info));
async function hitAt(x,y,label){
  var hit = await page.evaluate(function(pt){ var el=document.elementFromPoint(pt[0],pt[1]); if(!el) return 'null'; return el.tagName+(el.id?'#'+el.id:'')+'.'+((typeof el.className==='string')?el.className.split(' ')[0]:''); }, [x,y]);
  console.log('HIT '+label+' @'+Math.round(x)+','+Math.round(y)+' -> '+hit);
}
async function tapAt(x,y,label){
  await hitAt(x,y,label);
  if (MODE==='touch') await page.touchscreen.tap(x,y); else await page.mouse.click(x,y);
  await page.waitForTimeout(400);
  var st = await page.evaluate(function(){ return {pill:window.__pill||0, hdr:window.__hdr||0, exp:window.__exp||0, drawerOpen:document.getElementById('t-drawer').classList.contains('open'), bodyCollapsed:document.getElementById('t-body1').classList.contains('collapsed'), expText:document.getElementById('t-expand').textContent}; });
  console.log('TAP '+label+' -> '+JSON.stringify(st));
}
await tapAt(info.pill.x+13, info.pill.y+info.pill.h/2, 'pill-left(+glyph)');
await tapAt(info.header.x+10, info.header.y+info.header.h/2, 'tool-header-far-left');
await tapAt(info.expand.x+info.expand.w/2, info.expand.y+info.expand.h/2, 'expand-center');
await browser.close();
