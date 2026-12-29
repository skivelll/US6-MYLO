'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const {createScenario} = require('./virtual-lifecycle.cjs');
const {presentHistory} = require('./version-history.cjs');
const ota = require('../../simulator/m08_ota.cjs');
const consent = s => ({...s.preview,confirm:true});
function ready(s) {
  s.begin(consent(s));
  let step;
  do { step = s.chunk(); } while (step.sent < step.total);
  assert.equal(s.finish().phase,'VERIFIED');
}

test('strict consent bound to preview; production and rejected vectors cannot enter RAM transfer', () => {
  assert.throws(()=>createScenario({mode:'production'}),/BLOCKED/);
  assert.throws(()=>createScenario({vector:'payload.mylo-fw'}),/BAD_IMAGE/);
  const s = createScenario();
  const before = s.snapshot();
  for (const bad of [null,true,{confirm:true},{...consent(s),confirm:1},{...consent(s),running:1},
    {...consent(s),device_id:'other'},{...consent(s),package_id:'other'},{...consent(s),build_id:'other'}]) {
    assert.throws(()=>s.begin(bad),/CONSENT/);
    assert.deepEqual(s.snapshot(),before);
  }
});

test('wrong offset has no effect; progress and cancellation preserve prior slot and history', () => {
  for (const stage of ['header','app','verified']) {
    const s = createScenario(), before = s.snapshot();
    s.begin(consent(s));
    const status = s.status();
    assert.throws(()=>s.chunk(1),{message:'WRONG_OFFSET',next_offset:0});
    assert.deepEqual(s.status(),status);
    let prev=0;
    for (;;) {
      const p = s.chunk();
      assert.ok(p.sent>prev && p.sent-prev<=480 && p.sent<=p.total);
      prev=p.sent;
      if (stage==='header' || (stage==='app' && s.snapshot().writes>0)) break;
      if (p.sent===p.total) { s.finish(); break; }
    }
    assert.equal(s.cancel().phase,'ABORTED');
    assert.throws(()=>s.activate());
    assert.equal(s.snapshot().selections,0);
    assert.deepEqual(s.snapshot().prior,before.prior);
    assert.deepEqual(s.snapshot().history,before.history);
  }
});

for (const vector of ['valid.mylo-fw','reverse.mylo-fw']) {
  test(`lost ACK, status only, single boot selection and confirmation: ${vector}`, () => {
    const s = createScenario({vector}), before = s.snapshot();
    ready(s);
    assert.equal(s.activate({loseAck:true}).phase,'UNKNOWN');
    for (const attempt of [()=>s.activate(),()=>s.chunk(),()=>s.cancel(),()=>s.finish(),
      ()=>s.begin(consent(s)),()=>s.reboot(),()=>s.health(true)]) assert.throws(attempt,/STATUS_ONLY/);
    assert.equal(s.status().phase,'REBOOTING');
    assert.equal(s.status().phase,'REBOOTING');
    assert.throws(()=>s.activate(),/TOO_LATE/);
    assert.equal(s.reboot().phase,'PENDING_VERIFY');
    assert.deepEqual(s.snapshot().history,before.history);
    assert.equal(s.health(true).phase,'CONFIRMED');
    assert.equal(s.status().running,1-before.running);
    assert.equal(s.snapshot().selections,1);
    assert.equal(s.snapshot().installAllowed,false);
    assert.deepEqual(s.snapshot().prior,before.prior);
    assert.equal(presentHistory(s.snapshot()).lastConfirmed.release_seq,11);
    assert.throws(()=>s.activate(),/TOO_LATE/);
  });
}

test('equal adjacent app blocks cannot mask a stale requested offset', () => {
  const s = createScenario({vector:'slot-limit.mylo-fw'});
  s.begin(consent(s));
  while (s.status().part==='header') s.chunk();
  s.chunk();
  s.chunk();
  const before = s.snapshot();
  assert.throws(()=>s.chunk(480),{message:'WRONG_OFFSET',next_offset:960});
  assert.deepEqual(s.snapshot(),before);
  s.cancel();
});

test('missing prior RAM slot during failed trial locks recovery after lost ACK', t => {
  // Spies call the real simulator. Only the test can remove a slot.
  const make = t.mock.method(ota,'makeFlash');
  const check = t.mock.method(ota,'selfTest');
  for (const vector of ['valid.mylo-fw','reverse.mylo-fw']) {
    const s = createScenario({vector});
    const flash = make.mock.calls.at(-1).result;
    const before = s.snapshot();
    ready(s);
    assert.equal(s.activate({loseAck:true}).phase,'UNKNOWN');
    assert.throws(()=>s.reboot(),/STATUS_ONLY/);
    assert.equal(s.status().phase,'REBOOTING');
    assert.equal(s.reboot().phase,'PENDING_VERIFY');
    flash.slots[before.running] = null;
    const writes = flash.writes;
    const failure = s.health(false);
    assert.equal(check.mock.calls.at(-1).error.message,'RECOVERY_REQUIRED');
    assert.equal(failure.phase,'RECOVERY_REQUIRED');
    assert.equal(failure.installAllowed,false);
    assert.equal(failure.confirmed,false);
    for (const attempt of [()=>s.activate(),()=>s.begin(consent(s)),()=>s.chunk(),()=>s.finish(),
      ()=>s.reboot(),()=>s.health(true),()=>s.cancel()]) {
      assert.deepEqual(s.status(),failure);
      assert.throws(attempt,/RECOVERY_REQUIRED/);
    }
    const after = s.snapshot();
    assert.equal(after.prior,null);
    assert.equal(after.installAllowed,false);
    assert.deepEqual(after.history,before.history);
    assert.equal(after.writes,writes);
    assert.equal(after.selections,1);
    assert.equal(after.running,1-before.running);
    assert.equal(after.boot,after.running);
    assert.equal(flash.d.confirmed,false);
    assert.equal(flash.slots[after.running].state,'PENDING_VERIFY');
  }
});

test('failed frame or expired health window restores confirmed slot with identical history', () => {
  for (const args of [[false,10],[true,30000],[undefined,10]]) {
    const s = createScenario(), before = s.snapshot();
    ready(s);
    assert.equal(s.activate().phase,'REBOOTING');
    assert.throws(()=>s.cancel(),/TOO_LATE/);
    s.reboot();
    assert.equal(s.health(...args).phase,'ROLLED_BACK');
    assert.throws(()=>s.activate(),/TOO_LATE/);
    const after = s.snapshot();
    assert.equal(after.running,before.running);
    assert.equal(after.boot,before.boot);
    assert.deepEqual(after.prior,before.prior);
    assert.deepEqual(after.history,before.history);
    assert.equal(s.status().phase,'ROLLED_BACK');
    assert.equal(after.selections,1);
  }
});
