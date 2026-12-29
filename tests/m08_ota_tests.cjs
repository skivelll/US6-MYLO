'use strict';
const assert=require('node:assert/strict');
const crypto=require('node:crypto');
const fs=require('node:fs');
const path=require('node:path');
const {makeFlash,begin,status,reboot,selfTest}=require('../simulator/m08_ota.cjs');
const {inspect}=require('../tools/m08_package.cjs');
const read=name=>fs.readFileSync(path.join(process.argv[2],name));
const trust=new Map([['test-only',crypto.createPublicKey(read('test-only.pem'))]]);
const cases=JSON.parse(read('vectors.json'));
const health={psram:true,settings:true,display:true,touch:true,frame:true,loop:true,usb:true,sd:false,audio:false};
let groups=0,cuts=0,nested=0;
function test(name,fn){fn();groups++;console.log('PASS',name);}
const rejects=(fn,message)=>assert.throws(fn,{message});
function setup(file='valid.mylo-fw'){
  const {device,studio,expectedId}=cases.find(x=>x.file===file);
  const bytes=read(file);
  const end=10+bytes.readUInt16LE(8);
  const size=end+2+bytes.readUInt16LE(end);
  const header=bytes.subarray(0,size),app=bytes.subarray(size);
  const f=makeFlash(device);
  const info=inspect(bytes,trust,device,expectedId,studio);
  const request={device_id:expectedId,package_id:info.package_id,build_id:device.build_id,
    running:device.running,confirm:true,header_size:size};
  Object.assign(f.gates,{power:true,usb:true,idle:true,space:true,compatibleSettings:true});
  const start=()=>begin(f,request,trust,studio);
  const send=(s,part,b)=>{
    for(let i=0;i<b.length;i+=480)s.chunk(s,part,i,b.subarray(i,i+480));
  };
  function ready(){
    const before=f.erases,s=start();send(s,'header',header);assert.equal(f.erases,before);
    send(s,'app',app);assert.equal(s.finish(s).phase,'VERIFIED');
    assert.equal(f.d.boot,device.running);return s;
  }
  function launch(){const s=ready();s.activate(s,s.package_id);return s;}
  return {f,request,start,header,app,send,ready,launch,device};
}
test('U01 unsupported, consent, identity and unknown operation',()=>{
  const {f,start,request}=setup();
  f.d.update_api=0;rejects(start,'UNSUPPORTED');f.d.update_api=1;
  request.confirm=false;rejects(start,'WRONG_DEVICE');
  request.confirm=true;request.device_id='other';rejects(start,'WRONG_DEVICE');
  rejects(()=>status(f,{device_id:f.d.device_id}),'UNKNOWN_OP');assert.equal(f.erases,0);
});
test('U02 invalid signature and package ID before erase',()=>{
  for(const bad of ['signature','id']){
    const {f,start,header,send,request}=setup();
    if(bad==='id')request.package_id='f'.repeat(64);else header[header.length-1]^=1;
    const s=start();rejects(()=>send(s,'header',header),'BAD_SIGNATURE');
    assert.equal(f.erases,0);assert.equal(f.live,null);
  }
});
test('U03 truncated stream, readback corruption, corruption after verification',()=>{
  const {f,start,send,header,app,ready}=setup();
  const s=start();send(s,'header',header);rejects(()=>s.finish(s),'WRONG_OFFSET');
  send(s,'app',app);f.slots[1].data[12]^=1;rejects(()=>s.finish(s),'BAD_IMAGE');
  const t=ready();f.slots[1].data[31]^=1;
  rejects(()=>t.activate(t,t.package_id),'BAD_IMAGE');assert.equal(f.selections,0);
});
test('U04 gates before reservation, erase and activation',()=>{
  for(const [gate,code] of Object.entries({power:'POWER_NOT_READY',usb:'POWER_NOT_READY',idle:'BUSY',
    space:'IO_ERROR',compatibleSettings:'NOT_COMPATIBLE'})){
    const {f,start,send,header,app,ready}=setup();
    f.gates[gate]=false;rejects(start,code);f.gates[gate]=true;
    const s=start();send(s,'header',header);f.gates[gate]=false;
    rejects(()=>send(s,'app',app),code);assert.equal(f.erases,0);
    f.gates[gate]=true;const t=ready();f.gates[gate]=false;
    rejects(()=>t.activate(t,t.package_id),code);assert.equal(f.selections,0);
  }
});
test('U05 auth, retries, disconnect, expiry, cancel, reset',()=>{
  const {f,start,send,header,app}=setup();
  const s=start();rejects(start,'BUSY');
  rejects(()=>s.chunk({},'header',0,header.subarray(0,5)),'SESSION_EXPIRED');
  rejects(()=>s.chunk(s,'app',0,app),'WRONG_OFFSET');
  rejects(()=>s.chunk(s,'header',0,Buffer.alloc(481)),'BAD_IMAGE');
  send(s,'header',header);s.tick(119999);
  assert.equal(status(f,s).part,'app');
  send(s,'app',app);send(s,'app',app);assert.equal(f.writes,1);
  rejects(()=>s.chunk(s,'app',0,Buffer.of(1)),'WRONG_OFFSET');
  assert.equal(s.tick(120000),'EXPIRED');rejects(()=>s.finish(s),'SESSION_EXPIRED');
  const t=start();assert.equal(t.abort(t),'ABORTED');
  const u=start();send(u,'header',header);reboot(f);rejects(()=>send(u,'app',app),'SESSION_EXPIRED');
  const v=start();f.d.device_id='other';rejects(()=>send(v,'header',header),'WRONG_DEVICE');
});
test('U05–07 both slots, loss of ACK, no re-activation, operation result',()=>{
  for(const file of ['valid.mylo-fw','reverse.mylo-fw']){
    const {f,launch,device,start}=setup(file);const s=launch();
    assert.equal(status(f,s).phase,'REBOOTING');
    rejects(()=>s.activate(s,s.package_id),'TOO_LATE');rejects(()=>s.abort(s),'TOO_LATE');
    rejects(start,'BUSY');assert.equal(reboot(f),'PENDING_VERIFY');
    assert.equal(selfTest(f,health,29999),'CONFIRMED');
    assert.equal(reboot(f),'CONFIRMED');assert.equal(status(f,s).phase,'CONFIRMED');
    assert.equal(f.selections,1);assert.equal(f.d.running,device.target);
    assert.ok(!JSON.stringify([f.pc,f.nvs]).includes(s.token));
  }
});
test('U08 critical failures, watchdog, unavailable fallback',()=>{
  for(const key of [...Object.keys(health).slice(0,7),'timeout','reset','fallback']){
    const {f,launch}=setup();const s=launch();reboot(f);
    if(key==='fallback'){f.slots[0].data[0]^=1;rejects(()=>reboot(f),'RECOVERY_REQUIRED');continue;}
    const outcome=key==='reset'?reboot(f):selfTest(f,{...health,[key]:false},key==='timeout'?30000:1);
    assert.equal(outcome,'ROLLED_BACK');assert.equal(reboot(f),'ROLLED_BACK');
    assert.equal(status(f,s).phase,outcome);assert.equal(f.d.running,0);
  }
});
test('U09 corrupt journals and unexpected build',()=>{
  for(const place of ['pc','nvs','image']){
    const {f,launch,start}=setup();launch();
    if(place==='image')f.slots[1].build='other';else f[place][1].crc^=1;
    if(place==='pc'){reboot(f);selfTest(f,{...health,usb:false},5);rejects(start,'RECOVERY_REQUIRED');}
    else rejects(()=>reboot(f),'RECOVERY_REQUIRED');
  }
});
test('U05 partial app retry, wrong build, and interruption after verification',()=>{
  const {start,send,f,app,header}=setup();
  const s=start();send(s,'header',header);
  const first=app.subarray(0,80);
  s.chunk(s,'app',0,first);s.chunk(s,'app',0,first);
  assert.equal(f.writes,1);assert.equal(status(f,s).next_offset,80);
  assert.throws(()=>s.chunk(s,'app',81,app.subarray(81)),
    {message:'WRONG_OFFSET',part:'app',next_offset:80});
  s.chunk(s,'app',80,app.subarray(80));s.finish(s);
  f.d.build_id='unexpected';
  rejects(()=>s.activate(s,s.package_id),'WRONG_DEVICE');
  f.d.build_id='a'.repeat(24);
  assert.equal(reboot(f),'IDLE');
  rejects(()=>s.activate(s,s.package_id),'SESSION_EXPIRED');
  assert.equal(f.selections,0);
});
test('U04 power lost between app chunks',()=>{
  const {start,send,f,app,header}=setup();
  const s=start();send(s,'header',header);s.chunk(s,'app',0,app.subarray(0,40));
  f.gates.power=false;
  rejects(()=>s.chunk(s,'app',40,app.subarray(40)),'POWER_NOT_READY');
  assert.equal(f.writes,1);assert.equal(f.selections,0);assert.equal(reboot(f),'IDLE');
});
test('U06 gate closes after intent, status never replays activation',()=>{
  const {f,ready}=setup();const s=ready();
  f.cut=label=>{if(label==='before:select')f.gates.power=false;};
  rejects(()=>s.activate(s,s.package_id),'POWER_NOT_READY');
  assert.equal(reboot(f),'INTERRUPTED');
  assert.equal(status(f,s).phase,'INTERRUPTED');
  assert.equal(f.selections,0);
});
test('U07 lost receipt, missing journal and wrong status identity',()=>{
  const {f,launch}=setup();const s=launch();reboot(f);
  f.cut=label=>{if(label==='after:valid')throw Error('POWER_CUT');};
  rejects(()=>selfTest(f,health,1),'POWER_CUT');
  assert.notEqual(status(f,s).phase,'CONFIRMED');
  rejects(()=>status(f,{...s,device_id:'other'}),'WRONG_DEVICE');
  rejects(()=>status(f,{...s,package_id:'x'}),'UNKNOWN_OP');
  assert.equal(reboot(f),'CONFIRMED');
  f.nvs=[null,null];rejects(()=>reboot(f),'RECOVERY_REQUIRED');
});
test('U08 fresh explicit operation after rollback and alternating journal keys',()=>{
  const {f,launch}=setup();const old=launch();reboot(f);
  assert.equal(reboot(f),'ROLLED_BACK');
  const fresh=launch();assert.notEqual(old.op_id,fresh.op_id);
  rejects(()=>status(f,old),'UNKNOWN_OP');
  reboot(f);assert.equal(selfTest(f,health,1),'CONFIRMED');
  assert.equal(f.selections,2);
  assert.equal(status(f,fresh).phase,'CONFIRMED');
  assert.deepEqual(f.nvs.map(x=>JSON.parse(x.json).serial),[4,3]);
});
test('U09 failure to persist intent, receipt or read it back',()=>{
  for(const key of ['pc','nvs']){
    const {f,ready}=setup();const s=ready();
    f.cut=label=>{if(label==='after:'+key+'-ACTIVATING')f[key][1].crc^=1;};
    rejects(()=>s.activate(s,s.package_id),'RECOVERY_REQUIRED');
    assert.equal(f.selections,0);
  }
  const {f,launch}=setup();const s=launch();reboot(f);
  f.cut=label=>{if(label==='after:nvs-CONFIRMED')f.nvs[0].crc^=1;};
  rejects(()=>selfTest(f,health,1),'RECOVERY_REQUIRED');
  rejects(()=>status(f,s),'RECOVERY_REQUIRED');
});
// Inject on either side of every durable state transition. Replay from
// scratch with each additional cut observed on the recovery path.
function trace(fail,points){
  const {f,launch}=setup();
  const original=Buffer.from(f.slots[0].data);
  const seen=[];let index=0;
  f.cut=label=>{
    seen.push(label);
    if(points[index]===label){index++;throw Error('POWER_CUT');}
  };
  let initial=true,result;
  for(let attempt=0;attempt<5;attempt++){
    try{
      if(initial){initial=false;launch();}
      result=reboot(f);
      if(result==='PENDING_VERIFY')result=selfTest(f,{...health,frame:!fail},10);
      break;
    }catch(e){if(e.message!=='POWER_CUT')throw e;}
  }
  assert.equal(index,points.length);
  assert.ok(['IDLE','INTERRUPTED','CONFIRMED','ROLLED_BACK'].includes(result));
  assert.equal(reboot(f),result);assert.equal(f.d.boot,f.d.running);
  assert.equal(f.d.running,result==='CONFIRMED'?1:0);
  assert.equal(f.d.confirmed,true);assert.ok(f.selections<=1);
  assert.deepEqual(f.slots[0].data,original);
  if(fail)assert.notEqual(result,'CONFIRMED');
  if(points.includes('after:valid'))assert.equal(result,'CONFIRMED');
  return seen;
}
test('U06–09 power cuts and repeat recovery',()=>{
  for(const fail of [false,true]){
    for(const first of trace(fail,[])){
      const labels=trace(fail,[first]);cuts++;
      for(const second of labels.slice(labels.indexOf(first)+1)){
        trace(fail,[first,second]);nested++;
      }
    }
  }
});
console.log({groups,cuts,nested});
