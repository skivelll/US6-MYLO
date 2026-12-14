"""Package already verified Windows simulator and ESP32 binaries; never flashes."""
import hashlib
import json
from pathlib import Path
import subprocess
import zipfile

ROOT = Path(__file__).resolve().parents[1]

def hardware_validation():
    """Historical observations; packaging cannot certify a new firmware image."""
    return {
        'status': 'partial',
        'observed_on': 'Historical development builds through 2026-12-14. See HARDWARE_ACCEPTANCE.json for latest status. Plan A images not flashed.',
        'packaged_images_acceptance': 'Must be recorded separately after testing those images.',
        'board': {'status': 'identified', 'model': 'LILYGO T-Camera Plus S3 V1.2',
                  'sensor': 'OV5640', 'flash_bytes': 16777216, 'psram': 'approximately 8 MiB reported'},
        'factory_backup': {'status': 'verified_local', 'scope': 'Full flash read and verified before MYLO flashing; backup not distributed in this archive.'},
        'display': {'status': 'user_confirmed', 'clockwise_rotation_degrees': 90},
        'touch': {'status': 'user_confirmed_basic', 'all_edges': 'pending'},
        'camera_preview': {'status': 'user_confirmed_image_and_orientation',
                           'additional_clockwise_rotation_degrees': 90,
                           'last_observed_native_pixels': [320, 240],
                           'last_observed_fitted_pixels': [90, 120]},
        'autofocus': {'status': 'deferred_by_user', 'device_reported_completion_ms': 1075,
                      'visual_sharpness_improved': False},
        'io17': {'status': 'physical_press_release_logged', 'presses': 1, 'releases': 1},
        'speaker': {'status': 'user_heard_clear_diagnostic_tone', 'enable_gpio18': 'active_low',
                    'pcm_bytes': 15360, 'i2s_error': 0, 'tone_ms': 240},
        'wifi_antenna': {'status': 'scan_and_phone_association_confirmed', 'nearby_networks': 3,
                         'scan_rssi_dbm': [-69, -86, -90], 'phone_rssi_dbm': -31,
                         'http_page': 'user_confirmed_and_HTTP_GET_logged',
                         'both_QRs': 'physically_scanned', 'range_and_antenna_gain': 'not_measured'},
        'microsd_and_usb_msc': {'status': 'two originals verified on 06ad8999 before plan A; retest pending'},
        'power': {'tested_source': 'USB and battery; user confirmed3.96V battery-only and return to USB',
                  'battery': 'user_confirmed_battery_only_UI; latest RAM sample3944mV',
                  'charge_policy': 'Auto charge configured, hold checked on previous build. Natural completion pending.',
                  'percentage_and_cell_temperature': 'Estimated SOC, cell temperature not measured',
                  'connector_polarity': 'not_measured', 'charging_current_and_charging': 'Previous prototype only; see hardware acceptance',
                  'multimeter_calibration_and_reset_continuity': 'pending'},
    }

def package(name, files, revision, note):
    destination=ROOT/'build/releases'/f'{name}_{revision[:8]}.zip'
    destination.parent.mkdir(parents=True,exist_ok=True)
    manifest={'manifest_version':2,'source_commit':revision,
              'corresponding_source':f'https://github.com/skivelll/US6-MYLO/tree/{revision}',
              'corresponding_source_archive':'SOURCE.zip',
              'release_stage':'hardware_prototype','hardware_validation':hardware_validation(),
              'artifact_validation':'Packaging checks file presence and SHA256; it does not run builds or hardware acceptance.',
              'note':note,'files':{}}
    generated={}
    if name in ('MYLO_SIMULATOR_WINDOWS','US6_MYLO_PROTOTYPE_READY_KIT'):
        generated['START_MYLO.cmd']=b'@echo off\r\ncd /d "%~dp0"\r\nmylo_simulator.exe "%~dp0card" "%~1"\r\nif errorlevel 1 pause\r\n'
        generated['PREVIEW_DESIGN.cmd']=b'@echo off\r\ncd /d "%~dp0"\r\nmylo_simulator.exe --identity-preview\r\nif errorlevel 1 pause\r\n'
    for label,path in files.items():
        if not path.is_file():
            raise SystemExit(f'Missing artifact {path}; build and verify it first.')
        manifest['files'][label]={'bytes':path.stat().st_size,'sha256':hashlib.sha256(path.read_bytes()).hexdigest()}
    for label,data in generated.items():
        manifest['files'][label]={'bytes':len(data),'sha256':hashlib.sha256(data).hexdigest()}
    with zipfile.ZipFile(destination,'w',compression=zipfile.ZIP_DEFLATED) as archive:
        for label,path in files.items():archive.write(path,label)
        archive.writestr('MANIFEST.json',json.dumps(manifest,ensure_ascii=False,indent=2))
        for label,data in generated.items():archive.writestr(label,data)
    print(destination)

