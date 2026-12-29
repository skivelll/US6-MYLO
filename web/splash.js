(()=>{
'use strict';
const host=document.getElementById('splash');
if(!host)return;
host.innerHTML='<style>'+
'#splash{margin:20px 0;min-width:0}#splash .sgrid{display:grid;grid-template-columns:minmax(300px, .9fr) 1.1fr;gap:24px;align-items:start;max-width:1120px;margin:auto}'+
'#splash .sframe{display:grid;justify-items:center;background:#f4e6d8;border-radius:16px;padding:26px 8px 18px;gap:14px}'+
'#splash .sdisplay{position:sticky;top:10px}#splash canvas{border:10px solid #272138;outline:2px solid #534b61;box-shadow:0 12px 22px #36132e2e;border-radius:24px;width:min(100%,330px);height:auto;touch-action:none}'+
'#splash .sframe.over{outline:3px dashed var(--pink)}#splash .sdisplay .row{margin:14px 0;justify-content:center}'+
'#splash .sfields{background:#fffdf8;border:1px solid var(--edge);border-radius:16px;padding:18px}#splash h3{margin:0 0 12px}'+
'#splash .sfields hr{border:0;border-top:1px solid var(--edge);margin:15px 0}#splash input[type=text]{font:inherit;width:100%;border-radius:8px;border:1px solid var(--edge);padding:10px}'+
'#splash input[type=color]{width:54px;height:40px;cursor:pointer;border:0;padding:0;background:none}#splash .pair{display:grid;grid-template-columns:1fr 1fr;gap:14px}'+
'#splash .sfields button,#splash select{flex:auto}#splash output{font:600 14px monospace;color:var(--pink)}'+
'#splash .smsg{display:block;color:var(--pink);text-align:center;min-height:21px;margin-top:6px}'+
'@media(max-width:760px){#splash .sgrid{grid-template-columns:1fr;gap:10px}#splash .sdisplay{position:static}#splash .sframe{padding:14px;gap:8px}#splash canvas{width:min(230px,100%)}#splash .sfields{padding:12px}#splash .sdisplay .row{margin:8px 0}}'+
'</style>'+
'<div class="sgrid"><div class="sdisplay">'+
 '<div class="sframe"><canvas width="240" height="240" aria-label="Заставка 240 × 240"></canvas>'+
 '<small id="sp-hint">240 × 240 · Перетащите фото сюда</small><button id="sp-play">▶ Проверить запуск</button><button id="sp-upload" class="hot" data-demo-only>Загрузить в виртуальную камеру</button></div>'+
'<div class="row"><button id="sp-bin" class="hot" data-demo-only>Скачать для симулятора</button><button id="sp-png">PNG ↓</button></div>'+
'<small data-demo-only>Файл mylo.mys предназначен для симулятора.</small>'+
'<small class="smsg" role="status" id="sp-msg"></small></div>'+
'<div class="sfields"><h3>Заставка запуска</h3>'+
'<label>Вариант<select id="sp-list"></select></label>'+
'<div class="row"><button id="sp-save">Сохранить как…</button><button id="sp-delete">Удалить</button><button id="sp-reset">Заводская</button></div>'+
'<hr><div class="row"><input id="sp-file" type="file" hidden accept="image/jpeg,image/png,image/webp"><button id="sp-pick">＋ Загрузить фото</button><button id="sp-clear">Убрать</button>'+
'<label>Фон<input id="sp-bg" type="color"></label></div>'+
'<div id="sp-adjust"><label>Масштаб<output></output><input type="range" id="sp-zoom" min="25" max="400"></label>'+
'<div class="pair"><label>Сдвиг X<input id="sp-x" type="range" min="-100" max="100"></label><label>Сдвиг Y<input id="sp-y" type="range" min="-100" max="100"></label></div></div>'+
'<hr><div class="pair"><label>Кошка<input type="checkbox" id="sp-cat"></label><label>Логотип<input type="checkbox" id="sp-logo"></label></div>'+
'<label>Подпись<input type="text" id="sp-text" maxlength="40" autocomplete="off"></label>'+
'<div class="row"><label>Шрифт<select id="sp-font"><option>Моно</option><option>Гротеск</option><option>С засечками</option><option>Курсив</option></select></label>'+
'<label>Цвет<input type="color" id="sp-ink"></label></div>'+
'<label>Размер<output></output><input type="range" min="8" max="60" id="sp-size"></label>'+
'<div class="pair"><label>По горизонтали<input id="sp-tx" type="range" min="0" max="240"></label><label>По вертикали<input id="sp-ty" type="range" min="0" max="240"></label></div>'+
'<label>Длительность<output></output><input type="range" min="300" max="3000" step="100" id="sp-ms"></label>'+
'<div class="row"><input hidden type="file" id="sp-project" accept=".json"><button id="sp-export">Экспорт JSON</button><button id="sp-import">Импорт JSON</button></div></div></div>';
const el=k=>host.querySelector('#sp-'+k),screen=host.querySelector('canvas'),ctx=screen.getContext('2d',{willReadFrequently:true});
const frame=host.querySelector('.sframe'),key='mylo.splash.1',virtualKey='mylo.virtual.splash.1';
const defaults={bg:'#fff8ed',ink:'#b72e54',text:'',logo:true,cat:true,font:0,size:24,tx:120,ty:174,zoom:100,x:0,y:0,ms:1000};
const make=(name,values)=>({type:'MYLO-splash',version:1,name,options:{...defaults,...values},photo:''});
const themes=[make('Классическая US6:MYLO',{}),make('Привет, Юля!',{bg:'#ffd2dc',text:'Привет, Юля!',ms:1500}),
 make('Юля, улыбнись!',{bg:'#ffe6a8',ink:'#6d3154',text:'Юля, улыбнись!',font:1,size:22,ty:164,ms:1300}),
 make('Кошка · минимализм',{bg:'#fffdf8',ink:'#272138',logo:false,text:'MYLO',cat:true,font:0,size:20,ty:196}),
 make('Камера 2003',{bg:'#272138',ink:'#ffe489',text:'Сними момент',logo:false,font:2,size:23,ty:164,ms:1200})];
const custom=themes.length;
const fields=Object.keys(defaults);
function checked(p){
 const bad=()=>{throw Error('Повреждённый проект заставки')};
 if(p?.version!==1||p.type!=='MYLO-splash'||typeof p.name!=='string'||!p.name.trim()||p.name.length>40||
  !p.options||typeof p.photo!=='string'||p.photo.length>2000000||p.photo&&!/^data:image\/png;base64,[\w+/]+=*$/.test(p.photo))bad();
 const clean=make(p.name,{});clean.photo=p.photo;
 for(const k of fields){
  const v=p.options[k],r=el(k);
  if(typeof v!==typeof defaults[k])bad();
  if(typeof v==='number'){
   const lo=k==='font'?0:+r.min,hi=k==='font'?3:+r.max;
   if(!Number.isInteger(v)||v<lo||v>hi||k==='ms'&&v%100)bad();
  }
  if(typeof v==='string'&&(k==='text'?v.length>40||/[\x00-\x1f]/.test(v):!/^#[0-9a-f]{6}$/i.test(v)))bad();
  clean.options[k]=v;
 }
 return clean;
}
function status(msg,demo=false){el('msg').toggleAttribute('data-demo-only',demo);el('msg').textContent=msg}
try{
 const saved=JSON.parse(localStorage.getItem(key)||'[]');
 if(!Array.isArray(saved)||saved.length>12)throw Error();
 themes.push(...saved.map(checked));
}catch{status('Сохранённые варианты недоступны. Загружены заводские.')}
let picture=null,photo='',index=0,token=0,drag=null,timer=0;
const label='240 × 240 · Перетащите фото сюда';
function read(){
 const result={};
 for(const k of fields){
  const r=el(k);
  result[k]=typeof defaults[k]==='boolean'?r.checked:k==='font'?r.selectedIndex:typeof defaults[k]==='number'?+r.value:r.value;
 }
 return result;
}
function paint(g,t,img){
 g.fillStyle=t.bg;g.fillRect(0,0,240,240);
 if(img){
  const factor=240/Math.min(img.width,img.height)*t.zoom/100;
  const w=img.width*factor,h=img.height*factor;
  g.imageSmoothingQuality='high';
  g.drawImage(img,(240-w)/2+t.x*w/200,(240-h)/2+t.y*h/200,w,h);
 }
 g.fillStyle=t.ink;g.textAlign='center';g.textBaseline='middle';
 if(t.cat){
  g.save();g.translate(67,t.text?34:t.logo?55:72);g.scale(3,3);
  g.fill(new Path2D('M2 3H6V6H10V9H25V6H29V3H33V24H30V27H26V29H9V27H5V24H2Z'));
  g.fillStyle=t.bg;g.fillRect(9,13,3,6);g.fillRect(24,13,3,6);g.fillRect(15,22,5,3);g.restore();
 }
 if(t.logo){g.font='bold 16px monospace';g.fillText('US6:MYLO',120,t.text?211:173)}
 if(t.text){
  const face=['monospace','Arial, sans-serif','Georgia, serif','"Comic Sans MS", cursive'][t.font];
  g.font=(t.font===3?'italic ':'')+'bold '+t.size+'px '+face;
  if(g.measureText(t.text).width>224){
   const adjusted=Math.max(1,Math.floor(t.size*224/g.measureText(t.text).width));
   g.font=(t.font===3?'italic ':'')+'bold '+adjusted+'px '+face;
  }
  const half=Math.min(112,g.measureText(t.text).width/2)+6;
  g.fillText(t.text,Math.min(240-half,Math.max(half,t.tx)),Math.min(236-t.size/2,Math.max(4+t.size/2,t.ty)),224);
 }
}
function draw(){
 clearTimeout(timer);timer=0;
 const t=read();
 paint(ctx,t,picture);
 el('hint').textContent=picture?'Перемещайте фото пальцем или мышью':label;
 el('play').textContent='▶ Проверить запуск';
 el('clear').disabled=!picture;el('adjust').hidden=!picture;
 for(const [k,v] of [['size',t.size+' px'],['zoom',t.zoom+'%'],['ms',(t.ms/1000).toFixed(1).replace('.',',')+' с']])
  el(k).previousElementSibling.textContent=v;
 screen.style.cursor=picture?'grab':'default';
}
function virtualStatus(){
 try{
   const saved=JSON.parse(localStorage.getItem(virtualKey)||'null');
   if(saved?.name){
    const duration=saved.options?.ms;
    if(!Number.isInteger(duration)||duration<300||duration>3000||duration%100)throw Error();
    const name=saved.name.trim();
    if(!name||name.length>40||/[\x00-\x1f]/.test(name))throw Error();
    status('В виртуальной камере · '+name+' · '+(duration/1000).toFixed(1).replace('.',',')+' с',true);
   }
  }catch{status('Виртуальная камера недоступна',true)}
}
function show(p,img,selected){
 ++token;index=selected;picture=img;photo=p.photo;
 for(const k of fields){
  const r=el(k);
  if(typeof defaults[k]==='boolean')r.checked=p.options[k];
  else if(k==='font')r.selectedIndex=p.options[k];
  else r.value=p.options[k];
 }
 const select=el('list');select.replaceChildren();
 themes.forEach((v,i)=>select.add(new Option(v.name,i)));
 if(index===-1)select.add(new Option('Импорт · '+p.name,-1));
 select.value=index;el('delete').disabled=index<custom;
 draw();
}
async function decode(src){
 const img=new Image();img.src=src;await img.decode();
 if(!img.width||!img.height||img.width*img.height>24000000)throw Error('Максимум 24 Мп');
 return img;
}
async function load(p,i){
 const task=++token;
 try{
  const v=checked(p),img=v.photo?await decode(v.photo):null;
  if(task===token){show(v,img,i);status('')}
 }catch{
  if(task===token){show(themes[0],null,0);status('Проект повреждён. Восстановлена фирменная заставка.')}
 }
}
async function pick(file){
 if(!file)return;
 const task=++token;
 let url;
 try{
  if(!/^image\/(png|jpeg|webp)$/.test(file.type)||file.size>16*1024*1024)throw Error();
  url=URL.createObjectURL(file);
  const img=await decode(url);
  const tmp=document.createElement('canvas');
  let encoded;
  for(const edge of [960,720,540]){
   const ratio=Math.min(1,edge/Math.max(img.width,img.height));
   tmp.width=Math.max(1,Math.round(img.width*ratio));tmp.height=Math.max(1,Math.round(img.height*ratio));
   tmp.getContext('2d').drawImage(img,0,0,tmp.width,tmp.height);
   encoded=tmp.toDataURL('image/png');
   if(encoded.length<=2000000)break;
  }
  if(encoded.length>2000000)throw Error();
   const normalized=await decode(encoded);
   if(task!==token)return;
   picture=normalized;photo=encoded;
  el('x').value=el('y').value=0;el('zoom').value=100;draw();status('Фото добавлено');
 }catch{if(task===token)status('Выберите JPEG, WebP или PNG до 16 МиБ и 24 Мп. Попробуйте уменьшить фото.')}
 finally{if(url)URL.revokeObjectURL(url)}
}
el('file').onchange=e=>{pick(e.target.files[0]);e.target.value=''};
el('pick').onclick=()=>el('file').click();
el('clear').onclick=()=>{++token;picture=null;photo='';draw()};
el('list').onchange=e=>{const i=+e.target.value;if(themes[i])load(themes[i],i)};
el('reset').onclick=()=>load(themes[0],0);
for(const k of fields)el(k).oninput=draw;
for(const type of ['dragover','dragleave','drop']){
 const fallback=window['on'+type];
 window['on'+type]=e=>{
  if(!host.getClientRects().length)return fallback?.call(window,e);
  e.preventDefault();document.body.classList.remove('drag');
  frame.classList.toggle('over',type==='dragover');
  if(type==='drop')pick(e.dataTransfer.files[0]);
 };
}
screen.onpointerdown=e=>{
 if(!picture)return;
 draw();screen.setPointerCapture(e.pointerId);
 drag={left:e.clientX,top:e.clientY,...read()};
};
screen.onpointermove=e=>{
 if(!drag||!picture)return;
 const scale=(screen.clientWidth/Math.min(picture.width,picture.height))*drag.zoom/100;
 el('x').value=drag.x+200*(e.clientX-drag.left)/(picture.width*scale);
 el('y').value=drag.y+200*(e.clientY-drag.top)/(picture.height*scale);
 draw();
};
screen.onlostpointercapture=()=>drag=null;
el('play').onclick=()=>{
 if(timer){draw();return}
 draw();
 el('play').textContent='■ Завершить';el('hint').textContent='Запуск…';
 timer=setTimeout(()=>{
  ctx.fillStyle='#272138';ctx.fillRect(0,0,240,240);
  const gradient=ctx.createLinearGradient(0,30,0,210);
  gradient.addColorStop(0,'#7d3977');gradient.addColorStop(.75,'#ffc678');gradient.addColorStop(1,'#733155');
  ctx.fillStyle=gradient;ctx.fillRect(0,30,240,180);
  ctx.fillStyle='#fff8b0';ctx.beginPath();ctx.arc(72,132,27,0,Math.PI*2);ctx.fill();
  ctx.fillStyle='#422c5a';ctx.fill(new Path2D('M0 181L45 161L70 170L150 113L240 172V210H0Z'));
  el('hint').textContent='Видоискатель · имитация';
  timer=setTimeout(draw,1100);
 },+el('ms').value);
};
function snapshot(name){return {...make(name,read()),photo}}
function persist(items){
 try{localStorage.setItem(key,JSON.stringify(items.slice(custom)))}
 catch{status('Нет места в браузере. Сохраните проект в JSON.');return false}
 themes.splice(0,themes.length,...items);return true;
}
el('save').onclick=()=>{
 const name=prompt('Название заставки')?.trim();
 if(!name)return;
 if(name.length>40||themes.some(p=>p.name===name))return status('Введите новое имя до 40 знаков');
 if(themes.length>=custom+12)return status('Уже сохранено 12 вариантов. Освободите место.');
 const p=snapshot(name);
 if(persist([...themes,p])){show(p,picture,themes.length-1);status('Сохранено в этом браузере')}
};
el('delete').onclick=()=>{
 if(index<custom||!confirm('Удалить выбранную заставку из браузера?'))return;
 if(persist(themes.filter((_,i)=>i!==index)))load(themes[0],0);
};
el('import').onclick=()=>el('project').click();
el('project').onchange=async e=>{
 const f=e.target.files[0];e.target.value='';
 if(!f)return;
 const task=++token;
 try{
  if(f.size>2100000)throw Error();
  const p=JSON.parse(await f.text());
  if(task===token)load(p,-1);
 }catch{if(task===token)status('Не удалось открыть проект JSON')}
};
function download(file,blob){
 if(!blob)return status('Не удалось сохранить файл');
 const a=document.createElement('a');a.href=URL.createObjectURL(blob);a.download=file;a.click();
 setTimeout(()=>URL.revokeObjectURL(a.href),30000);
}
el('export').onclick=()=>download('mylo-splash.json',new Blob([JSON.stringify(snapshot(themes[index]?.name||'Моя заставка'))],{type:'application/json'}));
el('png').onclick=()=>{draw();screen.toBlob(b=>download('mylo-splash.png',b))};
el('bin').onclick=()=>{
 draw();
 const pixels=ctx.getImageData(0,0,240,240).data;
 const bytes=new Uint8Array(8+240*240*2+4),v=new DataView(bytes.buffer);
 bytes.set([77,89,83,49]);v.setUint32(4,+el('ms').value,true);
 for(let i=0;i<pixels.length;i+=4){
  const rgb=(pixels[i]>>3)<<11|(pixels[i+1]>>2)<<5|(pixels[i+2]>>3);
  v.setUint16(8+i/2,rgb,true);
 }
 let crc=0xffffffff;
 for(let i=0;i<bytes.length-4;i++){
  crc^=bytes[i];
  for(let j=0;j<8;j++)crc=(crc>>>1)^((crc&1)?0xedb88320:0);
 }
 v.setUint32(bytes.length-4,~crc,true);
 download('mylo.mys',new Blob([bytes],{type:'application/octet-stream'}));
 };
el('upload').onclick=()=>{
 try{
  const p=snapshot(themes[index]?.name||'Моя заставка');
  localStorage.setItem(virtualKey,JSON.stringify({name:p.name,options:p.options,photo:p.photo}));
  status('Загружено в виртуальную камеру · перезапустите её для проверки',true);
 }catch{status('Не удалось загрузить заставку в виртуальную камеру',true)}
};
show(themes[0],null,0);
virtualStatus();
})();
