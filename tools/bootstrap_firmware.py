"""Install PlatformIO locally and build without touching connected hardware."""
import os
from pathlib import Path
import subprocess
import sys
import venv

ROOT = Path(__file__).resolve().parents[1]
VENV = ROOT / '.tools/pio-venv'

def main():
    python = VENV / ('Scripts/python.exe' if os.name == 'nt' else 'bin/python')
    if not python.exists():
        venv.create(VENV, with_pip=True)
    subprocess.run([str(python), '-m', 'pip', 'install', 'platformio==6.1.18'], check=True)
    environment = os.environ.copy()
    environment['PLATFORMIO_CORE_DIR'] = str(ROOT / '.tools/platformio')
    subprocess.run([str(python), '-m', 'platformio', 'run', *sys.argv[1:]], cwd=ROOT,
                   env=environment, check=True)

if __name__ == '__main__':
    main()
