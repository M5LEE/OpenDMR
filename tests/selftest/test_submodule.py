"""testlib.need_path(): a submodule that is not checked out skips its tests with the git command, or fails them
under OPENDMR_REQUIRE"""
import pytest


@pytest.mark.parametrize('require, outcome', [(None, 'skipped'), ('p25', 'failed')])
def test_missing_submodule_skips_with_hint(inner, tmp_path, require, outcome):
    empty = tmp_path / 'p25'
    empty.mkdir()  # git leaves an empty directory for a submodule it has not checked out
    result = inner('from pathlib import Path\nfrom testlib import need_path\n\n'
                   'def test_it():\n    need_path(Path(%r) / "c" / "build.sh", "p25", '
                   '"the p25 submodule is not checked out")\n' % str(empty), require=require)
    result.assert_outcomes(**{outcome: 1})
    assert 'git submodule update --init p25' in result.stdout.str()
