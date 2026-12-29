(function(root,factory){if(typeof module!=='undefined'&&module.exports)module.exports=factory();else root.MyloMobileNext=factory();})(typeof globalThis==='undefined'?this:globalThis,function(){'use strict';
  const esc=v=>String(v).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
  function MobileStudio(options){options=options||{};this.adapter=options.adapter;this.state={view:'gallery-view',photos:[],selected:new Set(),presets:['Чистый','Тёплый','Ч/Б'],preset:'Чистый',rotation:0,editorPhoto:null,saveState:null,settings:{}};}
  const journal='mylo.mobile.pending.v1';
  const sameEdit=(a,b)=>a?.preset===b.preset&&a.rotation===b.rotation;
  const validId=v=>typeof v==='string'&&v.trim().length>0;
  const fields=['source_id','mount_id','photo_id','base_revision','operation_id'];
  function validPlan(op){
    return fields.every(k=>validId(op?.[k]))&&validId(op.edit?.preset)&&[0,90,180,270].includes(op.edit.rotation);
  }
  function matches(result,op){
    const receipt=result?.receipt, state=result?.state;
    if(result?.confirmed!==true||!receipt||!fields.every(k=>receipt[k]===op[k])||
       !sameEdit(receipt.edit,op.edit)||!validId(receipt.revision)||receipt.revision===op.base_revision||
       state?.source_id!==op.source_id||state.mount_id!==op.mount_id||!Array.isArray(state.photos))return false;
    const rows=state.photos.filter(p=>p.id===op.photo_id);
    const p=rows[0];
    return rows.length===1&&p.edited===true&&p.operation_id===op.operation_id&&
      p.revision===receipt.revision&&sameEdit(p.edit,op.edit);
  }
  MobileStudio.prototype.restore=function(storage){
    try{
      this.storage=storage;
      const raw=storage.getItem(journal);
      if(raw===null)return;
      const op=JSON.parse(raw);
      if(!validPlan(op))throw Error('invalid journal');
      this.pending=op;
      this.state.saveState={status:'ambiguous'};
    }catch{this.storageBlocked=true}
  };
  MobileStudio.prototype.applySnapshot=function(snapshot){
    const s=this.state;
    const same=s.source_id===snapshot.source_id&&s.mount_id===snapshot.mount_id;
    const current=same&&snapshot.photos.find(p=>p.id===s.editorPhoto?.id);
    if(!same||current?.revision!==s.editorPhoto?.revision){
      s.editorPhoto=null;
      if(!this.pending)s.saveState=null;
    }else s.editorPhoto=current||null;
    s.source_id=snapshot.source_id;s.mount_id=snapshot.mount_id;
    s.photos=snapshot.photos;s.settings=snapshot.settings;this.connected=true;
    return s;
  };
  MobileStudio.prototype.load=async function(){
    if(this.busy)throw Error('Дождитесь проверки');
    this.busy=true;
    try{return this.applySnapshot(await this.adapter.readState())}
    catch(e){this.connected=false;throw e}
    finally{this.busy=false}
  };
  MobileStudio.prototype.ordered=function(){return [...this.state.photos].sort((a,b)=>b.name.localeCompare(a.name,'en',{numeric:true}));};
  MobileStudio.prototype.toggle=function(id){this.state.selected.has(id)?this.state.selected.delete(id):this.state.selected.add(id);};
  MobileStudio.prototype.selectAll=function(){const all=this.state.photos.map(p=>p.id);if(this.state.selected.size===all.length)this.state.selected.clear();else all.forEach(id=>this.state.selected.add(id));};
  MobileStudio.prototype.downloadSelected=async function(){return this.adapter.download(this.state.photos.filter(p=>this.state.selected.has(p.id)));};
  MobileStudio.prototype.openEditor=function(id){
    const s=this.state,p=s.photos.find(p=>p.id===id);
    s.editorPhoto=p||null;s.view='editor-view';
    const edit=this.pending?.photo_id===id?this.pending.edit:p?.edit;
    s.rotation=edit?.rotation??0;s.preset=edit?.preset??s.presets[0];
    if(!this.pending)s.saveState=null;
  };
  MobileStudio.prototype.rotate=function(amount){this.state.rotation=(this.state.rotation+amount+360)%360;};
  MobileStudio.prototype.alreadySaved=function(){
    const p=this.state.editorPhoto;
    return p?.edited===true&&sameEdit(p.edit,this.state);
  };
  MobileStudio.prototype.canSave=function(){
    const s=this.state,p=s.editorPhoto;
    return !this.adapter.readOnly&&!this.pending&&!this.busy&&!this.storageBlocked&&this.connected&&!!p&&
      validId(s.source_id)&&validId(s.mount_id)&&validId(p.revision)&&
      s.photos.filter(x=>x.id===p.id).length===1&&!this.alreadySaved();
  };
  MobileStudio.prototype.finish=function(status){
    this.storage?.removeItem(journal);
    this.pending=null;
    return this.state.saveState=status;
  };
  MobileStudio.prototype.save=async function(){
    if(!this.canSave())throw Error('Повторная запись заблокирована');
    const s=this.state,p=s.editorPhoto;
    const op={source_id:s.source_id,mount_id:s.mount_id,photo_id:p.id,base_revision:p.revision,
      operation_id:this.adapter.prepare(),edit:Object.freeze({preset:s.preset,rotation:s.rotation})};
    if(!validPlan(op))throw Error('Неполные данные операции');
    try{this.storage?.setItem(journal,JSON.stringify(op))}
    catch{this.storageBlocked=true;throw Error('Не удалось сохранить сведения об операции')}
    this.pending=Object.freeze(op);s.saveState={status:'pending'};this.busy=true;
    let ack;
    try{ack=await this.adapter.saveToCamera(op)}
    catch{/* Lost response: keep the original plan until a matching read. */}
    finally{this.busy=false;s.saveState={status:'ambiguous'}}
    if(ack?.operation_id!==op.operation_id)return s.saveState;
    if(ack.status==='failed'&&ack.not_applied===true)return this.finish({status:'failed'});
    if(ack.status==='confirmed')return this.readBack();
    return s.saveState;
  };
  MobileStudio.prototype.readBack=async function(){
    const op=this.pending,s=this.state;
    if(!op||this.busy)throw Error('Нет операции для проверки');
    this.busy=true;
    try{
      const result=await this.adapter.readBack(op);
      if(s.source_id===op.source_id&&s.mount_id===op.mount_id&&matches(result,op)){
        const id=s.editorPhoto?.id;
        this.applySnapshot(result.state);
        s.editorPhoto=s.photos.find(p=>p.id===id)||null;
        return this.finish({status:'confirmed',photo_id:op.photo_id,read_back:true});
      }
    }catch{/* No proof: preserve the journal and allow another read only. */}
    finally{this.busy=false}
    return s.saveState={status:'ambiguous',read_back:true};
  };
  return {MobileStudio:MobileStudio,escapeHtml:esc};
});

