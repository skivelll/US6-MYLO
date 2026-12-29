'use strict';
const assert = require('node:assert/strict');
const diagnostic = require('../web/debugging-mobile.js');
const {FetchAdapter} = require('../web/debugging-mobile-fetch-adapter.js');

function makeAdapter(photos) {
  const calls = [];
  const fetch = async (url, options) => {
    calls.push({url, options});
    if (url.endsWith('/api/state')) return {ok:true, status:200, json:async()=>({photos, recipes:[], settings:{}})};
    if (url.includes('/api/thumb/') || url.includes('/api/photo/')) return {ok:true, status:200, blob:async()=>({size:64,type:'image/jpeg'})};
    throw new Error('Unexpected route: ' + url);
  };
  return {adapter:new FetchAdapter({origin:'http://camera.test',baseUrl:'/s7/debugging-mobile/'.replace(/debugging-mobile\/$/,''),fetch}),calls};
}

async function runOne(adapter, stepId) {
  const runner = new diagnostic.Runner({adapter});
  await runner.run(stepId);
  return runner.steps.find(step=>step.id===stepId);
}

(async()=>{
  const photo = {name:'MYLO_000001.JPG',size:64};
  const real = makeAdapter([photo]);
  const processed = await runOne(real.adapter,'processed.read');
  assert.equal(processed.status,'blocked');
  assert.equal(processed.error_code,'PROCESSED_ROUTE_UNAVAILABLE');
  const integrity = await runOne(real.adapter,'integrity.read');
  assert.equal(integrity.status,'blocked');
  assert.equal(integrity.error_code,'SHA_NOT_VERIFIED');
  assert.notEqual(integrity.status,'passed');
  const speed = await runOne(real.adapter,'speed.read');
  assert.equal(speed.status,'blocked');
  assert.equal(speed.error_code,'HARDWARE_SPEED_UNAVAILABLE');
  assert.equal(real.calls.some(call=>call.options.method!=='GET'),false);
  assert.equal(real.calls.every(call=>call.options.credentials==='same-origin'&&call.options.cache==='no-store'),true);

  const empty = makeAdapter([]);
  for (const id of ['gallery.large','thumbnails.read','requests.sequential']) {
    const step = await runOne(empty.adapter,id);
    assert.equal(step.status,'blocked',id);
    assert.equal(step.error_code,'NO_PHOTOS');
  }
  for (const id of ['thumbnails.read','original.read','processed.read','requests.sequential']) {
    const read = async item => item.id === 2 ? {blocked:true,reason:'SECOND_BLOCKED'} : {id:1,bytes:64};
    const mixed = {catalog:()=>({items:[{id:1},{id:2}]}),thumbnail:read,original:read,processed:read};
    assert.equal((await runOne(mixed,id)).error_code,'SECOND_BLOCKED',id);
  }
  const original = await runOne(empty.adapter,'original.read');
  assert.equal(original.status,'blocked');
  assert.equal(original.error_code,'NO_PHOTOS');
  const emptyIntegrity = await runOne(empty.adapter,'integrity.read');
  assert.equal(emptyIntegrity.status,'blocked');
  assert.equal(emptyIntegrity.error_code,'NO_PHOTOS');
  const emptyCatalog = await runOne(empty.adapter,'catalog.read');
  assert.equal(emptyCatalog.status,'passed');
  assert.equal(emptyCatalog.evidence_data.count,0);
  const emptyProcessed = await runOne(empty.adapter,'processed.read');
  assert.equal(emptyProcessed.status,'blocked');
  assert.equal(emptyProcessed.error_code,'NO_PHOTOS');

  const speedMustBeDeviceOnly = Object.create(real.adapter);
  speedMustBeDeviceOnly.original = async()=>({bytes:64,source:'synthetic',duration_ms:0,item_count:1});
  const rejectedSpeed = await runOne(speedMustBeDeviceOnly,'speed.read');
  assert.equal(rejectedSpeed.status,'blocked');
  assert.equal(rejectedSpeed.error_code,'HARDWARE_SPEED_UNAVAILABLE');

  const validIntegrityAdapter = Object.create(real.adapter);
  validIntegrityAdapter.original = async()=>({checked:true,valid:true,hash_reference_available:true,sha256:'a'.repeat(64)});
  validIntegrityAdapter.catalog = async()=>({count:1,items:[photo]});
  const validIntegrity = await runOne(validIntegrityAdapter,'integrity.read');
  assert.equal(validIntegrity.status,'passed');
  assert.equal(validIntegrity.evidence_data.checked,true);
  assert.equal(validIntegrity.evidence_data.valid,true);

  const nestedBlockedAdapter = Object.create(real.adapter);
  nestedBlockedAdapter.processed = async()=>({blocked:true,reason:'NESTED_BLOCK'});
  const nestedBlocked = await runOne(nestedBlockedAdapter,'processed.read');
  assert.equal(nestedBlocked.status,'blocked');
  assert.equal(nestedBlocked.error_code,'NESTED_BLOCK');
  console.log('PASS mobile return regression: blocked propagation, verified SHA only, no synthetic speed PASS, empty catalog and valid SHA control');
})().catch(error=>{console.error(error.stack||error);process.exitCode=1;});
