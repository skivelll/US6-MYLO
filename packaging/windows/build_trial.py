"""Cam 7 packaging-only recipe. Run with the existing desktop-pack Python -B."""
from pathlib import Path
import os, sys, shutil, hashlib, subprocess, json, time, argparse, importlib.metadata as md, platform
from PIL import Image,ImageDraw
H=Path(__file__).resolve().parent
repo=next(p for p in H.parents if (p/'docs/COORDINATION.md').is_file())
parser=argparse.ArgumentParser();parser.add_argument('--run',default='trial-01');parser.add_argument('--source',type=Path);parser.add_argument('--manifest',type=Path);parser.add_argument('--manifest-sha')
parser.add_argument('--inventory-only',action='store_true');pr=parser.parse_args()
assert pr.run.isascii() and pr.run.replace('-','').isalnum() and len(pr.run)<32
if not __debug__ or not all((pr.source,pr.manifest,pr.manifest_sha)):
 raise SystemExit('Use normal Python and supply the reviewed source, manifest and SHA')
source=pr.source.resolve();manifest=pr.manifest.resolve()
R7=repo/'build/opencode-usb/m08-r7/freeze/build-inputs.json';verdict=repo/'build/opencode-review/cam5-integration-followup-2-2026-12-23/VERDICT.md'
node=repo/'build/opencode-usb/m08-r2/runtime/node.exe'
def sha(p):
 with open(p,'rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
expected=pr.manifest_sha
assert sha(manifest)==expected.lower()
assert sha(R7)=='a7033d0ed4d30a54f00820faf559e644a2130f7f2cdba59a59d7738e0e33b81d'
assert sha(verdict)=='d15de983e56a4e0bd6c1d0d931266e3ae01706351d0bf21d23dea4d504024052'
r7=json.loads(R7.read_text(encoding='utf-8-sig'))
assert sha(node)==r7['dependency_sha256']['build/opencode-usb/m08-r2/runtime/node.exe']
hashes={}
for line in manifest.read_text(encoding='utf-8-sig').splitlines():
 if not line.strip():continue
 s,n=line.split(None,1);n=n.strip().lstrip('*').replace('\\','/');f=(source/n).resolve()
 assert f.is_relative_to(source) and n not in hashes and sha(f)==s.lower(),n
 hashes[n]=s.lower()
desktop=['desktop/'+n for n in ('__init__.py','app.py','gallery.py','m08_service.py','usb_link.py','serial_camera.py','virtual_catalog.py','CREATE_SHORTCUT.cmd')]
data=['web/'+n for n in ('index.html','app.js','style.css','splash.js','sounds.js')]+['desktop/m08_host.cjs','desktop/m08_runner.cjs','tools/m08_package.cjs','docs/contracts/M08-manifest.schema.json','simulator/m08_ota.cjs','build/codex/m083/vectors/vectors.json','build/codex/m083/vectors/test-only.pem','build/codex/m083/vectors/valid.mylo-fw','diagnostics/pc_adapter.py','diagnostics/pc-package/runner.py','diagnostics/pc-package/fixtures/synthetic_catalog.json','diagnostics/core/DIAGNOSTIC-SCHEMA.json']+['diagnostics/pc-package/static/debugging-pc.'+ext for ext in ('js','css','html')]+['diagnostics/core/'+n for n in ('adapters.py','diagnostic_core.py','schema_validation.py')]
data += ['desktop/package-inspector.cjs','desktop/m08_inspect.cjs']
data += ['web/mobile-next/'+n for n in ('mobile-next.html','mobile-next.css','mobile-next.js','mobile-next-adapter.js')]
assert hashes['desktop/serial_camera.py']=='276927ef5a08ac3130e04485b0025f4c83f9564412e117ab947d55bd99f18077'
launchers=['packaging/windows/'+n for n in ('START_LOCAL.cmd','START_DEMO.cmd','CREATE_SHORTCUT.cmd')]
assert set(hashes)=={f.relative_to(source).as_posix() for f in source.rglob('*') if f.is_file()}
assert source==H.parents[1] and sha(Path(__file__))==hashes['packaging/windows/build_trial.py']
assert set(desktop+data+launchers)<=hashes.keys()
if pr.inventory_only:
 print('PASS',len(hashes),'source files;',len(desktop),'desktop;',len(data),'resources;',len(launchers),'launchers; USB, R7, Node, verdict SHA OK')
 sys.exit(0)
run=H.parents[2]/pr.run; run.mkdir(exist_ok=False)
dist=run/'portable'; dest=run/'stage';logs=run/'logs'; logs.mkdir()
for name in ['tmp','appdata','localappdata','config','home','work','spec','portable','stage']:(run/name).mkdir()
env=dict(os.environ,PYTHONDONTWRITEBYTECODE='1',PYTHONNOUSERSITE='1',PIP_NO_INDEX='1',TMP=str(run/'tmp'),TEMP=str(run/'tmp'),APPDATA=str(run/'appdata'),LOCALAPPDATA=str(run/'localappdata'),PYINSTALLER_CONFIG_DIR=str(run/'config'),USERPROFILE=str(run/'home'))
for name in desktop+data:
 assert name in hashes,name
 target=dest/name;target.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(source/name,target);assert sha(target)==hashes[name]
assert (dest/'build/codex/m083/vectors/test-only.pem').read_text().startswith('-----BEGIN PUBLIC KEY-----')
icon=run/'studio.ico';im=Image.new('RGBA',(128,128),(28,38,53,255));d=ImageDraw.Draw(im);d.rounded_rectangle((12,43,116,105),14,fill=(139,225,199));d.rounded_rectangle((27,31,60,55),6,fill=(139,225,199));d.ellipse((45,49,94,98),fill=(28,38,53));d.ellipse((55,59,84,88),fill=(122,179,255));im.save(icon,format='ICO',sizes=[(16,16),(24,24),(32,32),(48,48),(64,64),(128,128)])
entry=dest/'pack_entry.py'
entry.write_text("import runpy\nimport desktop.app\nif __name__ == '__main__':\n    runpy.run_module('desktop.app', run_name='__main__', alter_sys=True)\n",encoding='utf8')
cmd=[sys.executable,'-B','-m','PyInstaller','--noconfirm','--onefile','--windowed','--noupx','--name','US6-MYLO','--icon',str(icon),'--paths',str(dest),'--distpath',str(dist),'--workpath',str(run/'work'),'--specpath',str(run/'spec')]
for n in data:cmd+=['--add-data',str(dest/n)+':'+str(Path(n).parent)]
cmd+=['--add-binary',str(node)+':node.exe',str(entry)]
info={'snapshot':str(source),'manifest':str(manifest),'manifest_sha256':sha(manifest),'verified_manifest_entries':len(hashes),'accepted_pc_verdict_reference':str(verdict),'verdict_sha256':sha(verdict),'r7_record_sha256':sha(R7),'compile_inputs_from_snapshot':{n:hashes[n] for n in desktop+data},'node':str(node),'node_sha256':sha(node),'node_version':subprocess.check_output([str(node),'--version'],cwd=run,env=env,text=True).strip(),'python':sys.executable,'python_version':platform.python_version(),'dependencies':{n:md.version(n) for n in ('PyInstaller','Pillow','pyserial','pyinstaller-hooks-contrib')},'exe_free_disk_bytes':shutil.disk_usage(run).free,'args':cmd,'cam2_used':True}
(run/'inputs.json').write_text(json.dumps(info,ensure_ascii=False,indent=2),encoding='utf8')
with open(logs/'build.log','wb') as log:
 r=subprocess.run(cmd,cwd=dest,env=env,stdout=log,stderr=subprocess.STDOUT)
if r.returncode:raise SystemExit(r.returncode)
for name in ('START_LOCAL.cmd','START_DEMO.cmd','CREATE_SHORTCUT.cmd'):
 rel='packaging/windows/'+name
 assert sha(source/rel)==hashes[rel]
 shutil.copyfile(source/rel,dist/name)
(dist/'READ-ME.txt').write_text('US6:MYLO Studio | Cam 7 PC-only trial (not a release)\nSTART_LOCAL.cmd: local library. START_DEMO.cmd: sample photos. Do not start the EXE without a mode in this hardware-free trial. CREATE_SHORTCUT.cmd writes links beside the EXE. The Editor shortcut uses --local. The other shortcut is for camera mode: not covered. The default OS browser must support the local Studio UI. No external Python/Node or installation required.\n',encoding='utf-8')
(run/'packaging.json').write_text(json.dumps({'exe_sha256':sha(dist/'US6-MYLO.exe'),'bytes':(dist/'US6-MYLO.exe').stat().st_size,'entry_sha':sha(entry),'icon_sha':sha(icon),'initial_manifest_count':len(hashes)},indent=2),encoding='utf8')
print((run/'packaging.json').read_text())