"""Explicit, guarded USB EDIT writeback. Never modifies the original JPEG.

Only confirmation sends PREPARE/CHUNK/COMMIT. Unknown COMMIT is status-only.
The local candidate is published only after receipt plus exact post-inspect.
"""
from base64 import b64encode
from hashlib import sha256
from io import BytesIO
import json
from pathlib import Path
from threading import RLock,Thread
from time import monotonic
import secrets
from PIL import Image
from .gallery import LocalLibrary,MAX_BYTES,_atomic
from .serial_camera import SerialCamera
from .sd_delete import SdError,GalleryBatchDelete,ExternalDeleteReconcile,exact_hex,named,check_ack,action_set
from .usb_link import CameraError,PUT_FAST_CHUNK,PUT_FAST_REQUEST,PUT_FAST_PROTOCOL

CHUNK_BYTES=480
PENDING=frozenset(('UNKNOWN','VERIFY_PENDING','LOCAL_PENDING'))
TERMINAL=frozenset(('DONE','ABORTED'))
QUEUE_LIMIT=128
QUEUE_BYTES_LIMIT=512*1024*1024
QUEUE_STATES=frozenset(('WAITING','RUNNING','DONE','ABORTED','NOT_SENT','INTERRUPTED'))|PENDING
TARGET_KEYS={'id','source','number','fingerprint','original_name','original_sha256','original_size','old_edit','old_edit_sha256','old_edit_size'}

