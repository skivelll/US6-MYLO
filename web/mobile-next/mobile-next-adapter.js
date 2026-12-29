(function(root,factory){if(typeof module!=='undefined'&&module.exports)module.exports=factory();else root.MyloMobileNextAdapter=factory();})(typeof globalThis==='undefined'?this:globalThis,function(){'use strict';
  const clone=v=>JSON.parse(JSON.stringify(v));
  function SyntheticAdapter(options){options=options||{};this.online=options.online!==false;this.saveMode=options.saveMode||'confirmed';this.saveCalls=0;this.state={settings:{filter:'Чистый',shakal:3,volume:70,mute:false},photos:[{id:'p-1',name:'MYLO_000003.JPG',size:240000,edited:false},{id:'p-2',name:'MYLO_000002.JPG',size:198000,edited:true},{id:'p-3',name:'MYLO_000001.JPG',size:310000,edited:false}]};}
  const token=()=>Array.from(globalThis.crypto.getRandomValues(new Uint8Array(16)),b=>b.toString(16).padStart(2,'0')).join('');
  SyntheticAdapter.prototype._check=function(){
    if(!this.online)throw Object.assign(new Error('Нет связи с источником'),{code:'OFFLINE'});
    if(!this.initialized){
      this.state.source_id='demo-source';this.state.mount_id='demo-mount';
      for(const p of this.state.photos)p.revision='original-'+p.id;
      this.initialized=true;
    }
  };
  SyntheticAdapter.prototype.readState=async function(){this._check();return clone(this.state);};
  SyntheticAdapter.prototype.download=async function(items){this._check();return {downloaded:items.map(x=>x.name),read_only:true};};
  SyntheticAdapter.prototype.prepare=function(){this._check();return token()};
  SyntheticAdapter.prototype.readBack=async function(op){
    this._check();
    const receipt=this.receipt?.operation_id===op.operation_id?clone(this.receipt):null;
    return {confirmed:Boolean(receipt),receipt,state:clone(this.state)};
  };
  SyntheticAdapter.prototype.completePending=function(){
    this._check();
    const op=this.pending;
    const photo=this.state.photos.find(p=>p.id===op?.photo_id);
    if(!op||this.state.source_id!==op.source_id||this.state.mount_id!==op.mount_id||
       !photo||photo.revision!==op.base_revision)throw Error('STALE');
    const revision=token();
    Object.assign(photo,{edited:true,revision,operation_id:op.operation_id,edit:clone(op.edit)});
    this.receipt={...clone(op),revision};this.pending=null;
  };
  SyntheticAdapter.prototype.saveToCamera=async function(op){
    this._check();this.saveCalls++;
    if(this.pending||this.receipt?.operation_id===op.operation_id)throw Error('BUSY');
    if(this.saveMode==='failed')return {status:'failed',operation_id:op.operation_id,not_applied:true};
    this.pending=clone(op);
    if(this.saveMode==='ambiguous')return {status:'ambiguous'};
    this.completePending();
    return {status:'confirmed',operation_id:op.operation_id};
  };
  class StudioReader {
    constructor(){this.readOnly=true}
    async readState(){
      const response=await fetch('/api/state',{cache:'no-store',mode:'same-origin'});
      if(!response.ok)throw Error('Нет связи со Studio');
      const state=await response.json();
      if(!state.simulated_usb||!Array.isArray(state.photos))throw Error('Демоисточник недоступен');
      const settings=state.settings;
      const photos=state.photos.map(({name,size})=>{
        if(!/^MYLO_\d{6}(?:_EDIT_\d+)?\.JPG$/i.test(name))throw Error('Некорректное имя снимка');
        return {id:name,name,size,edited:name.includes('_EDIT_')};
      });
      return {source_id:'studio-demo',mount_id:'studio-demo',photos,settings:{
        filter:String(settings.filter),shakal:settings.shakal,volume:settings.volume,mute:settings.muted}};
    }
    async download(items){
      for(const item of items){
        const response=await fetch('/api/photo/'+encodeURIComponent(item.name),{mode:'same-origin',cache:'no-store'});
        if(!response.ok||response.headers.get('Content-Type')!=='image/jpeg')throw Error('Снимок недоступен');
        const blob=await response.blob();if(blob.size!==item.size)throw Error('Снимок изменился. Обновите галерею.');
        const a=document.createElement('a');a.href=URL.createObjectURL(blob);a.download=item.name;
        a.click();setTimeout(()=>URL.revokeObjectURL(a.href),30000);
      }
      return {downloaded:items.map(p=>p.name),read_only:true};
    }
  }
  return {SyntheticAdapter,StudioReader};
});
