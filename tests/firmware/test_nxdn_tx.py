"""src/services/nxdn_core.c's NXDN48 transmit against nxdn/py/tx.py and TS 1-A: nxdn/c/check_tx.py does the checking"""
import subprocess
import sys

import pytest

from testlib import ROOT, need_module


def test_nxdn_tx(compiler):
    need_module('numpy')
    try:
        r = subprocess.run([sys.executable, '-B', str(ROOT / 'nxdn' / 'c' / 'check_tx.py')], cwd=str(ROOT),
                           env=dict(compiler.env, GCC=compiler.path), capture_output=True, text=True,
                           errors='replace', timeout=300)
    except subprocess.TimeoutExpired:
        pytest.fail('nxdn/c/check_tx.py did not finish in 300 s', pytrace=False)
    # exit 2 (not built) is a failure too: the compiler was found
    if r.returncode:
        pytest.fail('nxdn/c/check_tx.py exit %d\n%s' % (r.returncode, (r.stdout + r.stderr).strip()), pytrace=False)
