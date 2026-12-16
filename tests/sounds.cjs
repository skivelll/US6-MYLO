const fs=require('node:fs'),assert=require('node:assert/strict');
const {pathToFileURL}=require('node:url');
const {chromium}=require('../build/web-deps/node_modules/playwright-core');
const {names,pcm,encode}=require('../web/sounds.js');
async function run(){
 for(const [id,name] of names.entries()){
  const file=fs.readFileSync('build/personal/sounds/'+name+'.wav'),samples=pcm(id,100);
  assert.equal(file.readUInt32LE(24),16000);assert.equal(file.readUInt16LE(22),1);
  assert.equal(file.readUInt16LE(34),16);assert.equal(file.length,44+samples.length*2);
  for(const [n,x] of samples.entries()){
   assert.equal(file.readInt16LE(44+n*2),x);
   assert(Math.abs(x)<=4096);
  }
  assert.equal(samples.some(Boolean),id!==7);
  assert(!pcm(id,0).some(Boolean));
 }
 assert.deepEqual([...encode(6,42)],[77,89,65,49,6,42,62,82]);
 console.log('PASS sound samples, lengths, peaks, mutes, CRC fixture');
 const browser=await chromium.launch({channel:'msedge',headless:true,args:['--mute-audio']});
 try{
  const page=await browser.newPage({viewport:{width:1280,height:900}});
  const errors=[];page.on('pageerror',err=>errors.push(err.message));
  page.setDefaultTimeout(3500);
  const open=async()=>{
   await page.goto(pathToFileURL('web/index.html').href);
   await page.click('[data-page=personal]');await page.click('#showSounds');await page.waitForSelector('#themeVolume');
  };
  await open();
  const buttons=page.locator('#sounds .themes button');assert.equal(await buttons.count(),8);
  for(const [id,name] of names.entries()){
   await buttons.nth(id).click();
   assert((await page.innerText('#themeStatus')).startsWith(name));
   assert.equal(await page.isDisabled('#themePlay'),id===7);
  }
  await buttons.nth(6).click();await page.fill('#themeVolume','42');
  const [download]=await Promise.all([page.waitForEvent('download'),page.click('#themeSave')]);
  assert.equal(download.suggestedFilename(),'MYLO.mya');
  assert.deepEqual([...fs.readFileSync(await download.path())],[...encode(6,42)]);
  await open();assert.equal(await page.inputValue('#themeVolume'),'42');
  assert.equal(await buttons.nth(6).getAttribute('aria-pressed'),'true');
  await page.evaluate(()=>scrollTo(0,0));await page.screenshot({path:'build/personal/sounds.png',fullPage:true});
  await page.setViewportSize({width:390,height:844});
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=390));assert.deepEqual(errors,[]);
  console.log('PASS browser MYA download, selection, playback, settings persistence, mobile width');
 }finally{await browser.close()}
}
run().catch(e=>{console.error(e);process.exitCode=1});
