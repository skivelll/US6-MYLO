'use strict';
const rules = require('../../docs/contracts/M08-manifest.schema.json').properties;
const terminal = new Set(['CONFIRMED','ROLLED_BACK','REJECTED']);
const matches = (key, value) => typeof value === 'string' && new RegExp(rules[key].pattern).test(value);

// Service snapshots are chronological. Validate before reversing for display.
function presentHistory(status, studioVersion) {
  const base = {studioVersion:matches('version',studioVersion) ? studioVersion : null,
    physicalVersion:null, installAllowed:false, scope:'HOST_ONLY', rows:[], lastConfirmed:null};
  const invalid = error => ({...base,state:'INVALID',error});
  const source = Array.isArray(status) ? status : status?.history;
  if (!Array.isArray(source)) return invalid('BAD_HISTORY');
  const builds = new Set(), rows = [];
  let previous = 0;
  for (const item of source) {
    const {version,build_id,release_seq,image_sha256} = item ?? {};
    if (!matches('version',version) || !matches('build_id',build_id) || !matches('image_sha256',image_sha256) ||
        !Number.isSafeInteger(release_seq) || release_seq < rules.release_seq.minimum ||
        release_seq > rules.release_seq.maximum) return invalid('BAD_RECORD');
    if (builds.has(build_id)) return invalid('DUPLICATE_BUILD');
    if (release_seq <= previous) return invalid('NON_MONOTONIC');
    previous = release_seq;
    builds.add(build_id);
    const result = Object.hasOwn(item,'result') ? item.result : item.phase;
    const consistent = item.phase === undefined || item.phase === result;
    rows.push({version,build_id,release_seq,image_sha256,
      result:consistent && terminal.has(result) ? result : 'NOT CONFIRMED'});
  }
  rows.reverse();
  return {...base,state:rows.length ? 'HISTORY' : 'EMPTY',rows,
    lastConfirmed:rows.find(r=>r.result==='CONFIRMED') ?? null};
}
module.exports = {presentHistory};
