'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const {inspectPackage,inspectFile} = require('../../desktop/package-inspector.cjs');
const dir = path.resolve(__dirname,'../../build/codex/m083/vectors');
const cases = require(path.join(dir,'vectors.json'));
const {device,studio} = cases[0];
const valid = fs.readFileSync(path.join(dir,'valid.mylo-fw'));

for (const t of cases) test(`inspection ${t.file} ${t.expected}`, () => {
  const bytes = fs.readFileSync(path.join(dir,t.file));
  const report = inspectPackage(bytes,t.device,t.studio);
  assert.equal(report.installAllowed,false);
  assert.equal(report.compatible,t.expected==='OK');
  if (report.compatible) {
    assert.equal(report.package_id,t.package_id);
    assert.equal(report.manifest.release_seq,11);
    assert.deepEqual(report.errors,[]);
  } else {
    assert.equal(report.errors[0].code,t.expected);
    assert.ok(report.errors[0].message.length > 10);
    assert.equal(report.manifest,null);
  }
});

test('selection validates name and byte limit before reading; progress reaches checked only on success', async () => {
  for (const [name,size,code] of [['a.bin',300,'EXTENSION'],['a.mylo-fw',0,'BAD_IMAGE'],
      ['a.mylo-fw',6557781,'TOO_LARGE'],['a.mylo-fw',NaN,'BAD_IMAGE']]) {
    let read = false;
    const report = await inspectFile({name,size,arrayBuffer(){read=true;}},device,studio);
    assert.equal(report.errors[0].code,code);
    assert.equal(read,false);
    assert.equal(report.installAllowed,false);
  }
  const events = [];
  const report = await inspectFile(new File([valid],'пример.mylo-fw'),device,studio,e=>events.push(e.stage));
  assert.deepEqual(events,['SELECTED','READING','CHECKING','CHECKED']);
  assert.equal(report.compatible,true);
  assert.equal(report.installAllowed,false);
});

test('malformed JSON, changed file, I/O failure and injected trust all fail closed', async () => {
  const broken = Buffer.from(valid);
  broken[10]=0;
  assert.equal(inspectPackage(broken,device,studio).errors[0].code,'BAD_IMAGE');
  for (const arrayBuffer of [()=>new ArrayBuffer(1),()=>{throw Error('private path');}]) {
    const r = await inspectFile({name:'file.mylo-fw',size:valid.length,arrayBuffer},device,studio);
    assert.equal(r.errors[0].code,'IO_ERROR');
    assert.equal(r.stage,'REJECTED');
  }
  const foreign = fs.readFileSync(path.resolve(dir,'../../m081/valid.mylo-fw'));
  const key = require('node:crypto').createPublicKey(fs.readFileSync(path.resolve(dir,'../../m081/test-only.pem')));
  const trust = new Map([['test-only',key]]);
  assert.equal(inspectPackage(foreign,{...device,trust},studio,trust).errors[0].code,'BAD_SIGNATURE');
});

test('production file selection makes no API request and has no release roots', async t => {
  const request = t.mock.method(globalThis,'fetch',()=>{throw Error('unexpected API');});
  const report = await inspectFile(new File([valid],'valid.mylo-fw'),{...device,mode:'production'},studio);
  assert.equal(report.installAllowed,false);
  assert.equal(report.compatible,false);
  assert.equal(request.mock.callCount(),0);
});
