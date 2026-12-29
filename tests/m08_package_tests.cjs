'use strict';
const assert=require('node:assert/strict');
const crypto=require('node:crypto');
const fs=require('node:fs');
const path=require('node:path');
const {inspect}=require('../tools/m08_package.cjs');
const rules=require('../docs/contracts/M08-manifest.schema.json').properties;
const hash=b=>crypto.createHash('sha256').update(b).digest();
if(process.argv[2]==='--replay'){
  const dir=process.argv[3];
  const read=name=>fs.readFileSync(path.join(dir,name));
  const keys=new Map(['test-only','other-test'].map(id=>[id,crypto.createPublicKey(read(id+'.pem'))]));
  const cases=JSON.parse(read('vectors.json'));
  assert.ok(cases.length>0);
  for(const t of cases){
    assert.match(t.file,/^[a-z0-9_-]+\.mylo-fw$/);
    const bytes=read(t.file);
    assert.equal(hash(bytes).toString('hex'),t.sha256);
    const check=()=>inspect(bytes,keys,t.device,t.expectedId,t.studio);
    if(t.expected==='OK'){
      const result=check();
      assert.equal(result.package_id,t.package_id);
      assert.equal(result.installAllowed,false);
    }else assert.throws(check,{message:t.expected});
  }
  console.log(cases.length,'replay PASS');
  process.exit(0);
}
const {privateKey,publicKey}=crypto.generateKeyPairSync('ec',{namedCurve:'prime256v1'});
const trust=new Map([['test-only',publicKey]]);
const id='synthetic-camera';
const device={device_id:id,version:'1.0.0',update_api:1,product:rules.product.const,board_id:rules.board_id.const,
  chip:'ESP32-S3',channel:'mylo',layout_sha256:rules.layout_sha256.const,bootloader_sha256:rules.bootloader_sha256.const,
  slot_bytes:6553600,flash_bytes:16777216,chip_rev:1,settings:2,release_seq:10,build_id:'a'.repeat(24),
  running:0,boot:0,target:1,confirmed:true,rollback:true};
