"""src/services/dmr_data.c, dmr_sms.c and dmr_l2.c against messages captured from radios: the C test is
dmr_soft/c/sms_test.c"""
from testlib.cc import CProgram

DMR_SMS = CProgram('dmr_sms', sources=('dmr_soft/c/sms_test.c', 'src/services/dmr_data.c', 'src/services/dmr_sms.c',
                                       'src/services/dmr_l2.c', 'src/services/crc.c'),
                   includes=('src/services',),
                   flags=('-Wno-comment',))  # the build command in dmr_soft/c/sms_test.c:2 ends a // line with \


def test_dmr_sms(check_c):
    check_c(DMR_SMS)
