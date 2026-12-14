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
function init(){
 let state,photo,image,turn=0,base=0,before=false,seq=0,items=factory(),current='gallery',active,request;
 const form=$('config'),field=k=>form.elements.namedItem(k);
 const message=t=>{$('notice').hidden=!t;$('notice').textContent=t};
 const error=e=>{message(e.message||'Ошибка');$('notice').scrollIntoView({block:'nearest'})};
 const storage='mylo.filters.v1';
 try{const raw=localStorage.getItem(storage);if(raw)items=validate(JSON.parse(raw))}catch{message('Набор недоступен. Используем заводские фильтры.')}
 function page(id){
  current=id;for(const section of document.querySelectorAll('section'))section.hidden=section.id!==id;
  for(const b of document.querySelectorAll('nav button'))b.setAttribute('aria-pressed',b.dataset.page===(id==='editor'?'gallery':id));
  window.scrollTo(0,0);
 }
 document.querySelectorAll('[data-page]').forEach(b=>b.onclick=()=>{message('');page(b.dataset.page)});
 function options(select,labels){select.replaceChildren(...labels.map((t,i)=>new Option(t,i)))}
 options(field('filter'),names);options(field('shakal'),sizes);options($('resolution'),sizes);
 async function api(path,method='GET',body,headers={}){
  const controller=new AbortController(),timeout=setTimeout(()=>controller.abort(),60000);
  try{
   const res=await fetch('api/'+path,{method,cache:'no-store',headers:body?{'Content-Type':'application/json',...headers}:{},body:body&&JSON.stringify(body),signal:controller.signal});
   if(!res.ok){
    const info=await res.json().catch(()=>({}));
    throw Error(res.status===409?'Данные изменились. Нажмите «Обновить».':info.error||'Ошибка камеры '+res.status);
   }
   if(method==='POST')return;
   return await(path.startsWith('photo/')?res.blob():res.json());
  }catch(e){
   if(e.name==='AbortError'||e instanceof TypeError){$('connection').textContent='Нет связи';throw Error('Камера не отвечает. Проверьте подключение и нажмите «Обновить».')}
   throw e;
  }finally{clearTimeout(timeout)}
 }
 function save(blob,name){
  const a=document.createElement('a');a.href=URL.createObjectURL(blob);a.download=name;a.click();
  setTimeout(()=>URL.revokeObjectURL(a.href),60000);
 }
 const labels={filter:'Фильтр',shakal:'Шакал',brightness:'Яркость',volume:'Громкость',muted:'Без звука',date_stamp:'Дата'};
 const values=()=>Object.fromEntries(Object.keys(labels).map(k=>[k,field(k).type==='checkbox'?field(k).checked:Number(field(k).value)]));
 function delta(){
  const v=values(),diff=Object.keys(labels).filter(k=>state.settings[k]!==v[k]);
  for(const k of ['brightness','volume'])field(k).previousElementSibling.value=v[k]+'%';
  $('delta').textContent=diff.map(k=>labels[k]).join(' · ');
  $('apply').textContent='Применить'+(diff.length?' ('+diff.length+')':'');$('apply').disabled=!diff.length;
 }
 function config(){
  form.querySelector('fieldset').disabled=false;
  for(const k of Object.keys(labels))field(k)[field(k).type==='checkbox'?'checked':'value']=state.settings[k];
  field('date_stamp').disabled=!state.clock_valid&&!state.settings.date_stamp;
  $('clock').textContent=state.clock_valid?'':'Время камеры не подтверждено. Новый штамп недоступен.';
  delta();
 }
 form.oninput=delta;$('cancel').onclick=config;
 form.onsubmit=async e=>{
  e.preventDefault();const target=values();form.querySelector('fieldset').disabled=true;
  try{
   const old=await api('state');
   if(Object.keys(labels).some(k=>old.settings[k]!==state.settings[k])||old.revision!==state.revision)throw Error('Настройки изменились. Нажмите «Обновить».');
   await api('settings','PUT',target,old.revision==null?{}:{'If-Match':'"'+old.revision+'"'});
   state=await api('state');config();message(Object.keys(labels).every(k=>target[k]===state.settings[k])?'Сохранено':'Камера вернула другие значения. Проверьте настройки.');
   window.scrollTo(0,0);
  }catch(e){error(e)}finally{form.querySelector('fieldset').disabled=false}
 };
 const selected=()=>Array.from($('photos').querySelectorAll('input:checked')).map(box=>state.photos[Number(box.value)]);
 function selection(){
  const count=selected().length;
  $('all').textContent=count===state.photos.length?'Снять выбор':'Выбрать все';
  $('batch').disabled=!count;$('batch').textContent=count?'Скачать ZIP ('+count+')':'Скачать ZIP';
 }
 $('all').onclick=()=>{
  const mark=selected().length!==state.photos.length;
  $('photos').querySelectorAll('input').forEach(input=>input.checked=mark);selection();
 };
 $('batch').onclick=async()=>{
  const list=selected(),files=[];$('gallery').inert=true;
  try{
   if(list.reduce((s,f)=>s+f.size,0)>96*1024*1024)throw Error('Для одного архива выберите до 96 МБ');
   for(const {name} of list){
    message('Скачиваем '+(files.length+1)+' из '+list.length);
    const blob=await api('photo/'+encodeURIComponent(name));
    files.push([name,new Uint8Array(await blob.arrayBuffer())]);
   }
   save(zip(files),'MYLO.zip');message('Архив готов');
  }catch(e){error(e)}finally{$('gallery').inert=false}
 };
 function gallery(){
  const pics=state.photos;
  $('photos').replaceChildren();$('empty').hidden=!!pics.length;$('all').hidden=$('batch').hidden=!pics.length;
  $('empty').textContent=state.free==null&&state.mode==='wifi'?'Карта недоступна или пуста':'Фотографий пока нет';
  $('count').textContent='Снимков · '+pics.length+(state.free==null?'':' · Свободно '+(state.free/1073741824).toFixed(1)+' ГБ');
  pics.forEach((f,i)=>{
   const item=document.createElement('article'),button=document.createElement('button'),label=document.createElement('span'),box=document.createElement('input'),img=new Image();
   img.loading='lazy';img.alt='Миниатюра';img.onerror=()=>img.alt='Ошибка миниатюры';img.src='api/thumb/'+encodeURIComponent(f.name);
   box.type='checkbox';box.value=i;box.setAttribute('aria-label','Выбрать '+f.name);box.onchange=selection;
   label.textContent=f.name;button.append(img,label);button.onclick=()=>open(f);item.append(button,box);$('photos').append(item);
  });selection();
 }
 async function reload(){
  $('reload').disabled=true;message('Читаем данные…');
  try{
   const s=await api('state');
   if(s.version!==1||!Array.isArray(s.photos)||s.photos.some(f=>!/^[^\\/]+\.jpe?g$/i.test(f.name)))throw Error('Формат данных не поддерживается');
   state=s;
   $('connection').textContent=state.folder?'Папка · демо':({demo:'Демо',wifi:'Wi-Fi',usb:'USB'})[state.mode];
   $('close').hidden=state.mode==='wifi';
   if(!request)page(state.mode==='wifi'?'settings':'gallery');
   request=true;gallery();config();message('');
  }catch(e){error(e)}finally{$('reload').disabled=false}
 }
 $('reload').onclick=reload;
 $('close').onclick=async()=>{
  try{await api('close','POST',{});document.body.replaceChildren('Сеанс завершён. Можно закрыть вкладку.')}catch(e){error(e)}
 };
 const sliderNames=['Яркость','Контраст','Насыщенность','Теплота'];
 keys.forEach((key,i)=>{
  const row=document.createElement('label'),range=document.createElement('input');
  range.type='range';range.min=-100;range.max=100;range.value=0;range.id=key;
  range.oninput=preview;row.append(sliderNames[i],document.createElement('output'),range);$('sliders').append(row);
 });
 const parameters=()=>keys.map(key=>Number($(key).value));
 function use(item){
  base=item.base;active=item;$('recipe').value=items.indexOf(item);
  item.p.forEach((v,i)=>$(keys[i]).value=v);before=false;preview();
 }
 $('recipe').onchange=()=>use(items[Number($('recipe').value)]);
 $('compare').onclick=()=>{before=!before;preview()};
 $('left').onclick=()=>{turn=(turn+3)%4;preview()};
 $('right').onclick=()=>{turn=(turn+1)%4;preview()};
 $('resolution').onchange=$('stamp').onchange=preview;
 $('reset').onclick=()=>{turn=0;$('resolution').value=0;$('stamp').checked=false;use(clean())};
 function draw(canvas,limit,original=false){
  const w=turn%2?image.height:image.width,h=turn%2?image.width:image.height;
  const max=edges[$('resolution').value]||Infinity;
  const factor=Math.min(1,max/Math.max(w,h));
  const W=Math.max(1,Math.round(w*factor)),H=Math.max(1,Math.round(h*factor));
  const k=Math.min(1,limit/Math.max(W,H));
  canvas.width=Math.round(W*k);canvas.height=Math.round(H*k);
  const g=canvas.getContext('2d',{willReadFrequently:true});
  g.save();g.translate(canvas.width/2,canvas.height/2);g.rotate(turn*Math.PI/2);
  const x=turn%2?canvas.height:canvas.width,y=turn%2?canvas.width:canvas.height;
  g.drawImage(image,-x/2,-y/2,x,y);g.restore();
  const p=parameters();
  if(!original&&(base||p.some(Boolean))){
   const rgb=g.getImageData(0,0,canvas.width,canvas.height);pixels(rgb.data,base,p);g.putImageData(rgb,0,0);
  }
  if(!original&&photo?.date&&$('stamp').checked){
   const font=Math.max(9,Math.round(Math.min(canvas.width,canvas.height)/22));
   g.font='bold '+font+'px monospace';g.textAlign='right';g.fillStyle='#ffb767';g.shadowColor='#422';g.shadowBlur=2;
   g.fillText(photo.date,canvas.width-font/2,canvas.height-font/2,canvas.width*.9);
  }
  $('outputSize').textContent=W+' × '+H+' · JPEG';
 }
 let frame;
 function preview(){
  keys.forEach(key=>$(key).previousElementSibling.value=$(key).value);
  $('compare').setAttribute('aria-pressed',before);$('compare').textContent=before?'После':'До';
  cancelAnimationFrame(frame);
  if(image)frame=requestAnimationFrame(()=>{if(image)draw($('preview'),850,before)});
 }
 $('download').onclick=()=>{
  const c=document.createElement('canvas'),name=photo.name.replace(/\.jpe?g$/i,'_EDIT.JPG');
  $('download').disabled=true;
  try{
   draw(c,Infinity);c.toBlob(blob=>{
    $('download').disabled=false;
    if(blob)save(blob,name);else message('Не удалось сохранить JPEG');
   },'image/jpeg',.94);
  }catch(e){$('download').disabled=false;error(e)}
 };
 async function open(f,item=clean()){
  const id=++seq;photo=f;turn=0;image=null;page('editor');message('');
  $('filename').textContent=f?.name||'Палитра';$('loading').textContent='Открываем…';
  $('preview').width=1;$('preview').height=1;$('download').disabled=true;
  $('original').hidden=$('download').hidden=!f;
  $('stamp').disabled=!f?.date;$('stamp').checked=!!(f?.date&&state?.settings.date_stamp);
  $('stampLabel').textContent=f?.date?'Дата · '+f.date:'Дата неизвестна · копия без даты';
  $('resolution').value=0;use(item);
  try{
   if(f){
    const path='photo/'+encodeURIComponent(f.name);
    $('original').href='api/'+path;$('original').download=f.name;
    const url=URL.createObjectURL(await api(path));
    try{
     const img=new Image();img.src=url;await img.decode();
     if(id!==seq)return;
     image=img;$('download').disabled=false;
    }finally{URL.revokeObjectURL(url)}
   }else{
    image=document.createElement('canvas');image.width=640;image.height=480;
    const g=image.getContext('2d');
    ['#e06970','#ffbc6d','#ffecac','#6cb692','#64a5b8','#7c699f','#282038','#eee'].forEach((v,i)=>{g.fillStyle=v;g.fillRect(i*80,0,80,480)});
   }
   $('loading').textContent='';preview();
  }catch(e){if(id===seq){$('loading').textContent='Фото недоступно';error(e)}}
 }
 function clean(){return items.find(f=>f.factory&&!f.base)}
 function commit(next){
  const data={version:1,items:next};
  try{validate(data)}catch(e){error(e);return false}
  items=next;message('Набор сохранён');
  try{localStorage.setItem(storage,JSON.stringify(data))}catch{message('Доступно только до закрытия страницы. Экспортируйте набор.')}
  library();
  if(!items.includes(active)||active.hidden)use(clean());
  else $('recipe').value=items.indexOf(active);
  return true;
 }
 function add(f,title){
  const name=prompt('Название фильтра',title)?.trim();if(!name)return;
  const row={name,p:[...f.p],base:f.base,hidden:false,factory:false};
  if(commit([...items,row]))use(row);
 }
 $('store').onclick=()=>add({base,p:parameters()},active.factory?'':active.name+' +');
 $('create').onclick=()=>open(photo||state?.photos[0]);
 $('restore').onclick=()=>{if(confirm('Заводские фильтры вернутся в начало списка. Ваши фильтры останутся.'))commit([...factory(),...items.filter(f=>!f.factory)])};
 $('export').onclick=()=>save(new Blob([JSON.stringify({version:1,items})],{type:'application/json'}),'MYLO.json');
 $('import').onclick=()=>$('load').click();
 $('load').onchange=async e=>{
  const file=e.target.files[0];if(!file)return;e.target.value='';
  try{
   if(file.size>32768)throw Error('Слишком большой файл');
   const next=validate(JSON.parse(await file.text()));
   if(confirm('Заменить текущий набор?'))commit(next);
  }catch(e){error(e)}
 };
 function library(){
  $('list').replaceChildren();$('recipe').replaceChildren();
  items.forEach((f,i)=>{
   const row=document.createElement('div'),title=document.createElement('strong'),note=document.createElement('small');
   row.className='bar';title.textContent=f.name;note.textContent=(f.factory?'Заводской':'Мой')+(f.hidden?' · скрыт':'');
   title.append(note);row.append(title);
   if(!f.hidden)$('recipe').add(new Option(f.name,i));
   function button(text,action,disabled=false){
    const b=document.createElement('button');b.textContent=text;b.onclick=action;b.disabled=disabled;row.append(b);
   }
   const move=d=>{const next=[...items];[next[i],next[i+d]]=[next[i+d],next[i]];commit(next)};
   const replace=change=>commit(items.map(v=>v===f?{...v,...change}:v));
   button('Открыть',()=>open(photo||state?.photos[0],f),f.hidden);
   button('Копия',()=>add(f,f.name+' +'));
   button('↑',()=>move(-1),!i);button('↓',()=>move(1),i===items.length-1);
   if(f!==clean())button(f.hidden?'Показать':'Скрыть',()=>replace({hidden:!f.hidden}));
   if(!f.factory){
    button('Имя',()=>{const name=prompt('Название',f.name)?.trim();if(name)replace({name})});
    button('Удалить',()=>{if(confirm('Удалить '+f.name+'?'))commit(items.filter(v=>v!==f))});
   }
   $('list').append(row);
  });
 }
 library();page('gallery');reload();
}
if(typeof document!=='undefined')init();
if(typeof module!=='undefined')module.exports={pixels,zip,validate,factory};