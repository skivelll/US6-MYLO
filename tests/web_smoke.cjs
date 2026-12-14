// npm install --prefix build/web-deps --no-audit --no-fund --ignore-scripts playwright-core
// node tests/web_smoke.cjs (Windows with Edge, Python + Pillow)
const assert=require('node:assert/strict');
const {spawn,execFileSync}=require('node:child_process');
const fs=require('node:fs');
const {once}=require('node:events');
const {chromium}=require('../build/web-deps/node_modules/playwright-core');
const {zip,pixels,factory,validate}=require('../web/app.js');
const data=fs.mkdtempSync('build/web-test-');
async function run(){
 const filters=factory();validate({version:1,items:filters});
 assert.throws(()=>validate({version:1,items:[...filters,filters[0]]}));
 assert.throws(()=>validate({version:1,items:filters.slice(1)}));
 const mono=new Uint8ClampedArray([122,182,241,255]);
 pixels(mono,5,[0,0,0,0]);assert(Math.abs(mono[0]-mono[1])<8);assert.equal(mono[0],mono[2]);
 const file=await zip([['1.jpg',Uint8Array.of(1,2,3)]]).arrayBuffer();
 fs.writeFileSync(data+'/test.zip',Buffer.from(file));
 execFileSync('python',['-c','import zipfile,sys;assert zipfile.ZipFile(sys.argv[1]).read("1.jpg")==bytes([1,2,3])',data+'/test.zip']);
 const child=spawn('python',['desktop/app.py','--no-browser','--data',data,'--idle','45'],{windowsHide:true,stdio:['ignore','pipe','inherit']});
 let browser;
 try{
  const url=(await once(child.stdout,'data'))[0].toString().trim();
  browser=await chromium.launch({channel:'msedge',headless:true});
  const page=await browser.newPage({viewport:{width:375,height:790}});
  page.setDefaultTimeout(8000);
  const errors=[];page.on('pageerror',e=>{errors.push(e.message);console.log(e.message)});
  const fit=async()=>assert(await page.evaluate(()=>document.documentElement.scrollWidth<=window.innerWidth));
  const click=s=>page.locator(s).first().click();
  await page.goto(url);await page.waitForSelector('article img');await fit();
  await click('#all');await fit();
  const download=async(s,name)=>{
   const [d]=await Promise.all([page.waitForEvent('download'),click(s)]);
   await d.saveAs(data+'/'+name);
  };
  await download('#batch','pics.zip');
  await click('article button');await page.waitForSelector('#download:enabled');await fit();
  assert(await page.isDisabled('#stamp'));await click('#left');await page.selectOption('#resolution','1');
  await page.selectOption('#recipe','2');
  await download('#download','edit.jpg');
  execFileSync('python',['-c','import sys,zipfile;from PIL import Image;im=Image.open(sys.argv[1]);im.load();assert im.height==480 and im.width<480;zf=zipfile.ZipFile(sys.argv[2]);assert len(zf.namelist())==4 and zf.testzip() is None',data+'/edit.jpg',data+'/pics.zip']);
  page.once('dialog',d=>d.accept('Клюква'));
  await click('#store');await click('[data-page=library]');await fit();
  await page.reload();await page.waitForSelector('article');await click('[data-page=library]');
  await page.getByText('Клюква',{exact:false}).last().waitFor();
  await click('[data-page=settings]');await fit();await click('[name=muted]');await click('#apply');
  await page.getByText('Сохранено',{exact:true}).waitFor();
  await page.setViewportSize({width:1280,height:850});await click('[data-page=gallery]');await fit();
  // Simulate firmware's relative URLs and clock/SD flags on a separate origin.
  const phone=await browser.newPage({viewport:{width:360,height:720}});
  phone.setDefaultTimeout(6000);
  phone.on('pageerror',e=>errors.push(e.message));
  const model={version:1,mode:'wifi',sd:false,free:null,clock_valid:false,photos:[],
   settings:{filter:0,shakal:0,brightness:80,volume:50,muted:false,date_stamp:false}};
  await phone.route('**/*',async route=>{
   const req=route.request(),path=new URL(req.url()).pathname;
   const assets={'/test/':'index.html','/test/style.css':'style.css','/test/app.js':'app.js'};
   if(assets[path])return route.fulfill({path:'web/'+assets[path]});
   if(path==='/test/api/state')return route.fulfill({json:model});
   if(path==='/test/api/settings'&&req.method()==='PUT'){
    model.settings=req.postDataJSON();return route.fulfill({json:model.settings});
   }
   return route.fulfill({status:404});
  });
  await phone.goto('http://mylo.invalid/test/');
  await phone.waitForSelector('#settings');
  assert(await phone.isHidden('#close'));
  assert(await phone.isDisabled('[name=date_stamp]'));
  await phone.selectOption('[name=filter]','3');
  await phone.click('#apply');
  await phone.getByText('Сохранено',{exact:true}).waitFor();
  assert.equal(model.settings.filter,3);
  await phone.selectOption('[name=filter]','5');
  model.settings.filter=2;
  await phone.click('#apply');
  await phone.getByText(/Настройки изменились/).waitFor();
  assert.equal(model.settings.filter,2);
  await phone.click('nav [data-page=gallery]');
  await phone.waitForSelector('#empty');
  await phone.close();
  console.log('PASS simulated Wi-Fi path, no SD, clock invalid, settings read-back and stale edit');
  await click('#close');await page.getByText(/Сеанс завершён/).waitFor();
  assert.deepEqual(errors,[]);console.log('PASS browser demo, ZIP, rotation, resize, filter persistence, settings, close, mobile + desktop');
 }finally{if(browser)await browser.close();if(child.exitCode===null)child.kill()}
}
run().catch(e=>{console.error(e);process.exitCode=1});
