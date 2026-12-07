"""The C compiler for this computer, and C test programs built with one set of flags and run with a time limit.

The compiler is $GCC, else gcc on the PATH, else MSYS2's UCRT64 gcc on Windows. It is checked by building and running
a program, because a cross compiler (such as the firmware's csky one) builds programs this computer cannot run.
"""
import os
import shutil
import subprocess
import tempfile
from dataclasses import dataclass
from pathlib import Path

import pytest

from testlib import ROOT, need

MSYS_GCC = 'C:/msys64/ucrt64/bin/gcc.exe'
EXE = '.exe' if os.name == 'nt' else ''
WARNINGS = ('-O2', '-Wall', '-Wextra', '-Werror')
SANITIZE = ('-fsanitize=address,undefined', '-fno-sanitize-recover=undefined')  # where the compiler has them


@dataclass(frozen=True)
class Compiler:
    path: str
    env: dict
    machine: str
    sanitize: bool


@dataclass(frozen=True)
class CProgram:
    """a C test program: sources and include directories relative to the repository root, and the warnings it is
    excused from (each with its reason where the program is declared)"""
    name: str
    sources: tuple
    includes: tuple = ()
    flags: tuple = ()


class NoCompiler(Exception):
    pass


class BuildError(Exception):
    def __init__(self, output):
        super().__init__(output)
        self.output = output


def _probe(path, env, flags):
    """None when a program built with `flags` runs and returns 42, else what went wrong"""
    tmp = tempfile.mkdtemp(prefix='opendmr-probe-')
    try:
        src, exe = Path(tmp, 'probe.c'), Path(tmp, 'probe' + EXE)
        src.write_text('int main(void) { return 42; }\n')
        try:
            r = subprocess.run([path, *flags, '-o', str(exe), str(src)], capture_output=True, text=True,
                               errors='replace', env=env, timeout=120)
        except (OSError, subprocess.TimeoutExpired) as e:
            return 'the C compiler %s does not run: %s' % (path, e)
        if r.returncode:
            return 'the C compiler %s cannot build a program:\n%s' % (path, (r.stdout + r.stderr).strip())
        try:
            ran = subprocess.run([str(exe)], env=env, capture_output=True, timeout=30).returncode
        except (OSError, subprocess.TimeoutExpired) as e:
            ran = e
        if ran != 42:
            return ('%s builds programs this computer cannot run (%s): set GCC to a gcc for this computer, not the '
                    'firmware cross compiler' % (path, ran))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)  # Windows: a virus scanner may still hold the probe .exe
    return None


def find_gcc():
    path = os.environ.get('GCC') or shutil.which('gcc') or (MSYS_GCC if os.name == 'nt' and os.path.exists(MSYS_GCC)
                                                            else None)
    if not path:
        raise NoCompiler('no C compiler: gcc is not on the PATH and GCC is not set')
    env = dict(os.environ)
    if os.path.dirname(path):  # MSYS2's gcc needs its own directory on the PATH for cc1 and its DLLs
        env['PATH'] = os.path.dirname(path) + os.pathsep + env.get('PATH', '')
    problem = _probe(path, env, ())
    if problem:
        raise NoCompiler(problem)
    machine = subprocess.run([path, '-dumpmachine'], capture_output=True, text=True, errors='replace', env=env,
                             timeout=60).stdout.strip()
    return Compiler(path, env, machine, sanitize=_probe(path, env, SANITIZE) is None)


def build_c(cc, prog, out_dir):
    exe = Path(out_dir) / (prog.name + EXE)
    cmd = [cc.path, *WARNINGS, *(SANITIZE if cc.sanitize else ()), *prog.flags,
           *(a for d in prog.includes for a in ('-I', str(ROOT / d))), '-o', str(exe),
           *(str(ROOT / s) for s in prog.sources), '-lm']
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, errors='replace', env=cc.env, timeout=300)
    except subprocess.TimeoutExpired:
        raise BuildError('the compiler did not finish in 300 s: ' + ' '.join(cmd))
    if r.returncode:
        raise BuildError((r.stdout + r.stderr).strip())
    return exe


def run_c(cc, exe, args=(), timeout=300):
    try:
        return subprocess.run([str(exe), *args], cwd=str(ROOT), env=cc.env, capture_output=True, text=True,
                              errors='replace', timeout=timeout)
    except subprocess.TimeoutExpired:
        pytest.fail('%s did not finish in %g s' % (Path(exe).stem, timeout), pytrace=False)


def require_compiler(found):
    """the Compiler, else: fail when GCC named one (it was asked for, so a skip would hide the mistake), skip with the
    install hint when nothing was found"""
    if isinstance(found, Compiler):
        return found
    if os.environ.get('GCC'):
        pytest.fail('GCC=%s: %s' % (os.environ['GCC'], found), pytrace=False)
    need('gcc', str(found))
