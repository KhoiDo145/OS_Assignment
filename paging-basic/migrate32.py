"""One-off scope correction: remove our MM64 implementation, retain snapshots."""
from pathlib import Path
import hashlib
import json

ROOT = Path(__file__).resolve().parent.parent
HERE = ROOT / 'paging-basic'
history = HERE / 'history-mm64'
history.mkdir(exist_ok=True)
names = ['src/mm64.c', 'src/mm.c', 'src/libmem.c', 'src/mm-vm.c',
         'src/mm-memphy.c', 'src/sys_mem.c', 'paging-basic/test_paging.c',
         'paging-basic/run_tests.py', 'paging-basic/refresh_review.py',
         'README_PAGING_CHANGES.md', 'paging-basic/HUONG_DAN.md']
for name in names:
    p = ROOT / name
    dest = history / name
    if dest.exists():
        raise SystemExit('Do not replay migration over later edits.')
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_bytes(p.read_bytes())

current = ROOT / 'src/mm64.c'
review = HERE / 'review-src/mm64.c'
assert current.read_text(encoding='utf-8') == review.read_text(encoding='utf-8'), \
       'mm64.c has other edits; do not overwrite them.'
current.write_bytes((HERE / 'original/mm64.c').read_bytes())

for name in ['src/libmem.c', 'src/mm-vm.c', 'src/sys_mem.c']:
    p = ROOT / name
    raw = p.read_bytes()
    text = raw.decode('utf-8').replace('\r\n', '\n')
    text = text.replace('#include "mm64.h"', '#include "mm.h"')
    text = text.replace('PAGING64_PAGESZ', 'MM_PAGE_SIZE')
    text = text.replace('(UINT64_C(1) << 56)', 'MM_USER_LIMIT')
    text = text.replace('UINT64_C(1) << 56', 'MM_USER_LIMIT')
    text = text.replace('UINT64_MAX - area->sbrk', 'MM_USER_LIMIT - area->sbrk')
    nl = '\r\n' if b'\r\n' in raw else '\n'
    p.write_bytes(text.replace('\n', nl).encode('utf-8'))

protected = ['src/mm64.c', 'include/os-cfg.h', 'src/cpu.c', 'Makefile',
             'src/sched.c', 'src/queue.c', 'src/os.c']
hashes = {name: hashlib.sha256((ROOT/name).read_bytes()).hexdigest() for name in protected}
(HERE/'scope32-protected.json').write_text(json.dumps(hashes, indent=2))
print('Restored mm64.c byte-for-byte to the original snapshot.')
print('Library/VMA/syscall code now selects 32-bit or 64-bit geometry from mm.h.')
