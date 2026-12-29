"""Explicit, one-item SD deletion via authenticated Studio and MYL1 v1.

The local library is not a mutation target. Real-device capability remains
disabled until firmware storage/recovery qualification. This is a host bridge,
not a new device-write grant.
"""
from base64 import b64encode
from contextlib import contextmanager
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import secrets
from tempfile import NamedTemporaryFile
from threading import RLock, Thread
from time import monotonic

from .gallery import LocalLibrary, MAX_BYTES, thumbnail
from .serial_camera import SerialCamera, READY
from .usb_link import CameraError

ACTIONS = frozenset(('delete_edit', 'delete_photo'))
JPEG = re.compile(r'MYLO_([0-9]{6})(?:_EDIT_([0-9]{4}))?\.JPG', re.ASCII)
FAILURES = {
    'STALE': 'Снимок изменился. Обновите список SD и проверьте его заново.',
    'WRONG_CARD': 'Карта SD сменилась. Обновите список.',
    'NOT_FOUND': 'Снимок не найден. Обновите список SD.',
    'CONFLICT': 'Есть конфликт версий снимка. На карте ничего не подтверждено.',
    'BUSY': 'Камера занята. Освободите её и обновите список.',
    'MSC_ACTIVE': 'Карта недоступна в этом режиме. Откройте «ПК по USB».',
    'EXPIRED': 'Время подтверждения вышло. Обновите список SD.',
    'RECOVERY_REQUIRED': 'Прошивка не разрешает удаление с SD в этом режиме.',
    'UPGRADE_REQUIRED': 'Эта прошивка не поддерживает удаление с SD.',
}


class SdError(Exception):
    def __init__(self, message, status=409):
        super().__init__(message)
        self.status = status


def exact_hex(value, size):
    return (isinstance(value, str) and len(value) == size and
            re.fullmatch('[0-9a-f]+', value) is not None and any(c != '0' for c in value))


def named(value, number, edit=False):
    match = JPEG.fullmatch(value) if isinstance(value, str) else None
    return bool(match and int(match[1]) == number and bool(match[2]) == edit
                and (not edit or int(match[2]) >= 1))


def action_set(value):
    if (not isinstance(value, list) or len(value) > 2 or
            any(not isinstance(action, str) or action not in ACTIONS for action in value) or
            len(set(value)) != len(value)):
        raise SdError('Камера вернула неизвестные операции с SD.')
    return frozenset(value)


def check_ack(response, info):
    """A positive terminal status must match the operation and carry its revision."""
    state = response.get('state')
    if (response.get('ok') is True and response.get('op_id') == info['op_id'] and
            state in ('DONE', 'ABORTED', 'READY', 'APPLYING')):
        generation = response.get('generation')
        if state in ('APPLYING', 'READY') or type(generation) is int and 0 <= generation <= 2**64-1:
            return state
    return 'UNKNOWN'


