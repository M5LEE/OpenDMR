"""testlib.need(): a missing prerequisite skips with the reason and the fix, or fails when OPENDMR_REQUIRE names it"""
import pytest

NEEDS_NUMPY = 'from testlib import need\n\ndef test_it():\n    need("numpy", "x missing")\n'



def test_need_skips_by_default(inner):
    result = inner(NEEDS_NUMPY)
    result.assert_outcomes(skipped=1)
    assert 'x missing' in result.stdout.str()


def test_need_fails_when_required(inner):
    inner(NEEDS_NUMPY, require='numpy').assert_outcomes(failed=1)


def test_all_requires_everything(inner):
    inner(NEEDS_NUMPY, require=' all ').assert_outcomes(failed=1)


def test_unknown_require_name_stops_the_run(inner):
    result = inner(NEEDS_NUMPY, require='nump',
                 conftest='import testlib\n\ndef pytest_configure(config):\n    testlib.check_require(config)\n')
    assert result.ret == pytest.ExitCode.USAGE_ERROR
    assert 'nump' in result.stdout.str() + result.stderr.str()


def test_need_module_present_is_silent(inner):
    inner('from testlib import need_module\n\ndef test_it():\n    need_module("sys")\n').assert_outcomes(passed=1)


def test_a_skip_names_the_test_not_the_helper(inner):
    result = inner(NEEDS_NUMPY)
    assert 'test_it.py:4' in result.stdout.str()
