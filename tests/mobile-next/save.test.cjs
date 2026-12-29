const assert=require('node:assert/strict');
const {MobileStudio}=require('../../web/mobile-next/mobile-next');
const {SyntheticAdapter}=require('../../web/mobile-next/mobile-next-adapter');
(async()=>{
  const adapter=new SyntheticAdapter({saveMode:'ambiguous'});
  const s=new MobileStudio({adapter});
  await s.load();s.openEditor('p-1');s.rotate(90);
  const first=s.save();
  await assert.rejects(s.save(),/заблокирована/);
  await first;
  const pending=s.pending;
  const read=adapter.readBack.bind(adapter);
  adapter.completePending();
  const cases={
    flag:r=>delete r.receipt,
    offline:()=>{throw Error('offline')},
    source:r=>r.state.source_id='other',mount:r=>r.state.mount_id='other',
    duplicate:r=>r.state.photos.push(r.state.photos[0]),
    stale:(r,p)=>p.revision=r.receipt.revision=pending.base_revision,
    wrongRevision:(r,p)=>p.revision='other',wrongOp:(r,p)=>p.operation_id='other',
    unedited:(r,p)=>p.edited=false,rotation:(r,p)=>p.edit.rotation=0,
    preset:r=>r.receipt.edit.preset='other'
  };
  for(const field of ['source_id','mount_id','operation_id','photo_id','base_revision'])
    cases[field]=r=>r.receipt[field]='other';
  for(const [key,change] of Object.entries(cases)){
    adapter.readBack=async op=>{const r=await read(op);change(r,r.state.photos[0]);return r};
    assert.equal((await s.readBack()).status,'ambiguous',key);
    assert.equal(s.pending,pending);await assert.rejects(s.save(),/заблокирована/);
  }
  adapter.readBack=read;
  const snapshot=adapter.state.mount_id;
  adapter.state.mount_id='other';await s.load();adapter.state.mount_id=snapshot;
  assert.equal((await s.readBack()).status,'ambiguous','current mount differs');
  await s.load();s.openEditor('p-1');
  assert.equal((await s.readBack()).status,'confirmed');
  await assert.rejects(s.save(),/заблокирована/);
  assert.equal(adapter.saveCalls,1);
  console.log('PASS double send,',Object.keys(cases).length,'negative proofs, mount change, verified result, duplicate guard');
})().catch(e=>{console.error(e);process.exitCode=1});