class SdDelete:
    def __init__(self, data_root):
        self.lock = RLock()
        self.list_catalog = None
        self.journal = Path(data_root) / 'sd-delete-pending.json'
        self.listing = self.selection = self.plan = None

    def _record(self):
        try:
            with self.journal.open('rb') as stream:
                buf = stream.read(8193)
            if len(buf) > 8192:
                raise ValueError('journal bound')
            record = json.loads(buf)
            if (not isinstance(record, dict) or set(record) != {
                    'ticket', 'source_id', 'op_id', 'digest', 'number', 'action', 'files', 'state'} or
                    any(not exact_hex(record[k], n) for k, n in (
                         ('ticket',32), ('source_id',32), ('op_id',32), ('digest',64))) or
                    type(record['number']) is not int or not 1 <= record['number'] <= 999999 or
                    record['action'] not in ACTIONS or record['state'] not in ('UNKNOWN','DONE','ABORTED') or
                    not isinstance(record['files'], list) or not 1 <= len(record['files']) <= 2 or
                    not all(named(name, record['number'], edit=('_EDIT_' in name))
                            for name in record['files'])):
                raise ValueError('journal shape')
            return record
        except FileNotFoundError:
            return None
        except (ValueError, TypeError, OSError, RecursionError) as exc:
            raise SdError('Не удалось прочитать журнал удаления. Удаление с SD заблокировано.',503) from exc

    def _save(self, record):
        # Record intent before any serial mutation. No USB token or image bytes on disk.
        tmp = None
        try:
            self.journal.parent.mkdir(parents=True, exist_ok=True)
            with NamedTemporaryFile(mode='w', encoding='utf-8', dir=self.journal.parent,
                                    prefix='.sd-delete-', delete=False) as stream:
                tmp = Path(stream.name)
                json.dump(record, stream, separators=(',', ':'))
                stream.flush()
                os.fsync(stream.fileno())
            os.replace(tmp, self.journal)
        except OSError as exc:
            if tmp is not None:
                try:
                    tmp.unlink(missing_ok=True)
                except OSError:
                    pass
            raise SdError('Не удалось записать журнал удаления.',503) from exc

    @staticmethod
    def _outcome(record):
        return {key:record[key] for key in ('ticket','number','action','files','state')}

    @contextmanager
    def _source(self, gallery):
        camera = getattr(gallery, 'source', None)
        if not isinstance(gallery, LocalLibrary) or not isinstance(camera, SerialCamera):
            raise SdError('Удаление доступно только на карте камеры в Studio по USB.',403)
        library = gallery.library
        if not library.operation_lock.acquire(blocking=False):
            raise SdError('Дождитесь завершения импорта фотографий.')
        try:
            with library.lock:
                if library.status_value.get('running'):
                    raise SdError('Дождитесь завершения импорта фотографий.')
            yield camera
        finally:
            library.operation_lock.release()

    @staticmethod
    def _caps(link):
        caps = link._request('photo_caps')
        if (caps.get('ok') is not True or caps.get('state') != 'READY' or
                type(caps.get('photo_mutations')) is not int or caps['photo_mutations'] != 1):
            code = caps.get('code')
            return None, code if isinstance(code, str) else None
        if not exact_hex(caps.get('source_id'), 32):
            raise SdError('Камера не подтвердила номер карты SD.')
        actions = action_set(caps.get('actions'))
        return (caps['source_id'], actions) if actions else None, None

    @staticmethod
    def _ok(response, state):
        if response.get('ok') is not True:
            raise SdError(FAILURES.get(response.get('code'), 'Камера отклонила операцию. Обновите список SD.'))
        if response.get('state') != state:
            raise SdError('Камера вернула неподтверждённый ответ. Обновите список SD.')
        return response

    def list(self, gallery, *, _batch=False):
        with self.lock:
            record = self._record()
            if record and record['state'] == 'UNKNOWN':
                return {'supported':False,'pending':self._outcome(record)}
            if self.plan and monotonic() < self.plan['expires']:
                raise SdError('Завершите или отмените текущее подтверждение.')
            self.plan = self.selection = self.listing = None
            try:
                with self._source(gallery) as camera, camera.sd_session() as (link,generation):
                    before = self._caps(link)[0] if _batch and link.stream.challenge == (b'Z',READY) else None
                    live = link.state()
                    if _batch and (live.get('sd') is False or live.get('truncated') or live.get('next') is not None):
                        raise SdError('Камера не подтвердила полный доступный каталог SD.')
                    if link.stream.challenge != (b'Z',READY):
                        return {'supported':False,'message':FAILURES['UPGRADE_REQUIRED']}
                    caps, detail = self._caps(link)
                    if not caps:
                        return {'supported':False,'message':FAILURES.get(detail,FAILURES['UPGRADE_REQUIRED'])}
                    if _batch and before != caps:
                        raise SdError('Карта SD или разрешения изменились при чтении каталога.')
                    source_id, actions = caps
                    self.list_catalog = gallery.library._snapshot_index(live)[0]
                    groups = {}
                    for item in live['photos']:
                        match = JPEG.fullmatch(item['name'])
                        if not match or not int(match[1]) or match[2] == '0000':
                            continue
                        number = int(match[1])
                        group = groups.setdefault(number, [])
                        group.append(item['name'])
                    groups = {n:tuple(sorted(names)) for n,names in groups.items()
                              if any(named(name,n) for name in names)}
                    ticket = secrets.token_hex(16)
                    self.listing = (ticket,camera,generation,source_id,actions,groups)
                    return {'supported':True, 'listing':ticket, 'items':[
                            {'number':n,'name':names[-1] if len(names)==2 else names[0]}
                            for n,names in sorted(groups.items(),reverse=True)]}
            except CameraError as exc:
                raise SdError('Подключите камеру, откройте «ПК по USB» и обновите список SD.',503) from exc

    def inspect(self, gallery, listing, number, *, _batch=False):
        if type(number) is not int or not 1 <= number <= 999999:
            raise ValueError('number')
        with self.lock, self._source(gallery) as camera:
            if (self.plan is not None or not self.listing or self.listing[0] != listing or
                    self.listing[1] is not camera or number not in self.listing[5]):
                raise SdError('Список SD устарел. Обновите его.')
            _,_,generation,card,actions,groups = self.listing
            self.selection = None
            try:
                with camera.sd_session(generation) as (link,_):
                    raw = self._ok(link._request('photo_inspect',source_id=card,number=number),'READY')
                    original, edit = raw.get('original_name'), raw.get('edit_name')
                    original_sha, edit_sha = raw.get('original_sha256'), raw.get('edit_sha256')
                    allowed = action_set(raw.get('actions')) & actions
                    if (raw.get('source_id') != card or type(raw.get('number')) is not int or raw['number'] != number or
                            not exact_hex(raw.get('mount_id'),32) or not exact_hex(raw.get('revision'),64) or
                            not named(original,number) or not exact_hex(original_sha,64) or
                            (edit is None and (edit_sha is not None or 'delete_edit' in allowed)) or
                            (edit is not None and (not named(edit,number,True) or not exact_hex(edit_sha,64))) or
                            any(name not in groups[number] for name in (original,edit) if name is not None)):
                        raise SdError('Файлы на карте изменились. Обновите список SD.')
                    previews = {}
                    for name,digest,size in ((original,original_sha,raw.get('original_size')),
                                             (edit,edit_sha,raw.get('edit_size'))):
                        if name is None:
                            if size is not None:
                                raise SdError('Камера не подтвердила размеры файлов.')
                            continue
                        if type(size) is not int or not 0 < size <= MAX_BYTES:
                            raise SdError('Камера не подтвердила размеры файлов.')
                        if not _batch:
                            data = link.photo(name)
                            if len(data) != size or sha256(data).hexdigest() != digest:
                                raise SdError('Файл сменился при просмотре. Обновите список SD.')
                            previews[name] = 'data:image/jpeg;base64,' + b64encode(thumbnail(data)).decode('ascii')
                    expected = tuple(sorted(name for name in (original, edit) if name))
                    complete = groups[number] == expected
                    allowed = frozenset(('delete_photo',)) if complete and 'delete_photo' in allowed else frozenset()
            except (CameraError, OSError, ValueError, KeyError, TypeError) as exc:
                raise SdError('Не удалось подтвердить снимок на карте. Обновите список SD.') from exc
            ticket = secrets.token_hex(16)
            target = {k:raw[k] for k in ('source_id','mount_id','number','original_sha256','revision')}
            # Never pretend a legacy group with extra JPEGs was fully deleted.
            self.selection = (ticket,camera,generation,target,allowed,original,edit,groups[number]) if allowed else None
            return {'selection':ticket,'original':original,'edit':edit,
                    **({'facts':{k:raw.get(k) for k in ('source_id','mount_id','revision','original_name','original_sha256','original_size','edit_name','edit_sha256','edit_size')}} if _batch else {}),
                    'actions':sorted(allowed),'previews':previews,'read_only':not allowed,
                    'message':None if allowed else ('Неоднозначная группа: дополнительные версии снимка. Только просмотр.'
                                                     if not complete else 'Камера не разрешает удалить снимок целиком. Только просмотр.')}

    def prepare(self, gallery, selection, action):
        if action != 'delete_photo':
            raise ValueError('action')
        with self.lock, self._source(gallery) as camera:
            record = self._record()
            if (record and record['state'] == 'UNKNOWN') or self.plan:
                raise SdError('Сначала завершите предыдущую операцию с картой.')
            if (not self.selection or self.selection[0] != selection or
                    self.selection[1] is not camera or action not in self.selection[4]):
                raise SdError('Снимок больше не выбран. Обновите список SD.')
            _,_,generation,target,_,original,edit,listed = self.selection
            self.selection = None
            files = [name for name in (original,edit) if name]
            preserved = [name for name in listed if name not in files]
            if preserved or tuple(sorted(files)) != listed:
                raise SdError('Неоднозначная группа. Удаление снимка целиком не подтверждено.')
            max_sidecars = 3
            try:
                with camera.sd_session(generation) as (link,_):
                    raw = self._ok(link._request('photo_prepare', **target, action=action),'READY')
                    credentials = (exact_hex(raw.get('op_id'),32) and exact_hex(raw.get('digest'),64)
                                   and exact_hex(raw.get('token'),32))
                    if (not credentials or type(raw.get('expires_in')) is not int or not 1 <= raw['expires_in'] <= 120 or
                            type(raw.get('delete_jpegs')) is not int or raw['delete_jpegs'] != len(files) or
                            type(raw.get('delete_sidecars')) is not int or not 0 <= raw['delete_sidecars'] <= max_sidecars or
                            raw.get('replace') is not False or type(raw.get('next_offset')) is not int or raw['next_offset'] != 0):
                        if credentials:
                            link._request('photo_abort',**{k:raw[k] for k in ('op_id','digest','token')})
                        raise SdError('Камера не подтвердила точный состав удаления.')
            except (CameraError, OSError, ValueError, KeyError, TypeError) as exc:
                raise SdError('Не удалось подготовить удаление. Команда удаления не отправлена.') from exc
            record = dict(ticket=secrets.token_hex(16), source_id=target['source_id'],
                          op_id=raw['op_id'], digest=raw['digest'], number=target['number'],
                          action=action, files=files, state='UNKNOWN')
            self.plan = dict(camera=camera, generation=generation, token=raw['token'],
                             expires=monotonic()+raw['expires_in'], record=record)
            return dict(ticket=record['ticket'], files=files, action=action, preserved=preserved[:5],
                        preserved_count=len(preserved),
                        delete_jpegs=raw['delete_jpegs'],delete_sidecars=raw['delete_sidecars'],
                        expires_in=raw['expires_in'])

    def commit(self, gallery, ticket, confirmed):
        if confirmed is not True:
            raise ValueError('confirmed')
        with self.lock:
            if isinstance(gallery,LocalLibrary):
                with gallery.library.lock:gallery.library.delete_sync = gallery.library.writeback_sync = None
            record = self._record()
            if record and record['ticket'] == ticket:
                # Never resend a commit, even after a duplicate loopback POST or restart.
                return self._outcome(record)
            plan = self.plan
            if (not plan or plan['record']['ticket'] != ticket or
                    monotonic() >= plan['expires'] or record and record['state'] == 'UNKNOWN'):
                raise SdError('Подтверждение устарело. Обновите список SD.')
            sent = False
            record = plan['record']

            def persist_before_write():
                nonlocal sent
                self._save(record)
                self.plan = self.listing = self.selection = None
                sent = True

            try:
                with self._source(gallery) as camera:
                    if plan['camera'] is not camera:
                        raise SdError('USB-сеанс изменился. Обновите список SD.')
                    with camera.sd_session(plan['generation']) as (link,_):
                        raw = link._request('photo_commit',op_id=record['op_id'],
                                            digest=record['digest'],token=plan['token'],confirmed=True,
                                            _before_write=persist_before_write)
                        state = check_ack(raw,record)
            except (SdError,CameraError,OSError,ValueError,KeyError,TypeError,RecursionError) as exc:
                if not sent:
                    # The local ticket must not keep blocking list after a known
                    # pre-wire rejection. A peer's unused plan cannot commit.
                    self.plan = self.listing = self.selection = None
                    if isinstance(exc,SdError):
                        raise
                    raise SdError('USB-сеанс изменился. Команда удаления не отправлена.') from exc
                state = 'UNKNOWN'
            if state in ('DONE','ABORTED'):
                try:
                    self._save(dict(record,state=state))
                    record = dict(record,state=state)
                except SdError:
                    pass  # Incomplete host journal: retain unresolved intent and reconcile.
            return self._outcome(record)

    def status(self, gallery, ticket):
        with self.lock:
            record = self._record()
            if not record or record['ticket'] != ticket:
                raise SdError('Нет такой операции. Обновите список SD.')
            if record['state'] != 'UNKNOWN':
                return self._outcome(record)
            observation = None
            with self._source(gallery) as camera:
                try:
                    with camera.sd_session() as (link,_):
                        raw = link._request('photo_status',source_id=record['source_id'],
                                            op_id=record['op_id'],digest=record['digest'])
                        state = check_ack(raw,record)
                        if raw.get('ok') is False and raw.get('code') == 'UNKNOWN_OP':
                            # Receipt may have expired. Show what a fresh, same-card
                            # catalogue reports, never infer a committed mutation.
                            caps,_ = self._caps(link)
                            if caps and caps[0] == record['source_id']:
                                photos = link.state()['photos']
                                current,_ = self._caps(link)
                                if current == caps:
                                    n = record['number']
                                    observation = sorted(item['name'] for item in photos if
                                                         named(item['name'],n) or named(item['name'],n,True))
                    if state in ('DONE','ABORTED'):
                        self._save(dict(record,state=state))
                        record = dict(record,state=state)
                except (SdError,CameraError,OSError,ValueError,KeyError,TypeError):
                    pass
            result = self._outcome(record)
            if observation is not None:
                result['observed_files'] = observation
            return result

    def abort(self, gallery, ticket):
        with self.lock, self._source(gallery) as camera:
            plan = self.plan
            if not plan or plan['record']['ticket'] != ticket or plan['camera'] is not camera:
                raise SdError('Подтверждение уже недоступно. Обновите список SD.')
            self.plan = self.listing = self.selection = None
            record = plan['record']
            try:
                with camera.sd_session(plan['generation']) as (link,_):
                    link._request('photo_abort',op_id=record['op_id'],digest=record['digest'],token=plan['token'])
            except (CameraError,OSError,ValueError):
                pass
            # No COMMIT was sent; the RAM-only remote plan cannot execute.
            return {'state':'ABORTED'}


