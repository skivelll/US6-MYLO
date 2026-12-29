"use strict";
const $=id=>document.getElementById(id);
const names=['ЧИСТО','ТЁПЛАЯ ПАМЯТЬ','ЛЕТО 2007','ХОЛОДНЫЙ ДВОР','РОЗОВЫЙ ШУМ','Ч/Б ДЕЛА'];
const edges=[0,480,240,120], sizes=['Исходный размер','480px','240px','120px'];
const keys=['brightness','contrast','saturation','warmth'];
const clamp=n=>Math.min(255,Math.max(0,n));
// Same RGB565 factory transforms as src/filters.cpp. Recipe corrections follow the base.
function pixels(data,base,params){
 const [light,contrast,color,heat]=params;
 const trunc=Math.trunc;
 for(let i=0;i<data.length;i+=4){
  let r=data[i],g=data[i+1],b=data[i+2];
  if(base){
   r=trunc((r>>3)*255/31);g=trunc((g>>2)*255/63);b=trunc((b>>3)*255/31);
   const y=(77*r+150*g+29*b)>>8;
   if(base===5)r=g=b=clamp(trunc((y-128)*272/256)+133);
   else{
    let s=256,c=256,l=0,red=0,green=0,blue=0;
    switch(base){
     case 1:s=224;c=224;l=8;red=14;green=4;blue=-10;break;
     case 2:s=304;c=288;red=trunc(18*y/255)-trunc(4*(255-y)/255);blue=trunc(16*(255-y)/255);break;
     case 3:s=208;red=-10;blue=trunc(20*(255-y)/255);green=g>r&&g>b?-16:-2;break;
     case 4:s=216;c=224;l=8;red=18;green=-10;blue=12;break;
    }
    const apply=(v,h)=>clamp(trunc((y+trunc((v-y)*s/256)-128)*c/256)+128+l+h);
    r=apply(r,red);g=apply(g,green);b=apply(b,blue);
   }
   r=Math.round(r*31/255)*255/31;g=Math.round(g*63/255)*255/63;b=Math.round(b*31/255)*255/31;
  }
  const y=(77*r+150*g+29*b)/256;
  const adjust=v=>(y+(v-y)*(1+color/100)-128)*(1+contrast/100)+128+light;
  data[i]=adjust(r)+heat*.55;data[i+1]=adjust(g);data[i+2]=adjust(b)-heat*.55;
 }
}
// Uncompressed ZIP for JPEG originals. Keep all entries local, no third-party libraries.
function zip(files){
 const header=(...nums)=>new Uint8Array(nums.flatMap(n=>[n&255,(n>>>8)&255]));
 const pair=n=>[n,n>>>16];
 let offset=0,total=0;const blocks=[],directory=[];
 for(const [name,data] of files){
  let crc=-1;
  for(const byte of data){crc^=byte;for(let k=0;k<8;k++)crc=(crc>>>1)^((crc&1)?0xedb88320:0);}
  const key=new TextEncoder().encode(name);
  const fields=[20,2048,0,0,33,...pair(~crc),...pair(data.length),...pair(data.length),key.length,0];
  const entry=header(0x4b50,0x0403,...fields);
  const index=header(0x4b50,0x0201,20,...fields,0,0,0,0,0,...pair(offset));
  blocks.push(entry,key,data);directory.push(index,key);
  offset+=entry.length+key.length+data.length;total+=index.length+key.length;
 }
 return new Blob([...blocks,...directory,header(0x4b50,0x0605,0,0,files.length,files.length,...pair(total),...pair(offset),0)],{type:'application/zip'});
}
const factory=()=>names.map((name,base)=>({name,base,p:[0,0,0,0],hidden:false,factory:true}));
function validate(v){
 if(v?.version!==1||!Array.isArray(v.items)||v.items.length>60)throw Error('Неверный формат набора');
 const seen=new Set(),built=new Set();
 for(const f of v.items){
  checkItem(f);
  if(typeof f?.name!=='string'||!f.name.trim()||f.name.length>40||seen.has(f.name.trim().toUpperCase())||
    !Number.isInteger(f.base)||f.base<0||f.base>5||typeof f.hidden!=='boolean'||typeof f.factory!=='boolean'||
    !Array.isArray(f.p)||f.p.length!==4||!f.p.every(n=>Number.isInteger(n)&&Math.abs(n)<=100))throw Error('Проверьте имена и параметры фильтров');
  seen.add(f.name.trim().toUpperCase());
  if(f.factory){
   if(f.name!==names[f.base]||f.p.some(Boolean)||(!f.base&&f.hidden))throw Error('Изменены заводские фильтры');
   built.add(f.base);
  }
 }
 if(built.size!==6)throw Error('Неполный набор');
 return v.items;
}
const channels=['exposure','tint','highlights','shadows','white','black','sharp','grain','vignette','fade'];
const neutral=()=>[0,64,128,192,255];
const neutralRGB=()=>[neutral(),neutral(),neutral()];
const clone=v=>JSON.parse(JSON.stringify(v));
function checkItem(f){
 if(typeof f?.name!=='string'||!f.name.trim()||f.name.length>40||f.name.trim()!==f.name||/[\x00-\x1F]/.test(f.name)||
  !Number.isInteger(f.base)||f.base<0||f.base>5||typeof f.hidden!=='boolean'||typeof f.factory!=='boolean'||
  !Array.isArray(f.p)||f.p.length!==4||!f.p.every(n=>Number.isInteger(n)&&Math.abs(n)<=100)||
  f.extra!==undefined&&(!Array.isArray(f.extra)||f.extra.length!==10||!f.extra.every((n,i)=>Number.isInteger(n)&&n<=100&&n>=(i>=6?0:-100)))||
  f.curves!==undefined&&(!Array.isArray(f.curves)||f.curves.length!==3||!f.curves.every(c=>Array.isArray(c)&&c.length===5&&c.every(n=>Number.isInteger(n)&&n>=0&&n<=255)))||
  f.fav!==undefined&&typeof f.fav!=='boolean')throw Error('Проверьте имя и параметры фильтра');
 if(f.factory&&!lightRecipe(f))throw Error('Изменён заводской фильтр');
}
function lightRecipe(f){
 return !f.extra?.some(Boolean)&&!f.curves?.some(c=>c.some((v,i)=>v!==neutral()[i]));
}
function compatible(f){
 return lightRecipe(f)&&/^[a-zA-Z0-9ЁёА-Яа-я _.-]{1,16}$/.test(f.name)&&f.name===f.name.trim();
}
const starter=()=>[...factory(),...[
 ['Дача 2003',1,[4,9,13,16]],
 ['Полароид',0,[15,-17,-8,10]],
 ['Сумерки',3,[-3,14,-15,-18]],
 ['Золотой час',2,[-6,6,7,20]],
 ['Плёнка 400',5,[2,-12,0,3],[1,0,-20,10,0,0,8,46,22,15]],
 ['Вишня',4,[2,15,10,14],[2,13,-10,8,0,0,0,13,20,12]]
].map(([name,base,p,extra])=>({name,base,p,extra,hidden:false,factory:false}))];
function lut(nodes){
 const out=new Float32Array(256);
 for(let j=0;j<256;j++){
  const i=j>>6;out[j]=nodes[i]+(nodes[i+1]-nodes[i])*(j-i*64)/(i===3?63:64);
 }
 return out;
}
function tone(data,w,h,f){
 if(f.base||f.p.some(Boolean))pixels(data,f.base,f.p);
 if(lightRecipe(f))return;
 const [exp,tint,hi,shadows,white,black,sharp,grain,vig,fade]=f.extra||Array(10).fill(0);
 const map=(f.curves||neutralRGB()).map(lut);
 const exposure=2**(exp/33.333333),scale=1-fade*.0035;
 let seed=1234567;
 for(let y=0,i=0;y<h;y++){
  const yy=(2*y/h-1)**2;
  for(let x=0;x<w;x++,i+=4){
   const t=(77*data[i]+150*data[i+1]+29*data[i+2])/65280;
   const offset=hi*.67*t*t+shadows*.67*(1-t)**2+white*.55*t**4+black*.55*(1-t)**4;
   const gain=exposure*scale*(1-vig*.0023*((2*x/w-1)**2+yy)**2);
   seed=(Math.imul(1664525,seed)+1013904223)>>>0;
   const k=offset+fade*.57+grain*.65*(seed/4294967296-.5);
   for(let c=0;c<3;c++)data[i+c]=map[c][Math.round(clamp(data[i+c]*gain+k+tint*(c===1?-.4:.2)))];
  }
 }
 if(sharp&&w>2&&h>2){
  // Two original rows suffice for a cross-kernel unsharp mask.
  const stride=w*4;let previous=data.slice(0,stride),row=new Uint8ClampedArray(stride);
  for(let y=1;y<h-1;y++){
   row.set(data.subarray(y*stride,(y+1)*stride));
   for(let i=4;i<stride-4;i++){
    if((i&3)===3)continue;
    const blur=(previous[i]+data[(y+1)*stride+i]+row[i-4]+row[i+4])/4;
    data[y*stride+i]=row[i]+(row[i]-blur)*sharp*.017;
   }
   [previous,row]=[row,previous];
  }
 }
}
// Output bounds in the source's continuous coordinate space. The crop is
// contained by both rotated edges, including off-centre manual crops.
function geometry(iw,ih,o){
 const a=(o.turn*90+o.angle)*Math.PI/180;
 const c=Math.abs(Math.cos(a)),s=Math.abs(Math.sin(a));
 const W=iw*c+ih*s,H=ih*c+iw*s;
 const ratio=o.ratio||(o.autoCrop?(o.turn%2?ih/iw:iw/ih):W/H);
 const hh=o.autoCrop?Math.min(iw/(c*ratio+s),ih/(s*ratio+c)):Math.min(H,W/ratio);
 const h=hh*o.crop/100,w=h*ratio;
 let x=(W-w)*o.panX/200,y=(H-h)*o.panY/200;
 if(o.autoCrop){
  const k=Math.max(1,(2*Math.abs(x)*c+2*Math.abs(y)*s)/Math.max(.001,iw-c*w-s*h),
   (2*Math.abs(x)*s+2*Math.abs(y)*c)/Math.max(.001,ih-s*w-c*h));
  x/=k;y/=k;
 }
 const k=Math.min(1,(o.edge||Infinity)/Math.max(w,h));
 return {a,w,h,x,y,W:Math.max(1,Math.round(w*k)),H:Math.max(1,Math.round(h*k))};
}
function render(canvas,img,opt,limit,file,split=0){
 const {a,w,h,x,y,W,H}=geometry(img.width,img.height,opt);
 const k=Math.min(1,limit/Math.max(W,H));
 canvas.width=Math.max(1,Math.round(W*k));canvas.height=Math.max(1,Math.round(H*k));
 const cw=canvas.width,ch=canvas.height,g=canvas.getContext('2d',{willReadFrequently:true});
 if(!g||cw*ch>24000000)throw Error('Слишком большой холст. Выберите меньший размер.');
 function source(){
  g.save();g.fillStyle='#fff';g.fillRect(0,0,cw,ch);
  g.translate(cw/2,ch/2);g.scale(cw/w,ch/h);g.translate(-x,-y);
  g.scale(opt.fx?-1:1,opt.fy?-1:1);g.rotate(a);
  g.imageSmoothingQuality=k<1?'medium':'high';
  g.drawImage(img,-img.width/2,-img.height/2);g.restore();
 }
 source();
 const f=opt.filter;
 if(f.base||f.p.some(Boolean)||!lightRecipe(f)){
  const buf=g.getImageData(0,0,cw,ch);
  tone(buf.data,cw,ch,f);g.putImageData(buf,0,0);
 }
 if(split>0){
  const edge=Math.round(cw*split/100);
  g.save();g.beginPath();g.rect(0,0,edge,ch);g.clip();source();g.restore();
  g.fillStyle='white';g.fillRect(edge-1,0,2,ch);
 }
 return {W,H};
}


// Represent one logical frame, with the currently visible EDIT preferred.
 // Group membership is presentation metadata, never a permission: destructive
 // operations independently require the exact canonical role set from inspect.