def main():
    if subprocess.check_output(['git','status','--porcelain'],cwd=ROOT,text=True).strip():
        raise SystemExit('Commit reviewed source changes before packaging.')
    revision=subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip()
    source_archive=ROOT/'build'/f'SOURCE_{revision[:8]}.zip'
    source_archive.parent.mkdir(parents=True,exist_ok=True)
    subprocess.run(['git','archive','--format=zip','--output',str(source_archive),'HEAD'],cwd=ROOT,check=True)
    common={'LICENSE':ROOT/'LICENSE','NOTICE.md':ROOT/'NOTICE.md',
            'QR-generator-LICENSE.txt':ROOT/'third_party/QR-generator-LICENSE.txt',
            'SOURCE.zip':source_archive,'STAGE5.md':ROOT/'docs/STAGE5.md','POWER.md':ROOT/'docs/POWER.md'}
    simulator={**common,'mylo_simulator.exe':ROOT/'build/mylo_simulator.exe',
               'SDL2.dll':ROOT/'build/SDL2.dll','README.md':ROOT/'README.md',
               'UI_DESIGN.md':ROOT/'docs/UI_DESIGN.md','STATUS.md':ROOT/'docs/STATUS.md',
               'stb-LICENSE.txt':ROOT/'third_party/stb/LICENSE',
               'START_HERE_RU.txt':ROOT/'docs/START_HERE_RU.txt'}
    for name in ('LVGL-LICENSE.txt','SDL2-LICENSE.txt','3270font-LICENSE.txt','3270font-COPYRIGHT.txt'):
        simulator[name]=ROOT/'build'/name
    package('MYLO_SIMULATOR_WINDOWS',simulator,revision,
            'Windows simulator; generated scene if source omitted. START_MYLO.cmd creates a private card folder. No real camera or USB MSC on PC.')
    firmware={**common,'FIRST_BOOT.md':ROOT/'docs/FIRST_BOOT.md','HARDWARE.md':ROOT/'docs/HARDWARE.md',
              'STATUS.md':ROOT/'docs/STATUS.md','AUDIO.md':ROOT/'docs/AUDIO.md',
              'HARDWARE_ACCEPTANCE.json':ROOT/'docs/HARDWARE_ACCEPTANCE.json',
              'WIFI.md':ROOT/'docs/WIFI.md',
              'platformio.ini':ROOT/'platformio.ini','LILYGO-LICENSE.txt':ROOT/'firmware/LICENSE-LILYGO.txt'}
    for target in ('mylo','diagnostics'):
        for name in ('bootloader.bin','partitions.bin','firmware.bin'):
            firmware[f'{target}/{name}']=ROOT/'.pio/build'/target/name
    firmware['boot_app0.bin']=ROOT/'.tools/platformio/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin'
    for name,path in {'stb-LICENSE.txt':ROOT/'third_party/stb/LICENSE','LVGL-LICENSE.txt':ROOT/'build/LVGL-LICENSE.txt',
                      '3270font-LICENSE.txt':ROOT/'assets/fonts/LICENSE.txt',
                      '3270font-COPYRIGHT.txt':ROOT/'assets/fonts/COPYRIGHT.txt'}.items():
        firmware[name]=path
    package('MYLO_ESP32S3_PROTOTYPE',firmware,revision,
            'LILYGO T-Camera Plus S3 V1.2 / OV5640. Plan A images built offline. See STATUS.md and HARDWARE_ACCEPTANCE.json for hardware tests still required.')
    combined=dict(simulator)
    combined.update({'US6-MYLO.exe':ROOT/'build/desktop/US6-MYLO.exe',
                     'GALLERY.md':ROOT/'desktop/README.md',
                     'MASTER_PLAN.md':ROOT/'docs/MASTER_PLAN.md',
                     'PLAN_A.md':ROOT/'docs/PLAN_A.md'})
    combined.update({'firmware/'+name:path for name,path in firmware.items()})
    package('US6_MYLO_PROTOTYPE_READY_KIT',combined,revision,
            'Pink-design simulator with real host backend, design preview, prototype firmware and first-boot instructions. Main launcher is START_MYLO.cmd. Hardware validation is partial; review hardware_validation and STATUS.md for exclusions and deferred work.')

if __name__=='__main__':main()