class PhotoWriteback:
    def __init__(self,sd,batch,data_root):
        self.sd,self.batch=sd,batch
        self.root=Path(data_root).resolve()
        self.journal=self.root/'photo-put-pending.json'
        self.stage_dir=self.root/'photo-put-stage'
        self.lock=RLock();self.probe_value=None;self.plan=None;self.worker=None;self.progress=None;self.receipt_lock=RLock()
        self.queue_path=self.root/'photo-put-queue.json';self.queue_items=[];self.queue_paused=False;self.queue_reason=None
        self.queue_running=False;self.queue_anchor=None;self.queue_error=None;self.queue_revision=0
        self._load_queue()


    @staticmethod
    def _anchor(lib,proof,mount):
        return (proof[0],proof[1],proof[2],proof[3],proof[5],str(lib.root),mount)

    @staticmethod
    def _anchor_valid(gallery,anchor):
        if not anchor or not isinstance(gallery,LocalLibrary):return False
        camera,link,generation,source,operation,root,_=anchor;lib=gallery.library
        return (gallery.source is camera and lib.source is camera and str(lib.root)==root and camera.link is link
                and link is not None and not link.stream.closed and not camera.closed and not camera.require_listing
                and camera.session_generation==generation and lib.status_value.get('phase')=='done'
                and not lib.status_value.get('running') and lib.status_value.get('operation_id')==operation)

    @staticmethod
    def _queue_entry(p,state='WAITING'):
        return dict(ticket=p['ticket'],root=p['root'],target=dict(p['target']),jpeg_sha256=p['jpeg_sha256'],jpeg_size=p['jpeg_size'],
                    operation=p['anchor'][4],mount=p['anchor'][6],facts=p.get('facts'),state=state,error=None)

    @classmethod
    def _validate_queue_entry(cls,e):
        if (not isinstance(e,dict) or set(e)!={'ticket','root','target','jpeg_sha256','jpeg_size','operation','mount','facts','state','error'} or
                not exact_hex(e['ticket'],32) or not isinstance(e['root'],str) or not Path(e['root']).is_absolute() or
                not exact_hex(e['jpeg_sha256'],64) or type(e['jpeg_size']) is not int or not 0<e['jpeg_size']<=MAX_BYTES or
                not exact_hex(e['operation'],32) or e['mount'] is not None and not exact_hex(e['mount'],32) or
                e['state'] not in QUEUE_STATES or e['error'] is not None and not isinstance(e['error'],str)):
            raise ValueError('queue entry')
        cls._validate_target(e['target'])
        if e['facts'] is not None:
            f=e['facts']
            if (not isinstance(f,dict) or set(f)!={'source_id','mount_id','revision','original_name','original_sha256','original_size','edit_name','edit_sha256','edit_size'} or
                    f['mount_id']!=e['mount'] or not exact_hex(f['revision'],64)):raise ValueError('queue facts')
            cls._prior_match(e['target'],f)

    def _load_queue(self):
        try:
            with self.queue_path.open('rb') as f:raw=f.read(1048577)
        except FileNotFoundError:return
        try:
            q=json.loads(raw)
            if (len(raw)>1048576 or not isinstance(q,dict) or set(q)!={'version','items','paused','reason'} or q['version']!=1 or
                    type(q['paused']) is not bool or q['reason'] is not None and not isinstance(q['reason'],str) or
                    not isinstance(q['items'],list) or len(q['items'])>QUEUE_LIMIT):raise ValueError('queue')
            for e in q['items']:self._validate_queue_entry(e)
            if len({e['ticket'] for e in q['items']})!=len(q['items']):raise ValueError('queue tickets')
            pending=[e for e in q['items'] if e['state'] in PENDING|{'RUNNING','WAITING'}]
            if len({(e['root'],e['target']['source']) for e in pending})>1 or sum(e['state']=='RUNNING' for e in pending)>1:raise ValueError('queue source')
            if len({e['target']['number'] for e in pending})!=len(pending):raise ValueError('queue duplicate')
            r=self._record()
            for e in q['items']:
                if e['state'] in PENDING|{'RUNNING'}:
                    if (r and r['ticket']==e['ticket'] and r['root']==e['root'] and r['target']==e['target'] and
                            r['jpeg_sha256']==e['jpeg_sha256'] and r['jpeg_size']==e['jpeg_size']):e['state']=r['state']
                    else:e.update(state='INTERRUPTED',error='Предыдущая отправка остановлена. Автоматический повтор запрещён.')
            self.queue_items=q['items'];self.queue_paused=q['paused'] or any(e['state']=='WAITING' for e in self.queue_items)
            self.queue_reason='Studio открыта заново. Обновите данные той же SD и продолжите очередь вручную.' if any(e['state']=='WAITING' for e in self.queue_items) else q['reason']
        except (ValueError,TypeError,KeyError,OSError,SdError,RecursionError):
            self.queue_error='Квитанция очереди повреждена. Новая запись заблокирована.';self.queue_paused=True;self.queue_reason=self.queue_error

    def _save_queue(self,items,paused,reason):
        if self.queue_error:raise SdError(self.queue_error,503)
        if len(items)>QUEUE_LIMIT:raise SdError('Очередь заполнена. Уберите завершённые черновики.')
        for e in items:self._validate_queue_entry(e)
        try:_atomic(self.queue_path,json.dumps(dict(version=1,items=items,paused=paused,reason=reason),separators=(',',':'),ensure_ascii=False).encode('utf8'))
        except OSError as exc:raise SdError('Не удалось сохранить точную очередь. Запись не отправлена.',503) from exc
        self.queue_items,self.queue_paused,self.queue_reason=items,paused,reason;self.queue_revision+=1

    def _waiting(self):return [e for e in self.queue_items if e['state']=='WAITING']

    def queue_pending(self):return bool(self.queue_error or self.queue_running or self._waiting())

    def queue_status(self,gallery=None):
        with self.lock:
            items=[];waiting=self._waiting();anchor=self.queue_anchor
            for e in self.queue_items:
                current=self.progress if self.progress and self.progress.get('ticket')==e['ticket'] else {}
                state=e['state'];done=e['jpeg_size'] if state=='DONE' else min(e['jpeg_size'],max(0,current.get('done',0))) if state=='RUNNING' else 0
                items.append(dict(ticket=e['ticket'],number=e['target']['number'],name=e['target']['original_name'],source_id=e['target']['source'],state=state,done=done,total=e['jpeg_size'],error=e['error'],phase=current.get('phase'),
                                  removable=state in ('WAITING','NOT_SENT','ABORTED','INTERRUPTED')))
            accepting=(anchor[3] if self.queue_running and not self.queue_paused and anchor and anchor[6] and self._anchor_valid(gallery,anchor) else None)
            can_resume=False
            if waiting and not self.queue_running and not self.queue_error and self.queue_paused and isinstance(gallery,LocalLibrary) and not self.blocked():
                lib=gallery.library;source=lib.writeback_source();proof=lib.writeback_sync
                can_resume=bool(source and proof and not lib.has_pending_sync() and all(e['target']['source']==source and e['root']==str(lib.root) and e['operation']!=proof[5] for e in waiting))
            return dict(revision=self.queue_revision,items=items,running=self.queue_running,paused=self.queue_paused,reason=self.queue_reason,error=self.queue_error,
                        accepting_source=accepting,can_resume=can_resume,pending=len(waiting),done=sum(e['state']=='DONE' for e in items),total=len(items),
                        bytes_done=sum(e['done'] for e in items),bytes_total=sum(e['total'] for e in items))

    def _unique_target(self,target):
        if any(e['state'] in ('RUNNING','WAITING') and e['target']['source']==target['source'] and e['target']['number']==target['number'] for e in self.queue_items):
            raise SdError('Этот снимок уже есть в очереди.')

    def _enrollment(self,gallery,p):
        if self.queue_error or self.queue_paused and self._waiting():raise SdError(self.queue_reason or 'Очередь на паузе.')
        lib=gallery.library;anchor=p['anchor']
        if not self._anchor_valid(gallery,anchor) or self.queue_running and (not self.queue_anchor or self.queue_anchor!=anchor):
            raise SdError('Источник или USB-сеанс изменился. Обновите данные.')
        if not self.queue_running:
            _,source,proof=self._qualified(gallery)
            if self._anchor(lib,proof,anchor[6])!=anchor or p.get('facts') is not None and p.get('proof') is not proof:
                raise SdError('Проверка записи устарела. Откройте снимок заново.')
        self._unique_target(p['target'])
        if self._target(lib,anchor[3],p['target']['id'])!=p['target']:raise SdError('Локальный снимок изменился.')
        return lib

    def _start_queue(self,gallery,anchor):
        self.queue_anchor=anchor;self.queue_running=True;self.queue_revision+=1
        first=self._waiting()[0]
        self.progress=dict(ticket=first['ticket'],state='RUNNING',phase='checking',done=0,total=first['jpeg_size'],number=first['target']['number'])
        self.worker=Thread(target=self._run_queue,args=(gallery,),daemon=True)
        try:self.worker.start()
        except Exception:
            self.queue_running=False;self.queue_revision+=1;self._save_queue(self.queue_items,True,'Не удалось запустить очередь; обновите данные.');raise

    def _run_queue(self,gallery):
        lib=gallery.library
        while True:
            with self.lock:
                todo=self._waiting()
                if not todo or self.queue_paused:
                    self.queue_running=False;self.queue_revision+=1;return
                e=todo[0];proof=lib.writeback_sync;anchor=self.queue_anchor
                try:
                    if (not self._anchor_valid(gallery,anchor) or lib.writeback_source()!=e['target']['source'] or
                            not proof or self._anchor(lib,proof,anchor[6])!=anchor or e['root']!=str(lib.root) or e['operation']!=proof[5] or
                            e['mount'] is not None and e['mount']!=anchor[6]):raise SdError('USB-сеанс или карта изменились; очередь остановлена.')
                    started=dict(e,state='RUNNING',error=None)
                    self._save_queue([started if x is e else x for x in self.queue_items],False,None)
                    self.progress=dict(ticket=e['ticket'],state='RUNNING',phase='checking',done=0,total=e['jpeg_size'],number=e['target']['number'])
                    plan=dict(e,proof=proof,camera=anchor[0],expected_mount=anchor[6])
                except Exception as exc:
                    lib.delete_sync=lib.writeback_sync=None
                    try:self._save_queue(self.queue_items,True,str(exc))
                    except Exception:self.queue_paused=True;self.queue_reason=str(exc)
                    self.queue_running=False;self.queue_revision+=1;return
            self._execute(gallery,plan)
            with self.lock:
                result=self.progress or {};state=result.get('state') if result.get('ticket')==e['ticket'] else 'INTERRUPTED'
                if state not in QUEUE_STATES-{'WAITING','RUNNING'}:state='INTERRUPTED'
                error=result.get('error');settled=dict(started,state=state,error=error)
                success=state=='DONE' and result.get('writeback_ready') is True
                if success:
                    try:
                        receipt=self._record();next_proof=lib.writeback_sync
                        if not receipt or receipt['ticket']!=e['ticket'] or receipt['state']!='DONE' or not next_proof:raise SdError('Квитанция очереди не совпала.')
                        new_anchor=self._anchor(lib,next_proof,receipt['mount'])
                        if new_anchor[:6]!=anchor[:6] or anchor[6] is not None and new_anchor[6]!=anchor[6] or not self._anchor_valid(gallery,new_anchor):raise SdError('USB-сеанс изменился.')
                        self.queue_anchor=new_anchor
                    except Exception as exc:success=False;error=str(exc)
                if not success:lib.delete_sync=lib.writeback_sync=None
                reason=None if success else error or 'Очередь остановлена: требуется обновление данных и проверка квитанции.'
                try:self._save_queue([settled if x['ticket']==e['ticket'] else x for x in self.queue_items],not success,reason)
                except Exception as exc:
                    # No later PREPARE if the preceding exact state cannot be persisted.
                    self.queue_paused=True;self.queue_error='Не удалось сохранить результат очереди. Закройте Studio после проверки квитанции и откройте заново.';self.queue_reason=self.queue_error
                    lib.delete_sync=lib.writeback_sync=None;self.queue_running=False;self.queue_revision+=1;return
                if not success:self.queue_running=False;self.queue_revision+=1;return

    def queue_remove(self,gallery,ticket):
        with self.lock:
            entry=next((e for e in self.queue_items if e['ticket']==ticket),None)
            if not entry or entry['state'] not in ('WAITING','NOT_SENT','ABORTED','INTERRUPTED'):
                raise SdError('Активную или неподтверждённую запись удалить нельзя.')
            self._save_queue([e for e in self.queue_items if e is not entry],self.queue_paused,self.queue_reason)
            self._cleanup(ticket);return self.queue_status(gallery)

    def queue_resume(self,gallery,confirmed):
        if confirmed is not True:raise ValueError('confirmed')
        with self.lock:
            if not self.queue_status(gallery)['can_resume']:raise SdError('Нужно успешное новое обновление той же карты и проверенная квитанция.')
            lib,source,proof=self._qualified(gallery);anchor=self._anchor(lib,proof,None)
            for e in self._waiting():
                if self._target(lib,source,e['target']['id'])!=e['target']:raise SdError('Кадр в очереди изменился. Уберите устаревший черновик.')
                self._raw(e);self._check_destination(lib,e['target'],e['jpeg_sha256'],e['jpeg_size'])
            updated=[dict(e,operation=proof[5],mount=None,facts=None) if e['state']=='WAITING' else e for e in self.queue_items]
            self._save_queue(updated,False,None);self._start_queue(gallery,anchor);return self.queue_status(gallery)

    @staticmethod
    def _validate_target(t):
        if (not isinstance(t,dict) or set(t)!=TARGET_KEYS or not exact_hex(t['id'],64) or not exact_hex(t['source'],32) or
                not exact_hex(t['fingerprint'],64) or type(t['number']) is not int or not 1<=t['number']<=999999 or
                not named(t['original_name'],t['number']) or not exact_hex(t['original_sha256'],64) or
                type(t['original_size']) is not int or not 0<t['original_size']<=MAX_BYTES):raise ValueError('target')
        if t['old_edit'] is None:
            if t['old_edit_sha256']!='none' or t['old_edit_size']!=0 or type(t['old_edit_size']) is not int:raise ValueError('old edit')
        elif (not named(t['old_edit'],t['number'],True) or not exact_hex(t['old_edit_sha256'],64) or
                type(t['old_edit_size']) is not int or not 0<t['old_edit_size']<=MAX_BYTES):raise ValueError('old edit')

    def _record(self):
        # Windows atomic replace cannot overwrite the receipt while a status
        # poll holds an open read handle. Serialize only receipt I/O, not USB.
        with self.receipt_lock:return self._record_locked()

    def _record_locked(self):
        try:
            with self.journal.open('rb') as f:raw=f.read(16385)
        except FileNotFoundError:return None
        try:
            r=json.loads(raw)
            if (len(raw)>16384 or not isinstance(r,dict) or set(r)!={'ticket','root','state','target','mount','revision','jpeg_sha256','jpeg_size','op_id','digest'} or
                    not exact_hex(r['ticket'],32) or not isinstance(r['root'],str) or r['state'] not in PENDING|TERMINAL or
                    not exact_hex(r['mount'],32) or not exact_hex(r['revision'],64) or not exact_hex(r['op_id'],32) or not exact_hex(r['digest'],64) or
                    not exact_hex(r['jpeg_sha256'],64) or type(r['jpeg_size']) is not int or not 0<r['jpeg_size']<=MAX_BYTES):raise ValueError('receipt')
            self._validate_target(r['target']);return r
        except (ValueError,TypeError,KeyError,RecursionError) as exc:raise SdError('Квитанция записи EDIT повреждена. Новая запись заблокирована.',503) from exc

    def _save(self,r):
        with self.receipt_lock:
            try:_atomic(self.journal,json.dumps(r,separators=(',',':')).encode('utf8'))
            except OSError as exc:raise SdError('Не удалось сохранить квитанцию записи EDIT.',503) from exc

    def _stage_path(self,ticket):
        if not exact_hex(ticket,32):raise ValueError('ticket')
        if self.stage_dir.is_symlink() or getattr(self.stage_dir,'is_junction',lambda:False)():raise SdError('Некорректная временная папка EDIT.')
        self.stage_dir.mkdir(parents=True,exist_ok=True)
        p=self.stage_dir/(ticket+'.jpg')
        if p.is_symlink() or getattr(p,'is_junction',lambda:False)() or p.resolve().parent!=self.stage_dir.resolve():raise SdError('Некорректный временный путь EDIT.')
        return p

    def _cleanup(self,ticket):
        try:self._stage_path(ticket).unlink(missing_ok=True)
        except (OSError,SdError):pass

    @staticmethod
    def _jpeg(raw):
        if not isinstance(raw,bytes) or not 0<len(raw)<=MAX_BYTES or not raw.startswith(b'\xff\xd8') or not raw.endswith(b'\xff\xd9'):raise ValueError('JPEG')
        try:
            with Image.open(BytesIO(raw)) as im:
                if im.format!='JPEG' or not 0<im.width<=10000 or not 0<im.height<=10000 or im.width*im.height>40_000_000:raise ValueError('JPEG shape')
                im.verify()
            with Image.open(BytesIO(raw)) as im:im.load()
        except (OSError,ValueError,Image.DecompressionBombError) as exc:raise ValueError('JPEG') from exc
        return sha256(raw).hexdigest()

    def _raw(self,r):
        p=self._stage_path(r['ticket'])
        if not p.is_file() or p.stat().st_size!=r['jpeg_size']:raise SdError('Временная копия EDIT не подтверждена.')
        raw=p.read_bytes()
        if self._jpeg(raw)!=r['jpeg_sha256']:raise SdError('Временный JPEG изменён.')
        return raw

    def blocked(self):
        return bool(self.queue_running) or bool((r:=self._record()) and r['state'] in PENDING)

    @staticmethod
    def _public(r):
        return dict(ticket=r['ticket'],state=r['state'],number=r['target']['number'],total=r['jpeg_size'],done=r['jpeg_size'] if r['state'] in TERMINAL|{'VERIFY_PENDING','LOCAL_PENDING'} else 0)

    def status(self,gallery=None):
        if self.queue_running:return dict(self.progress or {},state='RUNNING')
        r=self._record()
        if self.progress and (not r or self.progress.get('ticket')!=r['ticket']):return dict(self.progress)
        if r:
            public=self._public(r)
            if self.progress and self.progress.get('ticket')==r['ticket']:public.update(self.progress)
            public['state']=r['state']
            return public
        return dict(state='IDLE',done=0,total=0)

    def _qualified(self,gallery):
        if not isinstance(gallery,LocalLibrary) or not isinstance(gallery.source,SerialCamera):raise SdError('Подключите камеру по USB и полностью обновите данные.')
        if self.queue_error:raise SdError(self.queue_error)
        if self.batch.blocked() or self.blocked():raise SdError('Сначала завершите предыдущую операцию с камерой.')
        lib=gallery.library;source=lib.writeback_source()
        if source is None or lib.has_pending_sync():raise SdError('Сначала полностью обновите данные этой карты по USB.')
        return lib,source,lib.writeback_sync

    @staticmethod
    def _original_item(lib,source,identity):
        data=lib._read();lib._migrate_legacy_versions(data)
        matches=[x for x in data['photos'] if x.get('source_id')==source and x.get('original') and
                 lib._photo_id(source,x['original']['name'],x['original']['sha256'])==identity]
        if len(matches)!=1:raise SdError('Исходник не относится к текущей зарегистрированной карте.')
        item=matches[0];o=item['original'];n=item['number'];active=data['active'].get(lib._pair_key(source,n),{})
        if (any(item.get(k) for k in ('versions','conflicts','pending_conflicts')) or active.get('original_sha256')!=o['sha256'] or
                sum(x['source_id']==source and x['number']==n for x in data['photos'])!=1):raise SdError('Есть неоднозначная история исходника. Запись недоступна.')
        if not named(o.get('name'),n) or not exact_hex(o.get('sha256'),64) or type(o.get('size')) is not int or not 0<o['size']<=MAX_BYTES:raise SdError('Исходник не подтверждён.')
        rel=(Path('photos')/lib._source_dir(source)/f"{n:06}_{o['sha256']}.JPG").as_posix()
        if Path(o.get('path','')).as_posix()!=rel:raise SdError('Исходник не является управляемой копией.')
        path=GalleryBatchDelete._managed_path(lib,rel)
        if not path.is_file() or path.stat().st_size!=o['size'] or GalleryBatchDelete._digest_file(path)!=o['sha256']:raise SdError('Локальный исходник изменён.')
        return data,item,active

    @classmethod
    def _target(cls,lib,source,identity):
        data,item,active=cls._original_item(lib,source,identity)
        ExternalDeleteReconcile._prior_observed(item)
        o=item['original'];n=item['number'];edits=[m for m in item['last_observed']['members'] if named(m[0],n,True)]
        old=edits[0] if edits else (None,'none',0)
        target=dict(id=identity,source=source,number=n,fingerprint=GalleryBatchDelete._fingerprint(item,active),original_name=o['name'],original_sha256=o['sha256'],original_size=o['size'],old_edit=old[0],old_edit_sha256=old[1],old_edit_size=old[2])
        cls._validate_target(target);return target

    @staticmethod
    def _check_destination(lib,target,digest,size):
        data,item,_=PhotoWriteback._original_item(lib,target['source'],target['id'])
        rel=(Path('photos')/lib._source_dir(target['source'])/f"{target['number']:06}_{digest}.JPG").as_posix()
        for other in data['photos']:
            if other is not item and Path(rel) in GalleryBatchDelete._refs(other):
                raise SdError('Путь EDIT уже связан с другим снимком. Запись недоступна.')
        path=GalleryBatchDelete._managed_path(lib,rel)
        if path.exists() and (not path.is_file() or path.stat().st_size!=size or GalleryBatchDelete._digest_file(path)!=digest):
            raise SdError('Управляемая копия EDIT уже занята другим файлом.')
        return rel,path

    def _caps(self,link,source):
        before,_=self.sd._caps(link)
        if not before or before[0]!=source:raise SdError('Карта SD или разрешения изменились.')
        raw=link._request('photo_put_caps')
        if raw.get('state')=='UNAVAILABLE' and (raw.get('photo_put')==0 and type(raw.get('photo_put')) is int or raw==dict(version=1,ok=False,state='UNAVAILABLE',code='UPGRADE_REQUIRED')):return None
        if (raw.get('ok') is not True or raw.get('state')!='READY' or type(raw.get('photo_put')) is not int or raw['photo_put']!=1 or raw.get('source_id')!=source or
                type(raw.get('max_bytes')) is not int or raw['max_bytes']!=MAX_BYTES or type(raw.get('chunk_bytes')) is not int or raw['chunk_bytes']!=CHUNK_BYTES):raise SdError('Камера не подтвердила контракт записи EDIT.')
        extension={'fast_chunk_bytes':PUT_FAST_CHUNK,'fast_request_bytes':PUT_FAST_REQUEST,'fast_protocol':PUT_FAST_PROTOCOL}
        fast=bool(extension.keys() & raw.keys())
        if fast and any(type(raw.get(k)) is not type(v) or raw.get(k)!=v for k,v in extension.items()):raise SdError('Камера сообщила неподдерживаемый контракт ускоренной записи EDIT.')
        after,_=self.sd._caps(link)
        if after!=before:raise SdError('Карта изменилась во время проверки записи EDIT.')
        return PUT_FAST_CHUNK if fast else CHUNK_BYTES

    @staticmethod
    def _prior_match(t,f):
        if (f.get('source_id')!=t['source'] or any(f.get(k)!=t[k] for k in ('original_name','original_sha256','original_size')) or
                f.get('edit_name')!=t['old_edit'] or (f.get('edit_sha256') or 'none')!=t['old_edit_sha256'] or
                (f.get('edit_size') or 0)!=t['old_edit_size']):raise SdError('Исходник или предыдущий EDIT изменился. Обновите данные.')

    def _facts(self,gallery,camera,proof,target):
        source=target['source'];generation=proof[2]
        try:
            with camera.sd_session(generation) as (link,_):
                if not self._caps(link,source):return None
            listed=self.sd.list(gallery,_batch=True)
            if (not listed.get('supported') or not self.sd.listing or self.sd.listing[2]!=generation or self.sd.listing[3]!=source or self.sd.list_catalog!=proof[4]):raise SdError('Каталог SD изменился; обновите данные.')
            inspected=self.sd.inspect(gallery,listed['listing'],target['number'],_batch=True)
            if 'delete_photo' not in inspected['actions']:raise SdError('Группа SD неоднозначна; запись EDIT недоступна.')
            facts=inspected['facts'];self._prior_match(target,facts);return facts
        finally:self.sd.listing=self.sd.selection=None

    def probe(self,gallery,id):
        if not exact_hex(id,64):raise ValueError('id')
        with self.lock:
            if self.queue_error or self.queue_paused and self._waiting():raise SdError(self.queue_reason or 'Очередь на паузе.')
            if self.plan and monotonic()<self.plan['expires']:raise SdError('Сначала завершите или отмените текущее подтверждение.')
            if self.plan:self._cleanup(self.plan['ticket']);self.plan=None
            if self.queue_running:
                anchor=self.queue_anchor;lib=gallery.library
                if not anchor or not anchor[6] or not self._anchor_valid(gallery,anchor):raise SdError('USB-сеанс очереди не подтверждён.')
                source=anchor[3];proof=None;facts=None;target=self._target(lib,source,id);self._unique_target(target)
            else:
                with self.sd.lock,self.sd._source(gallery) as camera:
                    lib,source,proof=self._qualified(gallery);target=self._target(lib,source,id);self._unique_target(target)
                    try:facts=self._facts(gallery,camera,proof,target)
                    except Exception:lib.writeback_sync=None;raise
                    if facts is None:return dict(supported=False,message='Прошивка не поддерживает запись EDIT по USB.')
                    if lib.writeback_sync is not proof:raise SdError('Актуальные данные изменились. Обновите список.')
                    anchor=self._anchor(lib,proof,facts['mount_id'])
            ticket=secrets.token_hex(16)
            self.probe_value=dict(ticket=ticket,proof=proof,target=target,facts=facts,anchor=anchor,root=str(lib.root),expires=monotonic()+120)
            return dict(supported=True,ticket=ticket,number=target['number'],replace=target['old_edit'] is not None,old_edit=target['old_edit'],queued=self.queue_running)

    def stage(self,gallery,ticket,raw):
        digest=self._jpeg(raw)
        with self.lock:
            p=self.probe_value
            if not p or p['ticket']!=ticket or monotonic()>=p['expires']:raise SdError('Проверка устарела. Откройте снимок заново.')
            lib=self._enrollment(gallery,p);self._check_destination(lib,p['target'],digest,len(raw))
            if sum(e['jpeg_size'] for e in self.queue_items if e['state']!='DONE')+len(raw)>QUEUE_BYTES_LIMIT:
                raise SdError('Черновики заняли 512 МБ. Уберите ненужные черновики или дождитесь передачи.')
            self.probe_value=None
            token=secrets.token_hex(16);path=self._stage_path(token)
            if path.exists():raise SdError('Временный файл уже существует.')
            _atomic(path,raw)
            self.plan=dict(p,ticket=token,jpeg_sha256=digest,jpeg_size=len(raw),expires=monotonic()+120)
            return dict(ticket=token,number=p['target']['number'],replace=p['target']['old_edit'] is not None,old_edit=p['target']['old_edit'],jpeg_size=len(raw),expires_in=120,queued=self.queue_running)

    def cancel(self,gallery,ticket):
        with self.lock:
            if self.plan and self.plan['ticket']==ticket:self._cleanup(ticket);self.plan=None
            if self.probe_value and self.probe_value['ticket']==ticket:self.probe_value=None
            return dict(state='NOT_SENT')

    def commit(self,gallery,ticket,confirmed):
        if confirmed is not True:raise ValueError('confirmed')
        with self.lock:
            p=self.plan
            if not p or p['ticket']!=ticket or monotonic()>=p['expires']:raise SdError('Подтверждение записи устарело. Откройте снимок заново.')
            self._enrollment(gallery,p);self._raw(p)
            items=list(self.queue_items)
            if len(items)>=QUEUE_LIMIT:
                old=next((e for e in items if e['state']=='DONE'),None)
                if old:items.remove(old)
            entry=self._queue_entry(p);was_running=self.queue_running
            self._save_queue([*items,entry],False,None);self.plan=None
            if not was_running:self._start_queue(gallery,p['anchor'])
            return dict(ticket=ticket,state='QUEUED' if was_running else 'RUNNING',done=0,total=p['jpeg_size'],queue=self.queue_status(gallery))

    def _post_inspect(self,link,r,mount=None):
        t=r['target'];source=t['source'];before,_=self.sd._caps(link)
        if not before or before[0]!=source:raise SdError('Не подтверждена та же карта для проверки записи.')
        raw=self.sd._ok(link._request('photo_inspect',source_id=source,number=t['number']),'READY')
        expected=f"MYLO_{t['number']:06}_EDIT_0001.JPG"
        if (raw.get('source_id')!=source or type(raw.get('number')) is not int or raw['number']!=t['number'] or
                not exact_hex(raw.get('mount_id'),32) or mount is not None and raw['mount_id']!=mount or not exact_hex(raw.get('revision'),64) or
                any(raw.get(k)!=t[k] for k in ('original_name','original_sha256','original_size')) or
                raw.get('edit_name')!=expected or raw.get('edit_sha256')!=r['jpeg_sha256'] or type(raw.get('edit_size')) is not int or raw['edit_size']!=r['jpeg_size']):raise SdError('Квитанция не совпадает с точным новым EDIT и исходником. Локальные снимки не изменены.')
        after,_=self.sd._caps(link)
        if before!=after:raise SdError('Карта изменилась при проверке квитанции.')
        return raw

    def _publish(self,lib,r,raw):
        t=r['target'];data,item,active=self._original_item(lib,t['source'],t['id'])
        n=t['number'];digest=r['jpeg_sha256'];name=f'MYLO_{n:06}_EDIT_0001.JPG';size=r['jpeg_size']
        observed=dict(original_sha256=t['original_sha256'],edits=[digest],date=item.get('date'),members=sorted([[t['original_name'],t['original_sha256'],t['original_size']],[name,digest,size]]))
        if GalleryBatchDelete._fingerprint(item,active)!=t['fingerprint']:
            if active.get('edit_sha256')==digest and item.get('last_observed')==observed:
                # Journal may have survived a completed local publication; verify the exact managed copy.
                for e in item.get('edits',[]):
                    if e.get('sha256')==digest and e.get('name')==name and e.get('original_sha256')==t['original_sha256'] and e.get('size')==size:
                        path=GalleryBatchDelete._managed_path(lib,Path(e['path']).as_posix())
                        if path.is_file() and path.stat().st_size==size and GalleryBatchDelete._digest_file(path)==digest:return
            raise SdError('Локальная версия изменилась после подтверждения. Требуется проверка квитанции.')
        rel,path=self._check_destination(lib,t,digest,size);path.parent.mkdir(parents=True,exist_ok=True)
        if path.exists():
            if not path.is_file() or path.stat().st_size!=size or GalleryBatchDelete._digest_file(path)!=digest:raise SdError('Управляемая копия EDIT уже занята другим файлом.')
        else:_atomic(path,raw)
        new=dict(name=name,size=size,sha256=digest,path=rel,kind='edit',original_sha256=t['original_sha256'])
        # Preserve offline/previous edits, including an independently saved active copy.
        previous=item.get('local_edit')
        if previous and not any(e.get('path')==previous.get('path') and e.get('sha256')==previous.get('sha256') for e in item['edits']):item['edits'].append(previous)
        if not any(e.get('path')==rel and e.get('sha256')==digest for e in item['edits']):item['edits'].append(new)
        item.pop('local_edit',None);item['last_observed']=observed;active['edit_sha256']=digest
        data.get('sync',{}).pop(t['source'],None);lib._save(data)

    def _renew(self,lib,camera,proof,r,link):
        t=r['target'];generation=proof[2]
        if camera is not proof[0] or camera.link is not link or camera.session_generation!=generation:return False
        before,_=self.sd._caps(link)
        if not before or before[0]!=t['source']:return False
        state=link.state();after,_=self.sd._caps(link)
        if after!=before or state.get('sd') is False or state.get('truncated') or state.get('next') is not None:return False
        signature,_=lib._snapshot_index(state);expected=proof[4].copy()
        old=t['old_edit'];new=f"MYLO_{t['number']:06}_EDIT_0001.JPG"
        if old is not None:
            for k in list(expected):
                if k[0]==old:expected.pop(k)
        rows=[k for k in signature if k[0]==new]
        if len(rows)!=1 or rows[0][1] not in (None,r['jpeg_sha256']) or rows[0][2]!=r['jpeg_size'] or signature[rows[0]]!=1:return False
        expected[rows[0]]+=1
        if signature!=expected or camera.link is not link or camera.session_generation!=generation or link.stream.closed:return False
        with lib.lock:lib.writeback_sync=(camera,link,generation,t['source'],signature,proof[5])
        return True

    def _outcome(self,r,error=None,renewed=False):
        view=self._public(r);view['error']=error;view['writeback_ready']=renewed;self.progress=view;return view

    def _execute(self,gallery,p):
        lib=gallery.library;target=p['target'];proof=p['proof'];sent=False;receipt=None;prepared=None
        try:
            raw=self._raw(p)
            with self.sd.lock,self.sd._source(gallery) as camera:
                if camera is not p['camera'] or lib.writeback_sync is not proof or lib.writeback_source()!=target['source'] or self._target(lib,target['source'],target['id'])!=target:raise SdError('Источник или локальный снимок изменился.')
                self._check_destination(lib,target,p['jpeg_sha256'],p['jpeg_size'])
                facts=self._facts(gallery,camera,proof,target)
                if (facts is None or p['facts'] is not None and facts!=p['facts'] or p.get('expected_mount') is not None and facts['mount_id']!=p['expected_mount']):raise SdError('Исходник, прежний EDIT или раздел SD изменился. Запись не отправлена.')
                with camera.sd_session(proof[2]) as (link,_):
                    chunk_bytes=self._caps(link,target['source'])
                    if not chunk_bytes:raise SdError('Камера больше не подтверждает запись EDIT.')
                    fast=chunk_bytes==PUT_FAST_CHUNK
                    prepare_op,chunk_op=('photo_put_prepare2','photo_put_chunk2') if fast else ('photo_put_prepare','photo_put_chunk')
                    # Confirmed intent includes PREPARE; it may change the new firmware ledger even if COMMIT is never sent.
                    with lib.lock:lib.delete_sync=lib.writeback_sync=None
                    try:
                        self.progress.update(phase='preparing')
                        prepared=self.sd._ok(link._request(prepare_op,_fast_put=fast,source_id=target['source'],mount_id=facts['mount_id'],number=target['number'],revision=facts['revision'],original_sha256=target['original_sha256'],original_size=target['original_size'],expected_edit_sha256=target['old_edit_sha256'],expected_edit_size=target['old_edit_size'],jpeg_sha256=p['jpeg_sha256'],jpeg_size=p['jpeg_size']),'RECEIVING')
                        if (not exact_hex(prepared.get('op_id'),32) or not exact_hex(prepared.get('digest'),64) or not exact_hex(prepared.get('token'),32) or
                                prepared.get('replace') is not (target['old_edit'] is not None) or type(prepared.get('next_offset')) is not int or prepared['next_offset']!=0 or
                                type(prepared.get('expires_in')) is not int or not 1<=prepared['expires_in']<=120):raise SdError('Камера не подтвердила точную подготовку EDIT.')
                        extension={'fast_chunk_bytes':PUT_FAST_CHUNK,'fast_request_bytes':PUT_FAST_REQUEST}
                        if (fast and any(type(prepared.get(k)) is not int or prepared.get(k)!=v for k,v in extension.items()) or
                                not fast and extension.keys() & prepared.keys()):raise SdError('Камера не подтвердила согласованный размер блока EDIT.')
                        credentials={k:prepared[k] for k in ('op_id','digest','token')};offset=0;limit=monotonic()+1800
                        self.progress.update(phase='uploading')
                        while offset<len(raw):
                            if monotonic()>=limit:raise SdError('Истекло время передачи EDIT. COMMIT не отправлен.')
                            chunk=raw[offset:offset+chunk_bytes];expected=offset+len(chunk);link.stream.deadline=min(limit,monotonic()+60)
                            ack=link._request(chunk_op,_fast_put=fast,**credentials,offset=offset,data_b64=b64encode(chunk).decode('ascii'),_final_put_total=p['jpeg_size'] if expected==p['jpeg_size'] else None)
                            if (ack.get('ok') is not True or ack.get('op_id')!=credentials['op_id'] or ack.get('state')!=('READY' if expected==len(raw) else 'RECEIVING') or
                                    type(ack.get('generation')) is not int or not 0<=ack['generation']<=2**64-1 or type(ack.get('next_offset')) is not int or ack['next_offset']!=expected):raise SdError('Камера не подтвердила точный блок EDIT. COMMIT не отправлен.')
                            offset=expected;self.progress.update(done=offset)
                        receipt=dict(ticket=p['ticket'],root=p['root'],state='UNKNOWN',target=target,mount=facts['mount_id'],revision=facts['revision'],jpeg_sha256=p['jpeg_sha256'],jpeg_size=p['jpeg_size'],op_id=credentials['op_id'],digest=credentials['digest'])
                        def before_write():
                            nonlocal sent
                            self._save(receipt);sent=True
                        self.progress.update(phase='committing');link.stream.deadline=monotonic()+120
                        ack=link._request('photo_commit',**credentials,confirmed=True,_before_write=before_write,_put_commit_ack=True)
                        state=check_ack(ack,receipt)
                        if state=='ABORTED':
                            receipt['state']='ABORTED';self._save(receipt);self._outcome(receipt);self._cleanup(receipt['ticket']);return
                        if state!='DONE':raise SdError('Результат COMMIT не подтверждён. Только проверка квитанции, без повторной записи.')
                        receipt['state']='VERIFY_PENDING';self._save(receipt)
                        self.progress.update(phase='verifying');link.stream.deadline=monotonic()+120
                        self._post_inspect(link,receipt,receipt['mount'])
                        receipt['state']='LOCAL_PENDING';self._save(receipt);self._publish(lib,receipt,raw)
                        receipt['state']='DONE';self._save(receipt)
                        renewed=False
                        try:link.stream.deadline=monotonic()+120;renewed=self._renew(lib,camera,proof,receipt,link)
                        except (CameraError,SdError,OSError,ValueError,KeyError,TypeError):pass
                        self._outcome(receipt,renewed=renewed);self._cleanup(receipt['ticket'])
                    except SdError:
                        # Only framed local/protocol rejection before COMMIT can attempt one same-session ABORT.
                        if not sent and prepared and all(exact_hex(prepared.get(k),n) for k,n in [('op_id',32),('digest',64),('token',32)]) and not link.stream.closed:
                            try:link.stream.deadline=monotonic()+15;link._request('photo_abort',**{k:prepared[k] for k in ('op_id','digest','token')})
                            except (CameraError,OSError,ValueError):pass
                        raise
        except Exception as exc:
            if sent and receipt:
                # Retain exact durable journal (possibly UNKNOWN if a later local write failed).
                try:record=self._record() or receipt
                except SdError:record=receipt
                self._outcome(record,error=str(exc))
            else:
                self.progress=dict(ticket=p['ticket'],state='NOT_SENT',done=0,total=p['jpeg_size'],error=str(exc),number=target['number'])
        finally:self.sd.selection=self.sd.listing=None

    def check(self,gallery,ticket):
        result=self._check(gallery,ticket)
        with self.lock:
            e=next((x for x in self.queue_items if x['ticket']==ticket),None)
            if e and result.get('state') in TERMINAL|PENDING:
                row=dict(e,state=result['state'],error=result.get('error'))
                self._save_queue([row if x is e else x for x in self.queue_items],True,'Квитанция проверена. Обновите данные и продолжите очередь вручную.')
        return dict(result,queue=self.queue_status(gallery))

    def _check(self,gallery,ticket):
        if not exact_hex(ticket,32):raise ValueError('ticket')
        with self.lock,self.sd.lock,self.sd._source(gallery) as camera:
            if self.queue_running:raise SdError('Запись выполняется.')
            r=self._record()
            if not r or r['ticket']!=ticket:raise SdError('Нет такой квитанции.')
            if r['state'] in TERMINAL:return self._public(r)
            lib=gallery.library
            if str(lib.root)!=r['root']:raise SdError('Откройте ту же рабочую библиотеку для проверки.')
            raw=self._raw(r);t=r['target']
            try:
                with camera.sd_session() as (link,_):
                    before,_=self.sd._caps(link)
                    if not before or before[0]!=t['source']:raise SdError('Для проверки подключите ту же SD.')
                    ack=link._request('photo_status',source_id=t['source'],op_id=r['op_id'],digest=r['digest']);state=check_ack(ack,r)
                    if state=='ABORTED':r['state']='ABORTED';self._save(r);self._cleanup(ticket);return self._outcome(r)
                    if state!='DONE':return self._outcome(r,error='Нет подтверждения записи. COMMIT не повторён.')
                    r['state']='VERIFY_PENDING';self._save(r);self._post_inspect(link,r)
                    r['state']='LOCAL_PENDING';self._save(r);self._publish(lib,r,raw)
                    r['state']='DONE';self._save(r);self._cleanup(ticket);return self._outcome(r)
            except (SdError,CameraError,OSError,ValueError,KeyError,TypeError) as exc:
                return self._outcome(self._record() or r,error=str(exc))
