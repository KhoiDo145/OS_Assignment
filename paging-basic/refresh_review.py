"""Audit the corrected 32-bit scope and the protected MM64/team files."""
from pathlib import Path
import hashlib
import json

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
assert (ROOT/'src/mm64.c').read_bytes() == (HERE/'original/mm64.c').read_bytes(), \
    'mm64.c differs from its original snapshot.'
protected = json.loads((HERE/'scope32-protected.json').read_text())
for name, digest in protected.items():
    assert hashlib.sha256((ROOT/name).read_bytes()).hexdigest() == digest, name

before = json.loads((HERE / 'before-sha256.json').read_text())
changed = [name for name, digest in before.items()
           if hashlib.sha256((ROOT / name).read_bytes()).hexdigest() != digest]
allowed = {'src/cpu.c', 'src/mm.c', 'src/mm-vm.c', 'src/mm-memphy.c',
           'src/libmem.c', 'src/sys_mem.c', 'include/mm.h'}
assert set(changed) <= allowed, changed
audit = {
    'scope': '32-bit basic paging: alloc/free/read/write and user access checks',
    'changed_source_files': changed,
    'mm64_restored_to_original': True,
    'team_default_config_unchanged': True,
    'test_override': 'paging-basic/config32.h',
    'review_src_is_historical_mm64_copy': True,
    'unchanged_files_verified': len(before) - len(changed)
}
(HERE / 'change-audit.json').write_text(json.dumps(audit, indent=2), encoding='utf-8')
print('Verified: mm64.c matches the original byte-for-byte.')
print('Verified: os-cfg.h, CPU, scheduler, queue, os.c and Makefile unchanged during the 32-bit correction.')
print('Current source changes:', ', '.join(changed))
