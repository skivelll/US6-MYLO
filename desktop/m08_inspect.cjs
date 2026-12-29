'use strict';
const {inspectPackage}=require('./package-inspector.cjs');
const device=JSON.parse(process.argv[2]);
const bytes=require('node:fs').readFileSync(0);
const report=inspectPackage(bytes,device,'1.0.0');
// Do not expose package notes or arbitrary manifest text to Studio.
if(report.manifest){
  const {version,build_id,release_seq}=report.manifest;
  report.manifest={version,build_id,release_seq};
}
process.stdout.write(JSON.stringify(report));
