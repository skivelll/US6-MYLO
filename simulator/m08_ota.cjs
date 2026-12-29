// Synthetic A/B flash only. No USB, files, timers or ESP-IDF calls.
'use strict';
const {randomBytes,createHash}=require('node:crypto');
const {crc32}=require('node:zlib');
const {inspect,inspectHeader}=require('../tools/m08_package.cjs');
const id=()=>randomBytes(16).toString('hex');
const sha=b=>createHash('sha256').update(b).digest('hex');
const check=(ok,code='RECOVERY_REQUIRED')=>{if(!ok)throw Error(code);};
const tests=['psram','settings','display','touch','frame','loop','usb'];
const step=(f,name,action)=>{
  f.cut('before:'+name);
  action();
  f.cut('after:'+name);
};
function makeFlash(device) {
  const d={...device}, slots=[null,null];
  const data=Buffer.from('synthetic baseline '+d.build_id);
  slots[d.running]={data,hash:sha(data),build:d.build_id,seq:d.release_seq,version:d.version,state:'VALID'};
  return {d,slots,pc:[null,null],nvs:[null,null],cut:()=>{},writes:0,erases:0,selections:0,
    gates:{usb:false,power:false,space:false,compatibleSettings:false,idle:false},live:null};
}
function latest(pair) {
  const records=[];
  for(const [index,entry] of pair.entries()){
    if(entry===null)continue;
    check(typeof entry.json==='string' && crc32(entry.json)===entry.crc);
    let r;
    try{r=JSON.parse(entry.json);}catch{throw Error('RECOVERY_REQUIRED');}
    check(r?.v===1 && Number.isSafeInteger(r.serial) && r.serial>0 && r.serial%2===index);
    records.push(r);
  }
  records.sort((a,b)=>b.serial-a.serial);
  if(records.length) check(records[0].serial===(records[1]?.serial??0)+1);
  return records[0];
}
function save(f,place,r,phase) {
  const pair=f[place],serial=(latest(pair)?.serial??0)+1;
  const json=JSON.stringify({...r,v:1,serial,phase});
  step(f,place+'-'+phase,()=>{pair[serial%2]={json,crc:crc32(json)};});
  check(JSON.stringify(latest(pair))===json);
}
function intact(s){
  return s && s.state==='VALID' && sha(s.data)===s.hash;
}
function selectRunning(f,i){
  const s=f.slots[i];
  Object.assign(f.d,{boot:i,running:i,target:1-i,confirmed:s.state==='VALID',
    build_id:s.build,release_seq:s.seq,version:s.version});
}
function matches(f,r){
  const s=f.slots[r.to];
  return s && s.build===r.next && s.data.length===r.size && sha(s.data)===r.hash;
}
function activeBase(f,r) {
  const s=f.slots[r.from];
  return intact(s) && s.build===r.old && s.hash===r.oldHash;
}
function recover(f){
  const r=latest(f.nvs),d=f.d;
  if(!r){
    check(d.boot===d.running && d.confirmed && intact(f.slots[d.running]) &&
      !f.slots[d.running].trial && d.build_id===f.slots[d.running].build);
    return 'IDLE';
  }
  check(r.device_id===d.device_id && r.from===1-r.to);
  if(r.phase==='CONFIRMED'){
    check(d.boot===r.to && d.running===r.to && d.confirmed && d.build_id===r.next &&
      f.slots[r.to]?.trial===r.op_id && matches(f,r) && intact(f.slots[r.to]));
    return r.phase;
  }
  check(activeBase(f,r));
  if(['ROLLED_BACK','INTERRUPTED'].includes(r.phase)){
    check(d.boot===r.from && d.running===r.from && d.confirmed && d.build_id===r.old);
    return r.phase;
  }
  check(r.phase==='ACTIVATING');
  const candidate=f.slots[r.to];
  if(d.boot===r.from){
    check(d.running===r.from && d.confirmed && d.build_id===r.old);
    check(matches(f,r) && ['VERIFIED','INVALID'].includes(candidate.state));
    const result=candidate.state==='INVALID'?'ROLLED_BACK':'INTERRUPTED';
    save(f,'nvs',r,result);
    return result;
  }
  check(d.boot===r.to && matches(f,r) && candidate.trial===r.op_id);
  if(candidate.state==='VALID'){
    check(d.running===r.to && d.build_id===r.next && d.confirmed);
    save(f,'nvs',r,'CONFIRMED');
    return 'CONFIRMED';
  }
  check(d.rollback===true,'NO_ROLLBACK');
  if(candidate.state==='PENDING_VERIFY'){
    check(d.running===r.to && d.build_id===r.next);
    return rollback(f,r);
  }
  check(candidate.state==='NEW' && d.running===r.from && d.build_id===r.old);
  step(f,'trial',()=>{candidate.state='PENDING_VERIFY';selectRunning(f,r.to);});
  return 'PENDING_VERIFY';
}
function rollback(f,r){
  check(activeBase(f,r) && f.d.rollback===true);
  step(f,'rollback',()=>{f.slots[r.to].state='INVALID';selectRunning(f,r.from);});
  save(f,'nvs',r,'ROLLED_BACK');
  return 'ROLLED_BACK';
}
// Reset invalidates every old token. A second reset during trial simulates WDT.
function reboot(f){
  f.live=null;
  return recover(f);
}
function selfTest(f,health,elapsedMs){
  const r=latest(f.nvs),d=f.d;
  check(r?.phase==='ACTIVATING' && r.device_id===d.device_id && d.running===r.to &&
    d.boot===r.to && d.build_id===r.next && f.slots[r.to]?.state==='PENDING_VERIFY' &&
    activeBase(f,r) && d.rollback===true);
  if(!matches(f,r) || !Number.isFinite(elapsedMs) || elapsedMs<0 || elapsedMs>=30000 ||
     !tests.every(k=>health?.[k]===true)) return rollback(f,r);
  step(f,'valid',()=>{f.slots[r.to].state='VALID';d.confirmed=true;});
  return recover(f);
}
function status(f,{device_id,op_id,package_id}){
  const d=f.d;
  check(device_id===d.device_id,'WRONG_DEVICE');
  const r=latest(f.nvs);
  const found=o=>o && o.op_id===op_id && o.package_id===package_id && o.device_id===device_id;
  if(found(f.live))return f.live.status();
  check(found(r),'UNKNOWN_OP');
  let phase=r.phase;
  if(phase==='ACTIVATING' && d.boot===r.to){
    check(matches(f,r) && f.slots[r.to].trial===op_id);
    const state=f.slots[r.to].state;
    if(state==='NEW')phase='REBOOTING';
    else if(state==='PENDING_VERIFY')phase='PENDING_VERIFY';
    else check(state==='VALID'); // No success until receipt reconciliation.
  }
  if(phase==='CONFIRMED')check(d.running===r.to && d.boot===r.to && d.confirmed &&
    d.build_id===r.next && matches(f,r) && f.slots[r.to].trial===op_id && intact(f.slots[r.to]));
  if(['ROLLED_BACK','INTERRUPTED'].includes(phase))check(d.running===r.from && d.boot===r.from &&
    d.confirmed && d.build_id===r.old && activeBase(f,r));
  return {phase,build_id:d.build_id,running:d.running,boot:d.boot,next_offset:r.size};
}
function begin(f,request,trust,studio){
  const d=f.d, {device_id,package_id,build_id,running,header_size}=request;
  check(!f.live,'BUSY');
  check(d.update_api===1,'UNSUPPORTED');
  check(request.confirm===true && typeof device_id==='string' && device_id && device_id===d.device_id &&
    build_id===d.build_id && running===d.running,'WRONG_DEVICE');
  check(typeof package_id==='string' && /^[0-9a-f]{64}$/.test(package_id) &&
    Number.isInteger(header_size) && header_size>=20 && header_size<=4180,'BAD_IMAGE');
  const previous=latest(f.nvs);
  check(previous?.phase!=='ACTIVATING','BUSY');
  if(previous) recover(f);
  latest(f.pc);
  const target=1-running;
  function gate(){
    check(d.device_id===device_id && d.build_id===build_id && d.running===running,'WRONG_DEVICE');
    check([0,1].includes(running) && d.boot===running && d.target===target && d.rollback===true &&
      d.confirmed===true && intact(f.slots[running]) && f.slots[running].build===build_id &&
      f.slots[running].seq===d.release_seq,'NO_ROLLBACK');
    check(f.gates.usb===true && f.gates.power===true,'POWER_NOT_READY');
    check(f.gates.idle===true,'BUSY');
    check(f.gates.space===true,'IO_ERROR');
    check(f.gates.compatibleSettings===true,'NOT_COMPATIBLE');
  }
  gate();
  const op_id=id(),token=id(),header=Buffer.alloc(header_size);
  const identity={device_id,op_id,package_id};
  let last,phase='RESERVED',pos=0,part='header',m,age=0,slot;
  const state=()=>({phase,part,next_offset:pos,build_id:d.build_id,running:d.running,boot:d.boot});
  const live={...identity,status:state};
  f.live=live;
  function guard(auth){
    check(f.live===live && auth?.token===token && auth.op_id===op_id,'SESSION_EXPIRED');
    check(d.device_id===device_id,'WRONG_DEVICE');
  }
  function close(){if(f.live===live)f.live=null;}
  function authorize(){
    gate();
    const info=inspectHeader(header,trust,d,device_id,studio);
    check(info.package_id===package_id,'BAD_SIGNATURE');
    return info.manifest;
  }
  function chunk(auth,which,offset,data){
    guard(auth);
    check(Buffer.isBuffer(data) && data.length>0 && data.length<=480,'BAD_IMAGE');
    if(last && last.which===which && last.offset===offset && data.equals(last.data)){
      age=0;return state();
    }
    if(phase==='VERIFIED' || which!==part || offset!==pos || pos+data.length>
      (part==='header'?header_size:m.image_size))
      throw Object.assign(Error('WRONG_OFFSET'),{part,next_offset:pos});
    try{
      if(which==='header'){
        data.copy(header,pos);pos+=data.length;
        if(pos===header_size){
          m=authorize();phase='HEADER_VERIFIED';part='app';pos=0;
        }
      }else{
        if(!slot){
          m=authorize();
          step(f,'erase',()=>{
            slot={data:Buffer.alloc(m.image_size),state:'WRITING',build:m.build_id,
              seq:m.release_seq,version:m.version,hash:m.image_sha256};
            f.slots[target]=slot;f.erases++;
          });
          phase='RECEIVING';
        }
        check(f.gates.power===true && f.gates.usb===true,'POWER_NOT_READY');
        check(f.slots[target]===slot && d.running===running && d.boot===running);
        step(f,'write',()=>{data.copy(slot.data,pos);pos+=data.length;f.writes++;});
      }
      last={which,offset,data:Buffer.from(data)};age=0;
      return state();
    }catch(e){close();throw e;}
  }
  function finish(auth){
    guard(auth);
    if(phase==='VERIFIED')return state();
    check(slot && pos===m.image_size,'WRONG_OFFSET');
    try{
      phase='VERIFYING';
      step(f,'end',()=>{slot.state='CLOSED';});
      step(f,'readback',()=>{
        check(f.slots[target]===slot,'IO_ERROR');
        inspect(Buffer.concat([header,slot.data]),trust,d,device_id,studio);
        slot.state='VERIFIED';
      });
      phase='VERIFIED';age=0;return state();
    }catch(e){close();throw e;}
  }
  function activate(auth,pkg){
    check(phase!=='ACTIVATING','TOO_LATE');
    guard(auth);
    check(phase==='VERIFIED' && pkg===package_id,'UNKNOWN_OP');
    authorize();
    check(slot===f.slots[target] && slot.state==='VERIFIED' && sha(slot.data)===m.image_sha256,'BAD_IMAGE');
    const r={...identity,old:build_id,oldHash:f.slots[running].hash,from:running,to:target,
      next:m.build_id,hash:m.image_sha256,size:m.image_size};
    phase='ACTIVATING';
    try{
      save(f,'pc',r,phase);
      save(f,'nvs',r,phase);
      gate();
      step(f,'select',()=>{
        gate();
        check(slot===f.slots[target] && matches(f,r) && slot.state==='VERIFIED','BAD_IMAGE');
        slot.trial=op_id;slot.state='NEW';d.boot=target;f.selections++;
      });
      return {phase:'REBOOTING'};
    }finally{close();}
  }
  function abort(auth){
    check(phase!=='ACTIVATING','TOO_LATE');
    guard(auth);close();return 'ABORTED';
  }
  function tick(ms){
    check(Number.isSafeInteger(ms) && ms>=0);
    if(f.live===live && (age+=ms)>=120000){close();return 'EXPIRED';}
  }
  return {...identity,token,chunk,finish,activate,abort,tick};
}
module.exports={makeFlash,begin,status,reboot,selfTest};