class GalleryBatchDelete:
    """One explicit confirmation, sequential whole-shot receipts, no deferred SD writes."""
    LIMIT = 512

    def __init__(self, sd, data_root):
        self.sd = sd
        self.lock = RLock()
        self.journal = Path(data_root) / 'gallery-delete-batch.json'
        self.plan_value = None
        self.worker = None
        self.progress = None

    @staticmethod
    def _digest_file(path):
        with path.open('rb') as f:
            return __import__('hashlib').file_digest(f, 'sha256').hexdigest()

    @staticmethod
    def _managed_path(library, rel):
        pure = Path(rel)
        if pure.is_absolute() or '..' in pure.parts or len(pure.parts) != 3 or pure.parts[0] != 'photos':
            raise SdError('Путь локальной копии не подтверждён.')
        cur = library.root
        for part in pure.parts:
            cur = cur / part
            if cur.is_symlink() or getattr(cur, 'is_junction', lambda: False)():
                raise SdError('Ссылка вместо управляемой копии. Удаление недоступно.')
        resolved = library._safe_path(rel)
        if resolved != cur or resolved.is_dir():
            raise SdError('Путь локальной копии изменился.')
        if resolved.exists() and resolved.stat().st_nlink != 1:
            raise SdError('Общий файл или жёсткая ссылка; удаление недоступно.')
        return resolved

    @staticmethod
    def _fingerprint(item, active):
        return sha256(json.dumps([item,active],sort_keys=True,separators=(',',':'),ensure_ascii=False).encode()).hexdigest()

    @staticmethod
    def _refs(item):
        # Include every nested historical record, not only direct versions.
        refs = set()
        stack = [item]
        while stack:
            node = stack.pop()
            if isinstance(node, dict):
                for key, value in node.items():
                    if key in ('path','thumbnail') and isinstance(value,str):
                        refs.add(Path(value))
                    elif isinstance(value,(dict,list)):
                        stack.append(value)
            elif isinstance(node,list):
                stack.extend(node)
        return refs

    @staticmethod
    def _remote_groups(signature):
        groups={}
        for (name,digest,size),count in signature.items():
            match=JPEG.fullmatch(name.upper()) if isinstance(name,str) else None
            if match and int(match[1]):
                groups.setdefault(int(match[1]),[]).extend([(name,digest,size)]*count)
        return groups

    HISTORY_LIMIT = 128

    @classmethod
    def _version_members(cls, library, data, item, source):
        # Ownership is the registered source + shot number + explicit original
        # SHA, not a filename alone. Only the active edit is compared to SD.
        original=item.get('original');n=item.get('number')
        if (not exact_hex(source,32) or item.get('source_id')!=source or type(n) is not int or
                not 1<=n<=999999 or not original or
                any(item.get(k) for k in ('versions','conflicts','pending_conflicts','edit'))):
            raise SdError('Снимок имеет неподтверждённые или конфликтующие версии.')
        active=data['active'].get(library._pair_key(source,n),{})
        if active.get('original_sha256')!=original.get('sha256'):
            raise SdError('Версия оригинала не подтверждена.')
        edits=[r for r in [*item.get('edits',[]),item.get('local_edit')] if r]
        if len(edits)>cls.HISTORY_LIMIT+1:
            raise SdError('Слишком много обработок для безопасного удаления.')
        directory=Path('photos')/library._source_dir(source)
        members={}
        for r in [original,*edits]:
            edit=r is not original;digest=r.get('sha256');name=r.get('name');size=r.get('size')
            if (not exact_hex(digest,64) or not named(name,n,edit) or type(size) is not int or
                    not 0<size<=MAX_BYTES or r.get('source_id',source)!=source or
                    r.get('number',n)!=n or r.get('kind')!=('edit' if edit else 'original') or
                    (edit and (r.get('original_sha256')!=original['sha256'] or r.get('_unproven_edit_binding')))):
                raise SdError('Версия файла не привязана к этому снимку.')
            expected=(directory/f'{n:06}_{digest}.JPG').as_posix()
            local_edit=(directory/f'{n:06}_EDIT_{digest[:12]}.JPG').as_posix()
            rel=Path(r.get('path','')).as_posix()
            if rel!=expected and not(edit and rel==local_edit):
                raise SdError('Файл не является управляемой копией этого снимка.')
            if edit:
                member=dict(name=name,sha256=digest,size=size,original_sha256=original['sha256'])
                if digest in members and members[digest]!=member:
                    raise SdError('Противоречивые записи обработок.')
                members[digest]=member
        if len(members)>cls.HISTORY_LIMIT:
            raise SdError('Слишком много обработок для безопасного удаления.')
        active_digest=active.get('edit_sha256')
        if active_digest is not None and active_digest not in members:
            raise SdError('Активная обработка в индексе не подтверждена.')
        active_edit=members.get(active_digest)
        return original,edits,active,active_edit,[members[d] for d in sorted(members)]

    @classmethod
    def _selection_presence(cls,library,data,source,signature):
        groups=cls._remote_groups(signature); statuses={}
        for item in data['photos']:
            if item.get('source_id')!=source or not item.get('original'):continue
            original=item['original'];n=item['number']
            identity=library._photo_id(source,original['name'],original['sha256'])
            remote=groups.get(n,[])
            if not remote:
                statuses[identity]=('pc_only',n);continue
            try:
                original,_,_,edit,_=cls._version_members(library,data,item,source)
                local={(r['name'],r['sha256'],r['size']) for r in [original,edit] if r}
                # Legacy wire state carries name+size only. Full SHA and mount are checked again by inspect.
                valid=len(local)==len(remote) and all(sum(1 for rn,rd,rs in local if name==rn and size==rs and (digest is None or digest==rd))==1 for name,digest,size in remote)
            except (SdError,ValueError,TypeError,KeyError):valid=False
            statuses[identity]=('current' if valid else 'unavailable',n)
        return statuses

    def decorate_state(self,gallery,state):
        if not isinstance(gallery,LocalLibrary) or not state.get('delete_source'):return state
        library=gallery.library
        with library.lock:
            source=library.delete_source()
            if source!=state['delete_source'] or self.blocked():
                state['delete_source']=state['library']['delete_source']=None
                return state
            data=library._read();library._migrate_legacy_versions(data)
            statuses=self._selection_presence(library,data,source,library.delete_sync[4])
            for photo in state['photos']:
                if photo.get('kind')=='original':photo['batch_sd']=statuses.get(photo.get('id'),('unavailable',None))[0]
            return state

    def _assert_unshared(self,library,data,owner,files):
        refs=set(map(Path,files));targets={self._managed_path(library,rel) for rel in files}
        for other in data['photos']:
            if other is owner:continue
            other_refs=self._refs(other)
            if other_refs&refs:
                raise SdError('Файл связан с другим снимком. Удаление запрещено.')
            # Catch path aliases outside the canonical record spelling as well.
            if any((library.root/ref).resolve() in targets for ref in other_refs):
                raise SdError('Путь-алиас связан с другим снимком.')

    def _local_plan(self, library, data, item, source):
        n=item['number'];original,edits,active,edit,members=self._version_members(library,data,item,source)
        files = {}
        def add(rel, digest=None, size=None):
            path = self._managed_path(library,rel)
            if not path.is_file() or path.stat().st_size <= 0 or path.stat().st_size > MAX_BYTES:
                raise SdError('Локальный файл не найден или повреждён.')
            actual = self._digest_file(path)
            if digest is not None and (digest != actual or size != path.stat().st_size):
                raise SdError('Локальная копия не совпадает с индексом.')
            files[rel] = dict(path=rel,sha=actual,size=path.stat().st_size)
        for r in [original,*edits]:
            rel=Path(r['path']).as_posix();add(rel,r['sha256'],r['size'])
            thumb=r.get('thumbnail')
            if thumb is not None:
                expected_thumb=Path(rel).with_name(Path(rel).stem+'_THUMB.JPG').as_posix()
                if r is not original or Path(thumb).as_posix()!=expected_thumb:
                    raise SdError('Миниатюра не принадлежит снимку.')
                add(expected_thumb)
        self._assert_unshared(library,data,item,files)
        group=dict(number=n,source=source,fingerprint=self._fingerprint(item,active),files=list(files.values()),
                   original_name=original['name'],original_sha256=original['sha256'],original_size=original['size'],
                   edit_name=edit['name'] if edit else None,edit_sha256=edit['sha256'] if edit else None,
                   edit_size=edit['size'] if edit else None)
        # Keep old receipts byte-compatible for the single active edit case.
        # Historical records require their own exact digest/size allowlist.
        if len(members)>int(edit is not None):group['managed_edits']=members
        self._validate_local_receipt(group,[n])
        return group

    def _remove_local(self, library, group):
        # Index first, then unlink only exact verified canonical managed files.
        # A durable SD receipt makes this idempotent even after an interrupted unlink.
        self._validate_local_receipt(group,[group['number']])
        with library.operation_lock, library.lock:
            data = library._read(); library._migrate_legacy_versions(data)
            matches = [x for x in data['photos'] if x['source_id']==group['source'] and x['number']==group['number']]
            if len(matches)>1:raise SdError('Неоднозначная локальная группа.')
            files = {f['path']:f for f in group['files']}
            if len(files)!=len(group['files']) or not files:raise SdError('Неоднозначная квитанция.')
            if matches:
                observed = self._local_plan(library,data,matches[0],group['source'])
                if observed != group:raise SdError('Локальная копия изменена после подтверждения.')
            self._assert_unshared(library,data,matches[0] if matches else None,files)
            for rel,f in files.items():
                path=self._managed_path(library,rel)
                if path.exists() and (not path.is_file() or path.stat().st_size!=f['size'] or self._digest_file(path)!=f['sha']):
                    raise SdError('Локальный файл изменён. Удаление остановлено.')
                if matches and not path.exists():raise SdError('Локальный файл отсутствует.')
            if matches:
                data['photos'].remove(matches[0]);data['active'].pop(library._pair_key(group['source'],group['number']),None)
                data.get('sync',{}).pop(group['source'],None)
                library._save(data)
            for rel,f in files.items():
                path=self._managed_path(library,rel)
                if path.exists():
                    if path.stat().st_size!=f['size'] or self._digest_file(path)!=f['sha']:
                        raise SdError('Локальный файл изменён после удаления записи.')
                    path.unlink()

    @staticmethod
    def _match(local,facts):
        fields=('original_name','original_sha256','original_size','edit_name','edit_sha256','edit_size')
        if facts['source_id']!=local['source'] or any(local[k]!=facts[k] for k in fields):
            raise SdError('Снимок на SD не совпадает с локальной копией. Обновите данные.')

    def _save(self, record):
        temp=None
        try:
            self.journal.parent.mkdir(parents=True,exist_ok=True)
            with NamedTemporaryFile('w',encoding='utf8',dir=self.journal.parent,prefix='.gallery-delete-',delete=False) as f:
                temp=Path(f.name);json.dump(record,f,separators=(',',':'));f.flush();os.fsync(f.fileno())
            os.replace(temp,self.journal)
            self.progress=self._public(record)
        except OSError as exc:
            if temp is not None:
                try:temp.unlink(missing_ok=True)
                except OSError:pass
            raise SdError('Не удалось записать квитанцию batch удаления.',503) from exc

    @classmethod
    def _validate_local_receipt(cls,group,allowed_numbers):
        old_fields={'number','source','fingerprint','files','original_name','original_sha256','original_size','edit_name','edit_sha256','edit_size'}
        if (not isinstance(group,dict) or set(group) not in (old_fields,old_fields|{'managed_edits'}) or
                type(group['number']) is not int or not 1<=group['number']<=999999 or group['number'] not in allowed_numbers or not exact_hex(group['source'],32) or
                not exact_hex(group['fingerprint'],64) or not exact_hex(group['original_sha256'],64) or not isinstance(group['files'],list) or not 1<=len(group['files'])<=2+2*cls.HISTORY_LIMIT):raise ValueError('group')
        n=group['number'];od=group['original_sha256'];ed=group['edit_sha256'];osize=group['original_size']
        if not named(group['original_name'],n) or type(osize) is not int or not 0<osize<=MAX_BYTES:raise ValueError('original')
        if ed is not None and (not exact_hex(ed,64) or not named(group['edit_name'],n,True) or type(group['edit_size']) is not int or not 0<group['edit_size']<=MAX_BYTES):raise ValueError('edit')
        if ed is None and (group['edit_name'] is not None or group['edit_size'] is not None):raise ValueError('edit')
        active=dict(name=group['edit_name'],sha256=ed,size=group['edit_size'],original_sha256=od) if ed else None
        edits=group.get('managed_edits',[active] if active else [])
        if (not isinstance(edits,list) or len(edits)>cls.HISTORY_LIMIT or
                ('managed_edits' in group and len(edits)<=int(active is not None)) or
                (active and active not in edits)):raise ValueError('managed_edits')
        canonical={f'{n:06}_{od}.JPG':(od,osize),f'{n:06}_{od}_THUMB.JPG':None};member_hashes=set()
        for edit in edits:
            if (not isinstance(edit,dict) or set(edit)!={'name','sha256','size','original_sha256'} or
                    not exact_hex(edit['sha256'],64) or not named(edit['name'],n,True) or
                    type(edit['size']) is not int or not 0<edit['size']<=MAX_BYTES or
                    edit['original_sha256']!=od or edit['sha256'] in member_hashes):raise ValueError('edit member')
            digest=edit['sha256'];member_hashes.add(digest);identity=(digest,edit['size'])
            for name in (f'{n:06}_{digest}.JPG',f'{n:06}_EDIT_{digest[:12]}.JPG'):
                if name in canonical and canonical[name]!=identity:raise ValueError('alias')
                canonical[name]=identity
        seen=set();present=set();dir_name=sha256(group['source'].encode()).hexdigest()[:24]
        for f in group['files']:
            if (not isinstance(f,dict) or set(f)!={'path','sha','size'} or not isinstance(f['path'],str) or not exact_hex(f['sha'],64) or type(f['size']) is not int or not 0<f['size']<=MAX_BYTES):raise ValueError('file')
            rel=Path(f['path'])
            if (len(rel.parts)!=3 or rel.parts[:2]!=('photos',dir_name) or rel in seen or
                    rel.name not in canonical or canonical[rel.name] is not None and canonical[rel.name]!=(f['sha'],f['size'])):raise ValueError('path')
            seen.add(rel)
            if canonical[rel.name] is not None:present.add(f['sha'])
        if Path('photos')/dir_name/f'{n:06}_{od}.JPG' not in seen or not member_hashes<=present:raise ValueError('missing member')

    def _record(self):
        try:
            with self.journal.open('rb') as f:raw=f.read(1048577)
        except FileNotFoundError:return None
        try:
            record=json.loads(raw)
            if (len(raw)>1048576 or not isinstance(record,dict) or set(record)!={'ticket','root','state','done','remaining','current','error'} or
                    not exact_hex(record['ticket'],32) or not isinstance(record['root'],str) or
                    record['state'] not in ('RUNNING','STOPPED','DONE','SD_PENDING','LOCAL_PENDING') or
                    (record['error'] is not None and not isinstance(record['error'],str)) or
                    any(not isinstance(record[x],list) or len(record[x])>self.LIMIT or any(type(n) is not int or not 1<=n<=999999 for n in record[x]) for x in ('done','remaining')) or
                    len(set(record['done']+record['remaining']))!=len(record['done']+record['remaining'])):
                raise ValueError('record')
            current=record['current']
            if current is not None:
                if not isinstance(current,dict) or set(current)!={'sd_ticket','local'} or not exact_hex(current['sd_ticket'],32):raise ValueError('receipt')
                self._validate_local_receipt(current['local'],record['remaining'])
            if record['state'] in ('SD_PENDING','LOCAL_PENDING') and current is None:raise ValueError('pending')
            if current is not None and record['state'] not in ('SD_PENDING','LOCAL_PENDING'):raise ValueError('state')
            return record
        except (ValueError,TypeError,KeyError,RecursionError) as exc:raise SdError('Квитанция batch повреждена; удаление заблокировано.',503) from exc

    @staticmethod
    def _public(record):
        return dict(ticket=record['ticket'],state=record['state'],done=list(record['done']),remaining=list(record['remaining']),error=record['error'])

    def blocked(self):
        return bool(self.worker and self.worker.is_alive()) or bool((r:=self._record()) and r['current'] is not None)

    def status(self, gallery):
        if self.worker and self.worker.is_alive():return dict(self.progress or {},state='RUNNING',error=None)
        rec=self._record()
        if not rec:return dict(state='IDLE',done=[],remaining=[])
        if rec['state']=='RUNNING':return dict(self._public(rec),state='STOPPED',error='Сеанс прерван. Повторите актуализацию; SD операции не будут повторены.')
        return self._public(rec)

    def plan(self, gallery, ids):
        if not isinstance(ids,list) or not 1<=len(ids)<=self.LIMIT or any(not exact_hex(x,64) for x in ids) or len(set(ids))!=len(ids):raise ValueError('ids')
        with self.lock,self.sd.lock,self.sd._source(gallery) as camera:
            if self.blocked():raise SdError('Сначала завершите предыдущую квитанцию.')
            library=gallery.library;source=library.delete_source()
            if source is None:raise SdError('Сначала полностью обновите данные этой карты по USB.')
            proof=library.delete_sync
            if library.has_pending_sync():raise SdError('Сначала завершите текущую синхронизацию.')
            data=library._read();library._migrate_legacy_versions(data)
            candidates={library._photo_id(x['source_id'],x['original']['name'],x['original']['sha256']):x for x in data['photos'] if x.get('original') and x['source_id']==source}
            statuses=self._selection_presence(library,data,source,proof[4])
            if any(x not in candidates for x in ids):raise SdError('Выбраны снимки другой или неизвестной карты.')
            only_pc=[str(statuses[x][1]) for x in ids if statuses[x][0]=='pc_only']
            if only_pc:raise SdError('Снимки № '+', '.join(only_pc)+' есть только на ПК. Снимите отметки. Ничего не удалено.')
            if any(statuses[x][0]!='current' for x in ids):raise SdError('Отмечены неоднозначные или неактуальные снимки. Снимите отметки. Ничего не удалено.')
            try:
                local=sorted((self._local_plan(library,data,candidates[i],source) for i in ids),key=lambda x:x['number'])
                result=self.sd.list(gallery,_batch=True)
                if not result.get('supported') or self.sd.listing[3]!=source or self.sd.listing[2]!=proof[2] or self.sd.list_catalog!=proof[4]:
                    raise SdError('Каталог SD изменился. Полностью обновите данные.')
                chosen=[];mount=None
                for item in local:
                    inspection=self.sd.inspect(gallery,result['listing'],item['number'],_batch=True)
                    if 'delete_photo' not in inspection['actions']:raise SdError('Неоднозначный снимок на SD. Удаление недоступно.')
                    facts=inspection['facts'];self._match(item,facts)
                    if mount is None:mount=facts['mount_id']
                    if facts['mount_id']!=mount:raise SdError('Карта изменилась во время проверки.')
                    chosen.append(dict(local=item,facts=facts))
                if library.delete_sync is not proof:raise SdError('Состояние библиотеки изменилось.')
                ticket=secrets.token_hex(16)
                self.plan_value=dict(ticket=ticket,proof=proof,root=str(library.root),source=source,groups=chosen,
                                     expires=monotonic()+120,catalog=self.sd.list_catalog.copy(),camera=camera)
                return dict(ticket=ticket,groups=[dict(number=x['local']['number'],sd=[v for v in (x['facts']['original_name'],x['facts']['edit_name']) if v],pc=len(x['local']['files'])) for x in chosen],expires_in=120)
            except Exception:
                library.delete_sync=None;self.plan_value=None;raise
            finally:self.sd.selection=self.sd.listing=None

    def cancel(self,gallery,ticket):
        with self.lock:
            if self.plan_value and self.plan_value['ticket']==ticket:self.plan_value=None
            return dict(state='STOPPED')

    def commit(self,gallery,ticket,confirmed):
        if confirmed is not True:raise ValueError('confirmed')
        with self.lock:
            plan=self.plan_value
            if self.blocked() or not plan or plan['ticket']!=ticket or monotonic()>=plan['expires']:
                raise SdError('Подтверждение устарело; обновите данные.')
            self.plan_value=None
            if gallery.library.delete_sync is not plan['proof'] or gallery.library.delete_source()!=plan['source']:
                raise SdError('Состояние карты изменилось. Обновите данные.')
            record=dict(ticket=ticket,root=plan['root'],state='RUNNING',done=[],remaining=[x['local']['number'] for x in plan['groups']],current=None,error=None)
            self._save(record)
            initial=self._public(record)
            self.worker=Thread(target=self._execute,args=(gallery,plan,record),daemon=True);self.worker.start()
            return initial

    def _execute(self,gallery,plan,record):
        library=gallery.library
        try:
            with self.sd.lock,self.sd._source(gallery) as camera:
                if camera is not plan['camera'] or library.delete_sync is not plan['proof'] or library.delete_source()!=plan['source']:
                    raise SdError('Карта или сеанс изменились. Обновите данные.')
                library.delete_sync=library.writeback_sync=None
                expected=plan['catalog'].copy()
                for index,g in enumerate(plan['groups']):
                    item,facts=g['local'],g['facts']
                    data=library._read();library._migrate_legacy_versions(data)
                    matches=[x for x in data['photos'] if x['source_id']==item['source'] and x['number']==item['number']]
                    if len(matches)!=1 or self._local_plan(library,data,matches[0],item['source'])!=item:
                        raise SdError('Локальный снимок изменился после подтверждения.')
                    listed=self.sd.list(gallery,_batch=True)
                    if not listed.get('supported') or self.sd.listing[2]!=plan['proof'][2] or self.sd.listing[3]!=plan['source'] or self.sd.list_catalog!=expected:
                        raise SdError('Каталог SD изменился; дальнейшее удаление остановлено.')
                    checked=self.sd.inspect(gallery,listed['listing'],item['number'],_batch=True)
                    now=checked['facts'];self._match(item,now)
                    if ('delete_photo' not in checked['actions'] or now['mount_id']!=facts['mount_id'] or
                            (index==0 and now['revision']!=facts['revision'])):
                        raise SdError('Снимок или раздел SD изменился; batch остановлен.')
                    prepared=self.sd.prepare(gallery,checked['selection'],'delete_photo')
                    current=dict(sd_ticket=prepared['ticket'],local=item)
                    record.update(state='SD_PENDING',current=current,error=None)
                    try:self._save(record)
                    except Exception:
                        self.sd.abort(gallery,prepared['ticket']);record.update(state='STOPPED',current=None);raise
                    try:outcome=self.sd.commit(gallery,prepared['ticket'],True)
                    except SdError:
                        # Commit's explicit pre-wire rejection sends no mutation.
                        record.update(state='STOPPED',current=None);raise
                    if outcome['state']=='ABORTED':
                        record.update(state='STOPPED',current=None);raise SdError('Камера отменила удаление снимка.')
                    if outcome['state']!='DONE':raise SdError('Нет подтверждения SD. Остальные снимки не затронуты.')
                    record['state']='LOCAL_PENDING'; self._save(record)
                    self._remove_local(library,item)
                    record['done'].append(item['number']);record['remaining'].remove(item['number'])
                    record.update(state='RUNNING',current=None,error=None);self._save(record)
                    names=set(prepared['files'])
                    expected=type(expected)({k:v for k,v in expected.items() if k[0] not in names})
                record.update(state='DONE',error=None);self._save(record)
        except Exception as exc:
            if record['current'] is None:record['state']='STOPPED'
            record['error']=str(exc)
            try:self._save(record)
            except SdError:self.progress=dict(self._public(record),error='Не удалось сохранить результат; проверьте квитанцию.')
        finally:library.delete_sync=library.writeback_sync=None;self.sd.selection=self.sd.listing=None

    def _matching(self,record):
        pending=self.sd._record();current=record['current'];item=current['local']
        if (not pending or pending['ticket']!=current['sd_ticket'] or pending['source_id']!=item['source'] or pending['number']!=item['number'] or pending['action']!='delete_photo'):
            raise SdError('Нет соответствующей квитанции карты. Локальные файлы не затронуты.')
        return pending

    def check(self,gallery,ticket):
        with self.lock,self.sd.lock:
            rec=self._record()
            if self.worker and self.worker.is_alive() or not rec or rec['ticket']!=ticket or rec['state'] not in ('SD_PENDING','LOCAL_PENDING'):
                raise SdError('Нет ожидающего подтверждения batch.')
            pending=self._matching(rec)
            result=self.sd.status(gallery,pending['ticket'])
            if result['state']=='DONE':rec.update(state='LOCAL_PENDING',error=None)
            elif result['state']=='ABORTED':rec.update(state='STOPPED',current=None,error='Удаление на SD отменено; локальная копия сохранена.')
            self._save(rec);return self._public(rec)

    def resume_local(self,gallery,ticket,confirmed):
        if confirmed is not True:raise ValueError('confirmed')
        with self.lock,self.sd.lock,gallery.library.operation_lock:
            rec=self._record()
            if self.worker and self.worker.is_alive() or not rec or rec['ticket']!=ticket or rec['state']!='LOCAL_PENDING' or rec['root']!=str(gallery.library.root):
                raise SdError('Нужна соответствующая локальная библиотека и подтверждение SD.')
            if self._matching(rec)['state']!='DONE':raise SdError('SD ещё не подтвердила удаление.')
            item=rec['current']['local'];self._remove_local(gallery.library,item)
            rec['done'].append(item['number']);rec['remaining'].remove(item['number'])
            rec.update(state='STOPPED' if rec['remaining'] else 'DONE',current=None,error='Остальные снимки не затронуты; обновите данные.' if rec['remaining'] else None)
            self._save(rec);return self._public(rec)


