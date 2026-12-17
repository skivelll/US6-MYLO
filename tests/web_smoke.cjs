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
  execFileSync('python',['-c','from PIL import Image;import sys;Image.new("RGB",(320,240),(120,160,200)).save(sys.argv[1],"JPEG")',data+'/fixture.jpg']);
  const child=spawn('python',['desktop/app.py','--demo','--no-browser','--data',data,'--idle','45'],{windowsHide:true,stdio:['ignore','pipe','inherit']});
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
   assert(await page.isEnabled('#stamp'));await click('#left');await page.selectOption('#resolution','1');
  await page.selectOption('#recipe','2');
    await download('#download','edit.jpg');
    execFileSync('python',['-c','import sys,zipfile;from PIL import Image;im=Image.open(sys.argv[1]);im.load();assert im.width==480 and im.height<480;zf=zipfile.ZipFile(sys.argv[2]);assert len(zf.namelist())==4 and zf.testzip() is None',data+'/edit.jpg',data+'/pics.zip']);
  page.once('dialog',d=>d.accept('Клюква'));
  await click('#store');await page.waitForSelector('#update');
  await page.locator('#warmth').fill('12');
  page.once('dialog',d=>d.accept());await click('#update');
  assert.equal(await page.locator('#warmth').inputValue(),'12');
  await click('[data-page=library]');await fit();
  await page.reload();await page.waitForSelector('article');await click('[data-page=library]');
  await page.getByText('Клюква',{exact:false}).last().waitFor();
  await click('[data-page=settings]');await fit();await click('[name=muted]');await click('#apply');
  await page.getByText('Сохранено',{exact:true}).waitFor();
  await page.setViewportSize({width:1280,height:850});await click('[data-page=gallery]');await fit();
  // Simulate firmware's relative URLs and clock/SD flags on a separate origin.
  const phone=await browser.newPage({viewport:{width:360,height:720}});
  phone.setDefaultTimeout(6000);
  phone.on('pageerror',e=>errors.push(e.message));
  const model={version:1,mode:'wifi',sd:false,free:null,clock_valid:false,can_set_clock:true,photos:[],
   settings:{filter:0,shakal:0,brightness:80,volume:50,muted:false,date_stamp:false}};
  let disconnected=false,clockSet=0,photoRequests=0,thumbRequests=0,editedJpeg;
  // Optional read-only fixture stays in RAM, never copied to the build or downloaded.
   const jpeg=process.env.MYLO_WEB_TEST_JPEG?fs.readFileSync(process.env.MYLO_WEB_TEST_JPEG):fs.readFileSync(data+'/fixture.jpg');
  await phone.route('**/*',async route=>{
   const req=route.request(),path=new URL(req.url()).pathname;
   const assets={'/test/':'index.html','/test/style.css':'style.css','/test/app.js':'app.js','/test/splash.js':'splash.js','/test/sounds.js':'sounds.js'};
   if(assets[path])return route.fulfill({path:'web/'+assets[path]});
   if(path==='/test/api/state')return route.fulfill(disconnected?{status:503,json:{error:'Порт недоступен'}}:{json:model});
   if(path==='/test/api/clock'&&req.method()==='PUT'){
    clockSet=req.postDataJSON().unix;model.clock_valid=true;
    return route.fulfill({json:{clock_valid:true}});
   }
     if(path==='/test/api/edit/MYLO_000003'&&req.method()==='PUT'){
      const body=req.postData();
      if(!/^[A-Za-z0-9+/]+={0,2}$/.test(body))return route.fulfill({status:400});
      editedJpeg=Buffer.from(body,'base64');
      const replacement={...model.photos[0],name:'MYLO_000003_EDIT_0001.JPG',size:editedJpeg.length};
      model.photos=[model.photos[0],replacement];
      return route.fulfill({status:204});
     }
    if(path.startsWith('/test/api/thumb/'))thumbRequests++;
   if(path.startsWith('/test/api/photo/')||path.startsWith('/test/api/thumb/')){
    if(path.startsWith('/test/api/photo/'))photoRequests++;
     const bytes=Buffer.from(path.endsWith('_EDIT_0001.JPG')&&editedJpeg?editedJpeg:jpeg);
     if(path.startsWith('/test/api/thumb/'))bytes[bytes.length-2]^=1;
    return route.fulfill({body:bytes,contentType:'image/jpeg'});
   }
   if(path==='/test/api/settings'&&req.method()==='PUT'){
    model.settings=req.postDataJSON();return route.fulfill({json:model.settings});
   }
   return route.fulfill({status:404});
  });
  await phone.goto('http://mylo.invalid/test/');
   await phone.waitForSelector('#gallery:not([hidden])');
   assert(await phone.isHidden('#settings'));
   await phone.click('nav [data-page=settings]');
  assert(await phone.isHidden('#close'));
  assert(await phone.isDisabled('[name=date_stamp]'));
  phone.once('dialog',d=>d.accept());await phone.click('#sync');
  await phone.getByText('Время передано',{exact:true}).waitFor();
  assert.ok(Math.abs(clockSet-Math.floor(Date.now()/1000)+new Date().getTimezoneOffset()*60)<15);
  assert(await phone.isEnabled('[name=date_stamp]'));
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
  model.mode='usb';model.port='COM_TEST';model.truncated=true;model.sd=true;
   model.photos=['MYLO_000003.JPG','MYLO_000003_EDIT_0001.JPG','MYLO_000003_EDIT_0002.JPG'].map((name,i)=>({name,size:jpeg.length-i,date:'2026-12-14'}));
  disconnected=true;await phone.click('#reload');
  await phone.getByText('Порт недоступен').waitFor();
  assert(await phone.isDisabled('[name=filter]'));
  disconnected=false;await phone.click('#reload');
  await phone.getByText('USB · COM_TEST').waitFor();
   await phone.waitForSelector('#partial');
   await phone.selectOption('#show','edit');
   assert.equal(await phone.locator('article').count(),1);
   assert.equal(await phone.locator('article').filter({hasText:'MYLO_000003_EDIT_0002.JPG'}).count(),1);
   await phone.locator('article').filter({hasText:'MYLO_000003_EDIT_0002.JPG'}).locator('input[type=checkbox]').check();
   await phone.setViewportSize({width:1280,height:900});
    await phone.evaluate(()=>{
     navigator.canShare=({files})=>files.length===1&&files[0].type==='image/jpeg';
     navigator.share=async({files})=>{window.shared=files.map(f=>[f.name,f.type])};
    });
     await phone.click('#share');await phone.waitForFunction(()=>window.shared?.length===1);
     assert.deepEqual(await phone.evaluate(()=>window.shared),[['MYLO_000003.JPG','image/jpeg']]);
     await phone.locator('article input[type=checkbox]').uncheck();
     await phone.locator('article input[type=checkbox]').check();
     await phone.evaluate(()=>{navigator.canShare=()=>false;navigator.share=undefined});
   const [sharedDownload]=await Promise.all([phone.waitForEvent('download'),phone.click('#share')]);
   assert.equal(sharedDownload.suggestedFilename(),'MYLO_000003.JPG');
    await phone.locator('#show').selectOption('all');
   await phone.waitForFunction(()=>[...document.querySelectorAll('#photos article img')].filter(i=>i.closest('article').querySelector('button span')?.textContent.includes('MYLO_000003')).every(i=>i.complete&&i.naturalWidth));
   const tile=phone.locator('article').filter({hasText:'MYLO_000003_EDIT_0002.JPG'}),tileHandle=await tile.elementHandle();
   const stableThumbRequests=thumbRequests;
   await phone.click('#reload');await phone.waitForFunction(()=>!document.getElementById('reload').disabled);
   assert.equal(await phone.locator('article').filter({hasText:'MYLO_000003_EDIT_0002.JPG'}).evaluate((el,old)=>el===old,tileHandle),true);
   assert.equal(thumbRequests,stableThumbRequests);
      await phone.locator('#show').selectOption('original');await phone.waitForFunction(()=>document.querySelectorAll('article').length===1);await phone.locator('article').filter({hasText:'Оригинал'}).first().locator('button').first().click();
   await phone.waitForSelector('#download:enabled');
    assert.equal(photoRequests,3);assert(await phone.isEnabled('#stamp'));
  await phone.click('[data-tool=imprint]');await phone.selectOption('#dateSource','manual');
  await phone.fill('#manualDay','2026-12-14');
  await phone.selectOption('#stampStyle',{label:'Классика'});
  await phone.getByText('Штамп · 14.12.2026').waitFor();
  await phone.click('#editor [data-page=gallery]');
  model.photos[0].size++;
  await phone.click('#reload');await phone.waitForSelector('#reload:enabled');
    await phone.locator('article').filter({hasText:'Оригинал'}).first().locator('button').first().click();
  await phone.getByText(/Размер файла изменился/).waitFor();
  assert(await phone.isDisabled('#original'));assert(await phone.isDisabled('#download'));
  console.log('PASS local clock sync, USB disconnect and retry, original/copy selection, size mismatch, filter update');
   model.mode='wifi';model.sd=true;model.truncated=false;model.photos[0].size=jpeg.length;
   await phone.click('#reload');await phone.getByText('Wi-Fi',{exact:true}).waitFor();
   await phone.click('#editor [data-page=gallery]');
   await phone.locator('#show').selectOption('original');
   await phone.locator('article').filter({hasText:'Оригинал'}).first().locator('button').first().click();
   await phone.waitForSelector('#download:enabled');
   const preview=()=>phone.locator('#preview').evaluate(canvas=>canvas.toDataURL());
   const originalPreview=await preview();
   await phone.click('#right');
   await phone.selectOption('#recipe','2');
   const saveEdit=async()=>{
    const [download]=await Promise.all([phone.waitForEvent('download'),phone.click('#download')]);
    assert.deepEqual(editedJpeg,fs.readFileSync(await download.path()),'camera receives the complete exported JPEG');
   };
   await saveEdit();const firstEdit=editedJpeg;
   await phone.click('#editor [data-page=gallery]');
   await phone.selectOption('#show','all');await phone.click('#reload');
   const card=phone.locator('article');
   await card.filter({hasText:'MYLO_000003_EDIT_0001.JPG'}).locator('button').first().click();
   await phone.waitForSelector('#download:enabled');
   const [source]=await Promise.all([phone.waitForEvent('download'),phone.click('#original')]);
   assert.deepEqual(fs.readFileSync(await source.path()),jpeg,'the original download contains source bytes');
   assert.notEqual(await preview(),originalPreview);
   await phone.click('#reset');
   await phone.waitForSelector('#download:enabled');
   assert.equal(await preview(),originalPreview,'reset uses the original pixels');
   await phone.selectOption('#recipe','3');await saveEdit();
   assert.notDeepEqual(editedJpeg,firstEdit);
   await phone.click('#editor [data-page=gallery]');await phone.click('#reload');
   assert.equal(await card.count(),1);
   assert.equal(await card.filter({hasText:'MYLO_000003_EDIT_0001.JPG'}).count(),1);
   console.log('PASS simulated Wi-Fi path, clock/settings read-back, edit save and reset');
   await phone.close();
  await click('#close');await page.getByText(/Сеанс завершён/).waitFor();
  assert.deepEqual(errors,[]);console.log('PASS browser demo, ZIP, rotation, resize, filter persistence, settings, close, mobile + desktop');
 }finally{if(browser)await browser.close();if(child.exitCode===null)child.kill()}
}
run().catch(e=>{console.error(e);process.exitCode=1});