if(typeof window!=='undefined'&&window.document)(function(){
  const api=window.MyloMobileNext, adapters=window.MyloMobileNextAdapter;
  const adapter=location.protocol==='file:'?new adapters.SyntheticAdapter():new adapters.StudioReader();
  const studio=new api.MobileStudio({adapter});
  if(!adapter.readOnly)try{studio.restore(window.sessionStorage)}catch{studio.storageBlocked=true}
  const $=id=>document.getElementById(id), notice=$('notice'), gallery=$('gallery');
  function showNotice(text,kind){notice.textContent=text;notice.className='notice '+(kind||'');}
   function renderGallery(){gallery.innerHTML='<div class="photo-grid">'+studio.ordered().map(p=>'<article class="photo '+(studio.state.selected.has(p.id)?'selected':'')+'"><button data-photo="'+api.escapeHtml(p.id)+'"><div class="thumb"><strong>'+api.escapeHtml(p.name.replace('MYLO_',''))+'</strong></div></button><div class="photo-meta"><span>'+api.escapeHtml(p.name.replace('MYLO_',''))+'</span><span class="'+(p.edited?'edited':'')+'">'+(p.edited?'edited':'original')+'</span></div></article>').join('')+'</div>';
    gallery.querySelectorAll('[data-photo]').forEach(btn=>{
      const id=btn.dataset.photo;
      if(adapter.readOnly){const img=new Image();img.alt=id;img.loading='lazy';img.src='/api/thumb/'+encodeURIComponent(id);img.style.cssText='width:100%;height:100%;object-fit:cover';btn.querySelector('.thumb').replaceChildren(img)}
      btn.onclick=()=>{if(studio.state.selected.size){studio.toggle(id);renderGallery();renderSelection();}else{studio.openEditor(id);showView('editor-view');renderEditor();}};
    });}
  function renderSelection(){const n=studio.state.selected.size;$('selection-bar').hidden=!n;$('selection-count').textContent=n+' выбрано';}
  function showView(id){studio.state.view=id;document.querySelectorAll('.view').forEach(v=>v.hidden=v.id!==id);document.querySelectorAll('.nav-item').forEach(v=>v.classList.toggle('active',v.dataset.view===id));}
  function renderEditor(){
    const s=studio.state,p=s.editorPhoto,op=studio.pending;
    const preset=$('preset'),message=$('save-state');
    if(!preset.options.length)for(const name of s.presets)preset.add(new Option(name,name));
    $('editor-file').textContent=p?.name||'Откройте снимок заново';
    preset.value=s.preset;
    $('rotation-value').textContent=s.rotation+'°';
    $('result-preview').style.transform='rotate('+s.rotation+'deg)';
    $('save-camera').disabled=!studio.canSave();
    if(adapter.readOnly){
      for(const id of ['original-preview','result-preview'])$(id).style.background=p?`center/contain no-repeat url("/api/photo/${encodeURIComponent(p.name)}")`:'none';
      $('preset').disabled=true;$('read-back').hidden=true;
      message.hidden=false;message.textContent='Демо Studio · только просмотр. Поворот действует на предпросмотр.';return;
    }
    $('read-back').hidden=!op;
    $('read-back').disabled=!!studio.busy;
    for(const id of ['preset','rotate-left','rotate-right'])$(id).disabled=!!op||!!studio.busy;
    let text='',ok=false;
    if(studio.storageBlocked)text='Журнал операции недоступен. Запись заблокирована.';
    else if(op){
      const original=s.source_id===op.source_id&&s.mount_id===op.mount_id;
      const label=original?(s.photos.find(row=>row.id===op.photo_id)?.name||op.photo_id):op.photo_id;
      const reason=studio.busy?'Проверяем результат…':s.saveState?.read_back?'Сохранение не подтверждено.':'Ответ неясен.';
      text=`${reason} Снимок: ${label}. Новая запись заблокирована. `+
        (original?'Проверьте сохранение.':'Подключите прежний источник и повторите чтение.');
    }else if(!studio.connected)text='Нет связи. Повторите чтение в разделе «Ещё».';
    else if(s.saveState?.status==='failed')text='Сохранение не выполнено.';
    else if(studio.alreadySaved()){
      ok=true;
      text=s.saveState?.photo_id===p.id&&s.saveState.status==='confirmed'?
        'Сохранение подтверждено. Галерея обновлена.':'Такая обработка уже сохранена.';
    }
    message.textContent=text;message.hidden=!text;message.className='notice '+(ok?'ok':'warn');
  }
  function renderSettings(){const s=studio.state.settings;$('setting-filter').value=s.filter;$('setting-shakal').value=s.shakal;$('shakal-value').value=s.shakal;$('setting-volume').value=s.volume;$('volume-value').value=s.volume;$('setting-mute').checked=s.mute;}
  if(adapter.readOnly){
    $('connection').textContent='Демо Studio';$('settings-connection').textContent='Демо Studio · только чтение';
    document.querySelectorAll('#settings-view input,#settings-view select').forEach(e=>e.disabled=true);
    $('setting-shakal').min=0;
  }
  async function boot(){try{await studio.load();
    if(adapter.readOnly)$('setting-filter').replaceChildren(new Option('№ '+studio.state.settings.filter,studio.state.settings.filter));
    renderGallery();renderSettings();renderSelection();showNotice(adapter.readOnly?'Демо Studio · только чтение. Камера не подключена.':'Synthetic gallery · только read-only host flow','ok');}catch(e){showNotice(e.message,'warn');$('connection').textContent='Нет связи';}}
  document.querySelectorAll('.nav-item:not(:disabled)').forEach(b=>b.onclick=()=>{showView(b.dataset.view);if(b.dataset.view==='settings-view')renderSettings();});
  $('select-all').onclick=()=>{studio.selectAll();renderGallery();renderSelection();};
  $('download-selected').onclick=async()=>{try{await studio.downloadSelected();showNotice('Файлы подготовлены к скачиванию. Save-to-camera не выполнялся.','ok');}catch(e){showNotice(e.message,'warn');}};
  $('editor-close').onclick=()=>{showView('gallery-view');renderGallery();};$('rotate-left').onclick=()=>{studio.rotate(-90);renderEditor();};$('rotate-right').onclick=()=>{studio.rotate(90);renderEditor();};$('preset').onchange=e=>{studio.state.preset=e.target.value;renderEditor();};
  async function runOperation(action){
    try{
      const task=action();renderEditor();
      const result=await task;
      if(result.status==='confirmed')renderGallery();
    }catch(e){showNotice(e.message,'warn')}
    finally{renderEditor()}
  }
  $('save-camera').onclick=()=>runOperation(()=>studio.save());
  $('read-back').onclick=()=>runOperation(()=>studio.readBack());
  [['setting-filter','filter'],['setting-shakal','shakal'],['setting-volume','volume'],['setting-mute','mute']].forEach(([id,key])=>$(id).onchange=e=>{studio.state.settings[key]=e.target.type==='checkbox'?e.target.checked:e.target.value;renderSettings();});
  $('retry-connection').onclick=async()=>{
    try{
      await studio.load();renderGallery();renderSettings();
      $('connection').textContent=adapter.readOnly?'Демо Studio':'Синтетика';$('settings-connection').textContent='Источник доступен';
      showNotice(studio.pending?'Соединение восстановлено. Сохранение требует проверки.':'Соединение восстановлено.','ok');
    }catch(e){$('settings-connection').textContent=e.message;showNotice('Повторное чтение не удалось; запись заблокирована.','warn')}
    finally{renderEditor()}
  };
  boot();
})();