class ExternalDeleteReconcile:
    """Explicit full-import absence reconciliation, with a separate local-only receipt.

    No device API here. Caller must hold a fresh same-session final catalogue fence.
    A pending receipt is never resumed passively or on another card.
    """
    def __init__(self, library):
        self.library=library
        self.local=GalleryBatchDelete(None,library.root)
        self.journal=library.root/'library-external-delete.json'

    @staticmethod
    def _catalog_digest(signature):
        rows=sorted((name,digest or '',size,count) for (name,digest,size),count in signature.items())
        return sha256(json.dumps(rows,separators=(',',':')).encode()).hexdigest()

    def _record(self):
        try:
            with self.journal.open('rb') as f:raw=f.read(1048577)
        except FileNotFoundError:return None
        try:
            rec=json.loads(raw)
            if (len(raw)>1048576 or not isinstance(rec,dict) or set(rec)!={'version','source','root','operation','catalog','state','group'} or
                    rec['version']!=1 or not exact_hex(rec['source'],32) or not exact_hex(rec['operation'],32) or
                    not exact_hex(rec['catalog'],64) or rec['root']!=str(self.library.root) or rec['state'] not in ('LOCAL_PENDING','DONE')):
                raise ValueError('record')
            group=rec['group']
            if group['source']!=rec['source']:raise ValueError('source')
            self.local._validate_local_receipt(group,[group['number']])
            return rec
        except (ValueError,TypeError,KeyError,RecursionError) as exc:
            raise SdError('Квитанция сверки локальной библиотеки повреждена; удаление остановлено.',503) from exc

    def _save(self,rec):
        temp=None
        try:
            with NamedTemporaryFile('w',encoding='utf8',dir=self.journal.parent,prefix='.external-delete-',delete=False) as f:
                temp=Path(f.name);json.dump(rec,f,separators=(',',':'));f.flush();os.fsync(f.fileno())
            os.replace(temp,self.journal)
        except OSError as exc:
            if temp is not None:
                try:temp.unlink(missing_ok=True)
                except OSError:pass
            raise SdError('Не удалось записать квитанцию локального удаления.',503) from exc

    @staticmethod
    def _prior_observed(item):
        observed=item.get('last_observed');original=item.get('original') or {};n=item['number']
        if not isinstance(observed,dict) or observed.get('original_sha256')!=original.get('sha256') or not isinstance(observed.get('members'),list) or not 1<=len(observed['members'])<=2:
            raise SdError('Нет точного доказательства прежнего импорта.')
        records=[original,*item.get('edits',[])]
        if item.get('local_edit'):records.append(item['local_edit'])
        known={(r.get('name'),r.get('sha256'),r.get('size')) for r in records}
        members=observed['members']
        if any(not isinstance(m,list) or len(m)!=3 or not exact_hex(m[1],64) or type(m[2]) is not int or not 0<m[2]<=MAX_BYTES or tuple(m) not in known for m in members):
            raise SdError('Прежняя группа не совпадает с локальным индексом.')
        bases=[m for m in members if named(m[0],n)]
        edits=[m for m in members if named(m[0],n,True)]
        if (len(bases)!=1 or tuple(bases[0])!=(original['name'],original['sha256'],original['size']) or len(bases)+len(edits)!=len(members) or
                not isinstance(observed.get('edits'),list) or set(observed['edits'])!={m[1] for m in edits}):
            raise SdError('Прежняя группа на SD неоднозначна.')

    def prepare(self,source,signature):
        data=self.library._read();self.library._migrate_legacy_versions(data)
        remote=self.local._remote_groups(signature);plans=[];retained=[]
        pending=self._record()
        if pending and pending['state']=='LOCAL_PENDING':
            n=pending['group']['number']
            if pending['source']!=source or n in remote:
                return [],[dict(number=n,reason='Незавершённая локальная квитанция относится к другой или вновь присутствующей группе.')]
            plans.append(pending['group'])
        planned={g['number'] for g in plans}
        seen=set()
        for item in data['photos']:
            if item.get('source_id')!=source or item['number'] in remote or item['number'] in planned:continue
            n=item['number']
            if n in seen or sum(x['source_id']==source and x['number']==n for x in data['photos'])!=1:
                if n not in seen:retained.append(dict(number=n,reason='Неоднозначная локальная группа.'))
                seen.add(n);continue
            seen.add(n)
            try:
                self._prior_observed(item)
                plan=self.local._local_plan(self.library,data,item,source)
                self.local._validate_local_receipt(plan,[n])
                plans.append(plan)
            except (SdError,ValueError,TypeError,KeyError,OSError) as exc:
                retained.append(dict(number=n,reason=str(exc)))
        return plans,retained

    def apply(self,source,signature,operation,plans,on_done):
        catalog=self._catalog_digest(signature);remote=self.local._remote_groups(signature)
        for group in plans:
            if group['source']!=source or group['number'] in remote:
                raise SdError('Локальные данные не соответствуют подтверждённому отсутствию группы.')
            # Every journal is an explicit local absence receipt, never an SD write/ACK.
            record=dict(version=1,source=source,root=str(self.library.root),operation=operation,catalog=catalog,state='LOCAL_PENDING',group=group)
            self._save(record)
            self.local._remove_local(self.library,group)
            self._save(dict(record,state='DONE'))
            on_done(group['number'])
