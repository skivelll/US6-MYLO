const assert=require('node:assert/strict');
const path=require('node:path'),fs=require('node:fs');
const {pathToFileURL}=require('node:url');
const {chromium}=require(process.env.PW_MODULE||'../../../../../web-deps/node_modules/playwright-core');
const out=path.resolve(__dirname,'../../../evidence/correction');
fs.mkdirSync(out,{recursive:true});
const url=pathToFileURL(path.resolve(__dirname,'../../web/mobile-next/mobile-next.html')).href;
async function journey(browser,width,height){
  const page=await browser.newPage({viewport:{width,height}});
  page.setDefaultTimeout(4000);
  const errors=[],steps=[];
  page.on('pageerror',e=>errors.push(String(e)));
  page.on('console',m=>{if(m.type()==='error')errors.push(m.text())});
  const click=id=>page.click('#'+id), open=id=>page.click(`[data-photo="${id}"]`);
  const shot=id=>page.screenshot({path:path.join(out,`${width}-${id}.png`)});
  async function blocked(label){
    const calls=await page.evaluate(()=>fixture.saveCalls);
    assert.equal(calls,1,label);
    assert(await page.isDisabled('#save-camera'),label);
    steps.push({label,calls,message:await page.innerText('#save-state')});
  }
  await page.goto(url);await page.waitForSelector('.photo');
  await click('select-all');assert.equal(await page.locator('.selected').count(),3);
  assert(await page.isDisabled('#delete-selected'));await click('select-all');
  await page.evaluate(()=>{
    const proto=MyloMobileNextAdapter.SyntheticAdapter.prototype,send=proto.saveToCamera;
    proto.saveToCamera=function(...args){window.fixture=this;this.saveMode='ambiguous';return send.apply(this,args)};
  });
  await open('p-1');await click('rotate-right');
  await page.evaluate(()=>{const b=document.querySelector('#save-camera');b.click();b.click()});
  await blocked('double click');
  await click('editor-close');await open('p-1');
  if(await page.isEnabled('#save-camera'))await click('save-camera');
  await blocked('reopen');await shot('reopen');
  await click('editor-close');await open('p-2');await blocked('switch');
  await page.click('[data-view="settings-view"]');await page.evaluate(()=>fixture.online=false);
  await click('retry-connection');assert.match(await page.innerText('#notice'),/не удалось/);
  await page.evaluate(()=>fixture.online=true);await click('retry-connection');
  assert.match(await page.innerText('#notice'),/восстановлено/);
  await page.click('[data-view="gallery-view"]');await open('p-1');await blocked('reconnect');
  await page.evaluate(()=>{
    const read=fixture.readBack.bind(fixture);
    fixture.readBack=async op=>({...await read(op),confirmed:true});
  });
  await click('read-back');await blocked('negative');
  assert.match(await page.innerText('#save-state'),/не подтверждено/);
  assert.equal(await page.evaluate(()=>fixture.state.photos[0].edited),false);await shot('negative');
  await page.evaluate(()=>{delete fixture.readBack;fixture.completePending()}); // delayed commit by simulated source only
  await click('read-back');await blocked('verified duplicate');
  assert.match(await page.innerText('#save-state'),/Сохранение подтверждено/);
  assert.equal(await page.evaluate(()=>fixture.state.photos[0].edited),true);await shot('verified');
  await click('editor-close');await open('p-1');await blocked('confirmed reopen');
  await click('rotate-left');assert(await page.isEnabled('#save-camera'));
  await click('save-camera');assert.equal(await page.evaluate(()=>fixture.saveCalls),2);
  await page.reload();await open('p-1');assert(await page.isDisabled('#save-camera'));
  await click('read-back');assert.match(await page.innerText('#save-state'),/не подтверждено/);
  assert(await page.isDisabled('#save-camera'));assert.deepEqual(errors,[]);
  await page.close();return {width,height,steps,errors,reloadBlocked:true,deleteDisabled:true};
}
(async()=>{
  const browser=await chromium.launch({channel:"msedge"});const results=[];
  try{for(const dims of [[360,800],[390,844]])results.push(await journey(browser,...dims))}
  finally{await browser.close()}
  fs.writeFileSync(path.join(out,'observations.json'),JSON.stringify({chromium:browser.version(),results},null,2));
  console.log('PASS',results.map(r=>[r.width,r.height,r.steps.map(s=>s.calls),r.errors]));
})().catch(e=>{console.error(e);process.exitCode=1});
