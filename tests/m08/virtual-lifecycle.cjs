'use strict';
const fs = require('node:fs');
const path = require('node:path');
const {createHash} = require('node:crypto');
const ota = require('../../simulator/m08_ota.cjs');
const {inspectPackage,syntheticTrust} = require('../../desktop/package-inspector.cjs');
const dir = path.resolve(__dirname,'../../build/codex/m083/vectors');
const sha = data => createHash('sha256').update(data).digest('hex');
const view = data => ({...data,installAllowed:false});

// A scenario owns one RAM device, one immutable vector and at most one activation.
function createScenario({mode='virtual-test',vector='valid.mylo-fw'}={}) {
  if (mode !== 'virtual-test') throw Error('BLOCKED');
  const cases = JSON.parse(fs.readFileSync(path.join(dir,'vectors.json'),'utf8'));
  const fixture = cases.find(t=>t.file===vector);
  if (!fixture || !/^[a-z0-9_-]+\.mylo-fw$/.test(vector)) throw Error('UNKNOWN_VECTOR');
  const {device,studio} = fixture;
  const bytes = fs.readFileSync(path.join(dir,vector));
  if (sha(bytes)!==fixture.sha256) throw Error('BAD_IMAGE');
  const report = inspectPackage(bytes,device,studio);
  if (!report.compatible) throw Error(report.errors[0].code);
  const {package_id,manifest} = report;
  if (package_id!==fixture.package_id) throw Error('BAD_SIGNATURE');
  const header_size = bytes.length-manifest.image_size;
  const {device_id,build_id,running} = device;
  const preview = Object.freeze(view({device_id,build_id,running,package_id}));
  const flash = ota.makeFlash(device);
  Object.assign(flash.gates,{usb:true,power:true,idle:true,space:true,compatibleSettings:true});
  function slot(i) {
    const s = flash.slots[i];
    if (!s) return null;
    return {version:s.version,build_id:s.build,release_seq:s.seq,image_sha256:sha(s.data),state:s.state};
  }
  const history = [{...slot(running),result:'CONFIRMED'}];
  let session, activated=false, uncertain=false, aborted=false;
  let recovery=null;
  function guard() {
    if (recovery) throw Error(recovery.phase);
    if (uncertain) throw Error('STATUS_ONLY');
    if (aborted) throw Error('ABORTED');
  }
  function writable() {
    guard();
    if (activated) throw Error('TOO_LATE');
    if (!session) throw Error('CONSENT_REQUIRED');
  }
  function begin(consent) {
    guard();
    if (session) throw Error(activated?'TOO_LATE':'BUSY');
    if (consent?.confirm!==true || !['device_id','build_id','running','package_id'].every(
        field=>consent[field]===preview[field])) throw Error('CONSENT_REQUIRED');
    session = ota.begin(flash,{device_id,build_id,running,package_id,header_size,confirm:true},syntheticTrust(),studio);
    return status();
  }
  function status() {
    if (recovery) return recovery;
    if (!session || aborted) return view({phase:aborted?'ABORTED':'IDLE'});
    const result = ota.status(flash,{device_id,op_id:session.op_id,package_id});
    if (result.phase==='REBOOTING') uncertain=false;
    const sent = result.next_offset + (result.part==='header' ? 0 : header_size);
    return view({...result,sent,total:bytes.length});
  }
  function chunk(offset) {
    writable();
    const {part,next_offset,sent} = status();
    const end = part==='header' ? header_size : bytes.length;
    // This command advances, never replays; adjacent chunks may have identical bytes.
    if (sent>=end || (offset!==undefined && offset!==next_offset)) {
      throw Object.assign(Error('WRONG_OFFSET'),{part,next_offset});
    }
    session.chunk(session,part,next_offset,bytes.subarray(sent,Math.min(sent+480,end)));
    return status();
  }
  function finish() {
    writable();
    session.finish(session);
    return status();
  }
  function cancel() {
    writable();
    session.abort(session);
    aborted=true;
    return status();
  }
  function activate({loseAck=false}={}) {
    writable();
    if (status().phase!=='VERIFIED') throw Error('NOT_VERIFIED');
    activated=true;
    uncertain=true;
    const ack = session.activate(session,package_id);
    if (loseAck) return view({phase:'UNKNOWN'});
    uncertain=false;
    return view(ack);
  }
  function reboot() {
    guard();
    if (!activated || status().phase!=='REBOOTING') throw Error('WRONG_PHASE');
    ota.reboot(flash);
    return status();
  }
  function health(frame,elapsedMs=1000) {
    guard();
    if (!activated || status().phase!=='PENDING_VERIFY') throw Error('WRONG_PHASE');
    try {
      ota.selfTest(flash,{psram:true,settings:true,display:true,touch:true,frame,loop:true,usb:true},elapsedMs);
    } catch (error) {
      if (error.message!=='RECOVERY_REQUIRED') throw error;
      // The simulator journal may still show PENDING_VERIFY. Never retry this trial.
      recovery = Object.freeze(view({phase:'RECOVERY_REQUIRED',confirmed:false}));
      return recovery;
    }
    const receipt = status();
    if (receipt.phase==='CONFIRMED') {
      const current = slot(receipt.running);
      if (receipt.running!==device.target || receipt.boot!==receipt.running || current.state!=='VALID' ||
          !['build_id','version','release_seq','image_sha256'].every(k=>current[k]===manifest[k])) {
        throw Error('RECOVERY_REQUIRED');
      }
      history.push({...current,result:'CONFIRMED'});
    }
    return receipt;
  }
  function snapshot() {
    if (uncertain) throw Error('STATUS_ONLY');
    return view({running:flash.d.running,boot:flash.d.boot,prior:slot(running),writes:flash.writes,
      selections:flash.selections,history:history.map(item=>({...item}))});
  }
  return Object.freeze({preview,begin,chunk,finish,cancel,activate,status,reboot,health,snapshot});
}
module.exports = {createScenario};
