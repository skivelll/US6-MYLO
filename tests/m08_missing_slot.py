"""Exercise the existing RAM fault seam before reopening the actual Studio process."""
import base64
from pathlib import Path
import sys
import time

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root))
from desktop.m08_service import M08Service

service = M08Service(Path(sys.argv[1]) / 'US6-MYLO' / 'M08', root)
service.enable_virtual()
payload = (root / 'build/codex/m083/vectors/valid.mylo-fw').read_bytes()
op = service.inspect_virtual(payload)['op_id']
service.start(base64.b64encode(payload).decode(), True, op, fault='missing-previous-slot')
deadline = time.monotonic() + 15
while service.status()['job']['running'] and time.monotonic() < deadline:
    time.sleep(.05)
job = service.status()['job']
assert job['phase'] == job['error'] == 'RECOVERY_REQUIRED' and not job['result'], job
assert not service.status()['history']
service.close()
print('PASS missing previous RAM slot at PENDING_VERIFY:', job['phase'])
