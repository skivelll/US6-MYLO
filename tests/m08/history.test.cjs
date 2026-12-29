'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const {presentHistory} = require('./version-history.cjs');
const {execFileSync} = require('node:child_process');
const row = (n, result) => ({version:'1.0.0', build_id:String(n).padStart(24,'0'),
  release_seq:n, image_sha256:'a'.repeat(64), result});

test('empty and virtual results never identify a physical version', () => {
  assert.equal(presentHistory({history:[]}).state,'EMPTY');
  const source = {installAllowed:false, history:[row(1,'CONFIRMED'),row(2,'REJECTED'),
    row(3,'ROLLED_BACK'),row(4,'REBOOTING')]};
  const saved = JSON.stringify(source);
  const view = presentHistory(source,'1.2.3');
  assert.deepEqual(view.rows.map(x=>x.result),['NOT CONFIRMED','ROLLED_BACK','REJECTED','CONFIRMED']);
  assert.equal(view.lastConfirmed.release_seq,1);
  assert.equal(view.physicalVersion,null);
  assert.equal(view.installAllowed,false);
  assert.equal(view.studioVersion,'1.2.3');
  assert.equal(JSON.stringify(source),saved);
});

test('invalid sequence, duplicate builds and malformed snapshots fail closed before ordering', () => {
  const first = row(2,'CONFIRMED');
  for (const next of [null, {...first,release_seq:3}, ...[1,2,0,-1,3.5,'3',true,4294967296,null].map(
    release_seq=>({...row(3,'CONFIRMED'),release_seq}))]) {
    const view = presentHistory({history:[first,next]});
    assert.equal(view.state,'INVALID');
    assert.equal(view.lastConfirmed,null);
  }
  assert.equal(presentHistory({history:{}}).state,'INVALID');
});

test('M08Service reopen preserves the same virtual history and presenter output', () => {
  const script = `
import sys, json, tempfile
from pathlib import Path
root = Path.cwd().parent
sys.path.insert(0, str(root/'desktop'))
from m08_service import M08Service
with tempfile.TemporaryDirectory(dir=Path.cwd()) as data:
    service = M08Service(data, root)
    service.mode = 'virtual-test'
    service._append_history(json.load(sys.stdin))
    before = service.status()
    reopened = M08Service(data, root)
    reopened.mode = 'virtual-test'
    print(json.dumps([before, reopened.status()]))`;
  const {result,...record} = row(11,'CONFIRMED');
  const [before,after] = JSON.parse(execFileSync('python',['-B','-c',script],{
    cwd:require('node:path').resolve(__dirname,'..'),input:JSON.stringify({...record,phase:result})}));
  assert.deepEqual(presentHistory(before),presentHistory(after));
  assert.equal(presentHistory(after).lastConfirmed.release_seq,11);
});
