from pathlib import Path
import os,sys,subprocess,hashlib,struct,json,shutil,tempfile
import pefile
from PyInstaller.archive.readers import CArchiveReader
H=Path(__file__).resolve().parent;trial=H.parents[2]/sys.argv[1]; dest=trial/'portable'
tgt=trial/'packaging-audit';tgt.mkdir(exist_ok=True)
info=json.loads((trial/'inputs.json').read_text(encoding='utf8'));rows=[]
def check(name,value,detail=''):
 rows.append(dict(check=name,ok=bool(value),details=detail));(tgt/'checks.json').write_text(json.dumps(rows,ensure_ascii=False,indent=2),encoding='utf8');assert value,name
def sha(data):return hashlib.sha256(data).hexdigest()
exe=dest/'US6-MYLO.exe';r=CArchiveReader(str(exe));paths={k.replace('\\','/'):k for k in r.toc}
for n,v in info['compile_inputs_from_snapshot'].items():
 if n.startswith('desktop/') and n.endswith(('.py','.cmd')):continue
 check('embedded '+n,n in paths and sha(r.extract(paths[n]))==v)
check('no private signing key in trial archive',not any('private' in a.lower() and a.lower().endswith(('.pem','.key','.pfx')) for a in paths) and r.extract(paths['build/codex/m083/vectors/test-only.pem']).startswith(b'-----BEGIN PUBLIC KEY-----'))
name='node.exe/node.exe';nodebytes=r.extract(paths[name]);check('bundled Node matches prior R7',sha(nodebytes)==info['node_sha256'],sha(nodebytes))
node=tgt/'node-runtime-check.exe';node.write_bytes(nodebytes)
env=dict(os.environ,PATH=str(Path(os.environ['SystemRoot'])/'System32'),TEMP=str(trial/'tmp'),TMP=str(trial/'tmp'),LOCALAPPDATA=str(trial/'localappdata'),APPDATA=str(trial/'appdata'),USERPROFILE=str(trial/'home'))
vers=subprocess.check_output([str(node),'--version'],cwd=tgt,env=env,text=True).strip();check('extracted runtime starts on restricted PATH',vers==info['node_version'],vers);node.unlink()
pe=pefile.PE(str(exe));check('Windows GUI subsystem',pe.OPTIONAL_HEADER.Subsystem==2);ents={e.id:e for e in pe.DIRECTORY_ENTRY_RESOURCE.entries};check('embedded group icon',14 in ents and 3 in ents)
icon=(trial/'studio.ico').read_bytes();cnt=struct.unpack_from('<H',icon,4)[0];expected=set()
for i in range(cnt):
 size,off=struct.unpack_from('<II',icon,6+16*i+8);expected.add(sha(icon[off:off+size]))
actual=set()
for iid in ents[3].directory.entries:
 dt=iid.directory.entries[0].data.struct;actual.add(sha(pe.get_data(dt.OffsetToData,dt.Size)))
check('artwork in Win32 icon resources',expected<=actual, str(len(expected))+' sizes match')
for n in ('START_LOCAL.cmd','START_DEMO.cmd','CREATE_SHORTCUT.cmd','READ-ME.txt','US6-MYLO.exe'):check('bundle '+n,(dest/n).is_file())
check('no separate Node or Python in portable folder',not (dest/'node.exe').exists() and not (dest/'python.exe').exists())
(tgt/'archive-members.txt').write_text('\n'.join(sorted(paths)),encoding='utf8')
print('PASS',len(rows))