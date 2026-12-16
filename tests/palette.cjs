/* Run after python tools/run.py test recipes */
const {execFileSync}=require('node:child_process');
const {pixels}=require('../web/app.js');
const assert=require('node:assert/strict');
const cpp=execFileSync(process.platform==='win32'?'build/recipes_tests.exe':'build/recipes_tests',['palette'],{encoding:'utf8'}).trim().split(/\s+/).map(Number);
const rgb=n=>[Math.round((n>>11)*255/31),Math.round(((n>>5)&63)*255/63),Math.round((n&31)*255/31)];
let index=0,total=0,max=0;
for(let base=0;base<6;base++)for(let n=0;n<65536;n+=17){
 const web=new Uint8ClampedArray([...rgb(n),255]);
 pixels(web,base,[-8,16,18,23]);
 rgb(cpp[index++]).forEach((x,k)=>{const delta=Math.abs(x-web[k]);total+=delta;max=Math.max(max,delta)});
}
assert.equal(index,cpp.length);
console.log({samples:index,mean:total/index/3,max});
assert(max<=8);
