"""Stage a local, offline-only test kit from verified outputs. No upload step."""
from hashlib import sha256
import json
from pathlib import Path
import shutil
from zipfile import ZipFile, ZIP_DEFLATED

ROOT = Path(__file__).resolve().parents[1]


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def main():
    acceptance = json.loads((ROOT/'docs/HARDWARE_ACCEPTANCE.json').read_bytes())
    app = acceptance['prepared_main']
    out = ROOT/'build/releases'/('MYLO-Studio-' + app['sha256'][:8])
    out.mkdir(exist_ok=True, parents=True)
    staged = []

    def copy(src, rel):
        target = out/rel
        target.parent.mkdir(exist_ok=True, parents=True)
        shutil.copy2(ROOT/src, target)
        if digest(target) != digest(ROOT/src):
            raise RuntimeError(rel)
        staged.append(rel)

    def launcher(name, text):
        (out/name).write_bytes(('@echo off\r\ncd /d "%~dp0"\r\n'+text+'\r\n').encode('ascii'))
        staged.append(name)

    prior = ROOT.parent/'hardware/power_20261209'
    baseline = prior/'planB_20261214_sdscan_usb1/mylo'
    for variant in ('mylo','diagnostics'):
        folder = ROOT/'.pio/build'/variant
        for name in ('bootloader.bin','partitions.bin'):
            assert digest(folder/name)==digest(baseline/name)
        data = (folder/'firmware.bin').read_bytes()
        for name in ('index.html','style.css','app.js','splash.js','sounds.js'):
            assert (ROOT/'web'/name).read_bytes() in data
        if variant=='mylo':
            assert sha256(data).hexdigest()==app['sha256'] and len(data)==app['bytes']
        copy(folder/'firmware.bin', 'firmware/'+variant+'.bin')
        copy(folder/'firmware.elf', 'symbols/'+variant+'.elf')
    for key,suffix in [('installed_main','usb1'),('pre_usb_timing','save')]:
        src=prior/('planB_20261214_sdscan_'+suffix)/'mylo/firmware.bin'
        assert digest(src)==acceptance[key]['sha256']
        copy(src,'rollback/'+digest(src)[:8]+'.bin')
    for name in ('US6-MYLO.exe','CREATE_SHORTCUT.cmd'):
        copy('build/desktop/'+name,name)
    copy('desktop/README.md','WINDOWS.md')
    launcher('DEMO.cmd','start "" "US6-MYLO.exe" --demo')
    launcher('EDITOR.cmd','start "" "US6-MYLO.exe" --local')
    for name in ('index.html','style.css','app.js','splash.js','sounds.js'):
        copy('web/'+name,'editor/'+name)
    for name in ('gallery.png','editor.png','mobile.png','curves.png','filters.png','settings.png','before.jpg','after.jpg'):
        copy('build/studio-shots/'+name,'examples/'+name)
    for name in ('ui_camera_grid.png','ui_camera_full.png','ui_camera_confirm.png','ui_settings.png'):
        copy('build/'+name,'examples/'+name)
    copy('START_MYLO.cmd','START_MYLO.cmd')
    for name in ['mylo_simulator.exe','SDL2.dll','LVGL-LICENSE.txt','SDL2-LICENSE.txt',
                 '3270font-LICENSE.txt','3270font-COPYRIGHT.txt']:
        copy('build/'+name,'build/'+name)
    for name in ('STUDIO.md','USB_RETURN.md','USB_AUDIT.md','MASTER_PLAN.md','STATUS.md','BANDS.md','HARDWARE_ACCEPTANCE.json'):
        copy('docs/'+name,'docs/'+name)
    for name in ('LICENSE','NOTICE.md'):
        copy(name,name)
    (out/'SHA256SUMS.txt').write_text(''.join(digest(out/name)+'  '+name+'\n' for name in sorted(staged)),encoding='ascii')
    archive=out.with_suffix('.zip')
    with ZipFile(archive,'w',ZIP_DEFLATED,compresslevel=4) as z:
        for name in staged+['SHA256SUMS.txt']:
            z.write(out/name,name)
    with ZipFile(archive) as z:
        assert z.testzip() is None
        for name in staged:
            assert sha256(z.read(name)).hexdigest()==digest(out/name)
    print(archive,archive.stat().st_size,digest(archive))


if __name__=='__main__':
    main()
