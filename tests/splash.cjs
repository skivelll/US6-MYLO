'use strict';
const assert=require('node:assert/strict'),fs=require('node:fs'),{pathToFileURL}=require('node:url');
const {chromium}=require('../build/web-deps/node_modules/playwright-core');
const out='build/opencode/m05/splash';
fs.mkdirSync('build/opencode/m05',{recursive:true});
async function run(){
 const browser=await chromium.launch({channel:'msedge',headless:true});
 try{
  const page=await browser.newPage({viewport:{width:1310,height:1050}});
  page.setDefaultTimeout(5000);
  const errors=[];page.on('pageerror',e=>errors.push(e.message));
  const id=k=>'#sp-'+k,click=k=>page.click(id(k));
  const download=async(k,suffix)=>{
   const [d]=await Promise.all([page.waitForEvent('download'),click(k)]);
   await d.saveAs(out+suffix);
   return fs.readFileSync(out+suffix);
  };
   const go=async()=>{
    const personal=page.locator('nav [data-page=personal]');
    if(await personal.isVisible())await personal.click();
    else {await page.click('#moreNav');await page.getByRole('button',{name:'Персонализация'}).click()}
    await page.waitForSelector('#splash canvas');
   };
  await page.goto(pathToFileURL('web/index.html').href);await go();
  const png=()=>page.locator('#splash canvas').evaluate(c=>c.toDataURL());
   for(let i=0;i<5;i++){
   await page.selectOption(id('list'),String(i));
   const data=await download('png','-'+i+'.png');
   assert.equal(data.readUInt32BE(16),240);assert.equal(data.readUInt32BE(20),240);
  }
  await page.selectOption(id('list'),'1');
  const card=await png();
  const bytes=await download('bin','-yulia.mys');
  assert.equal(bytes.length,115212);assert.equal(bytes.subarray(0,4).toString(),'MYS1');
  assert.equal(bytes.readUInt32LE(4),1500);
  assert.equal(bytes.readUInt16LE(8),0xfe9b);
  let crc=0xffffffff;
  const lut=Array.from({length:256},(_,v)=>{for(let i=0;i<8;i++)v=(v&1?0xedb88320:0)^(v>>>1);return v});
  for(const b of bytes.subarray(0,-4))crc=lut[(crc^b)&255]^(crc>>>8);
  assert.equal(bytes.readUInt32LE(bytes.length-4),~crc>>>0);
  await page.screenshot({path:out+'.png'});
  await page.setViewportSize({width:390,height:844});
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=window.innerWidth));
  await page.screenshot({path:out+'-mobile.png'});
    await page.fill(id('ms'),'300');await click('play');
  await page.waitForFunction(()=>document.getElementById('sp-hint').textContent.includes('имитация'));
   await click('play');assert.equal(await png(),card);
    await page.selectOption(id('list'),'0');await page.fill(id('ms'),'300');await page.fill(id('text'),'Тест 300');await click('upload');
    await page.reload();await go();await page.waitForFunction(()=>document.getElementById('sp-msg').textContent.includes('виртуальной камере'));
    const virtualStatus=await page.innerText('#sp-msg');
    assert.match(virtualStatus,/виртуальной камере · Классическая US6:MYLO · 0,3 с/);
    assert.doesNotMatch(virtualStatus,/NaN|undefined|null/);
    assert.match(virtualStatus,/виртуальн/);
   await page.evaluate(()=>localStorage.setItem('mylo.virtual.splash.1',JSON.stringify({name:'old project',ms:900})));
   await page.reload();await go();await page.waitForFunction(()=>document.getElementById('sp-msg').textContent==='Виртуальная камера недоступна');
   assert.doesNotMatch(await page.innerText('#sp-msg'),/NaN|undefined|null/);
   await page.evaluate(()=>localStorage.setItem('mylo.virtual.splash.1','{bad json'));
   await page.reload();await go();await page.waitForFunction(()=>document.getElementById('sp-msg').textContent==='Виртуальная камера недоступна');
  await page.evaluate(async()=>{
   const c=document.createElement('canvas');c.width=640;c.height=480;
   const g=c.getContext('2d');g.fillStyle='#ff3300';g.fillRect(0,0,320,480);
   const blob=await new Promise(resolve=>c.toBlob(resolve));
   const t=new DataTransfer();t.items.add(new File([blob],'fake.png',{type:'image/png'}));
   window.dispatchEvent(new DragEvent('drop',{dataTransfer:t}));
  });
  await page.waitForSelector('#sp-adjust:visible').catch(async err=>{
   console.log(await page.innerText('#sp-msg'),await page.isVisible('#personal'),errors);
   throw err;
  });
  assert.notEqual(await png(),card);assert(await page.isVisible('#personal'));
  await page.fill(id('zoom'),'150');await page.fill(id('x'),'53');await page.fill(id('text'),'Юлия');
  await click('cat');await click('logo');await page.fill(id('tx'),'145');
  const edited=await png();const project=await download('export','-project.json');
  const saved=JSON.parse(project);
  assert.equal(saved.options.zoom,150);assert.equal(saved.options.logo,false);
  await click('reset');assert.notEqual(await png(),edited);
  await page.setInputFiles(id('project'),out+'-project.json');
  await page.waitForFunction(()=>document.getElementById('sp-text').value==='Юлия');
  assert.equal(await png(),edited);
  page.once('dialog',d=>d.accept('Тест'));await click('save');
  await page.reload();await go();await page.selectOption(id('list'),'5');
  await page.waitForSelector('#sp-adjust:visible');
  assert.equal(await png(),edited);
  page.once('dialog',d=>d.accept());await click('delete');assert.equal(await page.inputValue(id('list')),'0');
  saved.options.ms=-1;
  await page.setInputFiles(id('project'),{name:'invalid.json',mimeType:'application/json',buffer:Buffer.from(JSON.stringify(saved))});
  await page.getByText('Проект повреждён. Восстановлена фирменная заставка.').waitFor();
  await page.evaluate(()=>localStorage.setItem('mylo.virtual.splash.1',JSON.stringify({name:'bad duration',options:{ms:300.5}})));
  await page.reload();await go();await page.waitForFunction(()=>document.getElementById('sp-msg').textContent==='Виртуальная камера недоступна');
  assert.deepEqual(errors,[]);
   console.log('PASS splash mobile and desktop, 5 PNG examples, MYS1 duration/size/RGB565/CRC, preview, virtual upload, drag/drop, JSON and storage round trip, bad project fallback');
 }finally{await browser.close()}
}
run().catch(e=>{console.error(e);process.exitCode=1});
