'use strict';
const fs=require('node:fs');
const {run}=require('./m08_host.cjs');
const [configPath,resultPath]=process.argv.slice(2);
if(!configPath||!resultPath)process.exit(64);
try{
  const cfg=JSON.parse(fs.readFileSync(configPath,'utf8'));
  if(!/^[0-9a-f]{32}$/.test(cfg.operationId||''))throw new Error('BAD_OPERATION_ID');
  const result=run(cfg);
  if(result.op_id!==cfg.operationId)throw new Error('OPERATION_ID_MISMATCH');
  fs.writeFileSync(resultPath,JSON.stringify({ok:true,result}));
}catch(e){
  const phase=e.message==='RECOVERY_REQUIRED'?'RECOVERY_REQUIRED':e.phase||'FAILED';
  fs.writeFileSync(resultPath,JSON.stringify({ok:false,error:e.message,phase}));
  process.exitCode=1;
}
