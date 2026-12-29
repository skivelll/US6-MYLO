'use strict';
const {host,launch}=require('../studio-host.cjs');
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),os=require('node:os');
(async()=>{
 const b=await launch(),root=fs.mkdtempSync(path.join(os.tmpdir(),'mobile-studio-'));
 try{
  for(const mode of ['--local','--demo']){
   const server=await host(b,path.join(root,mode),mode),p=server.page;
   try{
    const get=url=>p.evaluate(url=>fetch(url).then(r=>r.status),url);
    assert.equal(await get('/debugging-pc'),404);
    if(mode==='--local'){
     for(const asset of ['/mobile-next','/mobile-next.js','/mobile-next.css','/mobile-next-adapter.js'])assert.equal(await get(asset),404);
     assert.equal(await p.locator('a[href="/mobile-next"]').count(),0);
     console.log('PASS local mobile routes closed');continue;
    }
    const state=await p.evaluate(()=>fetch('/api/state').then(r=>r.json()));
    const writes=[];p.on('request',r=>{if(r.method()!=='GET')writes.push(r.url())});
    await p.locator('[data-page="device"]:visible').first().click();
    await p.locator('a[href="/mobile-next"]').click();
    for(const width of [360,390]){
     await p.setViewportSize({width,height:800});await p.reload();
     await p.waitForFunction(()=>document.querySelector('.photo img')?.naturalWidth>0);
     assert.equal(await p.locator('.photo').count(),state.photos.length);
     assert.match(await p.innerText('#notice'),/только чтение/i);
     assert.equal(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),true);
     await p.locator('[data-photo]').first().click();
     assert.ok(await p.isDisabled('#save-camera'));assert.ok(await p.isDisabled('#delete-selected'));
     await p.click('#editor-close');await p.click('#select-all');
     const dl=p.waitForEvent('download');await p.click('#download-selected');
     const file=await dl,meta=state.photos.find(row=>row.name===file.suggestedFilename());
     assert.ok(meta);assert.equal(fs.statSync(await file.path()).size,meta.size);
     console.log('PASS demo GET state, thumbnails, download and blocked mutations',width,state.photos.length);
    }
    assert.deepEqual(writes,[]);assert.deepEqual(server.errors,[]);
   }finally{await server.close()}
  }
 }finally{await b.close();fs.rmSync(root,{force:true,recursive:true})}
})().catch(e=>{console.error(e);process.exitCode=1});
