// Offline reference only. No transports, release keys or activation.
'use strict';
const crypto = require('node:crypto');
const schema = require('../docs/contracts/M08-manifest.schema.json');
const rules = schema.properties;
const SLOT = rules.image_size.maximum;
const sha = b => crypto.createHash('sha256').update(b).digest();
const hex = b => sha(b).toString('hex');
function requireThat(ok, code = 'NOT_COMPATIBLE') {
  if (!ok) throw new Error(code);
}
function matches(v, r) {
  if ('const' in r) return v === r.const;
  if (r.type === 'integer') return Number.isInteger(v) && v >= r.minimum && v <= r.maximum;
  return r.type === 'string' && typeof v === 'string' && new RegExp(r.pattern, 'u').test(v)
    && (!r.maxLength || [...v].length <= r.maxLength);
}
function manifest(bytes) {
  let m;
  try { m = JSON.parse(bytes.toString('utf8')); } catch { throw new Error('BAD_IMAGE'); }
  requireThat(m && typeof m === 'object' && !Array.isArray(m), 'BAD_IMAGE');
  // The wire grammar is narrower than JSON Schema. Rebuild in fixed order
  // to reject duplicate/unknown keys, alternate escapes and invalid UTF-8.
  const canonical = {};
  for (const k of schema.required) {
    requireThat(Object.hasOwn(m,k), 'BAD_IMAGE');
    if (k === 'image_size' && m[k] > SLOT) throw new Error('TOO_LARGE');
    requireThat(matches(m[k],rules[k]), k === 'image_size' ? 'BAD_IMAGE' : 'NOT_COMPATIBLE');
    canonical[k] = m[k];
  }
  requireThat(Buffer.from(JSON.stringify(canonical)).equals(bytes), 'BAD_IMAGE');
  requireThat(m.settings_read_min <= m.settings_read_max);
  return m;
}
function inspectApp(b,m,rev) {
  const check = ok => requireThat(ok,'BAD_IMAGE');
  check(b.length >= 288 && hex(b) === m.image_sha256);
  check(b[0] === 0xe9 && b[1] >= 1 && b[1] <= 16 && b[23] === 1);
  requireThat(b.readUInt16LE(12) === 9 && (b[3] >> 4) === 4);
  const min = b.readUInt16LE(15), max = b.readUInt16LE(17);
  requireThat(Number.isInteger(rev) && rev >= min && rev <= max && rev < 65535);
  let pos = 24, sum = 0xef;
  for (let n=0; n<b[1]; ++n) {
    check(pos+8 <= b.length);
    const len = b.readUInt32LE(pos+4);
    pos += 8;
    check(len%4 === 0 && pos+len <= b.length && (n || len>=256));
    for (const byte of b.subarray(pos,pos+len)) sum ^= byte;
    pos += len;
  }
  const end = (pos+16)&~15;
  check(end+32 === b.length && b[end-1] === sum && sha(b.subarray(0,end)).equals(b.subarray(end)));
  check(b.readUInt32LE(32) === 0xabcd5432);
  requireThat(b.readUInt32LE(36) === 0);
  const field = (offset,s) => b.subarray(offset,offset+32).equals(Buffer.from(s.padEnd(32,'\0')));
  requireThat(field(48,m.build_id) && field(80,'US6-MYLO') && field(144,'v4.4.6-dirty'));
}
function version(s) {
  requireThat(matches(s,rules.version));
  return s.split('.').reduce((a,v)=>a*10000+Number(v),0);
}
function inspectEnvelope(pkg,trust,d,expectedId,studio,headerOnly) {
  requireThat(Buffer.isBuffer(pkg) && pkg.length>=12 && pkg.subarray(0,8).equals(Buffer.from('MYLOFW01')), 'BAD_IMAGE');
  requireThat(pkg.length<=SLOT+4180,'TOO_LARGE');
  const n=pkg.readUInt16LE(8), end=10+n;
  requireThat(n>0 && n<=4096 && end+2<=pkg.length,'BAD_IMAGE');
  const size=pkg.readUInt16LE(end), start=end+2+size;
  requireThat(size>=8 && size<=72 && start<=pkg.length,'BAD_SIGNATURE');
  const m=manifest(pkg.subarray(10,end)), body=pkg.subarray(0,end);
  const key=trust.get(m.key_id);
  requireThat(key?.type==='public' && key.asymmetricKeyType==='ec' &&
    key.asymmetricKeyDetails.namedCurve==='prime256v1' &&
    crypto.verify('sha256',body,key,pkg.subarray(end+2,start)),'BAD_SIGNATURE');
  requireThat(pkg.length===start+(headerOnly?0:m.image_size),'BAD_IMAGE');
  requireThat(d?.update_api===1,'UNSUPPORTED');
  requireThat(typeof expectedId==='string' && expectedId.length && d.device_id===expectedId,'WRONG_DEVICE');
  for (const k of ['product','chip','board_id','channel','layout_sha256','bootloader_sha256'])
    requireThat(d[k]===m[k]);
  requireThat(version(studio)>=version(m.min_studio) && d.slot_bytes===SLOT && d.flash_bytes===16777216);
  requireThat(matches(d.settings,rules.settings_read_min) && d.settings>=m.settings_read_min && d.settings<=m.settings_read_max);
  requireThat(matches(d.release_seq,rules.release_seq) && matches(d.build_id,rules.build_id)
    && matches(d.version,rules.version));
  requireThat(m.release_seq>d.release_seq && m.build_id!==d.build_id,'DOWNGRADE');
  if (!headerOnly) inspectApp(pkg.subarray(start),m,d.chip_rev);
  requireThat([0,1].includes(d.running) && d.boot===d.running && d.target===1-d.running &&
    d.confirmed===true && d.rollback===true,'NO_ROLLBACK');
  const info={package_id:hex(body),manifest:m,installAllowed:false};
  return headerOnly ? {...info,headerOnly:true} : {...info,compatible:true};
}
function inspect(pkg,trust,d,expectedId,studio) {
  return inspectEnvelope(pkg,trust,d,expectedId,studio,false);
}
function inspectHeader(header,trust,d,expectedId,studio) {
  return inspectEnvelope(header,trust,d,expectedId,studio,true);
}
module.exports={inspect,inspectHeader};
