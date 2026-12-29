'use strict';
const {spawn}=require('node:child_process');
const fs=require('node:fs'),path=require('node:path');
const {once}=require('node:events');
const {chromium}=require(process.env.PW_MODULE||'../../../../web-deps/node_modules/playwright-core');
async function host(browser,data,mode='--demo'){
  const proc=spawn('python',['-B','desktop/app.py',mode,'--no-browser','--idle','60','--data',data],{
    windowsHide:true,stdio:['ignore','pipe','inherit'],env:{...process.env,LOCALAPPDATA:data,MYLO_DIAGNOSTIC_BUILD:'0'}});
  const page=await browser.newPage({viewport:{width:1366,height:850}});
  page.setDefaultTimeout(7000);
  const errors=[];page.on('pageerror',e=>errors.push(e.message));
  try{
    const [chunk]=await once(proc.stdout,'data',{signal:AbortSignal.timeout(10000)});
    const url=chunk.toString().trim();
    if(new URL(url).hostname!=='127.0.0.1')throw Error('Loopback only');
    await page.goto(url);
    return {page,errors,async close(){
      const exit=once(proc,'exit',{signal:AbortSignal.timeout(10000)});
      try{
        await page.evaluate(()=>fetch('/api/close',{method:'POST'})).catch(()=>{});
        if((await exit)[0]!==0||fs.existsSync(path.join(data,'session.json')))throw Error('Studio shutdown');
      }finally{if(proc.exitCode===null)proc.kill();await page.close()}
    }};
  }catch(e){proc.kill();await page.close();throw e}
}
module.exports={host,launch:()=>chromium.launch({headless:true,channel:'msedge'})};
