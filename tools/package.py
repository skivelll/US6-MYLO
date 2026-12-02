"""Package already verified Windows simulator and ESP32 binaries; never flashes."""
import hashlib
import json
from pathlib import Path
import subprocess
import zipfile

ROOT = Path(__file__).resolve().parents[1]

def package(name, files, revision, note):
    destination=ROOT/'build/releases'/f'{name}_{revision[:8]}.zip'
    destination.parent.mkdir(parents=True,exist_ok=True)
    manifest={'source_commit':revision,'corresponding_source':f'https://github.com/skivelll/US6-MYLO/tree/{revision}',
              'hardware_tested':False,'note':note,'files':{}}
    for label,path in files.items():
        if not path.is_file():
            raise SystemExit(f'Missing artifact {path}; build and verify it first.')
        manifest['files'][label]={'bytes':path.stat().st_size,'sha256':hashlib.sha256(path.read_bytes()).hexdigest()}
    with zipfile.ZipFile(destination,'w',compression=zipfile.ZIP_DEFLATED) as archive:
        for label,path in files.items():archive.write(path,label)
        archive.writestr('MANIFEST.json',json.dumps(manifest,ensure_ascii=False,indent=2))
        if name=='MYLO_SIMULATOR_WINDOWS':
            archive.writestr('START_MYLO.cmd','@echo off\r\ncd /d "%~dp0"\r\nmylo_simulator.exe "%~dp0card" ""\r\nif errorlevel 1 pause\r\n')
    print(destination)

def main():
    if subprocess.check_output(['git','status','--porcelain'],cwd=ROOT,text=True).strip():
        raise SystemExit('Commit reviewed source changes before packaging.')
    revision=subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip()
    common={'LICENSE':ROOT/'LICENSE','NOTICE.md':ROOT/'NOTICE.md',
            'QR-generator-LICENSE.txt':ROOT/'third_party/QR-generator-LICENSE.txt'}
    simulator={**common,'mylo_simulator.exe':ROOT/'build/mylo_simulator.exe',
               'SDL2.dll':ROOT/'build/SDL2.dll','README.md':ROOT/'README.md',
               'UI_DESIGN.md':ROOT/'docs/UI_DESIGN.md','STATUS.md':ROOT/'docs/STATUS.md',
               'stb-LICENSE.txt':ROOT/'third_party/stb/LICENSE'}
    for name in ('LVGL-LICENSE.txt','SDL2-LICENSE.txt','3270font-LICENSE.txt','3270font-COPYRIGHT.txt'):
        simulator[name]=ROOT/'build'/name
    package('MYLO_SIMULATOR_WINDOWS',simulator,revision,
            'Windows simulator; generated scene if source omitted. START_MYLO.cmd creates a private card folder. No real camera or USB MSC on PC.')
    firmware={**common,'FIRST_BOOT.md':ROOT/'docs/FIRST_BOOT.md','HARDWARE.md':ROOT/'docs/HARDWARE.md',
              'platformio.ini':ROOT/'platformio.ini','LILYGO-LICENSE.txt':ROOT/'firmware/LICENSE-LILYGO.txt'}
    for target in ('mylo','diagnostics'):
        for name in ('bootloader.bin','partitions.bin','firmware.bin'):
            firmware[f'{target}/{name}']=ROOT/'.pio/build'/target/name
    firmware['boot_app0.bin']=ROOT/'.tools/platformio/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin'
    for name,path in {'stb-LICENSE.txt':ROOT/'third_party/stb/LICENSE','LVGL-LICENSE.txt':ROOT/'build/LVGL-LICENSE.txt',
                      '3270font-LICENSE.txt':ROOT/'assets/fonts/LICENSE.txt',
                      '3270font-COPYRIGHT.txt':ROOT/'assets/fonts/COPYRIGHT.txt'}.items():
        firmware[name]=path
    package('MYLO_ESP32S3_PREHARDWARE',firmware,revision,
            'Compiled for LILYGO T-Camera Plus S3 V1.2 OV5640 AF; not hardware-tested. Prefer PlatformIO upload from corresponding source; see FIRST_BOOT.md.')

if __name__=='__main__':main()
