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
const stampLooks=[
 {title:'Quartz 1998',face:'led',pattern:"'YY MM DD",inkDate:'#ff913d',corner:'br',size:5,opacity:96,glow:24,inset:4},
 {title:'CCD 2004',face:'pixel',pattern:'YYYY/MM/DD',inkDate:'#ffe850',corner:'bl',size:4,opacity:100,glow:4,inset:3},
 {title:'Классика',face:'mono',pattern:'DD.MM.YYYY',inkDate:'#ffb767',corner:'br',size:4,opacity:100,glow:9,inset:3},
 {title:'Негатив',face:'led',pattern:"DD MM 'YY",inkDate:'#ff4838',corner:'tr',size:6,opacity:90,glow:36,inset:5}
];
const validDay=d=>typeof d==='string'&&/^\d{4}-\d\d-\d\d$/.test(d)&&!d.startsWith('0000')&&
 Number.isFinite(Date.parse(d))&&new Date(d).toISOString().slice(0,10)===d;
function stampText(opt,file){
 const manual=opt.dateSource==='manual',day=manual?opt.manualDay:file?.date;
 if(!validDay(day))return '';
 const [yyyy,mm,dd]=day.split('-'),time=manual?opt.manualClock:file?.shotTime;
 const parts={YYYY:yyyy,YY:yyyy.slice(-2),MM:mm,DD:dd};
 return opt.look.pattern.replace(/YYYY|YY|MM|DD/g,k=>parts[k])+
  (opt.withTime&&/^([01]\d|2[0-3]):[0-5]\d$/.test(time)?' '+time:'');
}
// Coordinates in units of one digit height, shared by preview and full export.
function drawStamp(g,w,h,opt,file){
 const text=stampText(opt,file);
 if(!text)return;
 const s=opt.look,short=Math.min(w,h),pad=short*s.inset/100;
 const unit=Math.min(short*s.size/100,(w-2*pad)/(.82*text.length));
 const width=text.length*.82*unit;
 g.save();
 g.translate(s.corner[1]==='l'?pad:w-pad-width,s.corner[0]==='t'?pad:h-pad-unit);
 g.scale(unit,unit);g.globalAlpha=s.opacity/100;
 g.shadowColor=g.fillStyle=s.inkDate;g.shadowBlur=unit*s.glow/100;
 const masks=[63,6,91,79,102,109,125,7,127,111];
 const segments=[[1,0,4,1],[5,1,1,3],[5,5,1,3],[1,8,4,1],[0,5,1,3],[0,1,1,3],[1,4,4,1]];
 const matrix=['75557','26227','71747','71717','55711','74717','74757','71111','75757','75717'];
 if(s.face==='mono'){
  g.font='bold 1.28px monospace';g.textBaseline='middle';g.fillText(text,0,.56,text.length*.82);
 }else{
  g.beginPath();
  for(let i=0;i<text.length;i++){
   const ch=text[i],x=i*.82;
   if(/\d/.test(ch)){
    if(s.face==='led')segments.forEach(([a,b,c,d],j)=>{if(masks[ch]&(1<<j))g.rect(x+a/9,b/9,c/9,d/9)});
    else for(let r=0;r<5;r++)for(let c=0;c<3;c++)if(matrix[ch][r]&(4>>c))g.rect(x+c*.218,r*.2,.183,.174);
   }else if(ch===':'){g.rect(x+.27,.21,.13,.14);g.rect(x+.27,.67,.13,.14)}
   else if(ch==='.')g.rect(x+.27,.84,.14,.16);
   else if(ch==="'")g.rect(x+.38,0,.13,.28);
   else if(ch==='-')g.rect(x+.08,.43,.5,.12);
   else if(ch==='/'){g.moveTo(x+.02,1);g.lineTo(x+.49,0);g.lineTo(x+.63,0);g.lineTo(x+.16,1);g.closePath()}
  }
  g.fill();
 }
 g.restore();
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
 if(file&&opt.stamp)drawStamp(g,cw,ch,opt,file);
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
 $('close').hidden=!desktop;
 const form=$('config'),field=k=>form.elements.namedItem(k);
 function connection(ok){
  online=ok;
  const c=$('connection');
  c.dataset.link=ok?'ok':'offline';
  c.textContent=ok?(state.local?'Локально':state.folder?'Папка · демо':({demo:'Демо',wifi:'Wi-Fi',usb:'USB'+(state.port?' · '+state.port:'')})[state.mode]||'Локально'):(standalone?'Локально':'Нет связи');
  $('reload').textContent=ok?'Обновить':'Повторить';
  if(!ok){
   form.querySelector('fieldset').disabled=true;
   $('empty').textContent='Проверьте подключение и нажмите «Повторить».';
  }
 }
 const message=t=>{$('notice').hidden=!t;$('notice').textContent=t};
 const error=e=>{message(e.message||'Ошибка');$('notice').scrollIntoView({block:'nearest'})};
 const storage='mylo.filters.v1';
 try{const raw=localStorage.getItem(storage);if(raw)items=validate(JSON.parse(raw))}catch{message('Набор недоступен. Используем заводские фильтры.')}
 for(const id of ['Splash','Sounds']){
  $('show'+id).onclick=()=>{
   for(const tab of ['Splash','Sounds']){
    $('show'+tab).setAttribute('aria-pressed',tab===id);
    $(tab.toLowerCase()).hidden=tab!==id;
   }
  };
 }
 function page(id){
  if(id==='editor'&&!opt){open();return}
  if(id==='library')library();
  current=id;for(const section of document.querySelectorAll('section'))section.hidden=section.id!==id;
  for(const b of document.querySelectorAll('nav button'))b.setAttribute('aria-pressed',b.dataset.page===id);
  window.scrollTo(0,0);
  if(id==='gallery')nextThumb();
 }
 document.querySelectorAll('[data-page]').forEach(b=>b.onclick=()=>{message('');page(b.dataset.page)});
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
   if(method==='POST')return;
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
   await captureDate(blob,source);
   return blob;
  }
  async function fileBlob(f,cancel){
   if(f.blob)return f.blob;
   const blob=await api('photo/'+encodeURIComponent(f.name),'GET',null,{},cancel);
   if(blob.size!==f.size)throw Error('Размер файла изменился. Обновите список фотографий.');
   return blob;
 }
 function save(blob,name){
  const a=document.createElement('a');a.href=URL.createObjectURL(blob);a.download=name;a.click();
  setTimeout(()=>URL.revokeObjectURL(a.href),60000);
 }
 const labels={filter:'Фильтр',shakal:'Шакал',brightness:'Яркость',volume:'Громкость',muted:'Без звука',date_stamp:'Дата',shutter_sound:'Звук затвора',charge_sound:'Завершение зарядки'};
 const editableLabels=()=>Object.fromEntries(Object.entries(labels).filter(([k])=>!state.legacy_sounds||!['shutter_sound','charge_sound'].includes(k)));
 const values=()=>Object.fromEntries(Object.keys(labels).map(k=>[k,field(k).type==='checkbox'?field(k).checked:Number(field(k).value)]));
 function delta(){
  const v=values(),diff=Object.keys(labels).filter(k=>state.settings[k]!==v[k]);
  for(const k of ['brightness','volume'])field(k).previousElementSibling.value=v[k]+'%';
   $('delta').textContent=diff.filter(k=>!state.legacy_sounds||!['shutter_sound','charge_sound'].includes(k)).map(k=>labels[k]).join(' · ');
   const editableDiff=diff.filter(k=>!state.legacy_sounds||!['shutter_sound','charge_sound'].includes(k));
   $('apply').textContent='Применить'+(editableDiff.length?' ('+editableDiff.length+')':'');$('apply').disabled=!editableDiff.length;
 }
 function config(){
  options(field('filter'),names);state.recipes?.forEach((r,i)=>{if(r)field('filter').add(new Option(r.name,i+6))});
  form.querySelector('fieldset').disabled=!online;
   for(const k of Object.keys(labels))field(k)[field(k).type==='checkbox'?'checked':'value']=state.settings[k];
   for(const k of ['shutter_sound','charge_sound'])field(k).disabled=!online||!!state.legacy_sounds;
   $('preview_'+ 'shutter_sound').disabled=!!state.legacy_sounds;$('preview_'+ 'charge_sound').disabled=!!state.legacy_sounds;
  field('date_stamp').disabled=!state.clock_valid&&!state.settings.date_stamp;
  clockStatus();
  delta();
 }
 function clockStatus(){
  $('sync').hidden=!state.can_set_clock;
   const now=new Date();
   const date=state.clock_valid?'Сейчас на камере: '+new Intl.DateTimeFormat('ru-RU',{dateStyle:'long',timeStyle:'short'}).format(now)+'. ':'';
   $('clock').textContent=date+(state.clock_valid?'Часы камеры настроены.':'Время камеры не подтверждено. Новый штамп недоступен.');
 }
 $('sync').onclick=async()=>{
  const now=new Date();
  if(!confirm('Установить время камеры '+now.toLocaleString('ru-RU')+'?'))return;
  form.querySelector('fieldset').disabled=$('reload').disabled=true;
  try{
   const d=new Date();
   await api('clock','PUT',{unix:Math.floor(d.getTime()/1000)-d.getTimezoneOffset()*60});
   state.clock_valid=(await api('state')).clock_valid;
   field('date_stamp').disabled=!state.clock_valid&&!state.settings.date_stamp;
   clockStatus();message(state.clock_valid?'Время передано':'Камера не подтвердила время');
  }catch(e){error(e)}finally{form.querySelector('fieldset').disabled=!online;$('reload').disabled=false}
 };
 form.oninput=delta;$('cancel').onclick=config;
 form.onsubmit=async e=>{
  e.preventDefault();const target=values();form.querySelector('fieldset').disabled=$('reload').disabled=true;
  try{
   const old=await api('state');
    if(Object.keys(editableLabels()).some(k=>old.settings[k]!==state.settings[k])||old.revision!==state.revision)throw Error('Настройки изменились. Нажмите «Обновить».');
   await api('settings','PUT',target,old.revision==null?{}:{'If-Match':'"'+old.revision+'"'});
   const updated=await api('state');
    state.settings=updated.settings;state.revision=updated.revision;state.clock_valid=updated.clock_valid;state.legacy_sounds=updated.legacy_sounds;
    config();message(Object.keys(editableLabels()).every(k=>target[k]===state.settings[k])?'Сохранено':'Камера вернула другие значения. Проверьте настройки.');
   window.scrollTo(0,0);
  }catch(e){error(e)}finally{form.querySelector('fieldset').disabled=!online;$('reload').disabled=false}
 };

  const starKey='mylo.stars.v1',key=f=>[f.blob?'local':'camera',f.baseId||f.name,f.blob?.lastModified].join('/');
 let stars=new Set(),shown=120;
 try{stars=new Set(JSON.parse(localStorage.getItem(starKey)||'[]'))}catch{}
   const selected=()=>visible.filter(f=>chosen.has(f));
  function selection(){
   const count=chosen.size;
   $('all').textContent=count&&count===visible.length?'Снять выбор':'Выбрать все';
    $('process').disabled=$('batch').disabled=$('share').disabled=!count;
    $('share').hidden=false;$('batch').hidden=false;
    $('share').textContent=count>5?'Выбрано '+count+' · ZIP':'Поделиться ('+count+')';
    $('batch').textContent=count&&count<=5?'Скачать ZIP ('+count+')':count?'ZIP ('+count+')':'Скачать ZIP';
 }
 $('all').onclick=()=>{
  const mark=chosen.size!==visible.length;
  chosen.clear();if(mark)visible.forEach(f=>chosen.add(f));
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
     const blob=await fileBlob(f.original||f,batchController.signal);
     files.push(new File([blob],f.original?.name||f.name,{type:blob.type==='image/jpeg'?'image/jpeg':blob.type}));
    }
    if(navigator.canShare?.({files})&&navigator.share){await navigator.share({files,title:'US6:MYLO'});message('Фото переданы в меню «Поделиться»')}
    else for(const file of files)save(file,file.name);
   }catch(e){if(e.name!=='AbortError')error(e)}finally{batchController=null;selection()}
  };
 $('process').onclick=()=>open(selected()[0],clean(),selected());
 $('renderBatch').onclick=()=>pack(batchList,clone(opt));
 async function pack(list,recipe){
  const files=[],progress=$('progress'),bar=progress.querySelector('progress');
  batchController=new AbortController();
   const signal=batchController.signal,offset=recipe?recipe.turn-initialTurn(image,photo):0;
  document.querySelectorAll('header,section').forEach(el=>el.inert=true);
  message('');bar.max=list.length;bar.value=0;let bytes=0;
  try{
   const limit=96*1024*1024;
   if(list.length>5000||(!recipe&&list.reduce((s,f)=>s+f.size,0)>limit))throw Error('Для одного архива выберите до 5000 кадров и 96 МБ');
   if(recipe?.stamp&&recipe.dateSource==='shot'&&list.some(f=>!validDay(f.date))&&!confirm('Часть дат неизвестна. Продолжить без штампа для таких кадров? Можно отменить и задать общую дату вручную.'))return;
   progress.hidden=false;progress.scrollIntoView({block:'nearest'});
   const names=new Set();
   for(const f of list){
    progress.querySelector('span').textContent=(recipe?'Обработка ':'Загрузка ')+(files.length+1)+' из '+list.length;
     let blob=await original(recipe?f:{...f,original:f.original||f},signal);
    if(recipe){
     const img=await decode(blob);
     recipe.turn=(initialTurn(img,f)+offset+4)%4;
     blob=await jpeg(img,recipe,f);
    }
    bytes+=blob.size;
    if(bytes>limit)throw Error('Для одного архива выберите до 96 МБ');
    let name=(recipe?editName(f):f.name).replace(/[:/\\\x00-\x1f]/g,'_');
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
   }else if(online)blob=await api('thumb/'+encodeURIComponent(f.name));else return;
   if(!f.blob)await captureDate(blob,f);
   if(img.isConnected){
    const url=URL.createObjectURL(blob);
    try{
     img.src=url;await img.decode();
     img.classList.toggle('sensor',initialTurn({width:img.naturalWidth,height:img.naturalHeight},f)===3);
    }finally{URL.revokeObjectURL(url)}
   }
  }catch(e){
   img.alt='Ошибка миниатюры';img.className='failed';
   if(!online&&!f.blob)error(e);
  }finally{thumbBusy=false;nextThumb()}
 }
 $('show').onchange=$('sort').onchange=()=>gallery();
 function gallery(keep=false){
  observer?.disconnect();pending.clear();if(!keep){chosen.clear();shown=120}
  if('IntersectionObserver' in window)observer=new IntersectionObserver(entries=>{
   for(const e of entries)if(e.isIntersecting&&e.target.isConnected){pending.add(e.target);observer.unobserve(e.target)}
   nextThumb();
  },{rootMargin:'120px'});
  const mode=$('show').value,sort=$('sort').value;
   const all=[...local,...(state?.photos||[])],byBase=new Map();
   for(const f of all){
    if(f.blob){byBase.set('local/'+f.name,{current:f,original:f});continue}
    const match=f.name.match(/^(MYLO_\d{6})(?:_EDIT_(\d{4}))?\.JPG$/i);if(!match)continue;
    const id=match[1].toUpperCase(),group=byBase.get(id)||{original:null,current:null,edits:[]};
    if(match[2])group.edits.push(f);else group.original=f;
    byBase.set(id,group);
   }
   const grouped=[];
   for(const [id,g] of byBase){
    g.edits?.sort((a,b)=>a.name.localeCompare(b.name,'en',{numeric:true}));
    const current=g.edits?.at(-1)||g.original;
    if(current)grouped.push({...current,original:g.original||current,edited:current!==g.original,baseId:id,variants:g.edits||[]});
   }
    const pics=visible=grouped.filter(f=>mode==='all'||mode==='local'&&f.blob||mode==='star'&&stars.has(key(f))||mode==='edit'&&f.edited||mode==='original').map(f=>mode==='original'&&f.edited?{...f,...f.original,original:f.original,edited:false,currentEdit:f}:f);
   pics.sort((a,b)=>sort==='size'?b.size-a.size:sort==='source'?a.name.localeCompare(b.name,'ru',{numeric:true}):
    (((a.date||'').localeCompare(b.date||''))||a.name.localeCompare(b.name,'en',{numeric:true}))*(sort==='new'?-1:1));
  $('photos').replaceChildren();$('empty').hidden=!!pics.length;
  $('all').disabled=!pics.length;
  $('partial').hidden=!state?.truncated;
  $('partial').textContent='Камера передала только часть списка. Выбор распространяется на полученные файлы.';
  $('empty').textContent=state?.sd===false?'Карта памяти не установлена':mode==='edit'?'Копий пока нет':'Фотографий пока нет';
  $('count').textContent='Файлов · '+pics.length+(state?.free==null?'':' · Свободно '+(state.free/1e9).toFixed(1)+' ГБ');
  let group='';
   pics.slice(0,shown).forEach((f,i)=>{
   if(['new','old'].includes(sort)&&group!==(f.date||'Без даты')){
    const title=document.createElement('h3');title.textContent=group=f.date||'Без даты';$('photos').append(title);
   }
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
   box.type='checkbox';box.checked=chosen.has(f);box.setAttribute('aria-label','Выбрать '+f.name);
   box.onchange=()=>{if(box.checked)chosen.add(f);else chosen.delete(f);selection()};
    label.textContent=f.name;
    meta.textContent=[f.blob?'Локально':f.edited?'Обработано':'Оригинал',f.edited?'Исходник · '+(f.original?.name||f.name):'',f.date,Math.ceil(f.size/1000)+' КБ'].filter(Boolean).join(' · ');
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
  if($('reload').disabled||batchController)return;
  $('reload').disabled=true;if(!quiet)message('Читаем данные…');
  try{
   const s=await api('state');
   if(s.version!==1||!Array.isArray(s.photos)||!s.settings||s.photos.some(f=>!/^MYLO_\d{6}(?:_EDIT_\d{4})?\.JPG$/i.test(f.name)||!Number.isSafeInteger(f.size)||f.size<0))throw Error('Формат данных не поддерживается');
    const photoIdentity=photos=>JSON.stringify(photos.map(f=>[f.name,f.size]));
    const wasOnline=online,photosUnchanged=wasOnline&&state&&photoIdentity(state.photos)===photoIdentity(s.photos);
    if(photosUnchanged&&!quiet){state=s;connection(true);config();if(current==='library')library();return}
   state=s;connection(true);
   $('spec').textContent=['Файлов · '+s.photos.length,s.free!=null?'Свободно · '+(s.free/1e9).toFixed(2)+' ГБ':null,s.recipes?'Свои фильтры · '+s.recipes.filter(Boolean).length+' / 4':'',s.clock_valid?'Часы настроены':'Часы не настроены'].filter(Boolean).join('\n');
   $('close').hidden=state.mode==='wifi';
     if(!request&&!quiet&&!image&&current==='gallery')page('gallery');
    request=true;if(!photosUnchanged)gallery();config();if(current==='library')library();if(!quiet)message('');
  }catch(e){connection(false);if(!quiet)error(e)}finally{$('reload').disabled=false}
 }
 $('refresh').onclick=$('reload').onclick=()=>reload();
 setInterval(()=>{if(!standalone&&!document.hidden&&!thumbBusy&&current==='gallery'&&!chosen.size&&(!online||state.mode==='usb'||state.mode==='wifi'))reload(true)},20000);
 $('close').onclick=async()=>{
  try{await api('close','POST',{});document.body.replaceChildren('Сеанс завершён. Можно закрыть вкладку.')}catch(e){error(e)}
 };
 // Browser Image.decode consumes EXIF orientation exactly once. Only raw MYLO
 // sensor images without an orientation hint need the board's quarter turn.
  const initialTurn=(img,f)=>img.width>img.height&&f&&!f.blob&&!f.oriented&&!/_EDIT_\d{4}\.JPG$/i.test(f.name)?3:0;
 async function decode(blob){
  const url=URL.createObjectURL(blob);
  try{
   const img=new Image();img.src=url;await img.decode();
   if(img.width*img.height>48000000)throw Error('Файл больше 48 Мп');
   return img;
  }finally{URL.revokeObjectURL(url)}
 }
  // DateTimeOriginal only. File modification time is not the capture date.
  async function captureDate(blob,file){
   try{
   const v=new DataView(await blob.slice(0,256*1024).arrayBuffer());
   if(v.getUint16(0)!==0xffd8)return;
   for(let i=2;i+10<v.byteLength;){
    const tag=v.getUint16(i),len=v.getUint16(i+2);
    if(tag===0xffda||len<2)break;
    if(tag===0xffe1&&v.getUint32(i+4)===0x45786966){
     const t=i+10,little=v.getUint16(t)===0x4949;
     const short=o=>v.getUint16(o,little),long=o=>v.getUint32(o,little);
     function entry(off,id){
      const n=Math.min(512,short(off));
      for(let j=0;j<n;j++){const at=off+2+j*12;if(short(at)===id)return t+long(at+8)}
      throw Error();
     }
     const root=t+long(t+4);
     for(let j=0;j<Math.min(short(root),512);j++){
      const at=root+2+j*12;
      if(short(at)===274&&short(at+2)===3&&long(at+4)===1&&short(at+8)>=1&&short(at+8)<=8&&file)file.oriented=true;
     }
     const at=entry(entry(root,0x8769),0x9003);
     const day=String.fromCharCode(...new Uint8Array(v.buffer,at,10)).replaceAll(':','-');
      if(validDay(day)&&file){
       file.date=day;
      if(at+19<=v.byteLength){
       const time=String.fromCharCode(...new Uint8Array(v.buffer,at+11,5));
       if(/^([01]\d|2[0-3]):[0-5]\d$/.test(time))file.shotTime=time;
      }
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
   const file={blob,size:blob.size,name:blob.name,oriented:true};
   await captureDate(blob,file);local.push(file);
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
  stamp:!!(validDay(photo?.date)&&state?.settings.date_stamp),look:clone(stampLooks[0]),dateSource:'shot',manualDay:'',withTime:false,manualClock:'',filter:tune(f),name:f.name});
 let opt,history=[],position=-1,batchList=[],frame,zoom=1,dx=0,dy=0;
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
 const styleKey='mylo.date.styles.v1',customStart=stampLooks.length;
 const styleRanges={size:['Высота, %',2,12],opacity:['Непрозрачность, %',1,100],glow:['Свечение, %',0,80],inset:['Отступ, %',0,20]};
 const styleKeys=['face','pattern','corner','inkDate',...Object.keys(styleRanges)];
 for(const [id,[label,min,max]] of Object.entries(styleRanges))range(id,label,'stampRanges',min,max);
 function validStyle(s){
  return s&&typeof s.title==='string'&&s.title.length<=30&&/^#[a-f0-9]{6}$/i.test(s.inkDate)&&
   ['face','pattern','corner'].every(k=>Array.from($(k).options).some(o=>o.value===s[k]))&&
   Object.entries(styleRanges).every(([key,[,lo,hi]])=>Number.isInteger(s[key])&&s[key]>=lo&&s[key]<=hi);
 }
 try{
  const saved=JSON.parse(localStorage.getItem(styleKey));
  if(Array.isArray(saved))stampLooks.push(...saved.slice(0,30).filter(validStyle));
 }catch{}
 function refreshStyles(){
  options($('stampStyle'),stampLooks.map(s=>s.title));
  $('stampStyle').add(new Option('Свой вариант',''));
 }
 refreshStyles();
 function storeStyles(){
  try{localStorage.setItem(styleKey,JSON.stringify(stampLooks.slice(customStart)))}
  catch{message('Стиль доступен только до закрытия вкладки')}
  refreshStyles();
 }
 function stampStatus(){
  const manual=opt.dateSource==='manual',text=stampText(opt,photo),missing=!text;
  $('manualFields').hidden=!manual;
  $('clockField').hidden=!manual||!opt.withTime;
  $('dateChoice').hidden=manual||!missing;
  $('stampShortcut').hidden=manual||!missing;
  $('stamp').disabled=missing&&!(batchList.length&&!manual&&batchList.some(f=>validDay(f.date)));
  $('stamp').checked=opt.stamp;
  $('stampLabel').textContent=text?'Штамп · '+text:'Дата неизвестна · копия без даты';
  $('dateHint').textContent=missing?(manual?'Введите дату или скачайте копию без штампа.':'Дата съёмки неизвестна. Можно ввести её вручную.'):
   opt.withTime&&!text.includes(':')?'Время неизвестно. Напечатается только дата.':manual&&batchList.length?'Одна дата для всей серии.':
   opt.stamp?text:'Штамп отключён';
  const index=stampLooks.findIndex(s=>s.title===opt.look.title&&styleKeys.every(k=>s[k]===opt.look[k]));
  $('stampStyle').value=index<0?'':index;
  $('dropStyle').hidden=index<customStart;
  for(const key of Object.keys(styleRanges))$(key).previousElementSibling.value=opt.look[key];
 }
 function restoreStamp(){
  for(const key of styleKeys)$(key).value=opt.look[key];
  for(const key of ['dateSource','manualDay','manualClock'])$(key).value=opt[key];
  $('withTime').checked=opt.withTime;
  stampStatus();
 }
 function enableStamp(){
  opt.stamp=!!stampText(opt,photo)||(opt.dateSource==='shot'&&batchList.some(f=>validDay(f.date)));
 }
 for(const key of styleKeys){
  const el=$(key);
  el.oninput=()=>{opt.look[key]=el.type==='range'?+el.value:el.value;enableStamp();stampStatus();preview()};
  el.onchange=()=>{el.oninput();record()};
 }
 for(const key of ['dateSource','manualDay','manualClock','withTime']){
  const el=$(key);
  el.onchange=()=>{
   opt[key]=el.type==='checkbox'?el.checked:el.value;
   enableStamp();record();
  };
 }
 $('stampShortcut').onclick=$('typeDay').onclick=()=>{
  document.querySelector('[data-tool=imprint]').click();
  opt.dateSource='manual';enableStamp();record();$('manualDay').focus();
 };
 $('skipDay').onclick=()=>{opt.stamp=false;record();$('download').focus()};
 $('stampStyle').onchange=e=>{
  if(e.target.value==='')return;
  opt.look=clone(stampLooks[+e.target.value]);enableStamp();record();
 };
 $('keepStyle').onclick=()=>{
  if(stampLooks.length>=customStart+30)return message('Сохранено 30 стилей. Удалите лишние.');
  const title=prompt('Название стиля даты')?.trim();
  if(!title)return;
  if(title.length>30||stampLooks.some(s=>s.title===title))return message('Выберите уникальное имя до 30 символов');
  opt.look.title=title;stampLooks.push(clone(opt.look));storeStyles();record();
 };
 $('dropStyle').onclick=()=>{
  const ix=+$('stampStyle').value;
  if(ix<customStart||!confirm('Удалить стиль даты?'))return;
  stampLooks.splice(ix,1);storeStyles();stampStatus();
 };
 function record(){
  const snap=JSON.stringify(opt);if(history[position]===snap)return;
  history.splice(position+1);history.push(snap);if(history.length>80)history.shift();
  position=history.length-1;restore();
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
  restoreStamp();$('autoCrop').checked=opt.autoCrop;
  $('graph').dataset.channel=$('channel').selectedIndex;
  for(const k of ['X','Y'])$('flip'+k).setAttribute('aria-pressed',opt['f'+k.toLowerCase()]);
  preview();
 }
 function use(f){opt.filter=tune(f);opt.name=f.name;record()}
 $('undo').onclick=()=>{if(position>0){position--;restore()}};
 $('redo').onclick=()=>{if(position<history.length-1){position++;restore()}};
   $('reset').onclick=async()=>{
    if(photo?.edited&&photo.original.name!==photo.name){
     const id=++seq,source={...photo,...photo.original,edited:false};
     $('reset').disabled=$('download').disabled=true;
     try{
      const blob=await original(source),img=await decode(blob);
      if(id!==seq)return;
      photo=source;image=img;sourceBlob=blob;$('filename').textContent=photo.name;
      history=[];position=-1;
     }catch(e){if(id===seq)error(e);return}
     finally{if(id===seq)$('reset').disabled=$('download').disabled=false}
    }
    opt=defaults(clean());opt.stamp=false;record();fit();
   };
 $('recipe').onchange=e=>use(items[+e.target.value]);
 $('compare').onclick=()=>{$('splitBox').hidden=!$('splitBox').hidden;$('compare').setAttribute('aria-pressed',!$('splitBox').hidden);preview()};
 $('split').oninput=()=>preview();
 for(const [id,n] of Object.entries({left:3,right:1,half:2})){
  $(id).onclick=()=>{
   opt.turn=(opt.turn+n)%4;
   if(n%2)[opt.fx,opt.fy]=[opt.fy,opt.fx];
   record();fit();
  };
 }
 for(const k of ['X','Y'])$('flip'+k).onclick=()=>{const p='f'+k.toLowerCase();opt[p]=!opt[p];record()};
 for(const key of ['resolution','ratio','autoCrop','stamp'])$(key).onchange=e=>{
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
 viewer.onpointerdown=e=>{if(e.target.closest('button'))return;viewer.setPointerCapture(e.pointerId);points.set(e.pointerId,e)};
 viewer.onlostpointercapture=e=>points.delete(e.pointerId);
 viewer.onpointermove=e=>{
  const p=points.get(e.pointerId);if(!p)return;
  if(points.size===1){dx+=e.clientX-p.clientX;dy+=e.clientY-p.clientY}
  else{
   const q=[...points.values()].find(a=>a!==p),dist=r=>Math.hypot(q.clientX-r.clientX,q.clientY-r.clientY);
   zoom*=dist(e)/Math.max(1,dist(p));
  }
  points.set(e.pointerId,e);transform();
 };
 $('expand').onclick=()=>{viewer.classList.toggle('full');document.body.classList.toggle('expanded');fit()};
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
   $('original').onclick=async()=>{
    const f=photo;if(!f)return;
    try{save((!f.edited&&sourceBlob)||await original(f),f.original?.name||f.name)}catch(e){error(e)}
   };
  $('download').onclick=async()=>{
   const f=photo;
   $('download').disabled=true;$('download').textContent='Сохраняем…';
    try{
     const result=await jpeg(image,opt,f);
    if(f?.baseId&&!f.blob&&current==='editor'&&state?.mode==='wifi'&&state?.demo!==true&&!standalone&&!desktop){
      // Arduino WebServer stores the request body in a null-terminated String.
      const encoded=await new Promise((resolve,reject)=>{
       const reader=new FileReader();
       reader.onload=()=>resolve(reader.result.split(',')[1]);
       reader.onerror=()=>reject(reader.error);
       reader.readAsDataURL(result);
      });
      const response=await fetch('api/edit/'+encodeURIComponent(f.baseId),{method:'PUT',cache:'no-store',headers:{'Content-Type':'text/plain'},body:encoded});
      if(!response.ok)throw Error('Не удалось записать копию на камеру');
      message('Изменение сохранено на камере');
     }
     save(result,editName(f));
   }
  catch(e){error(e)}finally{$('download').disabled=!image;$('download').textContent='Скачать копию ↓'}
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
  const id=++seq;photo=f;image=sourceBlob=null;batchList=batch;
  $('renderBatch').hidden=$('batchNote').hidden=!batch.length;
  $('batchNote').textContent='Выбрано · '+batch.length+'. Общие настройки применятся к каждому кадру в ZIP.';
  $('filename').textContent=f?.name||'Палитра';$('loading').textContent='Открываем…';
   $('preview').width=1;$('preview').height=1;$('download').disabled=$('reset').disabled=true;
   $('original').hidden=false;$('download').hidden=!f;
  $('original').disabled=true;
  if(!$('splitBox').hidden)$('compare').click();
  fit();opt=defaults(item);history=[];position=-1;record();page('editor');message('');
  $('editor').querySelector('.panel').inert=true;
  try{
    const blob=f?await fileBlob(f):null,img=f?await decode(blob):palette();
   if(id!==seq)return;
    image=img;sourceBlob=blob;$('original').disabled=$('download').disabled=!f;$('reset').disabled=false;
   $('loading').textContent='';opt=defaults(item);history=[];position=-1;record();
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
 const slots=document.createElement('select');slots.setAttribute('aria-label','Место на камере');
 async function upload(f){
  if(writing||!online||slots.value==='')return message('Сначала выберите место на камере');
  const slot=+slots.value,old=state.recipes[slot],recipe=f?{version:1,name:f.name,p:f.p,base:f.base}:null;
  if(!f&&!old)return message('Место свободно');
  if(old&&!confirm((f?'Заменить':'Удалить')+' «'+old.name+'» на камере?'))return;
  writing=true;$('library').inert=true;message('Запись…');
  try{
   const result=await api('recipe','PUT',{slot,recipe},{'If-Match':'"'+state.revision+'"'});
   const saved=result.recipes[slot];
   if(recipe?(saved?.name!==recipe.name||saved.base!==recipe.base||String(saved.p)!==String(recipe.p)):saved!==null)throw Error('Камера не подтвердила запись');
   state=await api('state');config();library();message(f?'Фильтр записан. Выберите его в настройках камеры.':'Место освобождено');
   window.scrollTo(0,0);
  }catch(e){error(e)}finally{writing=false;$('library').inert=false}
 }
 function library(){
  const panel=$('cameraRecipes'),sync=online&&Array.isArray(state?.recipes);
  panel.replaceChildren();panel.hidden=!sync;
  if(sync){
   slots.replaceChildren(new Option('Выберите место',''));
   state.recipes.forEach((r,i)=>slots.add(new Option((i+1)+' · '+(r?.name||'Свободно'),i)));
   const clear=document.createElement('button');clear.textContent='Освободить место';clear.onclick=()=>upload(null);
   panel.append(state.mode==='demo'?'Виртуальная камера':'Камера',slots,clear);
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
   if(sync&&!f.factory)button('Загрузить в камеру',()=>upload(f),!compatible(f));
   $('list').append(row);
  });
  if(opt)$('recipe').value=items.indexOf(active);
 }
 library();page('gallery');reload();
}
if(typeof document!=='undefined')init();
if(typeof module!=='undefined')module.exports={pixels,zip,validate,factory,starter,geometry,tone,compatible};
