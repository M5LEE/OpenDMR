"""src/services/radio_fsm.c, every state against every event: the C test is tools/radio_fsm/test_fsm.c"""
from testlib.cc import CProgram

RADIO_FSM = CProgram('radio_fsm', sources=('tools/radio_fsm/test_fsm.c', 'src/services/radio_fsm.c'),
                     includes=('src/services',),
                     flags=('-Wno-missing-field-initializers',  # clang: the tables at tools/radio_fsm/test_fsm.c:108
                            '-Wno-deprecated-declarations'))  # macOS's headers mark the sprintf in test_fsm.c:42


def test_radio_fsm(check_c):
    check_c(RADIO_FSM)
