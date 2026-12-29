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


function init(){
 let state,photo,image,seq=0,items=starter(),current='gallery',active,request;
 let sourceBlob,online=false,batchController,visible=[],thumbBusy=false,observer;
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
     b('Аккумулятор',unit(r.bat_mv,'В',1000,2));b('Оценка заряда',r.percent==null?null:'≈ '+r.percent+'%');
    }
    b('Питание USB',unit(r.usb_mv,'В',1000,2));b('Зарядка',charges[r.charge],r.charge>=6?'warn':'');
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
 const sdDialog=$('sdDialog'),sdRows=$('sdRows'),sdTarget=$('sdTarget'),sdMessage=$('sdMessage');
 let sdBusy=false,sdListing=null,sdPlan=null,sdPending=null,sdMayHaveCommitted=false;
 function sdAvailability(){
  $('sdOpen').hidden=!desktop||!online||state?.mode!=='library'||state.virtual_source===true;
 }
 function sdStatus(text){sdMessage.textContent=text}
 function sdBtn(text,act){
  const b=document.createElement('button');b.type='button';b.textContent=text;b.onclick=act;return b
 }
 function sdControls(){
  $('sdClose').disabled=sdBusy;
  $('sdRefresh').disabled=sdBusy||!!sdPlan||!!sdPending;
  for(const button of sdRows.querySelectorAll('button'))button.disabled=sdBusy||!!sdPlan||!!sdPending;
  for(const button of sdTarget.querySelectorAll('button')){
   button.disabled=sdBusy||(button=== $('sdConfirmDelete')&&!$('sdConsent')?.checked);
  }
 }
 async function sdRun(run){
  if(sdBusy)return;
  sdBusy=true;sdControls();
  try{await run()}catch(e){sdStatus(e.message||'Запрос к камере не выполнен.')}
  finally{sdBusy=false;sdControls()}
 }
 const sdApi=(act,body)=>api('library/sd/'+act,'POST',body,{'X-Mylo-Mode':'user-action'});
 function sdChecking(ticket,files,observed){
  sdPlan=null;sdPending=ticket;sdMayHaveCommitted=true;sdRows.replaceChildren();sdTarget.replaceChildren();
  if(files?.length){
   const description=document.createElement('p');description.textContent='Проверяем результат для: '+files.join(', ');
   sdTarget.append(description);
  }
  sdStatus('Камера не подтвердила результат. Не повторяйте удаление. Подключите ту же карту SD.');
  if(Array.isArray(observed)){
   const current=document.createElement('p');
   current.textContent=observed.length?'Сейчас на этой карте под тем же номером: '+observed.join(', ')+'.':
    'Сейчас на этой карте файлов с этим номером не видно.';
   sdTarget.append(current);
  }
  sdTarget.append(sdBtn('Проверить результат',()=>sdRun(async()=>{
   sdStatus('Проверяем результат на той же карте SD…');
   try{sdResult(await sdApi('status',{ticket}),{ticket,files})}
   catch{sdChecking(ticket,files)}
  })));
 }
 function sdResult(result,attempt){
  if(result?.state==='NOT_SENT'){
   sdPending=sdPlan=null;sdMayHaveCommitted=false;sdRows.replaceChildren();sdTarget.replaceChildren();
   sdStatus((result.error||'Удаление не отправлено.')+' Обновите список SD.');
  }else if(result?.state==='DONE'||result?.state==='ABORTED'){
   sdPending=sdPlan=null;sdMayHaveCommitted=false;sdRows.replaceChildren();sdTarget.replaceChildren();
   sdStatus(result.state==='DONE'?'Удалено с карты SD: '+result.files.join(', ')+'. Копии на ПК оставлены. Обновите список SD.':
    'Удаление отменено. Копии на ПК не изменены. Обновите список SD.');
  }else sdChecking(attempt.ticket,attempt.files,result?.observed_files);
 }
 async function sdList(){
  sdListing=null;sdRows.replaceChildren();sdTarget.replaceChildren();
  sdStatus('Читаем карту SD по USB…');
  const result=await sdApi('list',{});
  if(result.pending){sdChecking(result.pending.ticket,result.pending.files);return}
  if(!result.supported){sdStatus(result.message||'Эта прошивка не разрешает удаление с карты SD.');return}
  sdListing=result.listing;sdStatus(result.items.length?'Выберите один снимок на карте SD.':'На карте SD нет снимков.');
  const limit=100;
  function show(start){
   const next=sdRows.querySelector('.sd-more');if(next)next.remove();
   for(const item of result.items.slice(start,start+limit)){
    const li=document.createElement('li');li.append(sdBtn(item.name,()=>sdRun(()=>sdInspect(item.number))));sdRows.append(li);
   }
   if(start+limit<result.items.length){const li=document.createElement('li');li.className='sd-more';
    li.append(sdBtn('Показать ещё снимки',()=>show(start+limit)));sdRows.append(li)}
  }
  show(0);
 }
 async function sdInspect(number){
  sdTarget.replaceChildren();sdStatus('Проверяем файлы выбранного снимка на карте SD…');
  const result=await sdApi('inspect',{listing:sdListing,number});
  const name=result.edit||result.original;
  if(name){
   const fig=document.createElement('figure'),img=new Image(),caption=document.createElement('figcaption');
   img.src=result.previews[name];img.alt='Снимок на SD';caption.textContent='Снимок: '+name;
   fig.append(img,caption);sdTarget.append(fig);
  }
  if(!result.actions.includes('delete_photo')){sdStatus(result.message||'Удаление снимка целиком недоступно. Только просмотр.');return}
  const actions=document.createElement('div');actions.className='row';
  actions.append(sdBtn('Удалить снимок с SD…',()=>sdRun(()=>sdPrepare(result.selection,'delete_photo'))));
  sdTarget.append(actions);sdStatus('Сверьте выбранный снимок. Исходник и обработка будут удалены вместе; копии на ПК не изменятся.');
 }
 async function sdPrepare(selection,action){
  sdStatus('Проверяем, какие файлы будут удалены…');
  try{sdPlan=await sdApi('prepare',{selection,action})}
  catch(e){sdTarget.replaceChildren();throw e}
  const plan=sdPlan;
  const content=document.createElement('div');content.className='panel sd-plan';
  const summary=document.createElement('strong');summary.textContent='Удалить снимок целиком с карты SD без возможности отмены?';
  const list=document.createElement('p');list.className='sd-removing';
  list.textContent='Будут удалены с SD: '+plan.files.join(', ')+'.';
  const details=document.createElement('p');details.textContent=
   'JPEG: '+plan.delete_jpegs+' · служебные файлы: '+plan.delete_sidecars+'. Копии на ПК не изменятся.';
  const consent=document.createElement('input');consent.type='checkbox';consent.id='sdConsent';
  const label=document.createElement('label');label.htmlFor=consent.id;
  label.append(consent,' Подтверждаю список «Будут удалены с SD» и удаление указанных служебных файлов');
  consent.onchange=sdControls;
  const commit=sdBtn('Удалить с карты SD',()=>sdRun(async()=>{
   if(!consent.checked||sdPlan!==plan||sdMayHaveCommitted)return;
   sdMayHaveCommitted=true;sdStatus('Отправляем подтверждение удаления один раз…');
   try{sdResult(await sdApi('commit',{ticket:plan.ticket,confirmed:true}),plan)}
   catch{sdChecking(plan.ticket,plan.files)}
  }));
  commit.id='sdConfirmDelete';commit.className='sd-danger';commit.disabled=true;
  const cancel=sdBtn('Отменить удаление',()=>sdRun(sdAbort));cancel.id='sdAbort';
  const row=document.createElement('div');row.className='row';row.append(cancel,commit);
  content.append(summary,list,details);
  if(plan.preserved?.length){
   const kept=document.createElement('p');kept.className='sd-preserved';
   const more=plan.preserved_count-plan.preserved.length;
   kept.textContent='Не входят в удаление: '+plan.preserved.join(', ')+(more>0?' и ещё '+more:'')+'.';
   content.append(kept);
  }
  content.append(label,row);sdTarget.replaceChildren(content);
  sdStatus('Проверьте, что удаляете именно с карты SD. Это действие нельзя отменить.');
  queueMicrotask(()=>cancel.focus());
 }
 async function sdAbort(){
  if(!sdPlan||sdMayHaveCommitted)return;
  const plan=sdPlan;sdPlan=null;sdListing=null;sdRows.replaceChildren();sdTarget.replaceChildren();
  try{await sdApi('abort',{ticket:plan.ticket});sdStatus('Удаление отменено. Обновите список SD.')}
  catch{sdStatus('Удаление не отправлялось. Обновите список SD после переподключения камеры.')}
 }
 $('sdOpen').onclick=()=>{
  if(sdBusy||sdDialog.open)return;
  sdPlan=sdPending=null;sdMayHaveCommitted=false;
  sdDialog.showModal();sdRun(sdList);
 };
 $('sdRefresh').onclick=()=>sdRun(sdList);
 $('sdClose').onclick=()=>sdRun(async()=>{if(sdPlan&&!sdMayHaveCommitted)await sdAbort();sdDialog.close()});
 sdDialog.addEventListener('cancel',event=>{event.preventDefault();if(!sdBusy)$('sdClose').click()});

  $('chooseLibrary').onclick=async()=>{
   try{
    const result=await api('library/browse','POST',{});
    if(result.path){$('libraryFolder').textContent=result.path;await reload()}
   }catch(e){if(e.name!=='AbortError')error(e)}
  };
  let importPending=false,libraryPolling=false,importEpoch=0;
  let importPosting=false,importActive=false,importUncertain=false,cancelPending=false,readingState=false;
  let activeOperation=null,knownOperation=null,refreshAfterImport=false,configLoaded=false;
  const batchDialog=$('batchDeleteDialog');
  let batchPlan=null,batchBusy=false,batchRun=false,batchReceipt=null,batchTicket=null,deleteSource=null,batchRefresh=false,batchPhaseKey='';
  const pendingBatch=()=>['SD_PENDING','LOCAL_PENDING'].includes(batchReceipt?.state);
  function batchApi(action,body){return api('library/sd/batch_'+action,'POST',body,{'X-Mylo-Mode':'user-action'})}
  function batchControls(){
   const ready=!!(desktop&&online&&state?.mode==='library'&&!state.virtual_source&&state.source_connected&&state.delete_source&&deleteSource===state.delete_source&&
    !importPosting&&!importActive&&!importUncertain&&!refreshAfterImport&&!readingState&&!batchBusy&&!batchRun&&!pendingBatch()&&!putBlocked());
   const picked=selected(),isEligible=f=>!f.blob&&f.original?.source_id===deleteSource&&f.original?.batch_sd==='current'&&/^[0-9a-f]{64}$/.test(f.original?.id||''),eligible=picked.length>0&&picked.every(isEligible);
   $('deleteSelected').hidden=!ready;$('deleteSelected').disabled=!ready||!eligible||batchDialog.open;
   $('batchDeleteHint').hidden=!ready||!picked.length||eligible;
   const invalid=picked.filter(f=>!isEligible(f));$('batchDeleteHint').textContent='Снимите отметки: '+invalid.map(f=>(f.original?.name||f.name)+(f.original?.batch_sd==='pc_only'?' (только ПК)':' (недоступно для удаления с текущей SD)')).join(', ')+'. Ничего не удалено.';
   $('batchDeleteClose').disabled=batchBusy||batchRun;
   const checked=$('batchDeleteConfirmCheck').checked;
   $('batchDeleteConfirm').disabled=batchBusy||batchRun||!batchPlan||!checked;
   $('batchDeleteResume').disabled=batchBusy||batchRun||batchReceipt?.state!=='LOCAL_PENDING'||!checked;
   $('batchDeleteCheck').disabled=batchBusy||batchRun;
  }
  function batchMessage(text){$('batchDeleteStatus').textContent=text}
  function batchReceiptView(info){
   if(!info?.ticket)return;
   const phase=info.state,done=info.done?.length||0,total=done+(info.remaining?.length||0),key=info.ticket+'/'+phase;
   const pending=['SD_PENDING','LOCAL_PENDING'].includes(phase);
   $('batchDeleteProgress').hidden=phase!=='RUNNING';$('batchDeleteProgress').max=Math.max(1,total);$('batchDeleteProgress').value=done;
   $('batchDeleteConfirm').hidden=true;$('batchDeleteCheck').hidden=phase!=='SD_PENDING';$('batchDeleteResume').hidden=phase!=='LOCAL_PENDING';$('batchDeleteConsent').hidden=phase!=='LOCAL_PENDING';
   if(key!==batchPhaseKey){$('batchDeleteConfirmCheck').checked=false;batchPhaseKey=key}
   $('batchDeleteConsentText').textContent='Подтверждаю удаление оставшейся локальной копии. SD повторно не изменится.';
   if(phase==='RUNNING')batchMessage('Удаляем подтверждённые снимки: '+done+' из '+total+'. Не отключайте камеру.');
   else if(phase==='DONE')batchMessage('Удалено '+done+' из '+total+' снимков с SD и ПК.');
   else if(pending)batchMessage('Удаление остановлено. '+(phase==='SD_PENDING'?'Нет подтверждения карты SD. Проверка не повторяет удаление.':'Карта SD подтвердила удаление; нужно отдельно завершить удаление локальной копии.')+' Завершено: '+done+' из '+total+'. '+(info.error||''));
   else batchMessage('Удаление остановлено. Удалено '+done+' из '+total+' снимков. Остальные не затронуты. '+(info.error||''));
  }
  function paintBatch(info){
   if(!info||!info.state)return;
   const was=batchRun,prior=batchReceipt;batchReceipt=info;
   batchRun=info.state==='RUNNING';
   if(!batchRun&&(was||(info.ticket===batchTicket&&prior&&prior.ticket===batchTicket&&prior.state!==info.state))){deleteSource=null;if(state)state.delete_source=null;batchRefresh=true}
   $('batchDeleteNotice').hidden=!pendingBatch();
   $('batchDeleteNoticeText').textContent='Есть незавершённая квитанция удаления. Остальные снимки не затрагиваются.';
   if(batchDialog.open&&!batchPlan&&info.ticket&&info.ticket===batchTicket)batchReceiptView(info);
   batchControls();
  }
  $('batchDeleteConfirmCheck').onchange=batchControls;
  $('deleteSelected').onclick=async()=>{
   if($('deleteSelected').disabled||$('deleteSelected').hidden||batchBusy||batchRun)return;
   const ids=selected().map(f=>f.original.id);batchBusy=true;batchPlan=null;batchTicket=null;batchPhaseKey='';
   $('batchDeleteList').replaceChildren();$('batchDeleteConsent').hidden=true;$('batchDeleteConfirm').hidden=true;$('batchDeleteCheck').hidden=true;$('batchDeleteResume').hidden=true;$('batchDeleteProgress').hidden=false;$('batchDeleteProgress').removeAttribute('value');
   batchMessage('Сверяем '+ids.length+' снимков с текущей картой SD и ПК…');batchDialog.showModal();libraryButtons();
   try{
    const result=await batchApi('plan',{ids});batchPlan=result;batchTicket=result.ticket;
    for(const g of result.groups){const li=document.createElement('li');li.textContent='Снимок '+g.number+': SD '+g.sd.join(' + ')+'; ПК '+g.pc+' управляемых файла';$('batchDeleteList').append(li)}
    batchMessage('Будут удалены '+result.groups.length+' снимков с SD и ПК, включая оригинал, обработку и связанные служебные файлы. Другие файлы не затрагиваются.');
    $('batchDeleteConsentText').textContent='Подтверждаю удаление всех указанных снимков с SD и ПК.';$('batchDeleteConfirmCheck').checked=false;$('batchDeleteConsent').hidden=false;$('batchDeleteConfirm').hidden=false;
   }catch(e){deleteSource=null;if(state)state.delete_source=null;batchMessage(e.message)}
   finally{batchBusy=false;$('batchDeleteProgress').hidden=true;libraryButtons()}
  };
  $('batchDeleteConfirm').onclick=async()=>{
   if(!batchPlan||$('batchDeleteConfirm').disabled)return;
   const ticket=batchPlan.ticket;batchTicket=ticket;batchPlan=null;batchBusy=true;batchRun=true;deleteSource=null;if(state)state.delete_source=null;
   $('batchDeleteConsent').hidden=true;$('batchDeleteConfirm').hidden=true;batchMessage('Удаляем подтверждённые снимки…');libraryButtons();
   try{paintBatch(await batchApi('commit',{ticket,confirmed:true}))}
   catch(e){batchMessage('Ответ не подтверждён. '+e.message+' Не повторяйте удаление. Проверяем квитанцию.');}
   finally{batchBusy=false;libraryButtons();libraryProgress()}
  };
  $('batchDeleteRecovery').onclick=()=>{
   if(!pendingBatch()||batchDialog.open)return;
   batchPlan=null;batchTicket=batchReceipt.ticket;batchPhaseKey='';$('batchDeleteList').replaceChildren();batchDialog.showModal();batchReceiptView(batchReceipt);batchControls();
  };
  $('batchDeleteCheck').onclick=async()=>{
   if($('batchDeleteCheck').disabled||!pendingBatch())return;
   batchBusy=true;batchMessage('Проверяем имеющуюся квитанцию SD; удаление не повторяется…');libraryButtons();
   try{paintBatch(await batchApi('check',{ticket:batchTicket}))}catch(e){batchMessage(e.message)}finally{batchBusy=false;libraryButtons()}
  };
  $('batchDeleteResume').onclick=async()=>{
   if($('batchDeleteResume').disabled)return;
   batchBusy=true;libraryButtons();
   try{paintBatch(await batchApi('resume_local',{ticket:batchTicket,confirmed:true}));batchRefresh=true;}
   catch(e){batchMessage(e.message)}finally{batchBusy=false;libraryButtons();libraryProgress()}
  };
  $('batchDeleteClose').onclick=()=>{
   if(batchBusy||batchRun)return;
   if(batchPlan){batchApi('cancel',{ticket:batchPlan.ticket}).catch(()=>{});batchPlan=null}
   batchDialog.close();libraryButtons();
  };
  batchDialog.addEventListener('cancel',e=>{e.preventDefault();$('batchDeleteClose').click()});

  const putDialog=$('putDialog');
  let putProbe=null,putProbeEpoch=0,putProbing=false,putBusy=false,putRun=false,putStage=null,putTicket=null,putReceipt=null,putSource=null,putRefresh=false,putUncertain=false;
  let putQueue={items:[],running:false,pending:0,revision:-1},queueRender='',queueDone=new Set();
  const pendingPutStates=['UNKNOWN','VERIFY_PENDING','LOCAL_PENDING'];
  const putPending=()=>pendingPutStates.includes(putReceipt?.state);
  const putUpdateBlocked=()=>putBusy||putRun||putPending()||!!putStage||!!putQueue.error;
  const putBlocked=()=>putUpdateBlocked()||putQueue.pending>0;
  const putId=f=>f?.original?.id||f?.id;
  const offerSource=()=>putQueue.accepting_source||(!putQueue.running&&!(putQueue.paused&&putQueue.pending)?(putSource||state?.writeback_source):null);
  const alreadyQueued=f=>putQueue.items?.some(e=>(e.state==='RUNNING'||e.state==='WAITING')&&e.name===f?.original?.name&&e.source_id===f?.original?.source_id);
  const putLabels={WAITING:'В очереди',QUEUED:'В очереди',RUNNING:'Отправляется',DONE:'Готово',NOT_SENT:'Не получилось — проверить',ABORTED:'Отменено',INTERRUPTED:'Не получилось — проверить',UNKNOWN:'Не получилось — проверить',VERIFY_PENDING:'Проверяем запись',LOCAL_PENDING:'Проверяем запись'};
  const putPhases={checking:'Сверяем снимок…',preparing:'Готовим отправку…',uploading:'Отправляется…',committing:'Проверяем запись…',verifying:'Проверяем запись…'};
  const putVerifying=e=>e?.state==='RUNNING'&&['committing','verifying'].includes(e.phase);
  $('putCheck').textContent=$('putRecovery').textContent='Проверить запись';
  $('putQueuePanel').querySelector('small').textContent='Можно продолжать обработку других кадров. Не отключайте камеру и не закрывайте Studio до завершения.';
  function putApi(action,body){return api('library/put/'+action,'POST',body,{'X-Mylo-Mode':'user-action'})}
  function putControls(){
   const source=offerSource();
   const eligible=desktop&&online&&state?.mode==='library'&&!state.virtual_source&&source&&current==='editor'&&image&&photo&&!photo.blob&&photo.original?.source_id===source&&putProbe?.opening===seq&&putProbe?.id===putId(photo)&&!putBusy&&!putStage&&!putPending()&&!alreadyQueued(photo)&&!putProbing&&!importActive&&!importPosting&&!batchBusy&&!batchRun&&!pendingBatch();
   $('saveCamera').hidden=!eligible;$('saveCamera').disabled=!eligible;$('saveCamera').textContent=putRun?'Добавить в очередь':'Сохранить на камеру';
   $('putClose').disabled=putBusy;$('putClose').title=putRun?'Свернуть; передача продолжится':'Закрыть';$('putCheck').disabled=putBusy||putRun;
   $('putConfirm').disabled=putBusy||!putStage||!$('putConfirmCheck').checked;
   $('putQueueResume').disabled=putBusy||!putQueue.can_resume||importActive||importPosting||readingState;
   if(desktop&&state?.mode==='library'&&image&&photo&&!photo.blob)$('download').disabled=putBlocked()||!photo.baseId;
  }
  function putMessage(text,detail=''){$('putStatus').textContent=text;$('putStatus').title=detail}
  function paintQueue(q){
   if(!q||!Array.isArray(q.items)||!Number.isSafeInteger(q.revision)||q.revision<putQueue.revision)return false;
   if(q.revision===putQueue.revision){const prior=new Map(putQueue.items.map(e=>[e.ticket,e]));q={...q,items:q.items.map(e=>{const old=prior.get(e.ticket);return old?.state==='RUNNING'&&e.state==='RUNNING'&&old.done>e.done?{...e,done:old.done}:e;})};q.bytes_done=q.items.reduce((sum,e)=>sum+(e.done||0),0);}
   const previouslyRunning=putRun;putQueue=q;putRun=q.running===true;
   if(previouslyRunning&&!putRun)putRefresh=true;
   for(const item of q.items){if(item.state==='DONE'&&!queueDone.has(item.ticket)){queueDone.add(item.ticket);putRefresh=true;}}
   const panel=$('putQueuePanel');panel.hidden=!desktop||state?.mode!=='library'||(!q.items.length&&!q.error);
   $('putQueueSummary').textContent=`Готово: ${q.done||0} из ${q.total||0}`+(q.paused?' · пауза':q.running?(q.items.some(putVerifying)?' · Проверяем запись':' · Отправляется'):'');
   $('putQueueProgress').max=Math.max(1,q.bytes_total||0);$('putQueueProgress').value=Math.min(Math.max(0,q.bytes_done||0),Math.max(1,q.bytes_total||0));
   $('putQueueBytes').textContent=`${Math.round((q.bytes_done||0)/1024)} / ${Math.round((q.bytes_total||0)/1024)} КБ`;
   $('putQueueReason').hidden=!q.reason&&!q.error;$('putQueueReason').textContent=q.error?'Не получилось. Проверьте запись.':q.reason?'Очередь на паузе. Проверьте данные перед продолжением.':'';$('putQueueReason').title=q.error||q.reason||'';
   $('putQueueResume').hidden=!(q.paused&&q.pending>0);$('putQueueResume').disabled=!q.can_resume||putBusy||importActive||importPosting;
   const signature=JSON.stringify(q.items);
   if(signature!==queueRender){
    queueRender=signature;const host=$('putQueueList'),scroll=host.scrollTop,frag=document.createDocumentFragment();
    for(const e of q.items){
     const li=document.createElement('li'),text=document.createElement('span');li.dataset.number=e.number;li.dataset.state=e.state;text.textContent=`№${e.number} · ${putVerifying(e)?'Проверяем запись':putLabels[e.state]||'Проверить запись'}`+(e.state==='RUNNING'?` · ${Math.round((e.done||0)/1024)}/${Math.round((e.total||0)/1024)} КБ`:'');if(e.error)text.title=e.error;li.append(text);
     if(e.state==='RUNNING'){const progress=document.createElement('progress');progress.max=Math.max(1,e.total||0);progress.value=Math.max(0,e.done||0);progress.setAttribute('aria-label',`Передача кадра №${e.number}`);li.append(progress)}
     if(e.removable){const b=document.createElement('button');b.type='button';b.textContent='Убрать';b.setAttribute('aria-label',`Убрать черновик №${e.number} из очереди`);b.onclick=async()=>{b.disabled=true;try{paintQueue(await putApi('queue_remove',{ticket:e.ticket}));libraryButtons()}catch(err){message(err.message)}finally{libraryProgress()}};li.append(b)}
     frag.append(li);
    }
    host.replaceChildren(frag);host.scrollTop=scroll;
   }
   putControls();return true;
  }
  $('putQueueResume').onclick=async()=>{
   if($('putQueueResume').disabled)return;
   putBusy=true;libraryButtons();try{paintQueue(await putApi('queue_resume',{confirmed:true}))}catch(e){message(e.message)}finally{putBusy=false;libraryButtons();libraryProgress()}
  };
  async function probeWriteback(f,opening){
   const id=putId(f),source=f?.original?.source_id,epoch=++putProbeEpoch;
   putProbe=null;putProbing=false;$('writebackHint').hidden=true;putControls();
   if(alreadyQueued(f)){$('writebackHint').hidden=false;$('writebackHint').textContent='Этот кадр уже в очереди.';return;}
   if(!desktop||current!=='editor'||opening!==seq||!image||!f||f.blob||!online||state?.mode!=='library'||state.virtual_source||source!==offerSource()||!source||!/^([0-9a-f]{64})$/.test(id||'')||putBusy||putStage||putPending()||putDialog.open||batchDialog.open||importActive||importPosting||pendingBatch())return;
   putProbing=true;$('writebackHint').hidden=false;$('writebackHint').textContent=putRun?'Проверяем локальный черновик для очереди…':'Проверяем возможность записи на камеру…';putControls();
   try{
    const result=await putApi('probe',{id});if(epoch!==putProbeEpoch||opening!==seq||current!=='editor')return;
    if(result.supported){putProbe={...result,opening,id,source,expires:Date.now()+110000};$('writebackHint').hidden=true;}
    else {$('writebackHint').hidden=false;$('writebackHint').textContent=result.message||'Запись на камеру недоступна.';}
   }catch(e){if(epoch===putProbeEpoch&&opening===seq){$('writebackHint').hidden=false;$('writebackHint').textContent=e.message;}}
   finally{if(epoch===putProbeEpoch){putProbing=false;putControls()}}
  }
  function putReceiptView(info){
   if(!info?.ticket)return;
   const pending=pendingPutStates.includes(info.state);
   $('putConsent').hidden=true;$('putConfirm').hidden=true;$('putCheck').hidden=!pending;$('putProgress').hidden=info.state!=='RUNNING';
   if(info.state==='RUNNING'){
    $('putProgress').max=Math.max(1,info.total||0);$('putProgress').value=Math.max(0,info.done||0);
    putMessage((putPhases[info.phase]||'Отправляется…')+' '+Math.round((info.done||0)/1024)+' / '+Math.round((info.total||0)/1024)+' КБ. Не отключайте камеру.');
   }else if(info.state==='WAITING'||info.state==='QUEUED')putMessage('Кадр добавлен в очередь.');
   else if(info.state==='DONE')putMessage('Готово. Сохранено на камере и ПК. Исходник не изменён.'+(info.writeback_ready===false?' Для следующей записи может потребоваться обновление данных.':''));
   else if(pending)putMessage('Не получилось подтвердить запись. Не повторяйте её и не отключайте камеру. Нажмите «Проверить запись».',info.error||'');
   else putMessage('Не получилось завершить запись. Исходник и прежняя обработка сохранены. Проверьте данные.',info.error||'');
  }
  function paintPut(info,q){
   q=q||info?.queue;if(q&&!paintQueue(q))return;
   if(!info?.state)return;
   if(info.state!=='QUEUED')putReceipt=info;
   if(!q&&!putQueue.running&&info.state==='RUNNING')putRun=true;
   $('putNotice').hidden=!putPending();$('putNoticeText').textContent='Не получилось подтвердить запись. Не повторяйте её и не отключайте камеру.';
   if(putDialog.open&&!putStage&&putTicket){const row=putQueue.items?.find(e=>e.ticket===putTicket),current=info.ticket===putTicket?info:null;if(current||row)putReceiptView(row?.state==='DONE'&&current?.state!=='DONE'?row:(current||row));}
   putControls();
  }
  $('putConfirmCheck').onchange=putControls;
  $('saveCamera').onclick=async()=>{
   if($('saveCamera').hidden||$('saveCamera').disabled||!putProbe)return;
   const f=photo,opening=seq;
   if(Date.now()>putProbe.expires){await probeWriteback(f,opening);if(!putProbe)return;}
   const probe=putProbe;putBusy=true;putStage=null;putTicket=null;putUncertain=false;
   $('putSummary').textContent='';$('putConsent').hidden=$('putConfirm').hidden=$('putCheck').hidden=true;$('putProgress').hidden=false;$('putProgress').removeAttribute('value');putMessage('Готовим точный JPEG локально…');putDialog.showModal();libraryButtons();
   try{
    const raw=await jpeg(image,opt,f);if(opening!==seq||current!=='editor')throw Error('Редактор изменился. Запись не отправлена.');
    const response=await fetch('/api/library/put/stage/'+probe.ticket,{method:'PUT',cache:'no-store',headers:{'Content-Type':'image/jpeg','X-Mylo-Mode':'user-action'},body:raw});const data=await response.json();if(!response.ok)throw Error(data.error||'Не удалось подготовить JPEG');
    putStage=data;putTicket=data.ticket;
    $('putSummary').textContent=(data.replace?'Заменить обработку снимка №'+data.number+' на камере?':'Создать обработку снимка №'+data.number+' на камере?')+' '+Math.ceil(data.jpeg_size/1024)+' КБ. Исходник не изменяется.';
    $('putConsentText').textContent=data.replace?'Подтверждаю замену только обработанной версии на камере.':'Подтверждаю запись обработанного JPEG на камеру.';
    $('putConfirm').textContent=data.queued?'Добавить в очередь':'Сохранить на камеру';$('putConfirmCheck').checked=false;$('putConsent').hidden=$('putConfirm').hidden=false;putMessage('Проверьте выбранный кадр и подтвердите запись.');
   }catch(e){putProbe=null;putMessage(e.message||'Запись не отправлена.');}
   finally{putBusy=false;$('putProgress').hidden=true;libraryButtons()}
  };
  $('putConfirm').onclick=async()=>{
   if(!putStage||$('putConfirm').disabled)return;
   putTicket=putStage.ticket;putStage=null;putProbe=null;putBusy=true;putUncertain=false;deleteSource=null;if(state)state.delete_source=null;
   $('putConsent').hidden=$('putConfirm').hidden=true;putMessage('Добавляем подтверждённый кадр…');libraryButtons();
   try{
    const info=await putApi('commit',{ticket:putTicket,confirmed:true});paintPut(info);
    const row=putQueue.items?.find(e=>e.ticket===putTicket);
    if(info?.ticket===putTicket&&['RUNNING','QUEUED'].includes(info.state)&&row&&['RUNNING','WAITING','DONE'].includes(row.state)&&!putQueue.error){
     $('putQueuePanel').open=true;putDialog.close();
    }else if(row&&!['RUNNING','WAITING','DONE'].includes(row.state))putReceiptView(row);
    else {putUncertain=true;putMessage('Ответ о добавлении не получен. Не повторяйте запись и не отключайте камеру. Проверяем очередь.');}
   }
   catch(e){putUncertain=true;putMessage('Ответ о добавлении не получен. Не повторяйте запись и не отключайте камеру. Проверяем очередь.',e.message||'');}
   finally{putBusy=false;libraryButtons();libraryProgress()}
  };
  $('putCheck').onclick=async()=>{
   if(!putPending()||putBusy||putRun||putReceipt.ticket!==putTicket)return;putBusy=true;putMessage('Проверяем запись. Повторной отправки не будет…');libraryButtons();
   try{paintPut(await putApi('check',{ticket:putTicket}));putRefresh=true;}
   catch(e){putMessage('Не получилось проверить запись. Не повторяйте её и не отключайте камеру.',e.message||'')}finally{putBusy=false;libraryButtons();libraryProgress()}
  };
  $('putRecovery').onclick=()=>{
   if(!putPending()||putDialog.open)return;putTicket=putReceipt.ticket;putStage=null;$('putSummary').textContent='';putDialog.showModal();putReceiptView(putReceipt);putControls();
  };
  $('putClose').onclick=async()=>{
   if(putBusy)return;
   if(putStage){const ticket=putStage.ticket;putStage=null;putBusy=true;try{await putApi('cancel',{ticket})}catch{}finally{putBusy=false}}
   putDialog.close();libraryButtons();if(current==='editor'&&photo&&image&&!putPending()&&!alreadyQueued(photo))probeWriteback(photo,seq);
  };
  putDialog.addEventListener('cancel',e=>{e.preventDefault();$('putClose').click()});

  function libraryButtons(){
   const library=desktop&&state?.mode==='library';
   const updateBusy=importPosting||importActive||importUncertain||refreshAfterImport||readingState||batchBusy||batchRun||!!batchPlan||putUpdateBlocked();
   const busy=updateBusy||putQueue.pending>0;
   $('libraryUpdate').hidden=!library;
   $('libraryUpdate').disabled=!library||updateBusy||pendingBatch();$('close').disabled=putRun;
   $('reload').hidden=standalone||library;
   $('refresh').disabled=busy;
   $('chooseLibrary').disabled=importPosting||importActive||importUncertain||refreshAfterImport||readingState||batchBusy||batchRun||!!batchPlan||putBusy||putRun||!!putStage;$('librarySource').disabled=busy;
   $('sdOpen').disabled=busy||pendingBatch();
   $('libraryCancel').hidden=!library||!(importActive||importPosting);
   $('libraryCancel').disabled=cancelPending||!importActive;
   batchControls();putControls();
  }
  function importFeedback(text,busy=false,done=null,total=null,result=''){
   $('libraryActivity').hidden=false;
   $('libraryActivity').dataset.result=result;
   const bar=$('libraryProgress');bar.hidden=!busy;
   if(Number.isSafeInteger(done)&&Number.isSafeInteger(total)&&total>0&&done>=0&&done<=total){
    bar.max=total;bar.value=done;
   }else{bar.removeAttribute('value');bar.max=1}
   $('libraryActivityStatus').textContent=text;
   $('libraryStatus').textContent=text;
  }
  function paintImport(p){
   if(!p||typeof p.running!=='boolean')return;
   if(p.operation_id)knownOperation=p.operation_id;
   if(p.running){
    if(p.operation_id)activeOperation=p.operation_id;
    if(!readingState)$('stateActivity').hidden=true;
    importActive=true;importPending=true;importUncertain=false;
    const known=Number.isSafeInteger(p.total)&&p.total>0&&Number.isSafeInteger(p.done)&&p.done>=0&&p.done<=p.total;
    if(cancelPending)importFeedback('Отмена запрошена. Ждём безопасного завершения…',true);
    else if(p.phase==='connecting')importFeedback('Подключаем камеру, читаем каталог…',true);
    else if(p.phase==='reconciling')importFeedback('Сверяем локальную библиотеку: удалено с ПК '+(p.external_removed?.length||0)+' ранее удалённых с SD снимков…',true);
    else if(p.phase==='listing'||!known)importFeedback('Проверяем список снимков…',true);
     else if(p.phase==='finalizing')importFeedback('Проверено '+p.done+' из '+p.total+'. Завершаем проверку…',true);
    else importFeedback('Проверено файлов: '+p.done+' из '+p.total+'…',true,p.done,p.total);
   }else{
    // Do not mistake an older idle poll for completion during a pending POST.
    if(importPosting)return;
    const wasPending=importPending||importActive||importUncertain;
    const lostReceipt=!!activeOperation&&p.operation_id!==activeOperation&&importActive;
    importActive=false;importUncertain=false;cancelPending=false;activeOperation=null;
    if(lostReceipt)importFeedback('Результат не подтверждён: сервер не вернул статус этой операции. Проверьте список перед повтором.',false,null,null,'error');
    else if(p.error){
     const checked=Number.isSafeInteger(p.done)&&Number.isSafeInteger(p.total)&&p.total>0&&p.done>=0&&p.done<=p.total;
     importFeedback('Импорт прерван'+(checked?' · проверено '+p.done+' из '+p.total+' файлов':'')+(p.external_removed?.length?' · подтверждено удаление с ПК '+p.external_removed.length+' ранее удалённых с SD снимков':'')+'. Ошибка: '+p.error,false,null,null,'error');
    }
    else if(p.cancelled&&wasPending)importFeedback('Отменено после '+(p.done||0)+' файлов.');
    else if(wasPending&&p.operation_id){
     if(p.phase==='done'&&Number.isSafeInteger(p.done)&&p.done===p.total&&p.done>=0)
      importFeedback('Обновлено: '+p.done+' из '+p.total+' файлов.'+(p.external_removed?.length?' Удалено с ПК: '+p.external_removed.length+' ранее удалённых с SD снимков.':'')+(p.external_retained?.length?' Сохранены на ПК: '+p.external_retained.map(g=>'№'+g.number+' ('+g.reason+')').join(', ')+'.':'') );
     else importFeedback('Завершение импорта не подтверждено. Проверьте локальную библиотеку.',false,null,null,'error');
    }
    // If the HTTP result was uncertain and the server has no new operation,
    // retain the explicit uncertainty/error text instead of inventing success.
    if(importPending){importPending=false;refreshAfterImport=true}
   }
   libraryButtons();
  }
  async function libraryControl(action){
   if(action==='update'){
    if(importPosting||importActive||importUncertain||refreshAfterImport||readingState||sdDialog.open||putUpdateBlocked())return;
    const epoch=++importEpoch;importPosting=true;cancelPending=false;activeOperation=null;deleteSource=putSource=null;putProbe=null;if(state){state.delete_source=null;state.writeback_source=null;}
    $('stateActivity').hidden=true;
    importFeedback('Подключаем камеру, читаем каталог…',true);libraryButtons();
    try{
     const p=await api('library/update','POST',{});
     if(epoch!==importEpoch)return;
     importPosting=false;importPending=true;
     paintImport(p);
    }catch(e){
     if(epoch!==importEpoch)return;
     importPosting=false;importUncertain=true;
     importFeedback('Ответ о запуске не получен: '+(e.message||'Ошибка')+'. Проверяем состояние…',true,null,null,'error');
    }finally{libraryButtons();libraryProgress()}
   }else if(action==='cancel'){
    if(!importActive||cancelPending)return;
    cancelPending=true;
    importFeedback('Отмена запрошена. Ждём безопасного завершения…',true);libraryButtons();
    try{const p=await api('library/cancel','POST',{});paintImport(p)}
    catch(e){importFeedback('Ответ на отмену не получен. Проверяем состояние…',true,null,null,'error')}
    finally{libraryProgress()}
   }
  }
  async function libraryProgress(){
   if(!desktop||state?.mode!=='library'||libraryPolling)return;
   libraryPolling=true;
   const epoch=importEpoch;
   try{
    const p=await api('library/status');
    if(epoch!==importEpoch)return;
    deleteSource=p.delete_source||null;putSource=p.writeback_source||null;
    if(p.writeback)paintPut(p.writeback,p.writeback_queue);
    if(p.batch_delete){
     if(batchRun&&batchTicket&&p.batch_delete.ticket!==batchTicket&&p.batch_delete.state!=='RUNNING'){
      batchRun=false;batchMessage('Нет подтверждения операции; проверьте список. Не повторяйте удаление без новой проверки.');
     }
     paintBatch(p.batch_delete);
    }
    if(batchRefresh&&!batchRun&&!batchBusy&&!readingState&&!batchController){batchRefresh=false;await reload(true)}
    if(putRefresh&&!putBusy&&!putStage&&!readingState&&!batchController&&!importActive){putRefresh=false;await reload(true)}
    // A previous terminal receipt is not a newly started job. After an
    // uncertain transport failure, retain the message and allow explicit retry
    // only when the server confirms no operation is currently running.
    if(importUncertain&&!p.running&&p.operation_id===knownOperation&&!importActive&&!importPending){
     importUncertain=false;cancelPending=false;
     importFeedback('Запуск не подтверждён. '+(p.error||'Проверьте подключение и повторите обновление вручную.'),false,null,null,'error');
     libraryButtons();
    }else paintImport(p);
    if(refreshAfterImport&&!readingState&&!batchController&&!importPosting&&!importActive){
     try{await reload(true)}finally{refreshAfterImport=false;libraryButtons()}
    }
    const source=$('librarySource'),ids=p.sources||[];
    if(source&&epoch===importEpoch){
     const old=source.value;source.replaceChildren(new Option('Выберите источник…',''));
     for(const id of ids)source.add(new Option(id,id));if(ids.includes(old))source.value=old;
     $('librarySourcePicker').hidden=!ids.length;
    }
    if(!configLoaded&&!importPosting&&!importActive&&!importUncertain&&epoch===importEpoch){
     const config=await api('library/config');if(epoch!==importEpoch)return;
     if(config.library_root)$('libraryFolder').textContent=config.library_root;configLoaded=true;
    }
   }catch(e){
    deleteSource=null;
    if(epoch===importEpoch&&(importActive||importPosting||importUncertain))
     importFeedback('Нет свежего ответа о ходе обновления. Проверяем состояние…',true,null,null,'error');
   }finally{libraryPolling=false;libraryButtons()}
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
  $('librarySource')?.addEventListener('change',async e=>{if(e.target.value)try{await api('library/source','POST',{source_id:e.target.value});message('Источник выбран. Нажмите «Подключить камеру и обновить снимки».')}catch(err){error(err)}});
    setInterval(()=>{if(state?.mode==='library')libraryProgress()},700);
  if(desktop){
   const file=$('firmwareFile'),check=$('firmwareCheck'),summary=$('firmwareSummary');
   const message=$('firmwareCheckStatus'),consent=$('m08Consent'),start=$('m08Start');
   const run=$('m08RunStatus'),toggle=$('m08ModeToggle'),progress=$('m08Progress');
   const unavailable='Проверку завершить не удалось. Проверьте локальный сервис Studio и выберите пакет заново.';
   const codes=new Set(['EXTENSION','IO_ERROR','TOO_LARGE','BAD_IMAGE','BAD_SIGNATURE','DOWNGRADE','NOT_COMPATIBLE','UNSUPPORTED','WRONG_DEVICE','NO_ROLLBACK']);
   let generation=0,refreshId=0,identity='',virtual=false,blocked=true,checked=null,sending=false;
   function reset(){
    generation++;checked=null;consent.checked=false;consent.disabled=true;start.disabled=true;
    summary.hidden=true;summary.replaceChildren();message.textContent='';
   }
   function canStart(){return virtual&&!blocked&&!sending&&checked&&checked.file===file.files[0]&&consent.checked}
   function update(){start.disabled=!canStart()}
   async function refresh(){
    const id=++refreshId;
    let s;
    try{s=await api('m08/status');if(s.installAllowed!==false||!s.job)throw Error()}
    catch(e){if(id===refreshId){blocked=true;reset();message.textContent=unavailable}throw e}
    if(id!==refreshId)return;
    const d=s.device,j=s.job,recovery=j.phase==='RECOVERY_REQUIRED';
    virtual=s.mode==='virtual-test'&&!!d;
    const key=JSON.stringify([s.mode,d?.device_id,d?.build_id,d?.running,j.op_id]);
    blocked=!!j.running||recovery;
    if(identity!==key||blocked){identity=key;reset()}
    toggle.textContent=virtual?'Выключить виртуальный тест':'Включить виртуальный тест';
    $('m08ModeStatus').textContent=virtual?'Виртуальный тест · синтетическое устройство. Физическая установка заблокирована.':'Режим выключен. Физическая установка заблокирована.';
    $('m08Device').hidden=!d;
    $('m08Device').textContent=d?`Studio 1.0.0 · Виртуальная камера ${d.device_id} · ${d.version} · ${d.build_id} · слот ${d.running} · layout ${d.layout_sha256.slice(0,12)} · bootloader ${d.bootloader_sha256.slice(0,12)}`:'';
    $('m08RunPanel').hidden=!virtual&&!recovery;
    run.dataset.operationId=j.op_id||'';
    if(recovery)run.textContent='RECOVERY_REQUIRED · Восстановление не подтверждено. Остановите повторные попытки и обратитесь в сервис.';
    else if(j.running)run.textContent=j.phase||'Выполняется';
    else if(j.phase==='ROLLED_BACK'&&j.result?.phase==='ROLLED_BACK')run.textContent=`ROLLED_BACK · Возврат подтверждён · ${j.result.version} · ${j.result.build_id}`;
    else if(j.error)run.textContent='Не удалось подтвердить результат. Проверьте статус операции.';
    else if(j.result)run.textContent=`${j.phase} · ${j.result.version} · ${j.result.build_id} · SHA ${j.result.image_sha256}`;
    else run.textContent='';
    const last=j.progress?.at(-1);
    progress.hidden=!j.running;progress.value=last?.total?Math.round(100*last.next_offset/last.total):0;
    const history=$('m08History');history.replaceChildren();
    for(const item of [...s.history].reverse()){
     const row=document.createElement('div');row.className='m08-history-row';row.setAttribute('role','listitem');
     const label=item.result==='CONFIRMED'?'Виртуально подтверждено':item.result==='ROLLED_BACK'?'Виртуальный откат подтверждён':'Не удалось подтвердить результат';
     row.textContent=`${label} · ${item.version||''} · ${item.build_id||''} · ${item.image_sha256||''}`;history.append(row);
    }
    update();return s;
   }
   toggle.onclick=async()=>{
    reset();toggle.disabled=true;
    try{
     await api('m08/virtual/'+(virtual?'disable':'enable'),'POST',virtual?{}:{mode:'virtual-test'},{'X-Mylo-Mode':'user-action'});
     await refresh();
    }catch{$('m08ModeStatus').textContent=unavailable}finally{toggle.disabled=false}
   };
   file.onchange=()=>{
    reset();const f=file.files[0];check.disabled=!f;
    $('firmwareFileInfo').textContent=f?`Выбран локальный файл: ${f.name} · ${(f.size/1024).toFixed(1)} КиБ`:'Файл не выбран';
    if(!f)return;
    if(!/\.mylo-fw$/i.test(f.name))message.textContent='EXTENSION · Выберите локальный файл с расширением .mylo-fw.';
    else if(f.size>6557780)message.textContent='TOO_LARGE · Пакет или образ превышает допустимый размер. Выберите меньший пакет.';
    else if(f.size<12)message.textContent='BAD_IMAGE · Проверьте формат манифеста и целостность образа. Возможны лишние или недостающие байты.';
    check.disabled=!!message.textContent;
   };
   check.onclick=async()=>{
    const f=file.files[0];if(!f||check.disabled)return;
    reset();const token=generation;
    if(!virtual){message.textContent='Production: installAllowed=false. Включите виртуальный тест для синтетической проверки.';return}
    if(blocked||sending){message.textContent='Запуск заблокирован. Проверьте статус операции.';return}
    message.textContent='Проверяем пакет…';
    try{
     const response=await fetch('/api/m08/virtual/inspect',{method:'POST',headers:{'Content-Type':'application/octet-stream'},body:f,signal:AbortSignal.timeout(20000)});
     if(!response.ok)throw Error();
     const r=await response.json();if(token!==generation)return;
     const issue=r.errors?.[0];
     if(r.stage==='REJECTED'&&codes.has(issue?.code)&&typeof issue.message==='string'){
      message.textContent=`${issue.code} · ${issue.message}`;return;
     }
     if(r.stage!=='CHECKED'||r.compatible!==true||r.installAllowed!==false||!Array.isArray(r.errors)||r.errors.length||
        !/^[a-f0-9]{64}$/.test(r.package_id)||!/^[a-f0-9]{32}$/.test(r.op_id)||!/^[a-f0-9]{24}$/.test(r.manifest?.build_id)||
        !/^\d+\.\d+\.\d+$/.test(r.manifest?.version)||!Number.isSafeInteger(r.manifest.release_seq))throw Error();
     await refresh();if(token!==generation||blocked||!virtual)return;
     if(4*Math.ceil(f.size/3)+JSON.stringify({package:'',consent:true,op_id:r.op_id}).length>7500000){
      message.textContent='Пакет проверен, но превышает лимит передачи виртуального сервиса.';return;
     }
     summary.textContent=`${r.manifest.version} · ${r.manifest.build_id} · выпуск ${r.manifest.release_seq}`;summary.hidden=false;
     message.textContent='Пакет проверен для виртуального теста. Физическая установка заблокирована.';
     checked={file:f,op_id:r.op_id};consent.checked=false;consent.disabled=false;
    }catch{if(token===generation)message.textContent=unavailable}
   };
   consent.onchange=()=>{start.disabled=true;refresh().catch(()=>{})};
   start.onclick=async()=>{
    if(!canStart())return;
    const request=checked;sending=true;update();check.disabled=true;toggle.disabled=true;
    try{
     const encoded=await new Promise((resolve,reject)=>{const reader=new FileReader();reader.onerror=reject;reader.onload=()=>resolve(reader.result.split(',')[1]);reader.readAsDataURL(request.file)});
     await refresh();
     if(checked!==request||!consent.checked||!virtual||blocked)return;
     reset();run.textContent='Передача пакета в виртуальную модель…';
     await api('m08/virtual/start','POST',{package:encoded,consent:true,op_id:request.op_id});
    }catch{run.textContent='Ответ не получен. Проверяем статус операции.'}
    finally{
     sending=false;toggle.disabled=false;check.disabled=!file.files[0]||!file.files[0].name.toLowerCase().endsWith('.mylo-fw')||file.files[0].size<12||file.files[0].size>6557780;
     watch(request.op_id);
    }
   };
   async function watch(expected){
    try{
     const s=await refresh();if(!s)return;
     if(s.job.running)setTimeout(()=>watch(s.job.op_id),200);
     else if(expected&&s.job.op_id!==expected&&s.job.phase!=='RECOVERY_REQUIRED')run.textContent='Результат не подтверждён. Проверьте статус перед повтором.';
    }catch{$('m08ModeStatus').textContent=unavailable}
   }
   watch();
  }
 const form=$('config'),field=k=>form.elements.namedItem(k);
 function connection(ok){
    if(desktop&&state?.simulated_usb&&!$('mobileNextLink')){
     const link=document.createElement('a');link.id='mobileNextLink';link.href='/mobile-next';
     link.textContent='Мобильная галерея · демо, только чтение';$('device').append(link);
    }
  online=ok;
  document.body.classList.toggle('studio-demo',demo());
  if(current==='update'&&!demo())page('gallery');
  $('settingsUnavailable').hidden=cameraReady();
  if(!cameraReady())form.querySelector('fieldset').disabled=true;
  sampledAt=ok?new Date().toISOString():null;
  $('healthOpen').hidden=!desktop||state?.mode!=='usb';
  $('localLibrary').hidden=!desktop||state?.mode!=='library';
  libraryButtons();
   sdAvailability();
  if(healthDialog.open)paintHealth();
  const c=$('connection');
  c.dataset.link=ok?'ok':'offline';
  c.textContent=ok?(state.mode==='library'?(state.virtual_source?'Виртуальная библиотека':state.source_connected?'Studio · камера подключена':'Studio · локальная библиотека'):state.local?'Локальный редактор':state.mode==='folder'?'Папка с фотографиями':({demo:'Демо',wifi:'Wi-Fi',usb:'USB'+(state.port?' · '+state.port:'')})[state.mode]||'Локально'):(standalone?'Локально':'Нет связи');
  $('reload').textContent=ok?'Обновить список':'Повторить';
  if(!ok){
   form.querySelector('fieldset').disabled=true;
   $('empty').textContent='Проверьте подключение и нажмите «Повторить».';
  }
 }
  const message=t=>{$('notice').hidden=!t;$('notice').textContent=t};
  const error=e=>{message(e.message||'Ошибка');$('notice').scrollIntoView({block:'nearest'})};
 const storage='mylo.filters.v1';
 try{const raw=localStorage.getItem(storage);if(raw)items=validate(JSON.parse(raw))}catch{message('Набор недоступен. Используем заводские фильтры.')}
 function page(id){
   if(id==='personal'||id==='update'&&!demo())return;
   if(id==='editor'&&!opt){open();return}
  if(id==='library')library();
  current=id;putControls();for(const section of document.querySelectorAll('section'))section.hidden=section.id!==id;
  for(const b of document.querySelectorAll('nav button'))b.setAttribute('aria-pressed',b.dataset.page===id);
  window.scrollTo(0,0);
  if(id==='gallery')nextThumb();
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
  const cameraRequest=desktop && (state?.mode==='usb'||!state||path==='library/update'||(path.startsWith('library/sd/')||path.startsWith('library/put/')));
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
  async function original(f,cancel){
   if(f.blob)return f.blob;
   const source=f.original||f;
   const blob=await fileBlob(source,cancel);
   await readExifOrientation(blob,source);
   return blob;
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
  e.preventDefault();if(!cameraReady()||$('apply').disabled)return;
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
   batchControls();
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
     let blob=recipe?await original(f,signal):await fileBlob(f,signal);
    if(recipe){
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
  if(thumbBusy||current!=='gallery'||batchController||!pending.size)return;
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
    const url=URL.createObjectURL(blob);
    try{
     img.src=url;await img.decode();
     img.classList.toggle('sensor',sensorTurn({width:img.naturalWidth,height:img.naturalHeight},f)===3);
    }finally{URL.revokeObjectURL(url)}
   }
  }catch(e){
   img.alt='Ошибка миниатюры';img.className='failed';
   if(!online&&!f.blob)error(e);
  }finally{thumbBusy=false;nextThumb()}
 }
 if(desktop){$('show').querySelector('[value=original]')?.remove();$('show').querySelector('[value=edit]').textContent='Обработанные'}
 $('show').onchange=$('sort').onchange=()=>gallery();
 const ordinalFlag=$('ordinalNumbers');
 $('ordinalControl').hidden=!desktop;
 try{ordinalFlag.checked=desktop&&localStorage.getItem('mylo.displayOrdinals.v1')==='1'}catch{}
 ordinalFlag.onchange=()=>{
  try{localStorage.setItem('mylo.displayOrdinals.v1',ordinalFlag.checked?'1':'0')}catch{}
  gallery(true);
 };
  function groupShots(all){
   const byBase=new Map();
   for(const f of all){
    if(f.blob){byBase.set('local/'+f.importIndex,{current:f,original:f});continue}
    const match=f.name.match(/^(MYLO_\d{6})(?:_EDIT_(\d{4}))?\.JPG$/i);if(!match)continue;
     const id=(f.source_id?f.source_id+'/':'')+match[1].toUpperCase(),group=byBase.get(id)||{original:null,current:null,edits:[]};
    if(match[2])group.edits.push(f);else group.original=f;
    byBase.set(id,group);
   }
   const grouped=[];
   for(const [id,g] of byBase){
    g.edits?.sort((a,b)=>a.name.localeCompare(b.name,'en',{numeric:true}));
    const current=g.edits?.at(-1)||g.original;
    if(current)grouped.push({...current,original:g.original||current,edited:current!==g.original,baseId:id,variants:g.edits||[]});
   }
   return grouped;
  }
  function gallery(keep=false){
  observer?.disconnect();pending.clear();if(!keep){chosen.clear();shown=120}
  if('IntersectionObserver' in window)observer=new IntersectionObserver(entries=>{
   for(const e of entries)if(e.isIntersecting&&e.target.isConnected){pending.add(e.target);observer.unobserve(e.target)}
   nextThumb();
  },{rootMargin:'120px'});
  const mode=$('show').value,sort=$('sort').value;
   const grouped=groupShots([...local,...(state?.photos||[])]);
    // Display projection only. Derive a stable rank over every distinct
    // shot before applying the view's filter/sort; never modify a filename,
    // a source identity, or a request/selection ID.
    const ordinalOrder=[...grouped].sort((a,b)=>{
     if(a.blob&&b.blob)return a.importIndex-b.importIndex;
     if(!!a.blob!==!!b.blob)return a.blob?1:-1;
     const source=f=>String(f.original?.source_id||f.source_id||'');
     const number=f=>Number(/^MYLO_(\d{6})/i.exec(f.original?.name||f.name)?.[1]||0);
     return source(a).localeCompare(source(b),'en')||number(a)-number(b)||
      String(a.baseId).localeCompare(String(b.baseId),'en');
    });
    const displayOrdinals=new Map(ordinalOrder.map((f,i)=>[f.baseId,i+1]));
    const numberDisplay=desktop&&ordinalFlag.checked;
    const pics=visible=grouped.filter(f=>mode==='all'||mode==='local'&&f.blob||mode==='star'&&stars.has(key(f))||mode==='edit'&&f.edited||mode==='original').map(f=>mode==='original'&&f.edited?{...f,...f.original,original:f.original,edited:false,currentEdit:f}:f);
    if(mode==='original')for(const f of pics)if(f.currentEdit)f.baseId=f.currentEdit.baseId;
   const byName=(a,b)=>a.name.localeCompare(b.name,'ru',{numeric:true})||
     String(a.baseId).localeCompare(String(b.baseId),'ru',{numeric:true});
   const number=f=>Number(/^MYLO_(\d{6})/i.exec(f.name)?.[1]||0);
   const byNumber=(a,b)=>{
    if(a.blob&&b.blob)return a.importIndex-b.importIndex;
    if(!!a.blob!==!!b.blob)return a.blob?1:-1;
    return number(a)-number(b)||byName(a,b);
   };
   pics.sort((a,b)=>sort==='size'?b.size-a.size||byNumber(b,a):sort==='source'?byName(a,b):
    (numberDisplay?displayOrdinals.get(a.baseId)-displayOrdinals.get(b.baseId):byNumber(a,b))*(sort==='new'?-1:1));
  $('photos').replaceChildren();$('empty').hidden=!!pics.length;
  $('all').disabled=!pics.length;
  $('partial').hidden=!state?.truncated;
  $('partial').textContent='Камера передала только часть списка. Выбор распространяется на полученные файлы.';
  $('empty').textContent=state?.sd===false?'Карта памяти не установлена':mode==='edit'?'Копий пока нет':'Фотографий пока нет';
  $('count').textContent=(desktop?'Снимков · ':'Файлов · ')+pics.length+(state?.free==null?'':' · Свободно '+(state.free/1e9).toFixed(1)+' ГБ');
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
    label.textContent=numberDisplay?'Снимок № '+displayOrdinals.get(f.baseId):f.name;
    meta.textContent=[f.blob?'Локально':f.edited?'Обработано':'Оригинал',desktop&&state?.delete_source&&f.original?.batch_sd==='pc_only'?'Только ПК':desktop&&state?.delete_source&&f.original?.batch_sd==='unavailable'?'Удаление с SD недоступно':'',f.edited&&!desktop?'Исходник · '+(f.original?.name||f.name):'',Math.ceil(f.size/1000)+' КБ'].filter(Boolean).join(' · ');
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
  if(readingState||batchController||!quiet&&(importPosting||importActive||importUncertain))return;
  readingState=true;$('reload').disabled=true;libraryButtons();
  const showRead=!quiet||!request;
  if(showRead){$('stateActivity').hidden=false;$('stateActivity').dataset.result='';$('stateProgress').hidden=false;$('stateProgress').removeAttribute('value');$('stateActivityStatus').textContent='Читаем список снимков…';}
  let readError=null;
  try{
   const s=await api('state');
   if(s.version!==1||!Array.isArray(s.photos)||!s.settings||s.photos.some(f=>!/^MYLO_\d{6}(?:_EDIT_\d{4})?\.JPG$/i.test(f.name)||!Number.isSafeInteger(f.size)||f.size<0))throw Error('Формат данных не поддерживается');
    const photoIdentity=photos=>JSON.stringify(photos.map(f=>[f.source_id??null,f.id??null,f.sha256??null,f.name,f.size,f.sensor_raw===true,f.batch_sd??null]));
    const wasOnline=online,photosUnchanged=wasOnline&&state&&photoIdentity(state.photos)===photoIdentity(s.photos);
    if(photosUnchanged&&!quiet){state=s;connection(true);config();if(current==='library')library();return}
   state=s;connection(true);if(s.writeback_queue)paintQueue(s.writeback_queue);
   $('spec').textContent=[desktop?'Снимков · '+groupShots(s.photos).length:'Файлов · '+s.photos.length,s.free!=null?'Свободно · '+(s.free/1e9).toFixed(2)+' ГБ':null,s.recipes?'Свои фильтры · '+s.recipes.filter(Boolean).length+' / 4':''].filter(Boolean).join('\n');
      $('close').hidden=state.mode==='wifi';
   if($('librarySync'))$('librarySync').hidden=state.mode!=='library'||!state.virtual_source;
   if($('libraryResume'))$('libraryResume').hidden=state.mode!=='library'||!state.virtual_source||!state.sync_pending;
      if($('libraryFolder')&&state.folder)$('libraryFolder').textContent=state.folder;
     if(!request&&!quiet&&!image&&current==='gallery')page('gallery');
     request=true;if(!photosUnchanged)gallery();config();if(current==='library')library();if(!quiet)message('');
     if(current==='library'&&state?.mode==='library')libraryProgress();
  }catch(e){readError=e;connection(false);if(!quiet)error(e)}finally{
   readingState=false;$('reload').disabled=false;libraryButtons();
   if(showRead){$('stateProgress').hidden=true;$('stateActivity').dataset.result=readError?'error':'';
    $('stateActivityStatus').textContent=readError?'Не удалось прочитать список: '+(readError.message||'Ошибка'):(state?.mode==='library'?'Локальный список перечитан. Импорт не запускался.':'Список снимков обновлён.');
    if(importPosting||importActive||importUncertain)$('stateActivity').hidden=true;}
  }
 }
 $('refresh').onclick=$('reload').onclick=()=>reload();
  setInterval(()=>{if(!standalone&&!document.hidden&&!thumbBusy&&!batchController&&!importPosting&&!importActive&&!importUncertain&&(!online||current==='gallery'&&['usb','wifi'].includes(state?.mode)))reload(true)},online?20000:5000);
  setInterval(()=>{if(desktop&&state?.delete_source&&deleteSource&&online&&!document.hidden&&!batchDialog.open&&!sdDialog.open&&!batchController&&!thumbBusy&&!importPosting&&!importActive&&!importUncertain)reload(true)},20000);
 window.addEventListener('online',()=>reload(true));
  window.addEventListener('offline',()=>connection(false));
 $('close').onclick=async()=>{
  try{await api('close','POST',{});window.location.replace(URL.createObjectURL(new Blob(['<!doctype html><html lang=ru><meta charset=utf-8><title>US6:MYLO Studio</title><p>Сеанс завершён. Можно закрыть вкладку.</p></html>'],{type:'text/html;charset=utf-8'})))}catch(e){error(e)}
 };
 // Browser Image.decode consumes EXIF orientation exactly once. Only raw MYLO
 // sensor images without an orientation hint need the board's quarter turn.
  const sensorTurn=(img,f)=>img.width>img.height&&f&&!f.blob&&!f.oriented&&(/^MYLO_\d{6}\.JPG$/i.test(f.name)||f.sensor_raw===true&&/^MYLO_\d{6}_EDIT_0001\.JPG$/i.test(f.name))?3:0;
  const initialTurn=(img,f)=>{
   // An active edit inherits the orientation baseline of its immutable source.
   // Using the EDIT filename here makes every reopen reset the baseline and
   // applies another quarter-turn on each successive render.
   const source=f?.original||f;
   return sensorTurn(img,source);
  };
 async function decode(blob){
  const url=URL.createObjectURL(blob);
  try{
   const img=new Image();img.src=url;await img.decode();
   if(img.width*img.height>48000000)throw Error('Файл больше 48 Мп');
   return img;
  }finally{URL.revokeObjectURL(url)}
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
   $('reset').onclick=async()=>{
    if(photo?.edited&&photo.original.name!==photo.name){
     const id=++seq,source={...photo,...photo.original,edited:false};
     $('reset').disabled=$('download').disabled=true;
     try{
      const blob=await original(source),img=await decode(blob);
      if(id!==seq)return;
      savedExport=null;photo=source;image=img;sourceBlob=blob;$('filename').textContent=photo.name;
      history=[];position=-1;historyKey='';
     }catch(e){if(id===seq)error(e);return}
     finally{if(id===seq)$('reset').disabled=$('download').disabled=false}
    }
    opt=defaults(clean());record();fit();
   };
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
   const f=photo?.original||photo,blob=sourceBlob;
   if(!f||!blob)return;
   try{save(await photoCopy(f,blob),copyName(f))}catch(e){error(e)}
  };
  $('original').onclick=async()=>{
    const f=photo;if(!f)return;
    try{save((!f.edited&&sourceBlob)||await original(f),f.original?.name||f.name)}catch(e){error(e)}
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
    if(!image||!canStoreEdit(f)||putBlocked())return;
    const localLibraryEdit=state?.mode==='library'&&f.baseId&&!f.blob;
    const button=$('download'),label=button.textContent,opening=seq,settings=exportSettings();
    button.disabled=true;button.textContent='Сохраняем…';
    try{
     const result=await jpeg(image,opt,f);
     if(localLibraryEdit){
      const response=await fetch('/api/library/edit/'+encodeURIComponent(f.original?.id||f.id||f.name),
        {method:'PUT',cache:'no-store',headers:{'Content-Type':'image/jpeg'},body:result});
      if(!response.ok)throw Error((await response.json().catch(()=>({}))).error||'Не удалось сохранить локальную обработку');
      await reload(true);message('Локальная обработка сохранена. Оригинал не изменён.');if(opening===seq&&current==='editor')probeWriteback(f,opening);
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
   savedExport=null;const id=++seq;photo=f;image=sourceBlob=null;batchList=batch;putProbe=null;++putProbeEpoch;putProbing=false;$('writebackHint').hidden=true;putControls();
  $('renderBatch').hidden=$('batchNote').hidden=!batch.length;
  $('batchNote').textContent='Выбрано · '+batch.length+'. Общие настройки применятся к каждому кадру в ZIP.';
  $('filename').textContent=f?.name||'Палитра';$('loading').textContent='Открываем…';
    $('preview').width=1;$('preview').height=1;$('download').disabled=$('downloadFile').disabled=$('reset').disabled=true;
   $('original').hidden=false;
   const storedEdit=canStoreEdit(f);
   $('download').hidden=!storedEdit;
   $('downloadFile').classList.toggle('hot',!storedEdit);
   $('download').textContent=state?.mode==='library'&&f?.baseId&&!f.blob?'Сохранить обработку на ПК':'Скачать обработку';
  $('savePhoto').disabled=$('original').disabled=true;
  if(!$('splitBox').hidden)$('compare').click();
   fit();opt=defaults(item);history=[];position=-1;
   // Store the first history entry only once the image orientation is known.
   historyKey='';record();page('editor');message('');
  $('editor').querySelector('.panel').inert=true;
  try{
    // The active EDIT remains the item shown in the gallery, but every new
    // render must decode its immutable original. Never use an EDIT as a
    // fallback source when the original is missing.
    const renderSource=f ? (f.edited ? f.original : f) : null;
    if(f?.edited&&!renderSource)throw Error('Оригинал обработки недоступен');
    const blob=renderSource?await original(renderSource):null,img=renderSource?await decode(blob):palette();
   if(id!==seq)return;
    image=img;sourceBlob=blob;$('savePhoto').disabled=$('original').disabled=$('download').disabled=$('downloadFile').disabled=!f;$('reset').disabled=false;
    $('loading').textContent='';opt=defaults(item);history=[];position=-1;
    // USB and Wi-Fi may expose unrelated photos with identical filenames.
    historyLoad(f?JSON.stringify([state?.mode,f.source_id,f.id||f.name,f.size]):'',opt);restore();
   if(f?.edited&&item===clean())savedExport={settings:exportSettings()};probeWriteback(f,id);
   if(current==='library')library();
  }catch(e){if(id===seq){$('loading').textContent='Фото недоступно';error(e)}}
  finally{if(id===seq)$('editor').querySelector('.panel').inert=false}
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
    if(writing||!cameraReady()||!Number.isInteger(slot)||slot<0||slot>=4)return message('Сначала выберите место на камере');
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
 library();page('gallery');reload();
}
if(typeof document!=='undefined')init();
if(typeof module!=='undefined')module.exports={pixels,zip,validate,factory,starter,geometry,tone,compatible};
