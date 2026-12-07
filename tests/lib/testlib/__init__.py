"""What every test may need: the repository root, and need() for a prerequisite this computer may lack.

A missing prerequisite skips the test with the reason and the command that installs it. OPENDMR_REQUIRE (comma
separated names, or all) makes it a failure instead, so a CI run cannot pass by running nothing.
"""
import importlib.util
import os
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[3]

HINTS = {
    'gcc': {
        'linux': 'Ubuntu: sudo apt install gcc',
        'darwin': 'macOS: xcode-select --install',
        'win32': 'Windows: MSYS2 (msys2.org), then in its UCRT64 shell: pacman -S mingw-w64-ucrt-x86_64-gcc '
                 '(C:\\msys64\\ucrt64\\bin\\gcc.exe is found by itself)',
    },
    'numpy': {
        'linux': 'Ubuntu: sudo apt install python3-numpy',
        'darwin': 'macOS: python3 -m pip install numpy',
        'win32': 'Windows: py -3 -m pip install numpy',
    },
    'p25': dict.fromkeys(('linux', 'darwin', 'win32'), 'git submodule update --init p25'),
}


def platform():
    if sys.platform in ('win32', 'cygwin'):
        return 'win32'
    return 'darwin' if sys.platform == 'darwin' else 'linux'


def required():
    """the prerequisites OPENDMR_REQUIRE names; an unknown name is an error, so a typo cannot weaken it"""
    names = {n.strip() for n in os.environ.get('OPENDMR_REQUIRE', '').split(',') if n.strip()}
    if 'all' in names:
        names = (names - {'all'}) | set(HINTS)
    unknown = names - set(HINTS)
    if unknown:
        raise pytest.UsageError('OPENDMR_REQUIRE: no prerequisite %s (there are: all, %s)'
                                % (', '.join(sorted(unknown)), ', '.join(HINTS)))
    return names


def check_require(config):
    required()


def need(name, why):
    """skip this test because `name` is missing, or fail it when OPENDMR_REQUIRE names it"""
    __tracebackhide__ = True  # a skip or failure is reported at the test, not here
    message = '%s\n  %s' % (why, HINTS.get(name, {}).get(platform(), 'python3 -m pip install ' + name))
    if name in required():
        pytest.fail(message + '\n  (OPENDMR_REQUIRE=%s)' % os.environ['OPENDMR_REQUIRE'], pytrace=False)
    pytest.skip(message)


def need_module(module):
    __tracebackhide__ = True  # a skip or failure is reported at the test, not here
    if importlib.util.find_spec(module) is None:
        need(module, 'Python module %s is missing for %s' % (module, sys.executable))


def need_path(path, name, why):
    """need(name, why) unless `path` exists (a file a submodule or a download brings)"""
    __tracebackhide__ = True  # a skip or failure is reported at the test, not here
    if not Path(path).exists():
        need(name, why)
