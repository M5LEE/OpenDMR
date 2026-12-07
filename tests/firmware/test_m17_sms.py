"""src/services/m17_core.c's packet mode through its own receiver: the C test is dmr_soft/c/m17_sms_test.c"""
from testlib.cc import CProgram

M17_SMS = CProgram('m17_sms', sources=('dmr_soft/c/m17_sms_test.c', 'src/services/m17_core.c', 'src/services/crc.c'),
                   includes=('src/services',))


def test_m17_sms(check_c):
    check_c(M17_SMS)
