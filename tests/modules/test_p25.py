"""The p25 submodule's own tests (va3bpf/p25-core: the IMBE vocoder and the P25 frames and error correction), built
from p25/c as p25/c/build.sh builds them; nothing is written into the submodule"""
import pytest

from testlib import ROOT, need_path
from testlib.cc import CProgram

IMBE = tuple('p25/c/imbe/%s.c' % f for f in ('imbe_frame', 'imbe_parms', 'imbe_dec', 'imbe_enc', 'imbe_ana',
                                              'imbe_tables', 'imbe_ana_tables'))
# every source of p25/c/p25, as p25/c/build.sh links them all (the submodule adds files: TSBK, trunking ...)
P25 = tuple(sorted('p25/c/p25/' + p.name for p in (ROOT / 'p25' / 'c' / 'p25').glob('*.c')))
FLAGS = ('-std=c11',  # as p25/c/build.sh
         '-Wno-unused-function')  # clang: p25/c/imbe/imbe_ana.c:85 and :95
PROGRAMS = (
    CProgram('p25_fec', sources=('p25/c/test/p25_fec_test.c', *P25, *IMBE), includes=('p25/c/imbe', 'p25/c/p25'),
             flags=FLAGS),
    CProgram('p25_frame', sources=('p25/c/test/p25_frame_test.c', *P25, *IMBE), includes=('p25/c/imbe', 'p25/c/p25'),
             flags=FLAGS),
    CProgram('imbe', sources=('p25/c/test/imbe_test.c', *IMBE), includes=('p25/c/imbe',), flags=FLAGS),
)


@pytest.fixture(autouse=True, scope='module')
def p25_checked_out():
    need_path(ROOT / 'p25' / 'c' / 'build.sh', 'p25', 'the p25 submodule is not checked out')


@pytest.mark.parametrize('prog', PROGRAMS, ids=[p.name for p in PROGRAMS])
def test_p25(check_c, prog):
    check_c(prog)
