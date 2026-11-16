"""Build the 32-bit paging branch; never compile or modify mm64.c."""
from pathlib import Path
import os
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
BUILD = HERE / 'build'
BUILD.mkdir(exist_ok=True)
compiler = shutil.which('gcc')
if compiler is None:
    raise SystemExit('gcc is required (Ubuntu gcc or MSYS2 UCRT64 gcc).')
env = dict(os.environ)
env['PATH'] = str(Path(compiler).parent) + os.pathsep + env.get('PATH', '')
suffix = '.exe' if os.name == 'nt' else ''

# Same syscall table expansion as syscalltbl.sh, without editing src/.
entries = []
for line in (ROOT / 'src' / 'syscall.tbl').read_text().splitlines():
    fields = line.split()
    if fields and fields[0].isdigit():
        entries.append(f'__SYSCALL({fields[0]}, {fields[2]})\n')
(BUILD / 'syscalltbl.lst').write_text(''.join(entries))

results = []
for mode in ('source32',):
    modified = ROOT / 'src'
    modules = [modified / name for name in
               ('mm.c', 'mm-vm.c', 'mm-memphy.c', 'libmem.c', 'sys_mem.c')]
    modules += [modified / 'cpu.c']
    modules += [ROOT / 'src' / name for name in
                ('mem.c', 'libstd.c', 'syscall.c', 'sys_listsyscall.c')]
    exe = BUILD / (mode + suffix)
    command = [compiler, '-std=gnu11', '-O0', '-g', '-Wall', '-Wextra',
               '-I', str(ROOT / 'include'), '-I', str(BUILD),
               '-include', str(HERE / 'config32.h'),
               str(HERE / 'test_paging.c'), *map(str, modules), '-pthread', '-o', str(exe)]
    build = subprocess.run(command, env=env, capture_output=True, text=True, errors='replace')
    (BUILD / (mode + '-compile.log')).write_text(build.stdout + build.stderr, encoding='utf-8')
    if build.returncode:
        print(mode + ': COMPILE FAILED')
        print(build.stderr[-5000:])
        raise SystemExit(1)
    args = [str(exe)]
    try:
        run = subprocess.run(args, env=env, capture_output=True, text=True, errors='replace', timeout=20)
    except subprocess.TimeoutExpired:
        raise SystemExit(mode + ': timeout')
    output = run.stdout + run.stderr
    (BUILD / (mode + '-test.log')).write_text(output, encoding='utf-8')
    tail = output.strip().splitlines()[-1] if output.strip() else '(no output)'
    print(mode + ': ' + tail)
    results.append((mode, run.returncode, tail))

if results[0][1] != 0:
    raise SystemExit('Source tests have not passed.')
print('Tested actual src/: flat 32-bit paging, PID checks and CPU READ destination.')
print('mm64.c excluded; os-cfg.h unchanged (test-only config32.h selects the branch).')
