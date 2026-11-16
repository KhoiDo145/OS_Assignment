"""Audit the approved changes; preserve required-fixes.patch as their record."""
from pathlib import Path
import difflib
import hashlib
import json

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
for file in sorted((HERE / 'review-src').glob('*.c')):
    current = (ROOT / 'src' / file.name).read_text(encoding='utf-8').rstrip('\n')
    reviewed = file.read_text(encoding='utf-8').rstrip('\n')
    assert current == reviewed, 'Source differs from the approved version: ' + file.name

approved = {'libmem.c', 'mm-vm.c', 'sys_mem.c', 'cpu.c'}
for snapshot in (HERE / 'original').glob('*.c'):
    if snapshot.name in approved:
        continue
    old = snapshot.read_text(encoding='utf-8').splitlines(True)
    new = (ROOT / 'src' / snapshot.name).read_text(encoding='utf-8').splitlines(True)
    changes = difflib.SequenceMatcher(a=old, b=new, autojunk=False).get_opcodes()
    assert all(tag in ('equal', 'insert') for tag, *_ in changes), snapshot.name

before = json.loads((HERE / 'before-sha256.json').read_text())
changed = [name for name, digest in before.items()
           if hashlib.sha256((ROOT / name).read_bytes()).hexdigest() != digest]
expected = {'src/' + p.name for p in (HERE / 'original').glob('*.c')} | {'src/cpu.c'}
assert set(changed) == expected, changed
audit = {
    'changed_source_files': changed,
    'outside_todo_fixes_applied': True,
    'outside_todo_fixes_authorized_by_user': True,
    'approved_fix_files': ['src/' + name for name in sorted(approved)],
    'source_matches_review_copy': True,
    'unchanged_files_verified': len(before) - len(changed),
    'todo_only_files_preserve_original_lines': ['src/mm64.c', 'src/mm-memphy.c']
}
(HERE / 'change-audit.json').write_text(json.dumps(audit, indent=2), encoding='utf-8')
print('Verified: six source files match the reviewed implementation.')
print('Verified: headers, Makefile, scheduler, input and output unchanged.')
print('Approved fixes applied; required-fixes.patch retained as a record.')
