'use strict';
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const {inspect} = require('../tools/m08_package.cjs');
const {makeFlash,begin,status,reboot,selfTest} = require('../simulator/m08_ota.cjs');

const SLOT=6553600, MAX_PACKAGE=SLOT+4180;
const HEALTH={psram:true,settings:true,display:true,touch:true,frame:true,loop:true,usb:true,sd:false,audio:false};
const TEST_TRUST_ID='test-only';
function failure(message,phase='REJECTED'){const e=new Error(message);e.phase=phase;return e;}
function secureId(v){return typeof v==='string'&&/^[0-9a-f]{32}$/.test(v);}
function loadTrust(mode,root){
  if(mode==='production')return new Map();
  if(mode!=='virtual-test')throw failure('UNKNOWN_MODE');
  const pem=fs.readFileSync(path.join(root,'build/codex/m083/vectors/test-only.pem'));
  return new Map([[TEST_TRUST_ID,crypto.createPublicKey(pem)]]);
}
function virtualDevice(deviceId){
  const {device}=JSON.parse(fs.readFileSync(path.join(__dirname,'../build/codex/m083/vectors/vectors.json'),'utf8'))[0];
  return {...device,device_id:deviceId||crypto.randomBytes(16).toString('hex'),mode:'virtual-test',chip_rev:device.chip_rev,settings:2,
    confirmed:true,rollback:true,running:0,boot:0,target:1};
}
function freshDevice(device){return {...device};}
function resultProof(f,op,device,expected){
  const r=status(f,{device_id:op.device_id,op_id:op.op_id,package_id:op.package_id});
  // The simulator status API checks the supplied identity internally but
  // intentionally returns only observed state. Bind those facts to the
  // request tuple used for this exact live operation.
  if(r.phase!=='CONFIRMED'||op.device_id!==expected.device_id||op.package_id!==expected.package_id||
      r.build_id!==expected.build_id||r.running!==expected.target)
    throw failure('Не удалось подтвердить результат','UNCONFIRMED');
  const slot=f.slots[r.running];
  if(!slot||slot.build!==expected.build_id||slot.hash!==expected.image_sha256||
      crypto.createHash('sha256').update(slot.data).digest('hex')!==expected.image_sha256)
    throw failure('Не удалось подтвердить результат','UNCONFIRMED');
  return {phase:r.phase,device_id:op.device_id,op_id:op.op_id,package_id:op.package_id,
    build_id:r.build_id,version:expected.version,release_seq:expected.release_seq,
    slot:r.running,image_sha256:expected.image_sha256};
}
function run({mode,root,packagePath,expectedDevice,historyPath,devicePath,progressPath,operationRecordPath,operationId,consent,failPoint,deviceOverride,statusOverride}){
  if(mode!=='virtual-test')throw failure('Production installAllowed=false','BLOCKED');
  if(consent!==true)throw failure('Явное подтверждение виртуальной установки требуется','CONSENT_REQUIRED');
  if(!secureId(operationId))throw failure('BAD_OPERATION_ID');
  const trust=loadTrust(mode,root),bytes=fs.readFileSync(packagePath);
  if(bytes.length>MAX_PACKAGE)throw failure('TOO_LARGE');
  const fixture=virtualDevice('synthetic-camera');
  let f=makeFlash(fixture);
  const previous=expectedDevice?.release_seq===11&&expectedDevice.version==='1.1.0'&&expectedDevice.build_id==='bbbbbbbbbbbbbbbbbbbbbbbb';
  if(previous){
    const running=expectedDevice.running;
    const codexRelease11=path.join(root,'release-11.mylo-fw');
    const m083Release11=path.join(root,'build/codex/m083/vectors/valid.mylo-fw');
    const previousPackagePath=fs.existsSync(codexRelease11)?codexRelease11:m083Release11;
    const previousBytes=fs.readFileSync(previousPackagePath);
    const previousManifest=inspect(previousBytes,trust,f.d,'synthetic-camera','1.0.0').manifest;
    const previousStart=10+previousBytes.readUInt16LE(8)+2+previousBytes.readUInt16LE(10+previousBytes.readUInt16LE(8));
    const restored=Buffer.from(previousBytes.subarray(previousStart));
    if(previousManifest.release_seq!==11||previousManifest.version!=='1.1.0'||
       previousManifest.build_id!=='bbbbbbbbbbbbbbbbbbbbbbbb'||
       crypto.createHash('sha256').update(restored).digest('hex')!==previousManifest.image_sha256)
      throw failure('INVALID_PREVIOUS_RELEASE_FIXTURE');
    const base=f.slots[0];
    f.slots=[null,null];
    f.slots[running]={...base,version:previousManifest.version,build:previousManifest.build_id,
      seq:previousManifest.release_seq,data:restored,state:'VALID'};
    f.slots[running].hash=previousManifest.image_sha256;
    f.d={...f.d,version:'1.1.0',build_id:'bbbbbbbbbbbbbbbbbbbbbbbb',release_seq:11,running,boot:running,target:1-running};
  }
  if(failPoint==='wrong-revision')f.d.chip_rev=0;
  const device=deviceOverride?{...f.d,...deviceOverride}:f.d;
  f.d=device;
  const d=freshDevice(device),expectedId=d.device_id;
  if(expectedDevice&&[
      'device_id','product','board_id','chip','channel','update_api','slot_bytes','flash_bytes',
      'layout_sha256','bootloader_sha256','running','boot','target','confirmed','rollback',
      ...(failPoint==='wrong-revision'?['chip_rev']:[])
    ].some(k=>expectedDevice[k]!==undefined&&expectedDevice[k]!==d[k]))throw failure('STALE_STATUS');
  const inspected=inspect(bytes,trust,d,expectedId,'1.0.0');
  if(inspected.installAllowed!==false||inspected.compatible!==true)throw failure('NOT_COMPATIBLE');
  const manifest=inspected.manifest,appStart=10+bytes.readUInt16LE(8)+2+bytes.readUInt16LE(10+bytes.readUInt16LE(8));
  const header=bytes.subarray(0,appStart),app=bytes.subarray(appStart);
  const gates=f.gates;Object.assign(gates,{usb:true,power:true,space:true,compatibleSettings:true,idle:true});
  const request={device_id:expectedId,package_id:inspected.package_id,build_id:d.build_id,running:d.running,
    confirm:true,header_size:header.length};
  const op=begin(f,request,trust,'1.0.0');
  const simulatorOpId=op.op_id;
  if(operationRecordPath){
    const record=JSON.parse(fs.readFileSync(operationRecordPath,'utf8'));
    if(record.op_id!==operationId||record.package_id!==crypto.createHash('sha256').update(bytes.subarray(0,10+bytes.readUInt16LE(8))).digest('hex')||record.device_id!==expectedId)
      throw failure('OPERATION_BINDING_MISMATCH');
    record.simulator_op_id=simulatorOpId;
    record.phase='RUNNING';record.simulator_op_id=simulatorOpId;record.updated_at=Date.now();
    const temp=operationRecordPath+'.host-'+crypto.randomBytes(6).toString('hex');
    fs.writeFileSync(temp,JSON.stringify(record),{flag:'wx'});
    const check=JSON.parse(fs.readFileSync(temp,'utf8'));
    if(check.op_id!==operationId||check.simulator_op_id!==simulatorOpId)throw failure('RECORD_VERIFY_FAILED','UNCONFIRMED');
    for(let attempt=0;;attempt++){
      try{fs.renameSync(temp,operationRecordPath);break;}
      catch(error){
        if(process.platform!=='win32'||error.code!=='EPERM'||attempt>=4){try{fs.unlinkSync(temp);}catch{}throw error;}
        Atomics.wait(new Int32Array(new SharedArrayBuffer(4)),0,0,20*(attempt+1));
      }
    }
  }
  const progress=[];
  const emit=p=>{progress.push(p);if(progressPath)fs.writeFileSync(progressPath,JSON.stringify(progress));};
  const send=(part,data)=>{for(let offset=0;offset<data.length;offset+=480){
    if(failPoint==='disconnect'&&offset>=Math.min(480,data.length))throw failure('Связь потеряна','DISCONNECTED');
    op.chunk(op,part,offset,data.subarray(offset,Math.min(offset+480,data.length)));
    emit({phase:part==='header'?'Подготовка':'Передача',part,next_offset:Math.min(offset+480,data.length),total:data.length});
  }};
  send('header',header);send('app',app);
  op.finish(op);
  emit({phase:'Проверка',next_offset:app.length,total:app.length});
  op.activate(op,inspected.package_id);
  emit({phase:'Перезапуск',next_offset:app.length,total:app.length});
  reboot(f);
  // The host test harness alone can inject a lost RAM slot after activation.
  if(failPoint==='missing-previous-slot')f.slots[1-f.d.running]=null;
  if(failPoint==='lost-ack')throw failure('Не удалось подтвердить результат','UNCONFIRMED');
  if(failPoint==='cut-switch')throw failure('Обрыв при переключении: требуется сверить status','INTERRUPTED');
  const health=failPoint==='health-frame-fail'?{...HEALTH,frame:false}:HEALTH;
  selfTest(f,health,1000);
  const terminal=status(f,{device_id:op.device_id,op_id:op.op_id,package_id:op.package_id});
  if(terminal.phase==='ROLLED_BACK'){
    const restored=f.slots[terminal.running];
    if(!restored||restored.state!=='VALID'||restored.seq!==11||restored.build!=='bbbbbbbbbbbbbbbbbbbbbbbb'||
       crypto.createHash('sha256').update(restored.data).digest('hex')!==restored.hash)
      throw failure('ROLLBACK_RESTORE_PROOF_MISMATCH','UNCONFIRMED');
    return {mode:'virtual-test',installAllowed:false,result:'Synthetic update rolled back after health failure',
      phase:'ROLLED_BACK',device_id:op.device_id,op_id:operationId,package_id:op.package_id,
      simulator_op_id:simulatorOpId,build_id:restored.build,version:restored.version,
      release_seq:restored.seq,slot:terminal.running,image_sha256:restored.hash};
  }
  if(failPoint==='rollback-recovery')throw failure('Не удалось подтвердить результат','UNCONFIRMED');
  if(failPoint==='substitute-device')f.d.device_id='00000000000000000000000000000000';
  let proof=resultProof(f,op,device,{device_id:expectedId,build_id:manifest.build_id,package_id:inspected.package_id,
    target:1-d.running,image_sha256:manifest.image_sha256,version:manifest.version,release_seq:manifest.release_seq});
  if(failPoint==='stale-status')throw failure('STALE_STATUS','UNCONFIRMED');
  if(statusOverride)proof={...proof,...statusOverride};
  if(proof.device_id!==expectedId||proof.op_id!==op.op_id||proof.package_id!==inspected.package_id||
      proof.build_id!==manifest.build_id||proof.image_sha256!==manifest.image_sha256)
    throw failure('Не удалось подтвердить результат','UNCONFIRMED');
  proof.op_id=operationId;proof.simulator_op_id=simulatorOpId;
  const entry={at:new Date().toISOString(),mode:'virtual-test',result:'CONFIRMED',...proof};
  if(operationRecordPath){
    const record=JSON.parse(fs.readFileSync(operationRecordPath,'utf8'));
    if(record.op_id!==operationId||record.simulator_op_id!==simulatorOpId||record.package_id!==crypto.createHash('sha256').update(bytes.subarray(0,10+bytes.readUInt16LE(8))).digest('hex')||record.device_id!==expectedId)
      throw failure('OPERATION_BINDING_MISMATCH','UNCONFIRMED');
    record.phase='CONFIRMED';record.progress=progress;record.result={...entry,op_id:operationId,simulator_op_id:simulatorOpId};
    record.device={version:proof.version,build_id:proof.build_id,release_seq:proof.release_seq,
      running:proof.slot,sha256:proof.image_sha256};record.updated_at=Date.now();
    const temp=operationRecordPath+'.commit-'+crypto.randomBytes(6).toString('hex');
    fs.writeFileSync(temp,JSON.stringify(record),{flag:'wx'});
    const check=JSON.parse(fs.readFileSync(temp,'utf8'));
    if(check.op_id!==operationId||check.simulator_op_id!==simulatorOpId||check.result?.package_id!==inspected.package_id||check.result?.op_id!==operationId)throw failure('RECORD_VERIFY_FAILED','UNCONFIRMED');
    for(let attempt=0;;attempt++){
      try{fs.renameSync(temp,operationRecordPath);break;}
      catch(error){
        if(process.platform!=='win32'||error.code!=='EPERM'||attempt>=4){try{fs.unlinkSync(temp);}catch{}throw error;}
        Atomics.wait(new Int32Array(new SharedArrayBuffer(4)),0,0,20*(attempt+1));
      }
    }
  }
  emit({phase:'Подтверждено',next_offset:app.length,total:app.length});
  return {mode:'virtual-test',installAllowed:false,result:'Виртуальная установка подтверждена',...proof,manifest,progress};
}
module.exports={run,virtualDevice,loadTrust,TEST_TRUST_ID};
