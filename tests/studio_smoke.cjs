// node tests/studio_smoke.cjs (uses the same dependencies as web_smoke.cjs).
// Screens and exported examples are synthetic. Optional private fixture stays in RAM.
const fs=require('node:fs'),assert=require('node:assert/strict'),crypto=require('node:crypto');
const {execFileSync,spawn}=require('node:child_process');
const {once}=require('node:events');
const {pathToFileURL}=require('node:url');
const {chromium}=require('../../../../web-deps/node_modules/playwright-core');
const {validate,starter,geometry,compatible}=require('../web/app.js');
const dir=fs.mkdtempSync('build/studio-test-'),out='build/studio-shots/';
fs.mkdirSync(out,{recursive:true});
const py=src=>execFileSync('python',['-c','import sys\nfrom PIL import Image,ImageOps,ImageChops,ImageStat\np=sys.argv[1]+"/"\n'+src,dir]);
async function run(){
 const kit=starter();
 assert(compatible(kit[6]));assert(!compatible(kit.at(-1)));
 validate({version:1,items:kit});
 for(const patch of [{p:[101,0,0,0]},{curves:[['x']]},{extra:[0]},{fav:4}]){
  assert.throws(()=>validate({version:1,items:[...kit,{...kit[6],name:'Test',...patch}]}));
 }
 for(let turn=0;turn<4;turn++)for(let angle=-45;angle<=45;angle+=5){
  const {w,h,a,x,y}=geometry(1200,900,{turn,angle,autoCrop:true,crop:83,panX:97,panY:-81,ratio:1.5});
  assert(Math.abs(w/h-1.5)<1e-6);
  for(const i of [-1,1])for(const j of [-1,1]){
   const X=x+i*w/2,Y=y+j*h/2;
   assert(Math.abs(X*Math.cos(a)+Y*Math.sin(a))<600.001);
   assert(Math.abs(Y*Math.cos(a)-X*Math.sin(a))<450.001);
  }
 }
 py('im=Image.new("RGB",(320,240))\nfor n,c in enumerate(["red","green","blue","yellow"]):\n x=n%2*160;y=n//2*120;im.paste(c,(x,y,x+160,y+120))\nfor i in range(1,9):\n ex=Image.Exif();ex[274]=i;im.save(p+str(i)+".jpg",quality=98,exif=ex)');
 const child=spawn('python',['desktop/app.py','--demo','--no-browser','--data',dir,'--idle','60'],{windowsHide:true,stdio:['ignore','pipe','inherit']});
  let browser,closeTimer,startupTimer;
 try{
   const url=await Promise.race([
    once(child.stdout,'data').then(([data])=>data.toString().trim()),
    once(child,'error').then(([error])=>Promise.reject(error)),
    once(child,'exit').then(([code,signal])=>Promise.reject(Error(`Studio host exited before startup (${code??signal})`))),
    new Promise((_,reject)=>{startupTimer=setTimeout(()=>reject(Error('Studio host startup timeout')),10000)})
   ]);
   clearTimeout(startupTimer);
  browser=await chromium.launch({channel:'msedge',headless:true});
  const page=await browser.newPage({viewport:{width:1380,height:1050}});
  page.setDefaultTimeout(5000);
  const errors=[];page.on('pageerror',e=>{errors.push(e.message);console.error(e.message)});
  const click=s=>page.locator(s).first().click(),wait=s=>page.waitForSelector(s);
  const shot=async n=>{await page.evaluate(()=>window.scrollTo(0,0));await page.waitForTimeout(190);await page.screenshot({path:out+n+'.png'})};
  const download=async(s,name)=>{const [d]=await Promise.all([page.waitForEvent('download'),click(s)]);await d.saveAs(name)};
  await page.goto(url);await wait('article:last-of-type img[src]');
  await shot('gallery');await click('#all');await click('#process');await wait('#download:enabled');
  await click('#right');await download('#renderBatch',dir+'/edits.zip');
  py('import zipfile,io\nz=zipfile.ZipFile(p+"edits.zip");assert z.testzip() is None and len(z.namelist())==4\nfor name in z.namelist():\n assert Image.open(io.BytesIO(z.read(name))).size==(1200,900)');
  await click('#undo');await click('#redo');await click('#reset');
  await click('#editor [data-page=gallery]');await click('article button');await wait('#download:enabled');
  await download('#download',out+'before.jpg');
  await page.selectOption('#recipe','9');await download('#download',out+'after.jpg');
  await page.waitForTimeout(150);
  const preview=await page.locator('#preview').evaluate(c=>c.toDataURL().split(',')[1]);
  fs.writeFileSync(dir+'/preview.png',Buffer.from(preview,'base64'));
  py('a=Image.open(p+"preview.png").convert("RGB")\nb=Image.open("build/studio-shots/after.jpg")\nassert abs(a.width/a.height-b.width/b.height)<.005\nassert max(ImageStat.Stat(ImageChops.difference(a,b.resize(a.size))).mean)<4');
  console.log('PASS preview vs export, mean error below 4 levels per channel');
  await click('#compare');await shot('editor');
  await click('[data-tool=geometry]');await click('#flipX');await click('#flipY');
  await page.fill('#angle','14.4');await page.selectOption('#ratio','1');await page.fill('#crop','82');
   await click('[data-tool=curve]');await page.fill('#knot2','199');await shot('curves');
   await download('#download',dir+'/crop.jpg');
   py('w,h=Image.open(p+"crop.jpg").size;assert w==h and 200<w<900');
   await click('#reset');await page.selectOption('#recipe','6');await click('[data-tool=color]');
   page.once('dialog',d=>d.accept('Studio slot test'));
   await click('#store');
   await page.setViewportSize({width:390,height:844});await shot('mobile');
  await click('#expand');await wait('.viewer.full');await page.keyboard.press('Escape');
  assert.equal(await page.locator('.viewer.full').count(),0);
  await page.setViewportSize({width:1380,height:1050});await page.locator('#desktopNav [data-page=library]').click();await shot('filters');
  await page.setInputFiles('#load',{name:'broken.json',mimeType:'application/json',buffer:Buffer.from(JSON.stringify({version:1,filter:{...kit[6],extra:[1]}}))});
  await page.getByText('Проверьте имя и параметры фильтра',{exact:true}).waitFor();
   assert.equal(await page.locator('#cameraRecipes .recipe-slot').count(),4,'all four camera slots are visible');
   assert.equal(await page.locator('#cameraRecipes select').count(),4,'each slot has its own recipe selector');
   await page.selectOption('#cameraRecipes .recipe-slot:nth-of-type(2) select',{label:'Studio slot test'});
   await page.locator('#cameraRecipes .recipe-slot:nth-of-type(2)').getByRole('button',{name:'Загрузить в камеру'}).click();
   await page.getByText(/Виртуальная камера: фильтр сохранён в слоте/).waitFor();
   assert.match(await page.locator('#cameraRecipes .recipe-slot').nth(0).innerText(),/Слот 1/);
   page.once('dialog',d=>d.accept());
   await page.locator('#cameraRecipes .recipe-slot').nth(1).getByRole('button',{name:'Освободить'}).click();
   await page.getByText(/Виртуальная камера: слот 2 освобождён/).waitFor();
   for(const width of [1920,1366,1280,390,360]){
    await page.setViewportSize({width,height:width<700?800:900});
    await page.locator('section#update').evaluate(()=>{document.querySelectorAll('section').forEach(s=>s.hidden=s.id!=='update')});
    await page.waitForFunction(()=>document.querySelector('section#update').hidden===false);
    const layout=await page.evaluate(()=>({scroll:document.documentElement.scrollWidth,client:document.documentElement.clientWidth}));
    assert(layout.scroll<=layout.client,`M08 horizontal overflow at ${width}px: ${JSON.stringify(layout)}`);
    await page.screenshot({path:out+`update-${width}.png`});
   }
   await page.setViewportSize({width:1380,height:1050});
   assert.equal(await page.locator('section#update:not([hidden])').count(),1);
   assert.match(await page.locator('section#update').innerText(),/Физическая установка заблокирована/);
   const requestsBeforeUpdate=await page.evaluate(()=>performance.getEntriesByType('resource').filter(x=>x.name.includes('api/')).length);
   await page.setInputFiles('#firmwareFile',{name:'local-test.mylo-fw',mimeType:'application/octet-stream',buffer:Buffer.from('synthetic package')});
   await page.getByText(/Выбран локальный файл: local-test\.mylo-fw/).waitFor();
   await click('#firmwareCheck');
   assert.match(await page.locator('#firmwareCheckStatus').innerText(),/Production: installAllowed=false/);
   assert.equal(await page.evaluate(()=>performance.getEntriesByType('resource').filter(x=>x.name.includes('/api/m08/virtual/')).length),0);
   assert.equal(await page.locator('#updateCameraBadge').innerText(),'Камера не подтверждена');
   assert.equal(await page.evaluate(()=>performance.getEntriesByType('resource').filter(x=>x.name.includes('/api/m08/virtual/')).length),0);
   await page.locator('#desktopNav [data-page=settings]').click();await page.waitForFunction(()=>!document.querySelector('#config fieldset').disabled);await page.locator('[name=muted]').check();await click('#apply');
  await page.getByText('Сохранено',{exact:true}).waitFor();await shot('settings');await click('#close');
  console.log('PASS demo USB recipe, filters, crop, RGB curves, batch JPEG, UI screenshots');
  const settings={filter:0,shakal:0,brightness:80,volume:50,muted:false,date_stamp:false};
   const photos=Array.from({length:1024},(_,i)=>({name:'MYLO_'+String(i+1).padStart(6,'0')+'.JPG',size:fs.statSync(dir+'/'+(i%8+1)+'.jpg').size,oriented:true}));
   let thumbRequests=0,extraPhotos=[];
   await page.route('http://mylo.invalid/**',route=>{
   const path=new URL(route.request().url()).pathname.slice(1);
   if(['index.html','app.js','style.css','splash.js','sounds.js'].includes(path))return route.fulfill({path:'web/'+path});
    if(path==='api/state')return route.fulfill({json:{version:1,mode:'wifi',demo:true,photos:[...photos,...extraPhotos],settings}});
    if(path.startsWith('api/thumb/'))thumbRequests++;
   if(path.startsWith('api/thumb/')||path.startsWith('api/photo/')){
    const n=+path.match(/\d+/)[0];return route.fulfill({path:dir+'/'+((n-1)%8+1)+'.jpg'});
   }
   return route.fulfill({status:404});
  });
   await page.goto('http://mylo.invalid/index.html');await wait('#gallery:not([hidden])');
   assert.equal(await page.locator('#sort').inputValue(),'new');
    assert.equal(await page.locator('article').count(),120);
     await page.evaluate(()=>{navigator.canShare=({files})=>files.every(f=>f.type==='image/jpeg');navigator.share=async({files})=>{window.__shared=files.map(f=>[f.name,f.type])}});
    for(let i=0;i<5;i++)await page.locator('article input[type=checkbox]').nth(i).check();
    await click('#share');await page.waitForFunction(()=>window.__shared?.length===5);
    assert.equal(await page.evaluate(()=>window.__shared.length),5);
    assert(await page.evaluate(()=>window.__shared.every(f=>f[1]==='image/jpeg')));
    await page.locator('article input[type=checkbox]').nth(1).uncheck();
    await page.evaluate(()=>navigator.share=async()=>{throw new DOMException('dismissed','AbortError')});
    await click('#share');
    assert.equal(await page.locator('#notice').textContent(),'Фото переданы в меню «Поделиться»');
    await page.locator('article input[type=checkbox]').nth(1).check();
    await page.locator('article input[type=checkbox]').nth(5).check();
    await click('#share');await page.waitForFunction(()=>document.getElementById('progress').hidden);
    assert(await page.evaluate(()=>document.querySelector('#notice').textContent.includes('Архив готов')));
    for(let i=0;i<5;i++)await page.locator('article input[type=checkbox]').nth(i).uncheck();
   const firstTile=page.locator('article').first(),firstTileHandle=await firstTile.elementHandle();
    await page.waitForFunction(()=>[...document.querySelectorAll('#photos article img')].some(i=>i.complete&&i.naturalWidth>0));
   const thumbCount=thumbRequests;
    await click('#reload');await page.waitForFunction(()=>!document.getElementById('reload').disabled);
   assert.equal(await page.locator('article').first().evaluate((el,old)=>el===old,firstTileHandle),true);
   assert.equal(thumbRequests,thumbCount);
   extraPhotos=[
    {name:'MYLO_999999.JPG',size:100,date:'2026-12-17'},
    {name:'MYLO_999999_EDIT_0001.JPG',size:80,date:'2026-12-17'},
    {name:'MYLO_999999_EDIT_0002.JPG',size:70,date:'2026-12-17'}
   ];
     await click('#reload');await page.waitForFunction(()=>document.getElementById('count').textContent.includes('1025'));
   assert.equal(await page.locator('article').filter({hasText:'MYLO_999999_EDIT_0002.JPG'}).count(),1);
    assert.equal(await page.locator('article').filter({hasText:'MYLO_000999_EDIT_0002.JPG'}).count(),0);
       extraPhotos=[];await click('#reload');await page.waitForFunction(()=>document.getElementById('count').textContent.includes('1024'));
       await page.locator('#sort').selectOption('source');
      assert.equal(await page.locator('article').first().innerText().then(t=>t.includes('MYLO_000001.JPG')),true);
      await click('#all');assert.match(await page.innerText('#batch'),/1024/);await click('#all');
      await page.locator('#desktopNav [data-page=gallery]').click();
      await page.waitForFunction(()=>document.getElementById('gallery').hidden===false);
     await page.waitForFunction(()=>document.querySelectorAll('#photos article').length===120);
     await page.locator('#show').selectOption('all');
     for(let i=1;i<=8;i++){
     const target=page.locator('article button:first-child').filter({hasText:'MYLO_'+String(i).padStart(6,'0')+'.JPG'});
     await target.click();await wait('#download:enabled');
   for(let j=0;j<4;j++)await click('#right');
    await download('#download',dir+'/out'+i+'.jpg');
    await click('#editor [data-page=gallery]');await page.waitForFunction(()=>document.getElementById('gallery').hidden===false);
  }
  py('for n in range(1,9):\n im=ImageOps.exif_transpose(Image.open(p+str(n)+".jpg"));out=Image.open(p+"out"+str(n)+".jpg");assert out.size==im.size and out.getexif().get(274,1)==1,n\n assert max(ImageStat.Stat(ImageChops.difference(im,out)).mean)<4,n');
  console.log('PASS 1024 records, EXIF 1–8 all pixel comparisons after 4 rotations');
  await page.goto(pathToFileURL('web/index.html').href);
  const local=process.env.MYLO_WEB_TEST_JPEG||dir+'/1.jpg';
  const sha=data=>crypto.createHash('sha256').update(data).digest('hex');
  const hash=sha(fs.readFileSync(local));
  await page.evaluate(async()=>{
   const c=document.createElement('canvas');c.width=32;c.height=64;
   const blob=await new Promise(done=>c.toBlob(done));
   const dataTransfer=new DataTransfer();
   dataTransfer.items.add(new File([blob],'dropped.png',{type:'image/png'}));
   window.dispatchEvent(new DragEvent('drop',{dataTransfer}));
  });
  await wait('#download:enabled');assert.equal(await page.innerText('#filename'),'dropped.png');
  await page.setInputFiles('#file',local);await page.waitForFunction(()=>document.getElementById('filename').textContent!=='dropped.png');await wait('#download:enabled');
  await page.selectOption('#recipe','10');await click('#left');await page.waitForTimeout(200);
  assert(await page.evaluate(()=>document.getElementById('preview').width>100));
  assert.equal(sha(fs.readFileSync(local)),hash);assert.deepEqual(errors,[]);
  console.log('PASS standalone preview + SHA256 source invariant',process.env.MYLO_WEB_TEST_JPEG?'walk':'synthetic');
  }finally{
   if(browser)await browser.close();
   if(child.exitCode===null&&child.signalCode===null){
    child.kill();
    closeTimer=setTimeout(()=>{if(child.exitCode===null&&child.signalCode===null)child.kill('SIGKILL')},2500);
    if(closeTimer.unref)closeTimer.unref();
    await Promise.race([once(child,'close'),new Promise(resolve=>setTimeout(resolve,3500))]);
    if(child.exitCode===null&&child.signalCode===null)child.kill('SIGKILL');
   }
   if(closeTimer)clearTimeout(closeTimer);
   if(startupTimer)clearTimeout(startupTimer);
  }
}
run().catch(e=>{console.error(e);process.exitCode=1});