function galleryFrames(files){
 const groups=new Map();
 for(const f of files){
  if(!f)continue;
  if(f.blob){groups.set('local/'+f.importIndex,{originals:[f],edits:[],local:true});continue}
  const m=/^(MYLO_[0-9]{6})(?:_EDIT_([0-9]{4}))?\.JPG$/i.exec(f.name);
  if(!m)continue;
  const source=f.source_id||'',id=(source?source+'/':'')+m[1].toUpperCase();
  const g=groups.get(id)||{originals:[],edits:[]};
  (m[2]?g.edits:g.originals).push(f);groups.set(id,g);
 }
 const result=[];
 for(const [id,g] of groups){
  g.edits.sort((a,b)=>a.name.localeCompare(b.name,'en',{numeric:true}));
  const orig=g.originals.at(-1),current=g.edits.at(-1)||orig;
  if(!current)continue;
  const base=id.split('/').at(-1);
  const names=[orig,...g.edits].filter(Boolean);
  const valid=f=>typeof f.name==='string'&&Number.isSafeInteger(f.size)&&f.size>=1&&f.size<=16*1024*1024;
  const whole=!g.local&&g.originals.length===1&&g.edits.length<=1&&
   orig.name===base+'.JPG'&&Number(base.slice(5))>0&&valid(orig)&&
   (!g.edits.length||valid(current)&&new RegExp('^'+base+'_EDIT_[0-9]{4}\\.JPG$').test(current.name)&&Number(current.name.slice(-8,-4))>0)
   ?names.map(f=>({name:f.name,size:f.size,source_id:f.source_id})):null;
  result.push({...current,original:orig||current,edited:current!==orig,baseId:id,variants:g.edits,sdWhole:whole});
 }
 return result;
}
// Presentation only: one ordinal per unambiguous original and its active edit.
// Use the entire live catalogue before filtering/sorting/pagination. Local
// imports and ambiguous/orphan groups retain real names; sources never merge.
function galleryOrdinals(files){
 const groups=new Map();
 for(const f of files){
  if(!f||f.blob||typeof f.name!=='string')continue;
  const m=/^(MYLO_(\d{6}))(?:_EDIT_(\d{4}))?\.JPG$/i.exec(f.name);
  if(!m||f.source_id!=null&&typeof f.source_id!=='string')continue;
  const source=f.source_id||'',id=(source?source+'/':'')+m[1].toUpperCase();
  const g=groups.get(id)||{id,source,number:Number(m[2]),originals:0,edits:0,names:new Set(),ambiguous:false};
  const name=f.name.toUpperCase();
  if(g.names.has(name))g.ambiguous=true;
  g.names.add(name);
  if(!m[3])g.originals++;else g.edits++;
  groups.set(id,g);
 }
 const out=new Map(),sequence=new Map();
 const safe=[...groups.values()].filter(g=>g.originals===1&&g.edits<=1&&!g.ambiguous).sort((a,b)=>a.number-b.number||a.id.localeCompare(b.id,'en'));
 for(const g of safe){
  const n=(sequence.get(g.source)||0)+1;
  sequence.set(g.source,n);out.set(g.id,n);
 }
 return out;
}
function init(){
 let state,photo,image,seq=0,items=starter(),current='gallery',active,request;
 let sourceBlob,online=false,batchController,visible=[],thumbBusy=false,observer;
 let wifiPut=null,lastPutBlocked=false;const putBlocked=()=>!!wifiPut?.blocking(),putTransferring=()=>!!wifiPut?.transferring?.();
 const local=[],chosen=new Set(),standalone=location.protocol==='file:';
  const desktop=['127.0.0.1','localhost'].includes(location.hostname);
  const demo=()=>standalone&&new URLSearchParams(location.search).get('demo')==='1'||
    online&&desktop&&(state?.mode==='demo'||state?.simulated_usb===true||state?.virtual_source===true);
  const cameraReady=()=>online&&Number.isSafeInteger(state?.revision)&&
    (['wifi','usb','demo'].includes(state.mode)||state.mode==='library'&&state.source_connected===true);
  const healthDialog=$('healthDialog');
  let sampledAt=null,report=null;
  function paintHealth(){
   const usb=online&&state?.mode==='usb'&&!state.demo&&!state.simulated_usb;
   const simulated=online&&(state?.demo||state?.simulated_usb||['demo','virtual'].includes(state?.mode));
   const data=usb?state:{},h=data.health?.v===1?data.health:{};
   const flag=v=>typeof v==='boolean'?v:null;
   const num=(v,max,min=0)=>Number.isInteger(v)&&v>=min&&v<=max?v:null;
   const charges=['Выключена','Ожидание USB','Проверка','Заряжается','Завершена','Пауза','Ошибка','Тайм-аут'];
   const reset=['Неизвестно','Питание','Внешний','Программный','Сбой','Watchdog IRQ','Watchdog задачи','Watchdog','Выход из сна','Просадка питания','SDIO'];
   const r=report={schema:1,received:sampledAt,source:usb?'usb':simulated?'demo':online?'local':'offline',
    camera:flag(h.camera),af:flag(h.af),audio:flag(h.audio),touch:flag(h.touch),wifi:flag(h.wifi),
    sd:flag(data.sd),free_bytes:data.sd===false?null:num(data.free,Number.MAX_SAFE_INTEGER),clock:flag(data.clock_valid),
    bat_mv:num(h.bat_mv,6000,1),percent:num(h.percent,100),usb_mv:num(h.usb_mv,30000),
    bat_node_mv:num(h.bat_node_mv,6000,2500),node_percent:num(h.node_percent,100),
    last_mv:num(h.last_mv,6000,1),last_percent:num(h.last_percent,100),age_s:num(h.age_s,86399),
    charge_ma:num(h.charge_ma,10000),charge:num(h.charge,charges.length-1),reset:num(h.reset,255),
    heap:num(h.heap,4294967295),psram:num(h.psram,4294967295),
    chip_c:Number.isFinite(h.chip_c)&&h.chip_c>=-50&&h.chip_c<=150?h.chip_c:null};
   const source=$('healthSource'),groups=$('healthGroups');
   const title={usb:'USB · данные камеры',demo:'Демонстрация · камера не опрашивается',local:'Локальная библиотека',offline:'Нет связи с камерой'};
   source.replaceChildren(document.querySelector('h1 svg').cloneNode(true),
     title[r.source]);
   groups.replaceChildren();
   function panel(label){
    const dl=document.createElement('dl');dl.setAttribute('aria-label',label);groups.append(dl);
    return (key,value,style='')=>{
     const row=document.createElement('div'),dt=document.createElement('dt'),dd=document.createElement('dd');
     dt.textContent=key;dd.textContent=value??'Нет данных';dd.className=value==null?'unknown':style;
     row.append(dt,dd);dl.append(row);
    };
   }
   const unit=(v,u,scale=1,places=0)=>v==null?null:(v/scale).toFixed(places).replace('.',',')+' '+u;
   if(usb){
    const a=panel('Компоненты'),b=panel('Питание и память');
    for(const [key,v,yes,no] of [['Камера',r.camera,'Готова','Недоступна'],['Автофокус',r.af,'Готов','Недоступен'],
      ['Аудио',r.audio,'Готово','Недоступно'],['Сенсор',r.touch,'Отвечает','Нет ответа'],
      ['Карта SD',r.sd,'Подключена','Недоступна']])
      a(key,v==null?null:v?yes:no,v?'good':'warn');
    a('Свободно на SD',unit(r.free_bytes,'ГБ',1e9,2));
    a('Wi-Fi',r.wifi==null?null:r.wifi?'Включён':'Выключен');
    const previous=r.bat_mv==null&&r.last_mv!=null&&r.age_s!=null;
    if(previous){
     b('АКБ до USB',unit(r.last_mv,'В',1000,2)+(r.last_percent==null?'':' · ≈ '+r.last_percent+'%'));
     b('Давность замера',r.age_s<60?r.age_s+' с':Math.floor(r.age_s/60)+' мин');
    }else{
     const node=r.bat_mv==null&&r.bat_node_mv!=null;
     const pct=node?r.node_percent:r.percent;
     b(node?'BAT при USB':'Аккумулятор',unit(node?r.bat_node_mv:r.bat_mv,'В',1000,2));b('Оценка заряда',pct==null?null:'≈ '+pct+'%');
    }
    b('Питание USB',unit(r.usb_mv,'В',1000,2));b('Зарядка',r.charge===3&&!r.charge_ma?'Ожидание тока':charges[r.charge],r.charge>=6?'warn':'');
    b('Ток заряда',unit(r.charge_ma,'мА'));b('Свободная RAM',unit(r.heap,'КиБ',1024));
    b('Свободная PSRAM',unit(r.psram,'МиБ',1048576,2));b('Чип ESP32',unit(r.chip_c,'°C',1,1));
    b('Последний сброс',r.reset==null?null:reset[r.reset]??'Код '+r.reset);
   }
   $('healthNote').textContent=!usb?'Для диагностики подключите камеру по USB и откройте «Передать → ПК по USB».':
    h.v!==1?'Прошивка передаёт только базовые сведения. Отсутствие данных не означает поломку.':
    'Готовность модулей по данным прошивки. Температура относится к чипу ESP32. При питании от USB напряжение аккумулятора может быть недоступно.';
  }
  $('healthOpen').hidden=!desktop;
  $('healthOpen').onclick=()=>{paintHealth();healthDialog.showModal()};
  $('healthClose').onclick=()=>healthDialog.close();
  $('healthRefresh').onclick=async()=>{
   $('healthRefresh').disabled=true;
   try{await reload(true)}finally{$('healthRefresh').disabled=false}
  };
  $('healthSave').onclick=()=>save(new Blob([JSON.stringify(report,null,2)],{type:'application/json'}),'MYLO-diagnostics.json');
  $('close').hidden=!desktop;
  $('localLibrary').hidden=!desktop;
  $('chooseLibrary').onclick=async()=>{
   try{
    const result=await api('library/browse','POST',{});
    if(result.path){$('libraryFolder').textContent=result.path;await reload()}
   }catch(e){if(e.name!=='AbortError')error(e)}
  };
  let importPending=false,libraryPolling=false,importEpoch=0;
  async function libraryControl(action){
   try{
    await api('library/'+action,'POST',action==='folder'?{path:$('libraryFolder').value}:{});
    // A fast import can finish before the first status poll observes running.
    if(action==='update'){importPending=true;importEpoch++}
    else await reload();
    await libraryProgress();
   }
   catch(e){error(e)}
  }
   async function libraryProgress(){
     if(!desktop||!online||state?.mode!=='library')return;
     if(libraryPolling)return;
     libraryPolling=true;
     const epoch=importEpoch;
    try{
     const config=await api('library/config');if(config.library_root)$('libraryFolder').textContent=config.library_root;
     const p=await api('library/status');
     if(epoch!==importEpoch)return;
     if(p.running)importPending=true;
     else if(importPending){
      if($('reload').disabled||batchController||putTransferring())return;
      importPending=false;
      await reload(true);
      if(epoch!==importEpoch)return;
     }
    $('libraryCancel').hidden=!p.running;
     $('libraryStatus').textContent=p.running?`Копировано ${p.done} из ${p.total}…`:p.error?`Ошибка: ${p.error}`:p.cancelled?`Отменено после ${p.done} файлов.`:`Локально: ${p.done} файлов`;
     const source=$('librarySource');
     if(source){source.replaceChildren(new Option('Выберите источник…',''));for(const id of p.sources||[])source.add(new Option(id,id));$('librarySourcePicker').hidden=!(p.sources||[]).length}
   }catch{}finally{libraryPolling=false}
  }
  $('libraryUpdate').onclick=()=>libraryControl('update');
  $('libraryCancel').onclick=()=>libraryControl('cancel');
  if($('librarySync'))$('librarySync').onclick=async()=>{try{const result=await api('library/sync','POST',{});message(result.error||'Синхронизация виртуальной библиотеки завершена');await reload()}catch(e){error(e)}};
  if($('libraryResume'))$('libraryResume').onclick=async()=>{try{const result=await api('library/resume','POST',{});message(result.error|| (result.cancelled?'Синхронизация остановлена; можно повторить.':'Синхронизация возобновлена'));await reload()}catch(e){error(e)}};
  if($('libraryConflicts'))$('libraryConflicts').onclick=async()=>{try{
   const conflicts=await api('library/conflicts'),host=$('libraryConflictList');host.replaceChildren();
   if(!conflicts.length){$('libraryStatus').textContent='Неразрешённых конфликтов нет.';return}
   $('libraryStatus').textContent=`Конфликтов: ${conflicts.length}. Выберите сохраняемую версию для каждого кадра.`;
   for(const conflict of conflicts){
     const row=document.createElement('fieldset'),legend=document.createElement('legend'),button=document.createElement('button');
    legend.textContent=`${conflict.source_id} · MYLO_${String(conflict.number).padStart(6,'0')}`;row.append(legend);
    for(const candidate of conflict.candidates){
     const original=candidate.original;
     const section=document.createElement('div'),title=document.createElement('strong'),preview=document.createElement('img'),choice=document.createElement('label'),radio=document.createElement('input');
     title.textContent=`Оригинал · ${original.name} · ${original.sha256.slice(0,12)}`;
      preview.alt=`Предпросмотр оригинала ${original.name}`;preview.loading='lazy';preview.src='/api/photo/'+encodeURIComponent(original.id);
      radio.type='radio';radio.name=`choice-${conflict.source_id}-${conflict.number}`;radio.checked=candidate===conflict.candidates[0];radio.dataset.original=original.sha256;radio.dataset.edit='';
     choice.append(radio,document.createTextNode('Выбрать этот оригинал без обработки'));section.append(title,preview,choice);
     for(const edit of candidate.edits){
      const editLabel=document.createElement('label'),editRadio=document.createElement('input'),editPreview=document.createElement('img');
      editRadio.type='radio';editRadio.name=radio.name;editRadio.dataset.original=original.sha256;editRadio.dataset.edit=edit.sha256;
       editPreview.alt=`Предпросмотр обработки ${edit.name}`;editPreview.loading='lazy';editPreview.src='/api/photo/'+encodeURIComponent(edit.id);
       editLabel.append(editRadio,document.createTextNode(`Обработка ${edit.name} · база ${original.sha256.slice(0,12)}`),editPreview);section.append(editLabel);
     }
      row.append(section);
    }
    button.type='button';button.textContent='Выбрать и продолжить';
      button.onclick=async()=>{button.disabled=true;try{const selected=row.querySelector('input[type=radio]:checked');if(!selected)throw Error('Выберите оригинал или обработку.');const original_sha256=selected.dataset.original,edit_sha256=selected.dataset.edit||null;const result=await api('library/resolve','POST',{source_id:conflict.source_id,number:conflict.number,revision:conflict.revision,original_sha256,edit_sha256});const sync=result.sync;let outcome='Версия сохранена.';if(sync?.attempted&&!sync.ok)outcome=`Версия сохранена. Продолжение синхронизации не удалось: ${sync.error||sync.result?.error||'повторите Resume'}. ${sync.pending?'Операция сохранена; её можно возобновить.':''}`;else if(sync?.attempted)outcome='Версия сохранена; синхронизация продолжена.';await reload();$('libraryStatus').textContent=outcome}catch(err){error(err)}finally{button.disabled=false}};
     row.append(button);host.append(row);
   }
  }catch(e){error(e)}};
  async function refreshLibraryConflicts(){try{return await $('libraryConflicts').onclick()}catch{}}
  $('librarySource')?.addEventListener('change',async e=>{if(e.target.value)try{await api('library/source','POST',{source_id:e.target.value});message('Источник выбран. Нажмите «Актуализировать данные».')}catch(err){error(err)}});
    setInterval(()=>{if(online&&state?.mode==='library')libraryProgress()},700);
 const form=$('config'),field=k=>form.elements.namedItem(k);
 function connection(ok){
  online=ok;
  document.body.classList.toggle('studio-demo',demo());
  $('settingsUnavailable').hidden=cameraReady();
  if(!cameraReady())form.querySelector('fieldset').disabled=true;
  sampledAt=ok?new Date().toISOString():null;
  $('healthOpen').hidden=!desktop||state?.mode==='wifi';
  if(healthDialog.open)paintHealth();
  const c=$('connection');
  c.dataset.link=ok?'ok':'offline';
  c.textContent=ok?(state.local?'Локально':state.folder?'Папка · демо':({demo:'Демо',wifi:'Wi-Fi',usb:'USB'+(state.port?' · '+state.port:'')})[state.mode]||'Локально'):(standalone?'Локально':'Нет связи');
  $('reload').textContent=ok?'Обновить':'Повторить';
  if(!ok){
   form.querySelector('fieldset').disabled=true;
   $('empty').textContent='Проверьте подключение и нажмите «Повторить».';
  }
  wifiDelete.sync();wifiPut?.sync();
 }
  const message=t=>{$('notice').hidden=!t;$('notice').textContent=t};
  const error=e=>{message(e.message||'Ошибка');$('notice').scrollIntoView({block:'nearest'})};
 const storage='mylo.filters.v1';
 try{const raw=localStorage.getItem(storage);if(raw)items=validate(JSON.parse(raw))}catch{message('Набор недоступен. Используем заводские фильтры.')}
 function page(id){
   if(!document.getElementById(id)||document.getElementById(id).tagName!=='SECTION')return;
   if(id==='editor'&&!opt){open();return}
  if(id==='library')library();
  current=id;for(const section of document.querySelectorAll('section'))section.hidden=section.id!==id;
  for(const b of document.querySelectorAll('nav button'))b.setAttribute('aria-pressed',b.dataset.page===id);
  window.scrollTo(0,0);
  if(id==='gallery')nextThumb();
   wifiDelete.sync();wifiPut?.sync();
 }
  document.querySelectorAll('[data-page]').forEach(b=>b.onclick=()=>{
   message('');let target=b.dataset.page;
    if(target==='library'||target==='editor'){
    if(innerWidth<=700&&current!=='more'){page('more');return}
   }
   page(target);
  });
 function options(select,labels){select.replaceChildren(...labels.map((t,i)=>new Option(t,i)))}
 options(field('filter'),names);options(field('shakal'),sizes);edges.push(2560,2048,1600,1280,1024,800);options($('resolution'),[...sizes,...edges.slice(4).map(n=>n+'px')]);
 async function api(path,method='GET',body,headers={},cancel){
  // A full USB file may queue behind a thumbnail on the same serial port.
  // Let the bridge handle inactivity and reconnect before aborting the request.
  const cameraRequest=desktop && (state?.mode==='usb'||!state);
  const controller=new AbortController(),timeout=setTimeout(()=>controller.abort(),cameraRequest?600000:60000);
  const abort=()=>controller.abort();
  cancel?.addEventListener('abort',abort);
  try{
   const res=await fetch('api/'+path,{method,cache:'no-store',headers:body?{'Content-Type':'application/json',...headers}:{},body:body&&JSON.stringify(body),signal:controller.signal});
   if(!res.ok){
    const info=await res.json().catch(()=>({}));
    if(res.status===503||res.status===504)connection(false);
    throw Error(info.error||(res.status===409?'Данные изменились. Нажмите «Обновить».':'Ошибка камеры '+res.status));
   }
    if(method==='POST')return (res.status===202||path.startsWith('library/'))?await res.json():undefined;
   return await(/^(photo|thumb)\//.test(path)?res.blob():res.json());
  }catch(e){
   if(cancel?.aborted)throw Error('Скачивание отменено');
   if(e.name==='AbortError'||e instanceof TypeError){connection(false);throw Error('Камера не отвечает. Проверьте подключение и нажмите «Повторить».')}
   throw e;
  }finally{clearTimeout(timeout);cancel?.removeEventListener('abort',abort)}
 }
  async function fileBlob(f,cancel){
   if(f.blob)return f.blob;
    const blob=await api('photo/'+encodeURIComponent(f.id||f.name),'GET',null,{},cancel);
   if(blob.size!==f.size)throw Error('Размер файла изменился. Обновите список фотографий.');
   return blob;
 }
 function save(blob,name){
  const a=document.createElement('a');a.href=URL.createObjectURL(blob);a.download=name;document.body.append(a);try{a.click()}finally{a.remove()}
  setTimeout(()=>URL.revokeObjectURL(a.href),60000);
 }
 const labels={filter:'Фильтр',shakal:'Шакал',brightness:'Яркость',volume:'Громкость',muted:'Без звука',shutter_sound:'Звук затвора',charge_sound:'Завершение зарядки'};
 const editableLabels=()=>Object.fromEntries(Object.entries(labels).filter(([k])=>!state.legacy_sounds||!['shutter_sound','charge_sound'].includes(k)));
 const values=()=>({...Object.fromEntries(Object.keys(labels).map(k=>[k,field(k).type==='checkbox'?field(k).checked:Number(field(k).value)])),date_stamp:false});
 function delta(){
  const v=values(),diff=Object.keys(labels).filter(k=>state.settings[k]!==v[k]);
  $('shakalSize').textContent=v.shakal===0?'Исходное разрешение':'Фактический размер файла: '+[0,480,240,120][v.shakal]+' пикс.';
  for(const k of ['brightness','volume'])field(k).previousElementSibling.value=v[k]+'%';
   $('delta').textContent=diff.filter(k=>!state.legacy_sounds||!['shutter_sound','charge_sound'].includes(k)).map(k=>labels[k]).join(' · ');
   const editableDiff=diff.filter(k=>!state.legacy_sounds||!['shutter_sound','charge_sound'].includes(k));
   $('apply').textContent=(demo()?'Применить в демо':'Применить на камере')+(editableDiff.length?' ('+editableDiff.length+')':'');$('apply').disabled=!editableDiff.length;
 }
  function config(){
  options(field('filter'),names);state.recipes?.forEach((r,i)=>{if(r)field('filter').add(new Option(r.name,i+6))});
  form.querySelector('fieldset').disabled=!cameraReady();
   $('soundThemes').hidden=!!state.legacy_sounds;
   for(const k of Object.keys(labels))field(k)[field(k).type==='checkbox'?'checked':'value']=state.settings[k];
   for(const k of ['shutter_sound','charge_sound'])field(k).disabled=!online||!!state.legacy_sounds;
   $('preview_'+ 'shutter_sound').disabled=!!state.legacy_sounds;$('preview_'+ 'charge_sound').disabled=!!state.legacy_sounds;
  delta();
 }
 form.oninput=delta;$('cancel').onclick=config;
 form.onsubmit=async e=>{
  e.preventDefault();if(!cameraReady()||$('apply').disabled||putBlocked())return;
  const target=values();form.querySelector('fieldset').disabled=$('reload').disabled=true;
  try{
   const old=await api('state');
    if(Object.keys(editableLabels()).some(k=>old.settings[k]!==state.settings[k])||old.settings.date_stamp!==state.settings.date_stamp||old.revision!==state.revision)throw Error('Настройки изменились. Нажмите «Обновить».');
   await api('settings','PUT',target,{'If-Match':'"'+old.revision+'"'});
   const updated=await api('state');
    state.settings=updated.settings;state.revision=updated.revision;state.legacy_sounds=updated.legacy_sounds;
    config();message(state.settings.date_stamp===false&&Object.keys(editableLabels()).every(k=>target[k]===state.settings[k])?(demo()?'Сохранено':'Сохранено на камере'):'Камера вернула другие значения. Проверьте настройки.');
   window.scrollTo(0,0);
  }catch(e){error(e)}finally{form.querySelector('fieldset').disabled=!cameraReady();$('reload').disabled=false}
 };

  const starKey='mylo.stars.v1',key=f=>[f.blob?'local':'camera',f.baseId||f.name,f.blob?.lastModified].join('/');
  let stars=new Set(),shown=120;
 try{stars=new Set(JSON.parse(localStorage.getItem(starKey)||'[]'))}catch{}
   const identity=f=>f.blob?'local/'+f.importIndex:(f.baseId||f.id||f.name);
    const selected=()=>visible.filter(f=>chosen.has(identity(f)));
  function selection(){
    const count=selected().length;
   $('all').textContent=count&&count===visible.length?'Снять выбор':'Выбрать все';
    $('process').disabled=$('batch').disabled=$('share').disabled=!count;
    $('share').hidden=false;$('batch').hidden=false;
   $('share').textContent=count>5?'Выбрано '+count+' · ZIP':'Поделиться ('+count+')';
   $('batch').textContent=count&&count<=5?'Скачать ZIP ('+count+')':count?'ZIP ('+count+')':'Скачать ZIP';
    wifiDelete.sync();wifiPut?.sync();
 }
 $('all').onclick=()=>{
   const mark=selected().length!==visible.length;
   chosen.clear();if(mark)visible.forEach(f=>chosen.add(identity(f)));
  $('photos').querySelectorAll('input').forEach(input=>input.checked=mark);selection();
 };
   $('abort').onclick=()=>batchController?.abort();
  $('batch').onclick=()=>pack(selected());
  $('share').onclick=async()=>{
   const list=selected();if(!list.length)return;
    if(list.length>5)return pack(list);
   const files=[];
   try{
    batchController=new AbortController();$('share').disabled=true;
    for(const f of list){
     const blob=await photoCopy(f,await fileBlob(f,batchController.signal));
     files.push(new File([blob],copyName(f),{type:blob.type}));
    }
    try{if(navigator.canShare?.({files})&&navigator.share){await navigator.share({files,title:'US6:MYLO'});message('Фото переданы в меню «Поделиться»');return}}catch(e){if(e.name!=='NotAllowedError')throw e}
    for(const file of files)save(file,file.name);
   }catch(e){if(e.name!=='AbortError')error(e)}finally{batchController=null;selection()}
  };
 $('process').onclick=()=>open(selected()[0],clean(),selected());
 $('renderBatch').onclick=()=>pack(batchList,clone(opt));
  async function pack(list,recipe){
  const files=[],progress=$('progress'),bar=progress.querySelector('progress');
  batchController=new AbortController();
    // Editor history stores absolute turns. Apply only the user's delta to each source.
    const signal=batchController.signal,offset=recipe?recipe.turn-initialTurn(image,photo):0;
  document.querySelectorAll('header,section').forEach(el=>el.inert=true);
  message('');bar.max=list.length;bar.value=0;let bytes=0;
  try{
   const limit=96*1024*1024;
   if(list.length>5000||(!recipe&&list.reduce((s,f)=>s+f.size,0)>limit))throw Error('Для одного архива выберите до 5000 кадров и 96 МБ');
   progress.hidden=false;progress.scrollIntoView({block:'nearest'});
   const names=new Set();
   for(const f of list){
    progress.querySelector('span').textContent=(recipe?'Обработка ':'Загрузка ')+(files.length+1)+' из '+list.length;
     let blob=await fileBlob(f,signal);
    if(recipe){
     if(!f.blob)await readExifOrientation(blob,f);
      const img=await decode(blob);
      recipe.turn=initialTurn(img,f)+offset;
     blob=await jpeg(img,recipe,f);
    }else blob=await photoCopy(f,blob);
    bytes+=blob.size;
    if(bytes>limit)throw Error('Для одного архива выберите до 96 МБ');
    let name=(recipe?editName(f):copyName(f)).replace(/[:/\\\x00-\x1f]/g,'_');
    while(names.has(name.toLowerCase()))name='_'+name;
    names.add(name.toLowerCase());files.push([name,new Uint8Array(await blob.arrayBuffer())]);
    await new Promise(done=>setTimeout(done,0));
    if(signal.aborted)throw Error('Скачивание отменено');
    bar.value=files.length;
   }
   save(zip(files),recipe?'MYLO_EDIT.zip':'MYLO.zip');message('Архив готов');
  }catch(e){error(e)}finally{
   progress.hidden=true;
   document.querySelectorAll('header,section').forEach(el=>el.inert=false);
   batchController=null;nextThumb();
  }
 }
 // One thumbnail request in flight, including large local files.
  const pending=new Set();
 // Saved JPEG bytes are reusable only for the corresponding editor settings.
 let savedExport=null;
 const exportSettings=()=>JSON.stringify(opt);
 async function nextThumb(){
  if(thumbBusy||current!=='gallery'||batchController||putBlocked()||$('wifiSdDialog')?.open||!pending.size)return;
  const img=pending.values().next().value,f=img.file;
  pending.delete(img);thumbBusy=true;
  try{
   let blob=f.blob;
   if(blob){
    const source=await decode(blob),c=document.createElement('canvas'),scale=Math.min(1,450/Math.max(source.width,source.height));
    c.width=Math.max(1,Math.round(source.width*scale));c.height=Math.max(1,Math.round(source.height*scale));
    c.getContext('2d').drawImage(source,0,0,c.width,c.height);
    blob=await new Promise(resolve=>c.toBlob(resolve,'image/jpeg',.85));
    }else if(online)blob=await api('thumb/'+encodeURIComponent(f.id||f.name));else return;
   if(!f.blob)await readExifOrientation(blob,f);
   if(img.isConnected){
    const fallback=await decodeInto(img,blob);
    const sensor=sensorTurn({width:img.naturalWidth,height:img.naturalHeight},f)===3;
    // A thumb response may be a full original. Keep fallback gallery data small.
    if(fallback&&(blob.size>512*1024||Math.max(img.naturalWidth,img.naturalHeight)>450)){
     const w=img.naturalWidth,h=img.naturalHeight;
     if(w*h>48000000)throw Error('Файл больше 48 Мп');
     const c=document.createElement('canvas'),scale=Math.min(1,450/Math.max(w,h));
     try{
      c.width=Math.max(1,Math.round(w*scale));c.height=Math.max(1,Math.round(h*scale));
      c.getContext('2d').drawImage(img,0,0,c.width,c.height);
      await loadDataImage(img,c.toDataURL('image/jpeg',.85));
     }finally{c.width=c.height=1}
    }
    img.classList.toggle('sensor',sensor)
   }
  }catch(e){
   img.alt='Ошибка миниатюры';img.className='failed';
   if(!online&&!f.blob)error(e);
  }finally{thumbBusy=false;nextThumb()}
 }
 $('show').onchange=$('sort').onchange=()=>gallery();
  $('displayOrdinals').onchange=()=>gallery(true);
  function gallery(keep=false){
  observer?.disconnect();pending.clear();if(!keep){chosen.clear();shown=120}
  if('IntersectionObserver' in window)observer=new IntersectionObserver(entries=>{
   for(const e of entries)if(e.isIntersecting&&e.target.isConnected){pending.add(e.target);observer.unobserve(e.target)}
   nextThumb();
  },{rootMargin:'120px'});
  const mode=$('show').value,sort=$('sort').value;
   const grouped=galleryFrames([...local,...(state?.photos||[])]);
   const ordinals=$('displayOrdinals').checked?galleryOrdinals(state?.photos||[]):new Map();
   const pics=visible=grouped.filter(f=>mode==='all'||mode==='local'&&f.blob||mode==='star'&&stars.has(key(f)));
   const byName=(a,b)=>a.name.localeCompare(b.name,'ru',{numeric:true})||
     String(a.baseId).localeCompare(String(b.baseId),'ru',{numeric:true});
   const number=f=>Number(/^MYLO_(\d{6})/i.exec(f.name)?.[1]||0);
   const byNumber=(a,b)=>{
    if(a.blob&&b.blob)return a.importIndex-b.importIndex;
    if(!!a.blob!==!!b.blob)return a.blob?1:-1;
    return number(a)-number(b)||byName(a,b);
   };
   pics.sort((a,b)=>sort==='size'?b.size-a.size||byNumber(b,a):sort==='source'?byName(a,b):
    byNumber(a,b)*(sort==='new'?-1:1));
  $('photos').replaceChildren();$('empty').hidden=!!pics.length;
  $('all').disabled=!pics.length;
  $('partial').hidden=!state?.truncated;
  $('partial').textContent='Камера передала только часть списка. Выбор распространяется на полученные файлы.';
  $('empty').textContent=state?.sd===false?'Карта памяти не установлена':'Фотографий пока нет';
  $('count').textContent='Кадров · '+pics.length+(state?.free==null?'':' · Свободно '+(state.free/1e9).toFixed(1)+' ГБ');
   pics.slice(0,shown).forEach(f=>{
   const item=document.createElement('article'),button=document.createElement('button'),label=document.createElement('span'),box=document.createElement('input'),img=new Image();
   const thumb=document.createElement('div'),meta=document.createElement('small'),star=document.createElement('button');
   thumb.className='thumb';img.alt='Загрузка…';img.file=f;
   thumb.append(img);star.className='star';star.setAttribute('aria-label','Избранное · '+f.name);
   const paint=()=>{const on=stars.has(key(f));star.textContent=on?'★':'☆';star.setAttribute('aria-pressed',on)};
   paint();star.onclick=()=>{
    const k=key(f);if(stars.has(k))stars.delete(k);else stars.add(k);
    try{localStorage.setItem(starKey,JSON.stringify([...stars]))}catch{message('Избранное доступно только в этом сеансе')}
    paint();if(mode==='star')gallery();
   };
    box.type='checkbox';box.checked=chosen.has(identity(f));box.setAttribute('aria-label','Выбрать '+f.name);
    box.onchange=()=>{if(box.checked)chosen.add(identity(f));else chosen.delete(identity(f));selection()};
    const ordinal=f.blob?undefined:ordinals.get(f.baseId);
    label.textContent=ordinal===undefined?f.name:'№ '+ordinal;
    label.title=f.name;
    meta.textContent=[f.blob?'Локально':f.sdWhole?'Фото':'Только просмотр',Math.ceil(f.size/1000)+' КБ'].join(' · ');
    label.append(meta);button.append(thumb,label);button.onclick=()=>open(f);item.append(button,box,star);$('photos').append(item);
   if(observer)observer.observe(img);else pending.add(img);
  });
  if(shown<pics.length){
   const more=document.createElement('button');more.textContent='Показать ещё · '+(pics.length-shown);
   more.onclick=()=>{shown+=120;gallery(true)};$('photos').append(more);
  }
  selection();nextThumb();
 }
  async function reload(quiet=false){
  if(standalone){connection(false);gallery();$('reload').hidden=true;return}
  if($('reload').disabled||batchController||putTransferring())return;
  $('reload').disabled=true;if(!quiet)message('Читаем данные…');
  try{
   const s=await api('state');
   if(s.version!==1||!Array.isArray(s.photos)||!s.settings||s.photos.some(f=>!/^MYLO_\d{6}(?:_EDIT_\d{4})?\.JPG$/i.test(f.name)||!Number.isSafeInteger(f.size)||f.size<0))throw Error('Формат данных не поддерживается');
    const photoIdentity=photos=>JSON.stringify(photos.map(f=>[f.source_id,f.id,f.name,f.size,f.sensor_raw]));
    const wasOnline=online,photosUnchanged=wasOnline&&state&&photoIdentity(state.photos)===photoIdentity(s.photos);
    if(photosUnchanged&&!quiet){state=s;connection(true);config();if(current==='library')library();return}
   state=s;connection(true);
   $('spec').textContent=['Кадров · '+galleryFrames(s.photos).length,s.free!=null?'Свободно · '+(s.free/1e9).toFixed(2)+' ГБ':null,s.recipes?'Свои фильтры · '+s.recipes.filter(Boolean).length+' / 4':''].filter(Boolean).join('\n');
      $('close').hidden=state.mode==='wifi';
   if($('librarySync'))$('librarySync').hidden=state.mode!=='library'||!state.virtual_source;
   if($('libraryResume'))$('libraryResume').hidden=state.mode!=='library'||!state.virtual_source||!state.sync_pending;
      if($('libraryFolder')&&state.folder)$('libraryFolder').textContent=state.folder;
     if(!request&&!quiet&&!image&&current==='gallery')page('gallery');
     request=true;if(!photosUnchanged)gallery();config();if(current==='library')library();if(!quiet)message('');
     if(current==='library'&&state?.mode==='library')libraryProgress();
  }catch(e){connection(false);if(!quiet)error(e)}finally{$('reload').disabled=false}
 }
 $('refresh').onclick=$('reload').onclick=()=>reload();
  setInterval(()=>{if(!standalone&&!document.hidden&&!thumbBusy&&!batchController&&!putTransferring()&&!$('wifiSdDialog')?.open&&(!online||current==='gallery'&&['usb','wifi'].includes(state?.mode)))reload(true)},online?20000:5000);
  window.addEventListener('online',()=>reload(true));
  window.addEventListener('offline',()=>{wifiPut?.pause();connection(false)});
 $('close').onclick=async()=>{
  try{await api('close','POST',{});document.body.replaceChildren('Сеанс завершён. Можно закрыть вкладку.')}catch(e){error(e)}
 };
 // Browser Image.decode consumes EXIF orientation exactly once. Only raw MYLO
 // sensor images without an orientation hint need the board's quarter turn.
  const sensorTurn=(img,f)=>img.width>img.height&&f&&!f.blob&&!f.oriented&&(/^MYLO_\d{6}\.JPG$/i.test(f.name)||f.sensor_raw===true&&/^MYLO_\d{6}_EDIT_\d{4}\.JPG$/i.test(f.name))?3:0;
  const initialTurn=(img,f)=>sensorTurn(img,f);
 // WebKit may reject a Blob URL even though the same image bytes are valid.
 // Keep the normal Blob path; only retry a bounded, supported image as data.
 function imageDataURL(blob){
  return new Promise((resolve,reject)=>{
   const reader=new FileReader();
   const finish=(error,value)=>{
    clearTimeout(timer);reader.onload=reader.onerror=reader.onabort=null;
    if(error)reject(error);else resolve(value);
   };
   const timer=setTimeout(()=>{
    finish(Error('Не удалось прочитать изображение вовремя'));
    try{reader.abort()}catch{}
   },15000);
   reader.onload=()=>{
    const data=reader.result;
    if(typeof data==='string'&&data.startsWith('data:'+blob.type+';base64,'))finish(null,data);
    else finish(Error('Не удалось прочитать изображение'));
   };
   reader.onerror=()=>finish(reader.error||Error('Не удалось прочитать изображение'));
   reader.onabort=()=>finish(Error('Чтение изображения отменено'));
   try{reader.readAsDataURL(blob)}catch(e){finish(e)}
  });
 }
 function loadDataImage(img,data){
  return new Promise((resolve,reject)=>{
   const finish=error=>{
    clearTimeout(timer);img.removeEventListener('load',loaded);img.removeEventListener('error',failed);
    if(error){img.removeAttribute('src');reject(error)}else resolve();
   };
   const loaded=()=>finish(img.naturalWidth&&img.naturalHeight?null:Error('Изображение недоступно'));
   const failed=()=>finish(Error('Изображение недоступно'));
   const timer=setTimeout(()=>finish(Error('Не удалось открыть изображение вовремя')),15000);
   img.addEventListener('load',loaded);img.addEventListener('error',failed);
   img.src=data;
  });
 }
 async function decodeInto(img,blob){
  let url,failure;
  try{
   url=URL.createObjectURL(blob);img.src=url;await img.decode();return false;
  }catch(e){failure=e}
  finally{if(url)URL.revokeObjectURL(url)}
  // Camera originals are limited to 16 MiB; do not inflate larger local files.
  if(!(blob instanceof Blob)||!blob.size||blob.size>16*1024*1024||!/^image\/(jpeg|png|webp)$/.test(blob.type))throw failure;
  await loadDataImage(img,await imageDataURL(blob));return true;
 }
 async function decode(blob){
  const img=new Image();await decodeInto(img,blob);
  if(img.width*img.height>48000000)throw Error('Файл больше 48 Мп');
  return img;
 }
  // Inspect orientation only; original bytes/metadata are never rewritten here.
  async function readExifOrientation(blob,file){
   try{
   const v=new DataView(await blob.slice(0,256*1024).arrayBuffer());
   if(v.getUint16(0)!==0xffd8)return;
   for(let i=2;i+10<v.byteLength;){
    const tag=v.getUint16(i),len=v.getUint16(i+2);
    if(tag===0xffda||len<2)break;
    if(tag===0xffe1&&v.getUint32(i+4)===0x45786966){
     const t=i+10,little=v.getUint16(t)===0x4949;
     const short=o=>v.getUint16(o,little),long=o=>v.getUint32(o,little);
     const root=t+long(t+4);
     for(let j=0;j<Math.min(short(root),512);j++){
      const at=root+2+j*12;
      if(short(at)===274&&short(at+2)===3&&long(at+4)===1&&short(at+8)>=1&&short(at+8)<=8&&file){file.oriented=true;file.orientation=short(at+8)}
     }
      return;
    }
    i+=len+2;
   }
  }catch{}
  }
 async function addLocal(list){
  if(batchController)return;
  const files=Array.from(list).filter(f=>/^image\/(jpeg|png|webp)$/.test(f.type)&&f.size<=80*1024*1024);
  if(!files.length)return message('Выберите JPEG, PNG или WebP до 80 МБ');
  const first=local.length;
  for(const blob of files){
   const file={blob,size:blob.size,name:blob.name,oriented:true,importIndex:local.length};
   await readExifOrientation(blob,file);local.push(file);
  }
  $('show').value='all';gallery();
  if(files.length===1)await open(local[first]);else page('gallery');
  if(list.length>files.length)message('Некоторые файлы недоступны. Поддерживаются JPEG, PNG и WebP до 80 МБ.');
 }
 document.querySelectorAll('.local').forEach(b=>b.onclick=()=>$('file').click());
 $('file').onchange=e=>{addLocal([...e.target.files]);e.target.value=''};
 window.ondragover=e=>{e.preventDefault();document.body.classList.add('drag')};
 window.ondragleave=e=>{if(!e.relatedTarget)document.body.classList.remove('drag')};
 window.ondrop=e=>{e.preventDefault();document.body.classList.remove('drag');addLocal([...e.dataTransfer.files])};
 const sliders=[...keys,...channels],titles=['Яркость','Контраст','Насыщенность','Температура','Экспозиция','Оттенок','Света','Тени','Точка белого','Точка чёрного','Резкость','Зерно','Виньетка','Выцветание'];
 const tune=f=>({base:f.base,p:[...f.p],extra:f.extra?[...f.extra]:Array(10).fill(0),curves:f.curves?clone(f.curves):neutralRGB()});
 const defaults=f=>({turn:image?initialTurn(image,photo):0,angle:0,autoCrop:true,fx:false,fy:false,crop:100,panX:0,panY:0,ratio:0,edge:0,quality:94,
  filter:tune(f),name:f.name});
  let opt,history=[],position=-1,batchList=[],frame,zoom=1,dx=0,dy=0;
  let historyKey='';
  function historyStore(){
   if(!historyKey)return;
   try{localStorage.setItem('mylo.editor.history.'+historyKey,JSON.stringify({version:1,items:history,position}))}catch{}
  }
  function historyLoad(key,initial){
   historyKey=key||'';
   if(!historyKey){history=[JSON.stringify(initial)];position=0;return false}
   try{
    const saved=JSON.parse(localStorage.getItem('mylo.editor.history.'+historyKey)||'null');
    if(saved?.version===1&&Array.isArray(saved.items)&&saved.items.length&&Number.isInteger(saved.position)&&
      saved.position>=0&&saved.position<saved.items.length){
      history=saved.items.map(raw=>{
       const {stamp,look,dateSource,manualDay,withTime,manualClock,...rest}=JSON.parse(raw);
       return JSON.stringify(rest);
      });
      position=saved.position;opt=JSON.parse(history[position]);return true
    }
   }catch{}
   history=[JSON.stringify(initial)];position=0;historyStore();return false;
  }
 const rangeIds=['angle','crop','panX','panY','quality'];
 const curve=()=>opt.filter.curves[$('channel').selectedIndex];
 function range(key,title,at,min,max){
  const row=document.createElement('label'),r=document.createElement('input');
  r.type='range';r.min=min;r.max=max;r.id=key;
  row.append(title,document.createElement('output'),r);$(at).append(row);
  return r;
 }
 sliders.forEach((key,i)=>{
  const r=range(key,titles[i],i<10?'sliders':'details',i<10?-100:0,100);
  r.oninput=()=>{(i<4?opt.filter.p:opt.filter.extra)[i<4?i:i-4]=+r.value;preview()};
  r.onchange=record;
 });
 rangeIds.forEach(key=>{
  const r=$(key);r.oninput=()=>{opt[key]=+r.value;preview()};r.onchange=record;
 });
  function record(){
   const snap=JSON.stringify(opt);if(history[position]===snap)return;
   history.splice(position+1);history.push(snap);if(history.length>80)history.shift();
   position=history.length-1;historyStore();restore();
 }
 function restore(){
  opt=JSON.parse(history[position]);
  $('undo').disabled=!position;$('redo').disabled=position===history.length-1;
  active=items.find(f=>f.name===opt.name);
  $('recipe').value=active&&!active.hidden?items.indexOf(active):'';
  $('update').hidden=!active||active.factory||active.hidden;
  sliders.forEach((key,i)=>$(key).value=i<4?opt.filter.p[i]:opt.filter.extra[i-4]);
  rangeIds.forEach(k=>$(k).value=opt[k]);
  $('resolution').value=edges.indexOf(opt.edge);
  $('ratio').value=Array.from($('ratio').options).find(o=>+o.value===opt.ratio).value;
  $('autoCrop').checked=opt.autoCrop;
  $('graph').dataset.channel=$('channel').selectedIndex;
  for(const k of ['X','Y'])$('flip'+k).setAttribute('aria-pressed',opt['f'+k.toLowerCase()]);
  preview();
 }
 function use(f){opt.filter=tune(f);opt.name=f.name;record()}
  $('undo').onclick=()=>{if(position>0){position--;historyStore();restore()}};
  $('redo').onclick=()=>{if(position<history.length-1){position++;historyStore();restore()}};
   $('reset').onclick=()=>{opt=defaults(clean());record();fit();};
 $('recipe').onchange=e=>use(items[+e.target.value]);
 $('compare').onclick=()=>{$('splitBox').hidden=!$('splitBox').hidden;$('compare').setAttribute('aria-pressed',!$('splitBox').hidden);preview()};
 $('split').oninput=()=>preview();
  for(const [id,n] of Object.entries({left:3,right:1,half:2})){
   $(id).onclick=()=>{
    opt.turn+=n;
   if(n%2)[opt.fx,opt.fy]=[opt.fy,opt.fx];
   record();fit();
  };
 }
 for(const k of ['X','Y'])$('flip'+k).onclick=()=>{const p='f'+k.toLowerCase();opt[p]=!opt[p];record()};
 for(const key of ['resolution','ratio','autoCrop'])$(key).onchange=e=>{
  const el=e.target;
  opt[key==='resolution'?'edge':key]=key==='resolution'?edges[+el.value]:el.type==='checkbox'?el.checked:+el.value;record();
 };
 const tools=document.querySelectorAll('[data-tool]');
 tools.forEach(b=>b.onclick=()=>{
  for(const t of tools){$(t.dataset.tool).hidden=t!==b;t.setAttribute('aria-pressed',t===b)}
  document.querySelector('.tuning').scrollTop=0;
 });
 neutral().forEach((v,i)=>{
  const r=range('knot'+i,'Вход '+v,'knots',0,255);
  r.oninput=()=>{curve()[i]=+r.value;preview()};r.onchange=record;
 });
 $('linear').onclick=()=>{opt.filter.curves[$('channel').selectedIndex]=neutral();record()};
 $('channel').onchange=()=>graph();
 function graph(){
  const g=$('graph').getContext('2d'),w=280,h=136;
  g.clearRect(0,0,w,h);g.strokeStyle='#ddd2c9';g.lineWidth=1;
  g.beginPath();
  for(let i=1;i<4;i++){g.moveTo(w*i/4,0);g.lineTo(w*i/4,h);g.moveTo(0,h*i/4);g.lineTo(w,h*i/4)}
  g.stroke();g.strokeStyle=g.fillStyle=['#d64758','#239a78','#4760d8'][$('channel').selectedIndex];g.lineWidth=2;
  curve().forEach((v,i)=>{
   const x=5+(w-10)*neutral()[i]/255,y=5+(h-10)*(1-v/255);
   const r=$('knot'+i);r.value=v;r.previousElementSibling.value=v;
   if(!i){g.beginPath();g.moveTo(x,y)}else g.lineTo(x,y);
  });g.stroke();
  curve().forEach((v,i)=>{g.beginPath();g.arc(5+(w-10)*neutral()[i]/255,5+(h-10)*(1-v/255),4,0,2*Math.PI);g.fill()});
 }
 const chart=$('graph');let point;
 chart.onpointerdown=e=>{chart.setPointerCapture(e.pointerId);point=Math.max(0,Math.min(4,Math.round(4*e.offsetX/chart.clientWidth)));chart.onpointermove(e)};
 chart.onpointermove=e=>{if(chart.hasPointerCapture(e.pointerId)){curve()[point]=Math.round(clamp(255*(131-e.offsetY*136/chart.clientHeight)/126));preview()}};
 chart.onlostpointercapture=record;
 function preview(){
  [...sliders,...rangeIds].forEach(k=>$(k).previousElementSibling.value=$(k).value);
  graph();$('compat').textContent=lightRecipe(opt.filter)?'Совместимо с камерой':'Только редактор · дополнительные эффекты';
  cancelAnimationFrame(frame);
  if(image)frame=requestAnimationFrame(()=>{
   if(!image)return;
   try{
    const {W,H}=render($('preview'),image,opt,innerWidth<700?600:940,photo,$('splitBox').hidden?0:+$('split').value);
    $('outputSize').textContent=W+' × '+H+' · JPEG · '+opt.quality+'%';
   }catch(e){error(e)}
  });
 }
 const viewer=$('viewer'),points=new Map();
 function transform(){
  zoom=Math.min(8,Math.max(1,zoom));
  const canvas=$('preview'),bound=(v,side)=>Math.max(-side/2,Math.min(side/2,v));
  dx=bound(dx,Math.max(0,zoom*canvas.clientWidth-viewer.clientWidth));
  dy=bound(dy,Math.max(0,zoom*canvas.clientHeight-viewer.clientHeight));
  canvas.style.transform='translate('+dx+'px,'+dy+'px) scale('+zoom+')';
  $('fit').textContent=Math.round(zoom*100)+'%';
 }
 function fit(){dx=dy=0;zoom=1;transform()}
 $('fit').onclick=fit;$('in').onclick=()=>{zoom*=1.3;transform()};$('out').onclick=()=>{zoom/=1.3;transform()};
 viewer.onwheel=e=>{e.preventDefault();zoom*=e.deltaY>0?.9:1.1;transform()};
  viewer.onpointerdown=e=>{if(e.target.closest('button'))return;viewer.setPointerCapture(e.pointerId);points.set(e.pointerId,{x:e.clientX,y:e.clientY,lastX:e.clientX,lastY:e.clientY})};
  viewer.onpointerup=viewer.onpointercancel=e=>{
   const p=points.get(e.pointerId);
   if(p&&points.size===1&&zoom<=1.05&&!e.type.endsWith('cancel')){
    const dx=e.clientX-p.x,dy=e.clientY-p.y;
    if(Math.abs(dx)>64&&Math.abs(dx)>Math.abs(dy)*1.3){
     const index=visible.findIndex(f=>f.baseId===photo?.baseId),next=visible[index+(dx<0?1:-1)];if(next)open(next);
    }
   }
   points.delete(e.pointerId);
  };
  viewer.onlostpointercapture=e=>points.delete(e.pointerId);
 viewer.onpointermove=e=>{
  const p=points.get(e.pointerId);if(!p)return;
   if(points.size===1){dx+=e.clientX-p.lastX;dy+=e.clientY-p.lastY}
   else{
    const q=[...points.values()].find(a=>a!==p),before=Math.hypot(q.lastX-p.lastX,q.lastY-p.lastY),after=Math.hypot(q.lastX-e.clientX,q.lastY-e.clientY);
    zoom*=after/Math.max(1,before);
   }
   p.lastX=e.clientX;p.lastY=e.clientY;transform();
 };
  $('expand').onclick=async()=>{
   if(!viewer.classList.contains('full')){
    viewer.classList.add('full');document.body.classList.add('expanded');fit();
    try{await viewer.requestFullscreen?.()}catch{}
   }else{
    if(document.fullscreenElement)try{await document.exitFullscreen()}catch{}
    viewer.classList.remove('full');document.body.classList.remove('expanded');fit();
   }
  };
  document.addEventListener('fullscreenchange',()=>{
   if(!document.fullscreenElement){viewer.classList.remove('full');document.body.classList.remove('expanded')}
  });
 document.addEventListener('keydown',e=>{
  if(current!=='editor'||batchController)return;
  if(e.key==='Escape'&&viewer.classList.contains('full'))return $('expand').click();
  if(['INPUT','SELECT'].includes(e.target.tagName))return;
  const mod=e.ctrlKey||e.metaKey;
  const id=mod?(e.code==='KeyZ'?(e.shiftKey?'redo':'undo'):e.code==='KeyY'?'redo':null):
   ({KeyF:'expand',KeyR:e.shiftKey?'left':'right',KeyC:'compare',Equal:'in',Minus:'out',Digit0:'fit'})[e.code];
  if(id){e.preventDefault();$(id).click()}
 });

 const editName=f=>f.name.replace(/\.[^.]+$/,'')+'_EDIT.JPG';
 async function jpeg(img,settings,file){
  const c=document.createElement('canvas');
  try{
   render(c,img,settings,Infinity,file);
   const blob=await new Promise(done=>c.toBlob(done,'image/jpeg',settings.quality/100));
   if(!blob)throw Error('Не удалось сохранить JPEG');
   return blob;
  }finally{c.width=c.height=1}
 }
  const copyName=f=>f.blob?f.name:f.name.replace(/\.jpg$/i,'_PHOTO.JPG');
  async function photoCopy(f,blob){
   if(f.blob)return blob;
   // Read this JPEG's own EXIF even if its thumbnail has not loaded yet.
   const meta={name:f.name,sensor_raw:f.sensor_raw};await readExifOrientation(blob,meta);
   const img=await decode(blob),turn=sensorTurn(img,meta);
   if(!turn&&!(meta.orientation>1))return blob;
   const c=document.createElement('canvas');
   try{
    c.width=turn?img.height:img.width;c.height=turn?img.width:img.height;
    const g=c.getContext('2d');
    if(!g)throw Error('Не удалось подготовить фото');
    if(turn)g.setTransform(0,-1,1,0,0,img.width);
    g.drawImage(img,0,0);
    const result=await new Promise(done=>c.toBlob(done,'image/jpeg',.94));
    if(!result||result.type!=='image/jpeg')throw Error('Не удалось сохранить JPEG');
    return result;
   }finally{c.width=c.height=1}
  }
  $('savePhoto').onclick=async()=>{
   const f=photo,blob=sourceBlob;
   if(!f||!blob)return;
   try{save(await photoCopy(f,blob),copyName(f))}catch(e){error(e)}
  };
  $('original').onclick=async()=>{
    const f=photo;if(!f)return;
    try{save(sourceBlob||await fileBlob(f),f.name)}catch(e){error(e)}
    };
   $('downloadFile').onclick=async()=>{
    const f=photo;if(!f)return;
    try{
      if(savedExport?.settings===exportSettings()){
       save(savedExport.blob||await photoCopy(f,await fileBlob(f)),savedExport.blob?editName(f.original||f):f.name);
      }else{
       save(await jpeg(image,opt,f),editName(f.original||f));
      }
    }catch(e){error(e)}
   };
   const canStoreEdit=f=>!!f&&(!!f.blob||standalone||demo()||state?.mode==='library'&&!!f.baseId);
   $('download').onclick=async()=>{
    const f=photo;
    if(!image||!canStoreEdit(f))return;
    const localLibraryEdit=state?.mode==='library'&&f.baseId&&!f.blob;
    const button=$('download'),label=button.textContent,opening=seq,settings=exportSettings();
    button.disabled=true;button.textContent='Сохраняем…';
    try{
     const result=await jpeg(image,opt,f);
     if(localLibraryEdit){
      const response=await fetch('/api/library/edit/'+encodeURIComponent(f.original?.id||f.id||f.name),
        {method:'PUT',cache:'no-store',headers:{'Content-Type':'image/jpeg'},body:result});
      if(!response.ok)throw Error((await response.json().catch(()=>({}))).error||'Не удалось сохранить локальную обработку');
      await reload(true);message('Локальная обработка сохранена. Оригинал не изменён.');
      if(opening===seq&&photo===f&&current==='editor')savedExport={settings,blob:result};
     }else save(result,editName(f));
    }catch(e){error(e)}finally{if(opening===seq){button.disabled=!image;button.textContent=label}}
   };
 function palette(){
  const c=document.createElement('canvas');c.width=800;c.height=600;
  const g=c.getContext('2d'),sky=g.createLinearGradient(0,0,0,600);
  sky.addColorStop(0,'#5190b9');sky.addColorStop(.58,'#ffc398');sky.addColorStop(1,'#f57866');
  g.fillStyle=sky;g.fillRect(0,0,800,600);
  g.fillStyle='#ffefb3';g.beginPath();g.arc(495,257,106,0,7);g.fill();
  ['#bc7275','#854e68','#42394f','#24263b'].forEach((v,i)=>{
   g.beginPath();g.fillStyle=v;g.moveTo(0,600);
   for(let x=0;x<=800;x++)g.lineTo(x,314+59*i+Math.sin(x*.009+i*1.9)*57+Math.cos(x*.021+i*6)*18);
   g.lineTo(800,600);g.fill();
  });return c;
 }
  async function open(f,item=clean(),batch=[]){
   savedExport=null;const id=++seq;photo=f;image=sourceBlob=null;batchList=batch;
  $('renderBatch').hidden=$('batchNote').hidden=!batch.length;
  $('batchNote').textContent='Выбрано · '+batch.length+'. Общие настройки применятся к каждому кадру в ZIP.';
   wifiDelete.sync();wifiPut?.sync();
  $('filename').textContent=f?.name||'Палитра';$('loading').textContent='Открываем…';
    $('preview').width=1;$('preview').height=1;$('download').disabled=$('downloadFile').disabled=$('reset').disabled=true;
   $('original').hidden=false;
   const storedEdit=canStoreEdit(f);
   $('download').hidden=!storedEdit;
   $('downloadFile').classList.toggle('hot',!storedEdit);
   $('download').textContent=state?.mode==='library'&&f?.baseId&&!f.blob?'Сохранить обработку':'Скачать обработку';
  $('savePhoto').disabled=$('original').disabled=true;
  if(!$('splitBox').hidden)$('compare').click();
   fit();opt=defaults(item);history=[];position=-1;
   // Store the first history entry only once the image orientation is known.
   historyKey='';record();page('editor');message('');
  $('editor').querySelector('.panel').inert=true;
  try{
    // Display and edit exactly the single selected current representation.
     // No write to the card; the original remains untouched in storage.
     const blob=f?await fileBlob(f):null;
     if(f&&!f.blob)await readExifOrientation(blob,f);
     const img=f?await decode(blob):palette();
    if(id!==seq)return;
    image=img;sourceBlob=blob;$('savePhoto').disabled=$('original').disabled=$('download').disabled=$('downloadFile').disabled=!f;$('reset').disabled=false;
    $('loading').textContent='';opt=defaults(item);history=[];position=-1;
    // USB and Wi-Fi may expose unrelated photos with identical filenames.
    historyLoad(f?JSON.stringify(f.blob?[state?.mode,f.source_id,f.id||f.name,f.size]:['frame-v2',state?.mode,f.source_id,f.id||f.name,f.size]):'',opt);restore();
   if(f?.edited&&item===clean()&&exportSettings()===JSON.stringify(defaults(clean())))savedExport={settings:exportSettings()};
   if(current==='library')library();
  }catch(e){if(id===seq){$('loading').textContent='Фото недоступно';error(e)}}
  finally{if(id===seq){$('editor').querySelector('.panel').inert=false;wifiDelete.sync();wifiPut?.sync()}}
 }
 function clean(){return items.find(f=>f.factory&&!f.base)}
 function commit(next){
  const data={version:1,items:next};
  try{validate(data)}catch(e){error(e);return false}
  items=next;message('Набор сохранён');
  try{localStorage.setItem(storage,JSON.stringify(data))}catch{message('Доступно только до закрытия страницы. Экспортируйте набор.')}
  library();if(opt)restore();return true;
 }
 function add(f,title){
  const name=prompt('Название фильтра',title)?.trim();if(!name)return;
  const row={name,...tune(f),hidden:false,factory:false};
  if(commit([...items,row])&&current==='editor')use(row);
 }
 $('store').onclick=()=>add(opt.filter,!active||active.factory?'':active.name+' +');
 $('update').onclick=()=>{
  if(!active||active.factory||!confirm('Обновить фильтр «'+active.name+'»?'))return;
  const updated={...active,...tune(opt.filter)};
  if(commit(items.map(v=>v===active?updated:v)))use(updated);
 };
 $('create').onclick=()=>open(photo||local[0]||state?.photos[0]);
 $('restore').onclick=()=>{if(confirm('Восстановить исходные фильтры? Остальные сохранятся.'))commit([...starter(),...items.filter(f=>!f.factory&&!starter().some(s=>s.name===f.name))])};
 const json=(data,name)=>save(new Blob([JSON.stringify({version:1,...data})],{type:'application/json'}),name+'.json');
 $('export').onclick=()=>json({items},'MYLO');
 $('import').onclick=()=>$('load').click();
 $('load').onchange=async e=>{
  const file=e.target.files[0];if(!file)return;e.target.value='';
  try{
   if(file.size>65536)throw Error('Слишком большой файл');
   const data=JSON.parse(await file.text());
   if(data.version===1&&data.filter){
    checkItem(data.filter);add(data.filter,data.filter.name);
   }else{
    const next=validate(data);
    if(confirm('Заменить текущий набор?'))commit(next);
   }
  }catch(e){error(e)}
 };
 let onlyStars=false,writing=false;
 $('onlyStars').onclick=()=>{$('onlyStars').setAttribute('aria-pressed',onlyStars=!onlyStars);library()};
   async function upload(slot,f){
    if(writing||!cameraReady()||putBlocked()||!Number.isInteger(slot)||slot<0||slot>=4)return message('Сначала выберите место на камере');
    if(f&&(!items.includes(f)||f.hidden||f.factory||!compatible(f)))return message('Выберите видимый совместимый пользовательский фильтр');
    const old=state.recipes[slot],recipe=f?{version:1,name:f.name,p:f.p,base:f.base}:null;
   if(!f&&!old)return message('Место свободно');
   if(old&&!confirm((f?'Заменить':'Удалить')+' «'+old.name+'» на камере?'))return;
   writing=true;$('library').inert=true;message('Запись…');
  try{
   const result=await api('recipe','PUT',{slot,recipe},{'If-Match':'"'+state.revision+'"'});
   const saved=result.recipes[slot];
   if(recipe?(saved?.name!==recipe.name||saved.base!==recipe.base||String(saved.p)!==String(recipe.p)):saved!==null)throw Error('Камера не подтвердила запись');
    state=await api('state');config();library();
    const virtual=state.mode==='demo'||state.demo===true;
    message(virtual
     ?(f?'Виртуальная камера: фильтр сохранён в слоте '+(slot+1)+'.':'Виртуальная камера: слот '+(slot+1)+' освобождён.')
     :(f?'Камера подтвердила фильтр. Выберите его в настройках камеры.':'Камера подтвердила освобождение слота.'));
    window.scrollTo(0,0);
   }catch(e){error(e)}finally{writing=false;$('library').inert=false}
  }
  function library(){
  const panel=$('cameraRecipes'),sync=cameraReady()&&Array.isArray(state?.recipes);
   panel.replaceChildren();panel.hidden=!sync;
   if(sync){
    const heading=document.createElement('strong');
    heading.textContent=state.mode==='demo'||state.demo===true?'Виртуальная камера · 4 слота':'Камера · 4 слота';
    panel.append(heading);
    state.recipes.forEach((r,i)=>{
     const card=document.createElement('div');card.className='recipe-slot';card.dataset.slot=i;
     const title=document.createElement('strong');title.textContent='Слот '+(i+1);
     const current=document.createElement('span');current.className='recipe-slot-state';current.textContent=r?.name||'Свободен';
     const select=document.createElement('select');select.setAttribute('aria-label','Рецепт для слота '+(i+1));
     select.append(new Option('Выберите рецепт',''));
     items.forEach((f,j)=>{if(!f.hidden&&!f.factory&&compatible(f))select.append(new Option(f.name,j))});
     const selected=items.findIndex(f=>!f.hidden&&!f.factory&&compatible(f)&&f.name===r?.name);
     if(selected>=0)select.value=String(selected);
     const saveButton=document.createElement('button');saveButton.textContent='Загрузить в камеру';
     saveButton.disabled=select.value==='';
     saveButton.onclick=()=>{
      const index=select.value===''?-1:Number(select.value),recipe=index>=0?items[index]:null;
      if(!recipe||recipe.hidden||recipe.factory||!compatible(recipe))return message('Выберите видимый совместимый пользовательский фильтр');
      upload(i,recipe);
     };
     const clear=document.createElement('button');clear.textContent='Освободить';clear.disabled=!r;
     clear.onclick=()=>upload(i,null);
     select.onchange=()=>{saveButton.disabled=select.value===''};
     card.append(title,current,select,saveButton,clear);panel.append(card);
    });
   }
  $('list').replaceChildren();$('recipe').replaceChildren();
  const sample=image||palette(),orientation=image?initialTurn(image,photo):0;
  items.forEach((f,i)=>{
   if(!f.hidden)$('recipe').add(new Option(f.name,i));
   if(onlyStars&&!f.fav)return;
   const row=document.createElement('div'),title=document.createElement('strong'),note=document.createElement('small'),c=document.createElement('canvas');
   row.className='row';title.textContent=f.name;note.textContent=(f.factory?'Заводской':!lightRecipe(f)?'Только редактор':compatible(f)?'Для камеры':'Переименуйте для камеры')+(f.hidden?' · скрыт':'');
   render(c,sample,{...defaults(f),turn:orientation},226);
   title.append(note);row.append(c,title);
   function button(text,action,disabled=false){
    const b=document.createElement('button');b.textContent=text;b.onclick=action;b.disabled=disabled;row.append(b);
   }
   const move=d=>{const next=[...items];[next[i],next[i+d]]=[next[i+d],next[i]];commit(next)};
   const replace=change=>commit(items.map(v=>v===f?{...v,...change}:v));
   button('Открыть',()=>open(photo,f),f.hidden);
   button(f.fav?'★':'☆',()=>replace({fav:!f.fav}));
   button('Копия',()=>add(f,f.name+' +'));
   button('↑',()=>move(-1),!i);button('↓',()=>move(1),i===items.length-1);
   if(f!==clean())button(f.hidden?'Показать':'Скрыть',()=>replace({hidden:!f.hidden}));
   if(!f.factory){
    button('Имя',()=>{const name=prompt('Название',f.name)?.trim();if(name)replace({name})});
    button('Удалить',()=>{if(confirm('Удалить '+f.name+'?'))commit(items.filter(v=>v!==f))});
   }
   button('JSON ↓',()=>json({filter:f},'MYLO_filter'));
    $('list').append(row);
  });
  if(opt)$('recipe').value=items.indexOf(active);
 }
 const wifiDelete=mobileSdDelete({
  putBlocked,putHint:()=>state?.mobile_put_v2===1,putCapability:v=>wifiPut?.capability(v),putSync:()=>wifiPut?.sync(),
  live:()=>online&&state?.mode==='wifi'&&state.sd===true&&!state.demo&&!state.simulated_usb&&!state.virtual_source,
  selected:()=>current==='editor'&&image&&photo&&!photo.blob&&!batchList?.length?photo:null,
     bulkSelected:()=>current==='gallery'&&!batchController?selected():[],
   resumeThumbnails:nextThumb,
   read:fileBlob,
  async preview(img,blob,f){
   await readExifOrientation(blob,f);await decodeInto(img,blob);
   img.classList.toggle('sensor',sensorTurn({width:img.naturalWidth,height:img.naturalHeight},f)===3);
  },
  async refresh(){page('gallery');await reload(true)}
 });
 wifiPut=mobilePutQueue({
  live:()=>online&&state?.mode==='wifi'&&state.sd===true&&state.mobile_put_v2===1&&!state.demo&&!state.simulated_usb&&!state.virtual_source,
  selected:()=>current==='editor'&&image&&photo&&!photo.blob&&!batchList?.length?photo:null,
  deleteBusy:()=>!!wifiDelete.blocksPut?.()||writing||$('reload').disabled||!!batchController,
  snapshot:()=>{const f=photo,img=image,blob=sourceBlob,settings=clone(opt);return f&&img&&blob?{f,blob,render:()=>jpeg(img,settings,f)}:null},
  read:fileBlob,readState:()=>api('state'),
  accept(s){state=s;connection(true);$('spec').textContent='Кадров · '+galleryFrames(s.photos).length;if(current==='gallery')gallery();},
  changed(busy){if(busy===lastPutBlocked)return;lastPutBlocked=busy;wifiDelete.sync();if(!busy)nextThumb();}
 });
 library();page('gallery');reload();
}
// Camera AP runs on http://192.168.4.1: verify the exact preview bytes even
// when Web Crypto requires HTTPS. Standard SHA-256 compression, bounded by the
// existing 16 MiB JPEG limit and with no duplicate whole-file padding.
async function wifiPreviewSha(blob){
 const buf=await blob.arrayBuffer();
 const subtle=globalThis.crypto?.subtle;
 if(subtle)return Array.from(new Uint8Array(await subtle.digest('SHA-256',buf)),v=>v.toString(16).padStart(2,'0')).join('');
 const k=[
  0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
  0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
  0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
  0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
  0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
  0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
  0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
  0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2];
 const h=Uint32Array.of(0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19);
 const w=new Uint32Array(64),rotate=(x,n)=>(x>>>n)|(x<<(32-n));
 function block(data,offset){
  for(let i=0;i<16;i++)w[i]=data.getUint32(offset+i*4);
  for(let i=16;i<64;i++){
   const x=w[i-15],y=w[i-2];
   w[i]=w[i-16]+(rotate(x,7)^rotate(x,18)^(x>>>3))+w[i-7]+(rotate(y,17)^rotate(y,19)^(y>>>10));
  }
  let [a,b,c,d,e,f,g,j]=h;
  for(let i=0;i<64;i++){
   const t1=(j+(rotate(e,6)^rotate(e,11)^rotate(e,25))+((e&f)^(~e&g))+k[i]+w[i])>>>0;
   const t2=((rotate(a,2)^rotate(a,13)^rotate(a,22))+((a&b)^(a&c)^(b&c)))>>>0;
   j=g;g=f;f=e;e=(d+t1)>>>0;d=c;c=b;b=a;a=(t1+t2)>>>0;
  }
  h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=j;
 }
 const data=new DataView(buf),whole=buf.byteLength-buf.byteLength%64;
 for(let p=0;p<whole;p+=64)block(data,p);
 const left=buf.byteLength-whole,pad=new Uint8Array(left<56?64:128),tail=new DataView(pad.buffer);
 pad.set(new Uint8Array(buf,whole));pad[left]=128;
 tail.setUint32(pad.length-4,buf.byteLength*8);
 for(let p=0;p<pad.length;p+=64)block(tail,p);
 return Array.from(h,v=>v.toString(16).padStart(8,'0')).join('');
}
// Match per-photo roles, not gallery thumbnail/group ordering. Local imports
// and downloaded copies are never candidates for an SD operation.
 function wholeGroup(f){
  const jpeg=/^MYLO_([0-9]{6})(?:_EDIT_([0-9]{4}))?\.JPG$/;
  const roles=f?.sdWhole;
  if(!Array.isArray(roles)||roles.length<1||roles.length>2)return null;
  const m=jpeg.exec(f.name),o=jpeg.exec(roles[0]?.name||'');
  if(!m||!o||!Number(m[1])||o[2]||m[1]!==o[1])return null;
  if(roles.some(r=>!Number.isSafeInteger(r.size)||r.size<1||r.size>16*1024*1024||r.source_id!==f.source_id))return null;
  if(roles.length===2){
   const e=jpeg.exec(roles[1].name);
   if(!e||!e[2]||!Number(e[2])||e[1]!==o[1])return null;
  }
  const current=roles.at(-1);
  if(f.name!==current.name||f.size!==current.size)return null;
  return {number:Number(o[1]),action:'delete_photo',selected:roles.map(r=>({...r}))};
 }
 function wifiBulkGroups(files){
  const groups=new Map();let locals=0;
  for(const f of files){
   if(f.blob){locals++;continue}
   const group=wholeGroup(f);
   if(!group)throw Error('Снимок только для просмотра. Снимите его выбор или обновите список.');
   const prior=groups.get(group.number);
   if(prior&&JSON.stringify(prior.selected)!==JSON.stringify(group.selected))throw Error('Данные изменились. Обновите список.');
   groups.set(group.number,group);
  }
  return {groups:[...groups.values()],locals};
 }
function mobileSdDelete(view){
 const open=$('wifiSdOpen'),bulk=$('wifiSdBulk'),resume=$('wifiSdResume'),dialog=$('wifiSdDialog');
 if(!open||!bulk||!resume||!dialog)return {sync(){}};
 const box=$('wifiSdContent'),status=$('wifiSdStatus'),close=$('wifiSdClose');
 const slot='mylo.wifi-delete.pending.v1.',bulkSlot='mylo.wifi-delete.bulk-info.v1.',apRoot='/api/v1/photos/';
 const actions=['delete_edit','delete_photo'];
 const hex=(v,n)=>typeof v==='string'&&v.length===n&&/^[0-9a-f]+$/.test(v)&&/[1-9a-f]/.test(v);
 const allowed=v=>Array.isArray(v)&&v.length>0&&v.length<=2&&new Set(v).size===v.length&&v.every(a=>actions.includes(a));
 const jpeg=/^MYLO_([0-9]{6})(?:_EDIT_([0-9]{4}))?\.JPG$/;
 const number=name=>{const m=jpeg.exec(name);return m&&(!m[2]||Number(m[2]))?Number(m[1]):0};
 const size=n=>Number.isSafeInteger(n)&&n>=1&&n<=16*1024*1024;
 const ready=v=>v?.version===1&&v.ok===true&&v.state==='READY';
 const say=t=>status.textContent=t;
 const changed='Данные изменились. Обновите список и откройте снимок заново.';
 const unknown='Результат не подтверждён. Не повторяйте удаление; проверьте результат.';
 const recovery='Требуется восстановление SD. Не повторяйте удаление.';
 let caps=null,negotiating=false,attempted=false,epoch=0,busy=false,plan=null,bulkScan=false,bulkCancelled=false;
 function load(key){
  if(!key){
   const keys=[];
   for(let i=0;i<localStorage.length;i++){
    const k=localStorage.key(i);if(k?.startsWith(slot))keys.push(k);
   }
   key=keys.sort()[0];if(!key)return null;
  }
  const raw=localStorage.getItem(key);if(!raw)return null;
  const p=JSON.parse(raw);
  if(!hex(p?.source_id,32)||!hex(p.op_id,32)||!hex(p.digest,64)||!Array.isArray(p.files)||!p.files.length||
     p.files.length>2||p.files.some(f=>!number(f))||new Set(p.files).size!==p.files.length||
     Object.keys(p).length!==4||key!==slot+p.op_id)throw Error('Сохранённый результат повреждён. Не повторяйте удаление.');
  return p;
 }
 function pending(){try{return load()}catch{return true}}
 function paint(){
  const p=pending(),live=view.live();
  const blocked=!!view.putBlocked?.(),eligible=live&&caps?.actions.includes('delete_photo')&&!p&&!blocked;
  open.hidden=!eligible||!wholeGroup(view.selected());
  const selection=view.bulkSelected().filter(f=>!f.blob),count=selection.length,readonly=selection.some(f=>!wholeGroup(f));
  bulk.hidden=!eligible;bulk.disabled=busy||!count||readonly;
  bulk.textContent=readonly?'Есть снимки только для просмотра':'Удалить отмеченные'+(count?' ('+count+')':'');
  resume.hidden=!live||!p||blocked;view.putSync?.();
 }
 async function request(op,body,access){
  const ctrl=new AbortController(),timeout=setTimeout(()=>ctrl.abort(),30000);
  try{
   const r=await fetch(apRoot+op,{method:'POST',credentials:'same-origin',cache:'no-store',
    redirect:'error',headers:{'Content-Type':'application/json',...(access?{'X-MYLO-Session':access.session_id}:{})},
    body:JSON.stringify(body),signal:ctrl.signal});
   const v=await r.json();
   if(!r.ok||v?.version!==1||v.ok!==true){
    const e=Error(v?.code==='RECOVERY_REQUIRED'?recovery:
     ['STALE','CONFLICT','WRONG_CARD','NOT_FOUND','EXPIRED'].includes(v?.code)?changed:
     v?.code==='BUSY'?'Карта сейчас занята. Закройте окно и проверьте список.':'Камера не подтвердила запрос.');
    e.code=v?.code;throw e;
   }
   return v;
  }finally{clearTimeout(timeout)}
 }
 async function negotiate(){
  const v=await request('caps',{});
  if(!ready(v)||v.photo_mutations!==1||!hex(v.source_id,32)||!hex(v.session_id,32)||!allowed(v.actions))
   throw Error(v.code==='RECOVERY_REQUIRED'?recovery:'Эта прошивка не разрешает удаление с SD.');
  return v;
 }
 function sync(){
  if(!view.live()||view.putBlocked?.()){caps=null;attempted=false;++epoch;paint();return}
  paint();if(pending()||attempted||negotiating)return;
  attempted=negotiating=true;const e=epoch;
  negotiate().then(async v=>{if(e!==epoch||!view.live()||view.putBlocked?.())return;caps=v;
    if(view.putHint?.()){try{const p=await request('put_caps',{},v);if(e===epoch&&validPutCaps(p,v.source_id))view.putCapability?.(p)}catch{view.putCapability?.(null)}}
   }).catch(()=>{}).finally(()=>{
   negotiating=false;paint();if(e!==epoch&&view.live())sync();
  });
 }
 function button(label,fn){
  const b=document.createElement('button');b.type='button';b.textContent=label;b.onclick=fn;return b;
 }
 function run(fn){
  if(busy||view.putBlocked?.())return;
  busy=true;close.disabled=true;box.inert=true;
  Promise.resolve().then(fn).catch(e=>say(e.message||'Камера не ответила.')).finally(()=>{
   busy=false;close.disabled=false;box.inert=false;paint();
  });
 }
  async function abortPlan(strict=false){
   const p=plan;plan=null;if(!p)return;
   try{
    const r=await request('abort',p.credentials,p.access);
    if(strict&&(r.state!=='ABORTED'||r.op_id!==p.credentials.op_id))throw Error('Не удалось подтвердить отмену подготовки.');
   }catch(e){if(strict)throw e} // No COMMIT has been sent for this plan.
  }
  async function cancelAndClose(){
   await abortPlan();box.replaceChildren();dialog.close();view.resumeThumbnails();
  }
  function cancel(){
   if(busy&&bulkScan){bulkCancelled=true;close.disabled=true;say('Отмена после текущей проверки…');return}
   run(cancelAndClose);
  }
  close.onclick=cancel;
  dialog.addEventListener('cancel',e=>{e.preventDefault();cancel()});
  function loadBulk(p){
   try{
    const v=JSON.parse(localStorage.getItem(bulkSlot+p.op_id)||'null');
    const names=a=>Array.isArray(a)&&a.length<=10000&&a.every(f=>typeof f==='string'&&number(f)>0)&&new Set(a).size===a.length;
    if(v&&names(v.done)&&names(v.remaining)&&Number.isSafeInteger(v.locals)&&v.locals>=0)return v;
   }catch{}
   return null;
  }
  function summary(done,uncertain,remaining,locals){
   const list=xs=>xs.length?xs.join(', '):'нет';
   return 'Подтверждено удалённых JPEG: '+done.length+' · '+list(done)+
    (uncertain.length?'\nРезультат не подтверждён: '+list(uncertain):'')+
    '\nНе начато / не удалено: '+remaining.length+' · '+list(remaining)+
    (locals?'\nЛокальные файлы сохранены: '+locals:'')+'\nСкачанные копии сохранены.';
  }
  function settle(result,p){
   if(result?.op_id!==p.op_id||!Number.isSafeInteger(result.generation)||result.generation<0||
      !['DONE','ABORTED'].includes(result.state))return null;
   const saved=load(slot+p.op_id);
   if(saved?.op_id!==p.op_id||saved.digest!==p.digest||saved.source_id!==p.source_id||
      JSON.stringify(saved.files)!==JSON.stringify(p.files))return null;
   const extra=loadBulk(p);localStorage.removeItem(slot+p.op_id);
   try{localStorage.removeItem(bulkSlot+p.op_id)}catch{}
   return {state:result.state,extra};
  }
  async function finish(result,p){
   const settled=settle(result,p);
   if(!settled){offerStatus(p);return}
   box.replaceChildren();
   if(settled.state==='ABORTED'){
    say('Камера подтвердила отмену. Файлы не удалены.'+(settled.extra?'\n'+summary(settled.extra.done,[],[...p.files,...settled.extra.remaining],settled.extra.locals):''));return;
   }
   say('Удалено с карты SD: '+p.files.join(', ')+'. Скачанные копии сохранены.'+(settled.extra?'\n'+summary([...settled.extra.done,...p.files],[],settled.extra.remaining,settled.extra.locals)+'\nОставшиеся файлы выберите заново.':''));
   await view.refresh();
  }
 function offerStatus(p,note=unknown){
  box.replaceChildren(button('Проверить результат',()=>run(async()=>{
   say('Проверяем результат на той же карте SD…');
   try{
    // One fresh authenticated lease after a lost response/reload; only status
    // is legal here, and the previous commit token was deliberately discarded.
    const access=await negotiate();caps=access;
    if(access.source_id!==p.source_id){offerStatus(p,'Подключите ту же карту SD. '+unknown);return}
    const {source_id,op_id,digest}=p;
    const r=await request('status',{source_id,op_id,digest},access);
    await finish(r,p);
   }catch(e){offerStatus(p,e.code==='RECOVERY_REQUIRED'||e.message===recovery?recovery:unknown)}
  })));
  const extra=loadBulk(p);say(note+(extra?'\n'+summary(extra.done,p.files,extra.remaining,extra.locals):''));
 }
 resume.onclick=()=>run(async()=>{
  if(dialog.open)return;
  dialog.showModal();
  const p=load();if(p)offerStatus(p);else await cancelAndClose();
 });
  const fileList=(info,action)=>(action==='delete_edit'?[info.edit_name]:[info.original_name,info.edit_name]).filter(Boolean);
  async function prepareTicket(access,info,action){
    if(action!=='delete_photo')throw Error('Удаляется только весь кадр.');
   const files=fileList(info,action);
   if(!files.length||!view.live()||pending()||!info.actions.includes(action))throw Error(changed);
   const {source_id,mount_id,number,original_sha256,revision}=info;
   const r=await request('prepare',{source_id,number,mount_id,original_sha256,revision,action},access);
   if(!ready(r)||!hex(r.op_id,32)||!hex(r.digest,64)||!hex(r.token,32))throw Error('Не удалось подтвердить состав удаления.');
   const credentials={op_id:r.op_id,digest:r.digest,token:r.token};plan={access,credentials};
   if(r.delete_jpegs!==files.length||!Number.isInteger(r.delete_sidecars)||r.delete_sidecars<0||
      r.delete_sidecars>(action==='delete_edit'?2:3)||r.replace!==false||r.next_offset!==0||
      !Number.isInteger(r.expires_in)||r.expires_in<1||r.expires_in>120){
    await abortPlan();throw Error('Не удалось подтвердить состав удаления.');
   }
   return {r,credentials,files,exact:plan,deadline:performance.now()+r.expires_in*1000};
  }
  function saveReceipt(p,extra){
   const key=slot+p.op_id,snapshot=JSON.stringify(p);
   try{
    if(pending())throw Error();
    if(extra){const data=JSON.stringify(extra);localStorage.setItem(bulkSlot+p.op_id,data);if(localStorage.getItem(bulkSlot+p.op_id)!==data)throw Error()}
    localStorage.setItem(key,snapshot);
    if(localStorage.getItem(key)!==snapshot)throw Error();
   }catch{throw Error('Не удалось сохранить статус операции. Команда удаления не отправлена.')}
  }
  async function prepare(access,info,action){
   say('Проверяем список файлов…');
   const {r,credentials,files,exact,deadline}=await prepareTicket(access,info,action),{source_id}=info;
  const list=document.createElement('p');list.textContent=files.join(' · ');
  const details=document.createElement('p');
  details.textContent='JPEG: '+files.length+' · служебных файлов: '+r.delete_sidecars+'. Скачанные копии не изменятся.';
  const label=document.createElement('label'),check=document.createElement('input');
  check.type='checkbox';check.id='wifiSdConsent';
  label.append(check,' Я подтверждаю удаление этих файлов с карты SD');
  const commit=button('Удалить без восстановления',()=>run(async()=>{
   if(!check.checked||plan!==exact)return;
   if(performance.now()>=deadline||!view.live()||pending()){commit.disabled=true;throw Error(changed)}
    const p={source_id,op_id:r.op_id,digest:r.digest,files};
    saveReceipt(p);
   plan=null;box.replaceChildren();say('Отправляем команду удаления один раз…');
   try{await finish(await request('commit',{...credentials,confirmed:true},access),p)}
   catch(e){offerStatus(p,e.code==='RECOVERY_REQUIRED'?recovery:unknown)}
  }));
  commit.id='wifiSdConfirm';commit.disabled=true;
  check.onchange=()=>commit.disabled=!check.checked;
  box.replaceChildren(list,details,label,commit);
  say('Удаление с карты SD нельзя отменить.');
 }
 async function readInfo(access,selected){
  const issue=Error('Не удалось подтвердить выбранный снимок. Обновите список.');
  const n=number(selected[0]?.name||'');
  if(!n||!view.live()||pending())throw issue;
  const r=await request('inspect',{source_id:access.source_id,number:n},access);
  const base='MYLO_'+String(n).padStart(6,'0');
  if(!ready(r)||r.source_id!==access.source_id||r.number!==n||!hex(r.mount_id,32)||!hex(r.revision,64)||
     !hex(r.original_sha256,64)||r.original_name!==base+'.JPG'||!size(r.original_size)||!allowed(r.actions)||
     r.actions.some(a=>!access.actions.includes(a)))throw issue;
  const hasEdit=r.edit_name!==null;
  if(hasEdit
   ?!number(r.edit_name)||number(r.edit_name)!==n||!jpeg.exec(r.edit_name)?.[2]||!hex(r.edit_sha256,64)||!size(r.edit_size)
   :r.edit_sha256!==null||r.edit_size!==null||r.actions.includes('delete_edit'))throw issue;
   if(!access.actions.includes('delete_photo')||!r.actions.includes('delete_photo')||
       selected.length!==(hasEdit?2:1)||new Set(selected.map(f=>f.name)).size!==selected.length||
       selected.some(f=>number(f.name)!==n||(f.source_id&&f.source_id!==r.source_id)||
       (f.name!==r.original_name&&f.name!==r.edit_name)||f.size!==(f.name===r.original_name?r.original_size:r.edit_size)))throw issue;
   return r;
  }
  async function verifiedRoles(r,previews){
   const issue=Error('Не удалось подтвердить выбранный снимок. Обновите список.');
   const roles=[[r.original_name,r.original_size,r.original_sha256,'Оригинал']];
   if(r.edit_name!==null)roles.push([r.edit_name,r.edit_size,r.edit_sha256,'Обработка']);
   try{
    for(const [name,count,sha,label] of roles){
     const f={name,size:count},b=await view.read(f);
     if(b.type!=='image/jpeg'||b.size!==count||await wifiPreviewSha(b)!==sha)throw issue;
     // Bulk retains only metadata; no whole-gallery image memory.
     if(previews&&name===(r.edit_name||r.original_name)){
      const fig=document.createElement('figure'),image=new Image(),caption=document.createElement('figcaption');
      image.alt='Фото · '+name;caption.textContent=image.alt;
      await view.preview(image,b,f);fig.append(image,caption);previews.append(fig);
     }
    }
   }catch{throw issue}
   if(!view.live()||pending())throw issue;
  }
     async function inspect(access,selected){
    const group=wholeGroup(selected);
    if(!group)throw Error('Снимок только для просмотра.');
    const r=await readInfo(access,group.selected);
    const previews=document.createElement('div');previews.className='wifi-sd-previews';
    await verifiedRoles(r,previews);
    const controls=document.createElement('div');controls.className='row';
    controls.append(button('Удалить снимок с карты…',()=>run(async()=>{
      controls.remove();await prepare(access,r,'delete_photo');
    })));
    box.replaceChildren(previews,controls);
    say('Сверьте снимок. Исходник и обработка удаляются вместе.');
   }
// Compare exact JPEG identities and mount. Revision also binds generation;
  // after our own confirmed deletion the next group's revision is refreshed.
  const sameInfo=(a,b)=>['source_id','mount_id','number','original_name','original_size','original_sha256',
   'edit_name','edit_size','edit_sha256'].every(k=>a[k]===b[k]);
  async function executeBulk(access,entries,locals){
   const done=[];box.replaceChildren();
   const remaining=i=>entries.slice(i).flatMap(x=>x.files);
   for(let i=0;i<entries.length;i++){
    const entry=entries[i];let p=null,attemptedCommit=false;
    try{
     if(!view.live()||pending())throw Error(changed);
     say('Удаляем '+(i+1)+' из '+entries.length+' групп…\n'+summary(done,[],remaining(i),locals));
     const fresh=await readInfo(access,entry.selected);
     if(!sameInfo(entry.info,fresh)||(!i&&fresh.revision!==entry.info.revision)||!fresh.actions.includes(entry.action))throw Error(changed);
     const ticket=await prepareTicket(access,fresh,entry.action);
     if(JSON.stringify(ticket.files)!==JSON.stringify(entry.files)||ticket.r.delete_sidecars!==entry.sidecars||
        performance.now()>=ticket.deadline||!view.live()||plan!==ticket.exact||pending())throw Error(changed);
     p={source_id:fresh.source_id,op_id:ticket.r.op_id,digest:ticket.r.digest,files:entry.files};
     saveReceipt(p,{done:[...done],remaining:remaining(i+1),locals});
     // One irreversible command. A lost ACK is status-only: no retry, next
     // group, or catch-path abort after this point.
     plan=null;attemptedCommit=true;
     const result=await request('commit',{...ticket.credentials,confirmed:true},access);
     const settled=settle(result,p);
     if(!settled){offerStatus(p);return}
     if(settled.state==='ABORTED'){
      say('Остановлено: камера подтвердила отмену.\n'+summary(done,[],remaining(i),locals));
      if(done.length)await view.refresh();return;
     }
     done.push(...entry.files);
    }catch(e){
     if(attemptedCommit){offerStatus(p,e.code==='RECOVERY_REQUIRED'?recovery:unknown);return}
     await abortPlan();say('Остановлено: '+(e.message||'Камера не ответила.')+'\n'+summary(done,[],remaining(i),locals));
     if(done.length)await view.refresh();return;
    }
   }
   say('Удалено с карты SD.\n'+summary(done,[],[],locals));await view.refresh();
  }
  bulk.onclick=()=>run(async()=>{
   const selection=view.bulkSelected(),oldAccess=caps;
   if(!view.live()||!oldAccess||pending()||dialog.open)return;
   const {groups,locals}=wifiBulkGroups(selection);
   if(!groups.length)return;
   const entries=[];box.replaceChildren();dialog.showModal();bulkScan=true;bulkCancelled=false;close.disabled=false;
   const valid=()=>{if(bulkCancelled)throw Error('Подготовка отменена.');if(!view.live()||pending())throw Error(changed)};
   let access,mt;
   try{
    access=await negotiate();caps=access;
    if(access.source_id!==oldAccess.source_id)throw Error(changed);
    for(const group of groups){
     valid();say('Проверяем '+(entries.length+1)+' из '+groups.length+' групп…');
     const info=await readInfo(access,group.selected);
     if(mt&&mt!==info.mount_id)throw Error(changed);mt=info.mount_id;
     if(!info.actions.includes(group.action))throw Error(changed);
     await verifiedRoles(info,null);valid();
     // PREPARE is reversible; abort it before the next group. Capture the
     // exact JPEG list and sidecar count before the one user confirmation.
     const ticket=await prepareTicket(access,info,group.action);
     await abortPlan(true);valid();
     entries.push({...group,info,files:ticket.files,sidecars:ticket.r.delete_sidecars});
    }
   }catch(e){await abortPlan();if(bulkCancelled){box.replaceChildren();dialog.close();view.resumeThumbnails();return}throw e}
   finally{bulkScan=false;close.disabled=true}
   const list=document.createElement('ol');list.className='wifi-sd-bulk-list';
   for(const entry of entries){const line=document.createElement('li');line.textContent=entry.files.join(' · ')+' · служебных файлов этой группы: '+entry.sidecars;list.append(line)}
   const details=document.createElement('p');details.textContent='JPEG: '+entries.reduce((n,x)=>n+x.files.length,0)+' · групп: '+entries.length+'. '+
    (locals?'Локальные файлы не удаляются: '+locals+'. ':'')+'Скачанные копии не изменятся. При ошибке удаление остановится.';
   const label=document.createElement('label'),check=document.createElement('input');check.type='checkbox';check.id='wifiSdConsent';
   label.append(check,' Я подтверждаю удаление всех перечисленных файлов с карты SD');
   const commit=button('Удалить без восстановления',()=>run(async()=>{
    if(!check.checked)return;commit.disabled=true;await executeBulk(access,entries,locals);
   }));commit.id='wifiSdConfirm';commit.disabled=true;check.onchange=()=>commit.disabled=!check.checked;
   box.replaceChildren(details,list,label,commit);say('Сверьте весь список. Удаление выполняется по группам, отменить удалённые файлы нельзя.');
  });
 open.onclick=()=>run(async()=>{
  const selected=view.selected(),access=caps;
  if(!view.live()||!access||!selected||pending()||dialog.open)return;
  box.replaceChildren();say('Сверяем файлы на карте SD…');dialog.showModal();
  await inspect(access,selected);
 });
 window.addEventListener('storage',e=>{if(e.key===null||e.key.startsWith(slot))paint()});
 return {sync,blocksPut:()=>busy||negotiating||dialog.open||!!pending()};
}

// Mobile edit writeback: exact same-origin guarded v2 only. No legacy PUT,
// automatic resume, ambiguous commit replay, or camera ORIGINAL mutation.
const PUT_MAX=16*1024*1024,PUT_CHUNK=3072,PUT_REQUEST=4352;
const putHex=(v,n)=>typeof v==='string'&&v.length===n&&/^[0-9a-f]+$/.test(v)&&/[1-9a-f]/.test(v);
const putSize=v=>Number.isSafeInteger(v)&&v>0&&v<=PUT_MAX;
const putReady=v=>v?.version===1&&v.ok===true&&v.state==='READY';
const putBase=n=>'MYLO_'+String(n).padStart(6,'0');
const putName=n=>putBase(n)+'_EDIT_0001.JPG';
const putSort=a=>a.sort((x,y)=>x[0]<y[0]?-1:x[0]>y[0]?1:0);
const putSame=(a,b)=>JSON.stringify(a)===JSON.stringify(b);
function validPutCaps(v,source){return putReady(v)&&v.photo_put===1&&v.source_id===source&&putHex(source,32)&&v.max_bytes===PUT_MAX&&v.chunk_bytes===480&&v.fast_chunk_bytes===PUT_CHUNK&&v.fast_request_bytes===PUT_REQUEST&&v.fast_protocol==='put-json-v2'}
function putCatalogue(s,source){
 if(s?.version!==1||s.mode!=='wifi'||s.sd!==true||!Array.isArray(s.photos)||s.demo||s.simulated_usb||s.virtual_source)throw Error('Карта не подтверждена.');
 const names=new Set();return putSort(s.photos.map(f=>{
  if(!/^MYLO_\d{6}(?:_EDIT_\d{4})?\.JPG$/i.test(f.name)||!putSize(f.size)||f.source_id&&f.source_id!==source||names.has(f.name.toUpperCase()))throw Error('Неоднозначный каталог SD.');
  names.add(f.name.toUpperCase());return [f.name,f.size];
 }));
}
function putExpected(catalog,target){
 const base=putBase(target.number),members=catalog.filter(f=>f[0].toUpperCase()===base+'.JPG'||f[0].toUpperCase().startsWith(base+'_EDIT_'));
 const expected=putSort([[target.original.name,target.original.size],...(target.edit?[[target.edit.name,target.edit.size]]:[])]);
 if(!putSame(members,expected))throw Error('Снимок изменился. Обновите список.');
 return putSort([...catalog.filter(f=>!members.includes(f)),[target.original.name,target.original.size],[putName(target.number),target.size]]);
}
function putFacts(v,t,mount,done=false){
 const edit=done?{name:putName(t.number),size:t.size,sha:t.sha}:t.edit;
 return putReady(v)&&v.source_id===t.source_id&&v.number===t.number&&putHex(v.mount_id,32)&&(!mount||v.mount_id===mount)&&putHex(v.revision,64)&&
  v.original_name===t.original.name&&v.original_size===t.original.size&&v.original_sha256===t.original.sha&&putHex(v.original_sha256,64)&&putSize(v.original_size)&&
  (edit?v.edit_name===edit.name&&v.edit_size===edit.size&&v.edit_sha256===edit.sha&&putHex(v.edit_sha256,64)&&putSize(v.edit_size):v.edit_name===null&&v.edit_size===null&&v.edit_sha256===null);
}
const putEmpty=()=>({entries:[],source_id:null,catalog:null,owner:null,paused:false});
// One origin-local durable record. A read/write IndexedDB transaction is the
// cross-tab compare-and-set: stage and receipt are committed BEFORE wire PUT
// or COMMIT respectively. No persistence = no operation on the camera.
function mobilePutStore(){
 let db;
 const opening=new Promise((resolve,reject)=>{
  try{const r=indexedDB.open('mylo-mobile-put-v1',1);
   r.onupgradeneeded=()=>r.result.createObjectStore('queue');r.onblocked=()=>reject(Error('Хранилище очереди заблокировано другой вкладкой.'));
   r.onerror=()=>reject(Error('На этом устройстве недоступно хранилище очереди.'));r.onsuccess=()=>{db=r.result;db.onversionchange=()=>db.close();resolve(db)};
  }catch(e){reject(e)}
 });
 async function access(fn,key='state'){await opening;return new Promise((resolve,reject)=>{
  let value,problem;const tx=db.transaction('queue',fn?'readwrite':'readonly'),store=tx.objectStore('queue'),r=store.get(key);
  tx.oncomplete=()=>resolve(value);tx.onabort=tx.onerror=()=>reject(problem||Error('Не удалось сохранить очередь на телефоне.'+(tx.error?.name==='QuotaExceededError'?' Освободите место.':'')));
  r.onsuccess=()=>{try{if(key!=='state'){value=r.result;return}value=r.result||putEmpty();if(!Array.isArray(value.entries))throw Error('Очередь повреждена.');if(fn){fn(value,{put:(id,bytes)=>store.put(bytes,'draft/'+id),remove:id=>store.delete('draft/'+id)});store.put(value,'state')}}catch(e){problem=e;tx.abort()}};
 })}
 return {get:()=>access(),change:fn=>access(fn),readDraft:id=>access(null,'draft/'+id)};
}
function mobilePutQueue(view){
 const panel=$('wifiPutQueue'),save=$('wifiPutSave'),dialog=$('wifiPutDialog');
 if(!panel||!save||!dialog)return {sync(){},blocking:()=>false,capability(){},pause(){}};
 const lines=$('wifiPutRows'),summary=$('wifiPutSummary'),progress=$('wifiPutProgress'),resume=$('wifiPutResume'),receipt=$('wifiPutReceipt'),clear=$('wifiPutClear'),status=$('wifiPutStatus');
 const close=$('wifiPutClose'),consent=$('wifiPutConsent'),confirmButton=$('wifiPutConfirm'),details=$('wifiPutDetails');
 const store=mobilePutStore(),owner=Array.from(crypto.getRandomValues(new Uint8Array(16)),b=>b.toString(16).padStart(2,'0')).join('');
 const errStale='Карта или снимок изменились. Обновите список; старую операцию не повторяем.';
 let q=putEmpty(),probe=null,access=null,mount=null,loaded=false,failure='',active=false,preparing=false,draft=null,stop=false,offset=0,runningId=null;
 const pending=e=>!['done','discarded','aborted'].includes(e.status);
 const unresolved=e=>['started','receiving','commit_unknown'].includes(e.status);
 const blocking=()=>preparing||dialog.open||active||q.entries.some(pending);
 const owned=()=>q.owner===owner&&!q.paused;
 const apt=()=>loaded&&view.live()&&!view.deleteBusy();
 const stateLabel={waiting:'В очереди',started:'Подготавливаем',receiving:'Отправляем',commit_unknown:'Проверяем запись',done:'Готово',aborted:'Отменено камерой',discarded:'Снято из очереди'};
 function paint(){
  const f=view.selected(),busy=blocking(),hasPending=q.entries.some(pending),foreign=q.owner&&q.owner!==owner,paused=hasPending&&(q.paused||foreign||stop||!active&&!preparing);
  panel.hidden=!q.entries.length&&!active&&!(failure&&probe);save.hidden=!apt()||(!probe&&!access)||!wholeGroup(f)||q.paused||foreign||stop||q.entries.some(e=>pending(e)&&e.number===wholeGroup(f)?.number);
  save.disabled=preparing||!!draft;summary.textContent=`Запись на камеру · ${q.entries.filter(e=>e.status==='done').length}/${q.entries.filter(e=>e.status!=='discarded').length}${paused?' · Пауза':active?' · Передаём':''}`;
  const total=q.entries.filter(e=>e.status!=='discarded').reduce((n,e)=>n+e.size,0),sent=q.entries.reduce((n,e)=>n+(e.status==='done'?e.size:e.id===runningId?Math.min(offset,e.size):0),0);
  progress.max=Math.max(1,total);progress.value=sent;progress.setAttribute('aria-valuetext',`${Math.round(sent/Math.max(1,total)*100)}% байтов, подтверждение записи отдельно`);
  lines.replaceChildren();for(const e of q.entries){
   const row=document.createElement('li'),label=document.createElement('span'),p=document.createElement('progress');
   label.textContent=`${putBase(e.number)} · ${stateLabel[e.status]||'Пауза'}`+(e.id===runningId?` · ${Math.floor(offset/Math.max(1,e.size)*100)}%`:'');
   p.max=e.size;p.value=e.status==='done'?e.size:e.id===runningId?Math.min(offset,e.size):0;p.setAttribute('aria-label',`Передано ${putBase(e.number)}`);row.append(label,p);
   if(e.status==='waiting'&&!foreign){const b=document.createElement('button');b.type='button';b.textContent='Убрать';b.onclick=()=>remove(e.id);row.append(b)}
   lines.append(row);
  }
  const selectedStage=q.entries.find(e=>e.id===runningId),note=failure||(paused?(q.entries.some(unresolved)?'Передача остановлена. Нажмите «Проверить результат».':'Очередь на паузе. Нажмите «Возобновить после проверки».'):selectedStage?.status==='commit_unknown'?'Фото передано. Камера проверяет и сохраняет обработку.':active?'Можно редактировать другие фото. Не сворачивайте MYLO.':q.entries.length&&!hasPending?'Все подтверждённые записи завершены.':'Оставьте MYLO открытым.');if(status.textContent!==note)status.textContent=note;
  const issue=q.entries.find(unresolved);
  resume.hidden=!apt()||active||preparing||!hasPending||!!issue||!paused;
  receipt.hidden=!loaded||!view.live()||active||preparing||!issue;
  receipt.textContent=issue?.receipt?'Проверить результат':'Проверить прерванную подготовку';
  clear.hidden=active||preparing||hasPending||!q.entries.length;
  view.changed(busy);
 }
 async function refreshLocal(){q=await store.get();paint();return q}
 async function change(fn){q=await store.change(fn);paint();return q}
 function error(e){failure=e?.name==='AbortError'||e instanceof TypeError?'Камера не ответила. Проверьте Wi-Fi и состояние очереди.':e?.message||'Камера не подтвердила запрос.';paint()}
 async function fail(e){stop=true;access=null;mount=null;try{await change(s=>{if(s.owner===owner)s.paused=true})}catch{}error(e)}
 async function assertOwner(){const fresh=await store.get();if(fresh.owner!==owner||fresh.paused)throw Error('Очередь открыта на другой вкладке.');if(stop||!view.live()||document.hidden)throw Error('Передача приостановлена; откройте MYLO и проверьте результат.')}
 async function api(op,body,lease,write=false,timeout=30000){
  if(write)await assertOwner();const controller=new AbortController(),timer=setTimeout(()=>controller.abort(),timeout);
  try{
   const data=JSON.stringify(body);if(data.length>(op==='put_chunk2'?PUT_REQUEST:1024))throw Error('Слишком большой запрос.');
   const r=await fetch('/api/v1/photos/'+op,{method:'POST',credentials:'same-origin',cache:'no-store',redirect:'error',headers:{'Content-Type':'application/json',...(lease?{'X-MYLO-Session':lease.session_id}:{})},body:data,signal:controller.signal});
   const v=await r.json();if(!r.ok||v?.version!==1||v.ok!==true){const e=Error(v?.code==='BUSY'?'Камера занята. Подождите до двух минут и проверьте результат.':v?.code==='RECOVERY_REQUIRED'?'SD требует восстановления. Запись остановлена.':['STALE','WRONG_CARD','CONFLICT','NOT_FOUND'].includes(v?.code)?errStale:v?.code==='NO_SPACE'?'На карте SD недостаточно места.':v?.code==='EXPIRED'?'Сеанс закончился. Проверьте результат.':'Камера не подтвердила запрос.');e.code=v?.code;throw e}return v;
  }finally{clearTimeout(timer)}
 }
 async function negotiate(source){
  const caps=await api('caps',{});if(!putReady(caps)||caps.photo_mutations!==1||caps.source_id!==source||!putHex(caps.session_id,32)||!caps.actions?.includes('delete_photo'))throw Error(errStale);
  if(!validPutCaps(await api('put_caps',{},caps),source))throw Error('Штатная запись с телефона недоступна на этой прошивке.');return caps;
 }
 async function inspect(t,lease,pinned,done=false){const v=await api('inspect',{source_id:t.source_id,number:t.number},lease);if(!putFacts(v,t,pinned,done))throw Error(errStale);return v}
 async function catalogue(source){const s=await view.readState();return {raw:s,rows:putCatalogue(s,source)}}
 async function capture(){
  const snap=view.snapshot(),group=wholeGroup(snap?.f),source=q.entries.some(pending)?q.source_id:probe?.source_id||access?.source_id;
  if(!apt()||!snap||!group||!putHex(source,32)||preparing||dialog.open)return;
  failure='';preparing=true;draft=null;details.textContent='Подготавливаем обработанный JPEG и проверяем исходные файлы…';consent.checked=false;consent.disabled=true;confirmButton.disabled=true;close.disabled=true;dialog.showModal();paint();
  try{
   const o=group.selected[0],prior=group.selected[1],read=async f=>{
    const blob=f.name===snap.f.name?snap.blob:await view.read(f);
    if(!blob||blob.type!=='image/jpeg'||blob.size!==f.size)throw Error(errStale);return {name:f.name,size:f.size,sha:await wifiPreviewSha(blob)};
   };
   if(group.selected.some(f=>f.source_id&&f.source_id!==source))throw Error(errStale);
   const original=await read(o),edit=prior?await read(prior):null,blob=await snap.render();
   if(!putSize(blob?.size)||blob.type!=='image/jpeg')throw Error('JPEG должен быть от 1 байта до 16 МиБ.');
   const sha=await wifiPreviewSha(blob),id=Array.from(crypto.getRandomValues(new Uint8Array(16)),b=>b.toString(16).padStart(2,'0')).join('');
   draft={id,source_id:source,number:group.number,original,edit,sha,size:blob.size,bytes:await blob.arrayBuffer(),status:'waiting',receipt:null};
   details.textContent=`${putBase(group.number)} · ${Math.ceil(blob.size/1024)} КБ. ${edit?'Заменить текущую обработку на SD.':'Сохранить обработку рядом с исходником.'} Исходник останется без изменений.`;
   consent.disabled=false;confirmButton.disabled=!consent.checked;
  }catch(e){details.textContent=e.message;draft=null}finally{preparing=false;close.disabled=false;paint()}
 }
 async function enqueue(){
  if(!draft||!consent.checked||preparing)return;if(!view.live()){details.textContent='Подключите камеру по Wi-Fi и повторите проверку.';return}const t=draft;preparing=true;close.disabled=true;confirmButton.disabled=true;paint();
  try{
   await refreshLocal();const live=q.entries.some(pending);
   if(live&&(q.owner!==owner||q.paused||stop||q.source_id!==t.source_id))throw Error('Сначала проверьте и возобновите очередь.');
   let cat=null;
   if(!live&&!active){
    const fresh=await negotiate(t.source_id),before=await catalogue(t.source_id),facts=await inspect(t,fresh,null);
    putExpected(before.rows,t);access=fresh;mount=facts.mount_id;cat=before.rows;
   }
   await change((s,io)=>{
    const occupied=s.entries.some(pending);
    if(occupied&&(s.owner!==owner||s.paused||s.source_id!==t.source_id)||s.entries.some(e=>pending(e)&&e.number===t.number))throw Error('Снимок уже в очереди или другой сеанс активен.');
    if(!occupied&&!active){if(!cat)throw Error(errStale);s.entries=[];s.source_id=t.source_id;s.catalog=cat;s.paused=false;s.owner=owner}
    if(s.owner!==owner||s.source_id!==t.source_id||!s.catalog)throw Error(errStale);
    if(s.entries.filter(pending).length>=8||s.entries.filter(pending).reduce((n,e)=>n+e.size,0)+t.size>64*1024*1024)throw Error('Очередь заполнена: до 8 кадров / 64 МиБ.');
    const {bytes,...record}=t;io.put(t.id,bytes);s.entries.push(record);
   });
   draft=null;dialog.close();failure='';stop=false;
  }catch(e){details.textContent=e?.name==='AbortError'||e instanceof TypeError?'Камера не ответила. Проверьте Wi-Fi; кадр не добавлен.':e.message;confirmButton.disabled=false;return}finally{preparing=false;close.disabled=false;paint()}
  pump();
 }
 async function remove(id){try{await change((s,io)=>{if(s.owner!==owner&&s.owner!==null)throw Error('Другая вкладка управляет очередью.');const e=s.entries.find(x=>x.id===id);if(!e||e.status!=='waiting')throw Error('Передача уже началась.');e.status='discarded';io.remove(e.id)});if(!q.entries.some(pending)&&!active)await change(s=>{if(s.owner===owner)s.owner=null})}catch(e){error(e)}}
 async function mark(id,from,to,extra={}){await change((s,io)=>{if(s.owner!==owner)throw Error('Очередь передана другой вкладке.');const e=s.entries.find(x=>x.id===id);if(!e||e.status!==from)throw Error('Состояние очереди изменилось.');Object.assign(e,extra,{status:to});if(!pending(e))io.remove(e.id)})}
 function terminal(v,t,state){return v?.version===1&&v.ok===true&&v.state===state&&v.op_id===t.receipt?.op_id&&Number.isSafeInteger(v.generation)&&v.generation>=1}
 async function finish(t,lease,pinned){
  const v=await inspect(t,lease,pinned,true),s=await catalogue(t.source_id);
  const desired=putExpected(q.catalog,t);if(!putSame(desired,s.rows))throw Error(errStale);
  await change((f,io)=>{if(f.owner!==owner)throw Error('Очередь изменена.');const e=f.entries.find(x=>x.id===t.id);if(!e||e.status!=='commit_unknown'||e.receipt?.op_id!==t.receipt.op_id||!putSame(f.catalog,q.catalog))throw Error(errStale);e.status='done';io.remove(e.id);f.catalog=s.rows});
  view.accept(s.raw);mount=v.mount_id;
 }
 async function execute(t){
  await assertOwner();if(!access||access.source_id!==t.source_id)throw Error(errStale);
  const bytes=await store.readDraft(t.id),blob=bytes instanceof ArrayBuffer?new Blob([bytes],{type:'image/jpeg'}):null;
  if(!blob||blob.size!==t.size||await wifiPreviewSha(blob)!==t.sha)throw Error('Сохранённый JPEG повреждён.');
  const before=await catalogue(t.source_id);if(!putSame(before.rows,q.catalog))throw Error(errStale);putExpected(before.rows,t);
  const f=await inspect(t,access,mount);mount=f.mount_id;
  await mark(t.id,'waiting','started');
  const plan=await api('put_prepare2',{source_id:t.source_id,mount_id:mount,number:t.number,revision:f.revision,original_sha256:t.original.sha,original_size:t.original.size,expected_edit_sha256:t.edit?.sha||'none',expected_edit_size:t.edit?.size||0,jpeg_sha256:t.sha,jpeg_size:t.size},access,true);
  if(plan.state!=='RECEIVING'||!putHex(plan.op_id,32)||!putHex(plan.digest,64)||!putHex(plan.token,32)||plan.replace!==!!t.edit||plan.next_offset!==0||plan.fast_chunk_bytes!==PUT_CHUNK||plan.fast_request_bytes!==PUT_REQUEST||!Number.isInteger(plan.expires_in)||plan.expires_in<1||plan.expires_in>120)throw Error('Камера вернула неверный план.');
  const cred={op_id:plan.op_id,digest:plan.digest,token:plan.token};t.receipt={source_id:t.source_id,op_id:plan.op_id,digest:plan.digest};
  await mark(t.id,'started','receiving',{receipt:t.receipt});
  for(let n=0;n<t.size;){
   const bytes=new Uint8Array(await blob.slice(n,n+PUT_CHUNK).arrayBuffer()),end=n+bytes.length;
   const data_b64=btoa(String.fromCharCode(...bytes));
   const ack=await api('put_chunk2',{...cred,offset:n,data_b64},access,true,end===t.size?65000:30000);
   if(ack.op_id!==cred.op_id||ack.next_offset!==end||ack.state!==(end===t.size?'READY':'RECEIVING')||!Number.isSafeInteger(ack.generation)||ack.generation<1)throw Error('Камера не подтвердила отправленные байты.');
   offset=end;n=end;paint();
  }
  // Durable exact receipt BEFORE one and only COMMIT. Never retransmit.
  await mark(t.id,'receiving','commit_unknown');
  const result=await api('commit',{...cred,confirmed:true},access,true,65000);
  if(!terminal(result,t,'DONE'))throw Error('Запись не подтверждена; используйте проверку результата.');
  await finish(t,access,mount);
 }
 async function pump(){
  if(active||stop||!owned())return;active=true;view.changed(true);paint();
  try{
   while(true){await assertOwner();await refreshLocal();if(q.owner!==owner||q.paused)throw Error('Очередь остановлена.');const t=q.entries.find(e=>e.status==='waiting');if(!t)break;
    if(q.entries.some(unresolved))throw Error('Сначала проверьте результат предыдущей записи.');runningId=t.id;offset=0;paint();await execute(t);runningId=null;offset=0;
   }
   await change(s=>{if(s.owner===owner&&!s.entries.some(pending))s.owner=null});
  }catch(e){await fail(e)}finally{active=false;runningId=null;offset=0;paint();if(owned()&&!stop&&q.entries.some(e=>e.status==='waiting'))pump()}
 }
 async function recover(checkOnly){
  if(active||preparing||!loaded||!view.live()||view.deleteBusy())return;
  preparing=true;failure='';paint();
  try{
   await refreshLocal();const t=q.entries.find(unresolved),source=q.source_id;
   if(checkOnly!==!!t||!putHex(source,32))throw Error('Очередь изменилась.');
   // Explicit owner action only. An old page cannot continue after this CAS;
   // camera lease cannot be replaced while a plan is prepared.
   await change(s=>{if(s.source_id!==source)throw Error(errStale);s.owner=owner;s.paused=true});
   const fresh=await negotiate(source),before=await catalogue(source);access=fresh;mount=null;
   if(t){
    if(!t.receipt){
     // No durable receipt: COMMIT was never sent. Prove a fresh idle lease,
     // unchanged catalogue and exact prior target, then discard, never replay.
     if(!putSame(before.rows,q.catalog))throw Error(errStale);await inspect(t,fresh,null);
     if(!window.confirm('Подготовка не была подтверждена. Снять этот кадр из очереди без повторной записи?'))return;
     await mark(t.id,t.status,'discarded');
    }else{
     const r=await api('status',t.receipt,fresh);
     if(terminal(r,t,'DONE')&&t.status==='commit_unknown')await finish(t,fresh,null);
     else if(terminal(r,t,'ABORTED')&&putSame(before.rows,q.catalog)){await inspect(t,fresh,null);await mark(t.id,t.status,'aborted')}
     else throw Error('Камера не подтвердила завершение. Не повторяйте запись; проверьте позже.');
    }
    await change(s=>{if(s.owner===owner){s.paused=s.entries.some(pending);if(!s.paused)s.owner=null}});stop=q.paused;failure='';return;
   }
   if(!putSame(before.rows,q.catalog))throw Error(errStale);
   // Validate ALL waiting immutable targets against the same freshly acquired
   // card and mount before user-controlled continuation, then each again at PUT.
   for(const e of q.entries.filter(x=>x.status==='waiting')){const bytes=await store.readDraft(e.id);if(!(bytes instanceof ArrayBuffer)||bytes.byteLength!==e.size||await wifiPreviewSha(new Blob([bytes],{type:'image/jpeg'}))!==e.sha)throw Error('JPEG очереди повреждён.');const f=await inspect(e,fresh,mount);mount=f.mount_id;putExpected(before.rows,e)}
   await change(s=>{if(s.owner!==owner||s.entries.some(unresolved)||!putSame(s.catalog,before.rows))throw Error(errStale);s.paused=false});stop=false;failure='';
  }catch(e){await fail(e);return}finally{preparing=false;paint()}
  if(!checkOnly)pump();
 }
 save.onclick=capture;consent.onchange=()=>confirmButton.disabled=!consent.checked||!draft||preparing;confirmButton.onclick=enqueue;
 close.onclick=()=>{if(!preparing){draft=null;dialog.close();paint()}};dialog.addEventListener('cancel',e=>{if(preparing)e.preventDefault();else{draft=null;setTimeout(paint,0)}});
 resume.onclick=()=>recover(false);receipt.onclick=()=>recover(true);clear.onclick=async()=>{try{await change(s=>{if(s.entries.some(pending))throw Error('Есть незавершённые операции.');Object.assign(s,putEmpty())});failure='';stop=false;access=null;mount=null;paint()}catch(e){error(e)}};
 const pause=()=>{if(active||q.entries.some(pending)){stop=true;paint()}};
 window.addEventListener('offline',pause);window.addEventListener('pagehide',pause);document.addEventListener('visibilitychange',()=>{if(document.hidden)pause();else paint()});
 refreshLocal().then(()=>{loaded=true;if(q.entries.some(pending))stop=true;paint()}).catch(e=>{loaded=false;error(e)});
 return {blocking,transferring:()=>active||preparing,sync:paint,capability(v){probe=v;paint()},pause};
}
if(typeof document!=='undefined')init();
if(typeof module!=='undefined')module.exports={pixels,zip,validate,factory,starter,geometry,tone,compatible,wifiPreviewSha,wifiBulkGroups,galleryOrdinals,galleryFrames,wholeGroup,putCatalogue,putExpected,putFacts,validPutCaps};