const build='b'.repeat(24);
function image(size=336,edit=()=>{}) {
  // Deliberately non-bootable. One descriptor segment, no executable code.
  const b=Buffer.alloc(size);
  b[0]=0xe9;b[1]=1;b[3]=0x4f;b[12]=9;b[17]=10;b[23]=1;
  b.writeUInt32LE(size-80,28);b.writeUInt32LE(0xabcd5432,32);
  b.write(build,48);b.write('US6-MYLO',80);b.write('v4.4.6-dirty',144);
  edit(b);
  let sum=0xef;
  for(const v of b.subarray(32,size-48))sum^=v;
  b[size-33]=sum; hash(b.subarray(0,-32)).copy(b,size-32);
  return b;
}
const le=n=>{const b=Buffer.alloc(2);b.writeUInt16LE(n);return b;};
function pack(change={},b=image(),transform=s=>s){
  const m={schema:1,product:device.product,board_id:device.board_id,chip:device.chip,channel:'mylo',
    version:'1.1.0',build_id:build,release_seq:11,min_studio:'1.0.0',update_api:1,
    layout_sha256:device.layout_sha256,bootloader_sha256:device.bootloader_sha256,
    image_size:b.length,image_sha256:hash(b).toString('hex'),settings_read_min:1,settings_read_max:2,
    key_id:'test-only',notes:'Макет MYLO. Только проверка.',...change};
  const json=Buffer.from(transform(JSON.stringify(m)));
  const body=Buffer.concat([Buffer.from('MYLOFW01'),le(json.length),json]);
  const sig=crypto.sign('sha256',body,privateKey);
  return Buffer.concat([body,le(sig.length),sig,b]);
}
const pkg=pack();
const out=process.argv[2];
const vectors=[];
if(out){
  fs.mkdirSync(out,{recursive:false});
  fs.writeFileSync(path.join(out,'test-only.pem'),publicKey.export({type:'spki',format:'pem'}));
}
function run(name,expected,b=pkg,delta={},studio='1.0.0'){
  const d={...device,...delta};
  let result;
  try{result=inspect(b,trust,d,id,studio);}catch(e){assert.equal(e.message,expected,name);}
  if(expected==='OK'){
    assert.equal(result?.compatible,true,name);assert.equal(result.installAllowed,false);
    assert.equal(result.package_id,hash(b.subarray(0,10+b.readUInt16LE(8))).toString('hex'));
  }else assert.equal(result,undefined,name);
  const file=name+'.mylo-fw';
  if(out)fs.writeFileSync(path.join(out,file),b);
  vectors.push({file,expected,device:d,studio,expectedId:id,sha256:hash(b).toString('hex'),package_id:result?.package_id});
}
const bad='BAD_IMAGE',no='NOT_COMPATIBLE',sig='BAD_SIGNATURE';
run('valid','OK');run('reverse','OK',pkg,{running:1,boot:1,target:0});
run('slot-limit','OK',pack({},image(6553600)));
run('too-large','TOO_LARGE',pack({image_size:6553601}));
run('empty',bad,pack({},Buffer.alloc(0)));
run('extra',bad,Buffer.concat([pkg,Buffer.of(0)]));
run('missing',bad,pkg.subarray(0,-1));
for(const [name,offset,code] of [['magic',0,bad],['notes',pkg.indexOf('MYLO. '),sig],['signature',12+pkg.readUInt16LE(8),sig],['payload',pkg.length-2,bad]]){
  const x=Buffer.from(pkg);x[offset]^=1;run(name,code,x);
}
run('unknown-key',sig,pack({key_id:'other'}));
trust.set('other-test',crypto.generateKeyPairSync('ec',{namedCurve:'prime256v1'}).publicKey);
if(out)fs.writeFileSync(path.join(out,'other-test.pem'),trust.get('other-test').export({type:'spki',format:'pem'}));
run('foreign-key',sig,pack({key_id:'other-test'}));
run('duplicate',bad,pack({},image(),s=>s.replace('{','{"schema":1,')));
run('bom',bad,pack({},image(),s=>'\ufeff'+s));
run('unknown-field',bad,pack({extra:true}));
run('manifest-limit',bad,pack({},image(),s=>s.padEnd(4097)));
run('bad-size',bad,pack({image_size:1.5}));
run('settings-range',no,pack({settings_read_min:3}));
run('diagnostics',no,pack({channel:'diagnostics'}));
run('downgrade','DOWNGRADE',pack({release_seq:9}));
run('repeat','DOWNGRADE',pkg,{release_seq:11});
run('build-repeat','DOWNGRADE',pkg,{build_id:build});
run('studio',no,pkg,{},'0.9.99');
run('legacy','UNSUPPORTED',pkg,{update_api:0});
run('swapped','WRONG_DEVICE',pkg,{device_id:'other'});
for(const k of ['chip','board_id','channel','layout_sha256','bootloader_sha256','flash_bytes','settings','chip_rev','slot_bytes'])
  run('wrong-'+k,no,pkg,{[k]:k==='chip_rev'?11:null});
for(const k of ['rollback','confirmed','boot','target'])
  run('unsafe-'+k,'NO_ROLLBACK',pkg,{[k]:null});
for(const [k,offset] of [['chip',12],['project',80],['sdk',144],['build',48],['descriptor',32],['length',30],['segments',1]])
  run('image-'+k,offset===32||offset===30||offset===1?bad:no,pack({},image(336,b=>{b[offset]^=1;})));
run('secure-version',no,pack({},image(336,b=>{b[36]=1;})));
run('old-image-format',no,pack({},image(336,b=>{b.fill(0,80,112);b.write('arduino-lib-builder',80);})));
const damaged=image();damaged[335]^=1;
run('inner-digest',bad,pack({},damaged));
run('bad-utf8',bad,pack({},image(),s=>{const x=Buffer.from(s);x[x.indexOf('MYLO. ')]=255;return x;}));
if(out)fs.writeFileSync(path.join(out,'vectors.json'),JSON.stringify(vectors,null,2));
console.log(vectors.length,'PASS');
