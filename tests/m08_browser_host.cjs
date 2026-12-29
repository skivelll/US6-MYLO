'use strict';
const {host,launch}=require('./studio-host.cjs');
const {execFileSync}=require('node:child_process');
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),os=require('node:os');
const vector=n=>path.resolve('build/codex/m083/vectors',n+'.mylo-fw');
const status=p=>p.evaluate(()=>fetch('/api/m08/status').then(r=>r.json()));
const wait=(p,id,text)=>p.waitForFunction(([i,t])=>document.getElementById(i).innerText.includes(t),[id,text]);
async function journey(b,data,recovery){
 const instance=await host(b,data),p=instance.page,starts=[],inspections=[];
 p.on('request',r=>{if(r.url().endsWith('/start'))starts.push(r);if(r.url().endsWith('/inspect'))inspections.push(r)});
 const select=n=>p.setInputFiles('#firmwareFile',vector(n));
 const check=async n=>{await select(n);await p.click('#firmwareCheck')};
 const disabled=async()=>{
  assert.ok(await p.isDisabled('#m08Start'));assert.ok(await p.isHidden('#firmwareSummary'));
  assert.equal(await p.textContent('#firmwareSummary'),'');assert.ok(!await p.isChecked('#m08Consent'));
 };
 try{
  await p.locator('[data-page="update"]:visible').first().click();
  await check('valid');await wait(p,'firmwareCheckStatus','Production: installAllowed=false');
  assert.equal(inspections.length,0);assert.equal((await status(p)).installAllowed,false);
  if(recovery)await wait(p,'m08RunStatus','RECOVERY_REQUIRED');
  await p.click('#m08ModeToggle');await wait(p,'m08ModeStatus','Виртуальный тест');
  if(recovery){
   await check('valid');await disabled();await wait(p,'m08RunStatus','RECOVERY_REQUIRED');
   const s=await status(p);assert.equal(s.job.phase,'RECOVERY_REQUIRED');assert.equal(s.job.result,null);
   assert.equal(s.history.length,0);assert.doesNotMatch(await p.innerText('#update'),/ROLLED_BACK/);
   assert.equal(starts.length+inspections.length,0);assert.deepEqual(instance.errors,[]);
   await p.screenshot({path:'../evidence/recovery.png'});
   console.log('PASS RECOVERY_REQUIRED after Studio restart; no retry, no rollback claim');return;
  }
  for(const [n,code] of Object.entries({payload:'BAD_IMAGE',extra:'BAD_IMAGE',signature:'BAD_SIGNATURE',downgrade:'DOWNGRADE'})){
   await check(n);await wait(p,'firmwareCheckStatus',code+' ·');await disabled();
   if(n==='payload')await p.screenshot({path:'../evidence/bad-image.png'});
   console.log('PASS',n,code);
  }
  const url='**/api/m08/virtual/inspect';
  let release,ready;const held=new Promise(r=>release=r),seen=new Promise(r=>ready=r);
  await p.route(url,async route=>{const response=await route.fetch();ready();await held;await route.fulfill({response})},{times:1});
  await check('valid');await seen;await select('payload');const delivered=p.waitForResponse(r=>r.url().endsWith('/inspect'));release();await delivered;
  await p.evaluate(()=>new Promise(r=>requestAnimationFrame(()=>requestAnimationFrame(r))));await disabled();
  for(const action of [route=>route.abort(),route=>route.fulfill({json:{stage:'REJECTED',errors:[{code:'UNKNOWN',message:'internal'}]}})]){
   await p.route(url,action,{times:1});await check('valid');await wait(p,'firmwareCheckStatus','Проверку завершить не удалось');await disabled();
  }
  assert.equal(starts.length,0);assert.deepEqual((await status(p)).history,[]);
  await check('valid');await wait(p,'firmwareCheckStatus','Пакет проверен');assert.ok(await p.isDisabled('#m08Start'));
  await p.check('#m08Consent');await p.waitForFunction(()=>!document.querySelector('#m08Start').disabled);
  await select('payload');await disabled();assert.equal(starts.length,0);
  console.log('PASS production, stale response, unavailable host, unknown code, new consent; zero starts');
  let lost=false;
  await p.route('**/api/m08/virtual/start',async route=>{
   const accepted=await route.fetch();assert.equal(accepted.status(),202);lost=true;await route.abort();
  });
  await check('valid');await wait(p,'firmwareCheckStatus','Пакет проверен');await p.check('#m08Consent');await p.click('#m08Start');
  await wait(p,'m08RunStatus','CONFIRMED');const s=await status(p);assert.equal(s.job.phase,'CONFIRMED');
  assert.equal(starts.length,1);assert.equal(s.job.op_id,starts[0].postDataJSON().op_id);
  assert.equal(s.installAllowed,false);assert.deepEqual(instance.errors,[]);
  assert.ok(lost);console.log('PASS lost ACK, exactly one explicit start, status CONFIRMED; installAllowed=false');
 }finally{await instance.close()}
}
(async()=>{
 const root=fs.mkdtempSync(path.join(os.tmpdir(),'studio-m08-')),b=await launch();
 try{
  await journey(b,path.join(root,'check'),false);
  const data=path.join(root,'fault');execFileSync('python',['-B','tests/m08_missing_slot.py',data],{stdio:'inherit'});
  await journey(b,data,true);await journey(b,data,true);
 }finally{await b.close();fs.rmSync(root,{recursive:true,force:true})}
})().catch(e=>{console.error(e);process.exitCode=1});
