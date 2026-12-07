"""testlib.cc: the compiler found and checked, C programs built with one flag set and run with a time limit"""
import os
import stat
import sys

import pytest

from testlib.cc import BuildError, CProgram, NoCompiler, build_c, find_gcc, run_c


def program(tmp_path, source, flags=(), name='prog'):
    tmp_path.mkdir(parents=True, exist_ok=True)
    path = tmp_path / (name + '.c')
    path.write_text(source)
    return CProgram(name, sources=(str(path),), flags=flags)


def test_builds_and_runs_in_a_path_with_spaces(compiler, tmp_path):
    where = tmp_path / 'a b'
    exe = build_c(compiler, program(where, 'int main(void) { return 0; }\n'), where)
    assert run_c(compiler, exe).returncode == 0


def test_build_error_carries_compiler_output(compiler, tmp_path):
    with pytest.raises(BuildError) as e:
        build_c(compiler, program(tmp_path, 'int main(void) { return undefined_name; }\n'), tmp_path)
    assert 'undefined_name' in e.value.output


def test_warnings_are_errors(compiler, tmp_path):
    with pytest.raises(BuildError):
        build_c(compiler, program(tmp_path, 'int main(void) { int unused; return 0; }\n'), tmp_path)


def test_listed_exception_allows_a_warning(compiler, tmp_path):
    prog = program(tmp_path, 'int main(void) { int unused; return 0; }\n', flags=('-Wno-unused-variable',))
    assert run_c(compiler, build_c(compiler, prog, tmp_path)).returncode == 0


def test_hanging_program_fails_after_timeout(compiler, tmp_path):
    exe = build_c(compiler, program(tmp_path, 'int main(void) { for (;;) {} }\n'), tmp_path)
    with pytest.raises(pytest.fail.Exception) as e:
        run_c(compiler, exe, timeout=1)
    assert 'did not finish in 1' in str(e.value)


@pytest.mark.skipif(sys.platform == 'win32', reason='the stand-in compiler is a POSIX shell script')
def test_cross_compiler_is_rejected(tmp_path, monkeypatch):
    fake = tmp_path / 'fake-gcc'
    # writes a file that is not a program for this computer wherever -o points, like a cross compiler
    fake.write_text('#!/bin/sh\nwhile [ "$1" != "-o" ]; do shift; done\nprintf "\\177ELF-not-this" > "$2"\n'
                    'chmod +x "$2"\n')
    fake.chmod(fake.stat().st_mode | stat.S_IXUSR)
    monkeypatch.setenv('GCC', str(fake))
    with pytest.raises(NoCompiler) as e:
        find_gcc()
    assert 'cannot run' in str(e.value)


def test_sanitizers_catch_an_out_of_bounds_write(compiler, tmp_path):
    if not compiler.sanitize:
        pytest.skip('%s has no address/undefined sanitizers' % compiler.path)
    prog = program(tmp_path, 'int a[2];\nint main(int c, char **v) { (void)v; a[c + 1] = 1; return 0; }\n')
    assert run_c(compiler, build_c(compiler, prog, tmp_path)).returncode != 0


REQUIRE_COMPILER = 'from testlib.cc import NoCompiler, require_compiler\n\ndef test_it():\n' \
                   '    require_compiler(NoCompiler("probe said no"))\n'


def test_a_compiler_that_was_asked_for_fails_instead_of_skipping(inner, monkeypatch):
    monkeypatch.setenv('GCC', '/no/such/gcc')
    result = inner(REQUIRE_COMPILER)
    result.assert_outcomes(failed=1)
    assert 'GCC=/no/such/gcc' in result.stdout.str() and 'apt install' not in result.stdout.str()


def test_no_compiler_at_all_skips_with_the_hint(inner, monkeypatch):
    monkeypatch.delenv('GCC', raising=False)
    inner(REQUIRE_COMPILER).assert_outcomes(skipped=1)


def test_a_probe_file_that_cannot_be_removed_is_left_behind(compiler, monkeypatch):
    # on Windows an antivirus scanner may still hold the probe .exe just after it ran
    real_unlink = os.unlink

    def locked(path, *args, **kwargs):
        if os.path.basename(str(path)).startswith('probe'):
            raise PermissionError(13, 'locked by another process', str(path))
        return real_unlink(path, *args, **kwargs)
    monkeypatch.setattr(os, 'unlink', locked)
    monkeypatch.setenv('GCC', compiler.path)
    assert find_gcc().path == compiler.path
