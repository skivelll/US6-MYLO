'use strict';
const fs=require('node:fs');
const assert=require('node:assert/strict');
const {chromium}=require('../../../../web-deps/node_modules/playwright-core');
const out='../evidence/m07';
async function main(){
 fs.mkdirSync(out,{recursive:true});
 const browser=await chromium.launch({channel:'msedge',headless:true});
 try{
 const p=await browser.newPage({viewport:{width:1200,height:820}});
 p.setDefaultTimeout(5000);
 const errors=[];p.on('pageerror',e=>errors.push(e.message));
 const s={version:1,mode:'usb',sd:true,free:12345678900,clock_valid:true,photos:[],port:'COM5',source_id:'private',
  settings:{filter:0,shakal:0,brightness:80,volume:50,muted:false,date_stamp:false,shutter_sound:0,charge_sound:2},
  health:{v:1,camera:true,af:true,touch:true,audio:true,wifi:false,last_mv:3880,last_percent:60,age_s:24,usb_mv:4960,
  charge_ma:100,charge:3,reset:6,heap:153600,psram:5000000,chip_c:42.2,other:'private'}};
 let fail=false;
 await p.route('**/*',route=>{
  const u=new URL(route.request().url()).pathname;
  if(u==='/api/library/config'||u==='/api/library/status')return route.fulfill({json:{done:0}});
  if(u==='/api/state')return route.fulfill(fail?{status:503,json:{}}:{json:s});
  if(['/','/style.css','/app.js','/sounds.js','/splash.js'].includes(u))
    return route.fulfill({path:'web'+(u==='/'?'/index.html':u)});
  return route.abort();
 });
 await p.goto('http://127.0.0.1:49213/');
 await p.waitForSelector('#connection[data-link=ok]');
 await p.click('[data-page=device]:visible');await p.click('#healthOpen');
 const dialog=p.locator('#healthDialog');
 assert.match(await dialog.innerText(),/3,88 В/);
 assert.match(await dialog.innerText(),/АКБ до USB/);assert.match(await dialog.innerText(),/24 с/);
 assert.match(await dialog.innerText(),/Watchdog задачи/);
 await p.screenshot({path:out+'/diagnostics.png'});
 const [download]=await Promise.all([p.waitForEvent('download'),p.click('#healthSave')]);
 const raw=fs.readFileSync(await download.path(),'utf8');
 assert.equal(JSON.parse(raw).charge_ma,100);assert.ok(!raw.includes('private'));
 await p.setViewportSize({width:370,height:740});
 assert.ok(await dialog.evaluate(e=>e.scrollWidth<=e.clientWidth));
 const refresh=async()=>{
  await p.click('#healthRefresh');
  await p.waitForSelector('#healthRefresh:enabled');
 };
 delete s.health;await refresh();assert.match(await dialog.innerText(),/базовые/);assert.doesNotMatch(await dialog.innerText(),/3,88/);
 fail=true;await refresh();assert.match(await dialog.innerText(),/Нет связи/);assert.equal(await p.locator('#healthGroups dl').count(),0);
 fail=false;s.mode='demo';await refresh();assert.match(await dialog.innerText(),/Демонстрация/);
 s.mode='library';await refresh();assert.match(await dialog.innerText(),/Локальная/);
 await p.keyboard.press('Escape');await dialog.waitFor({state:'hidden'});
 s.mode='wifi';await p.reload();await p.waitForSelector('#connection[data-link=ok]');
 assert.ok(await p.locator('#healthOpen').evaluate(b=>b.hidden));
 assert.deepEqual(errors,[]);console.log('PASS diagnostics: USB, download, narrow, legacy, offline, demo, library, Wi-Fi');
 }finally{await browser.close();}
}
main().catch(e=>{console.error(e);process.exitCode=1});
