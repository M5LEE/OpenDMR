"""The test run's set-up: OPENDMR_REQUIRE checked before anything runs, the C compiler found once, and check_c to
build and run a C test program. Helpers are in tests/lib/testlib."""
import pytest

import testlib
from testlib.cc import BuildError, NoCompiler, build_c, find_gcc, require_compiler, run_c

pytest_plugins = ['pytester']  # tests/selftest runs small pytest sessions of its own

_found = []  # [Compiler or NoCompiler], filled on first use


def _compiler():
    if not _found:
        try:
            _found.append(find_gcc())
        except NoCompiler as e:
            _found.append(e)
    return _found[0]


def pytest_configure(config):
    testlib.check_require(config)


def pytest_report_header(config):
    cc = _compiler()
    if isinstance(cc, NoCompiler):
        return 'compiler: none'
    return 'compiler: %s (%s), sanitizers %s' % (cc.path, cc.machine, 'on' if cc.sanitize else 'off')


@pytest.fixture(scope='session')
def compiler():
    return require_compiler(_compiler())


@pytest.fixture(scope='session')
def check_c(compiler, tmp_path_factory):
    """check_c(prog): build the C program (once per run), run it, fail with its output unless it exits 0"""
    built = {}
    out = tmp_path_factory.mktemp('c')

    def check(prog, timeout=300):
        if prog.name not in built:
            try:
                built[prog.name] = build_c(compiler, prog, out)
            except BuildError as e:
                built[prog.name] = e
        exe = built[prog.name]
        if isinstance(exe, BuildError):
            pytest.fail('%s did not build:\n%s' % (prog.name, exe.output), pytrace=False)
        r = run_c(compiler, exe, timeout=timeout)
        if r.returncode:
            tail = '\n'.join((r.stdout + r.stderr).splitlines()[-60:])
            pytest.fail('%s exit %d\n%s' % (prog.name, r.returncode, tail), pytrace=False)
    return check
