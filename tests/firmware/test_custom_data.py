"""src/app/keymap.c with src/services/custom_data.c and src/drivers/flash.c on a simulated flash: a key setting kept
through a restart. The C test is tools/custom_data/test_keymap_persist.c"""
from testlib.cc import CProgram

SRC = ('config', 'hal', 'drivers', 'services', 'app', 'ui', 'ui/text', 'freertos/include', 'freertos/portable/CK803')
CUSTOM_DATA = CProgram('custom_data',
                       sources=('tools/custom_data/test_keymap_persist.c', 'tools/custom_data/flashsim.c',
                                'src/app/keymap.c', 'src/services/custom_data.c', 'src/drivers/flash.c'),
                       includes=('tools/custom_data', *('src/' + d for d in SRC)),
                       flags=('-Wno-sign-compare',  # src/app/keymap.c:285 (tools/custom_data/run.py has it too)
                              # clang on arm64: the CPU's register asm in src/hal/hal.h:66 and
                              # src/freertos/portable/CK803/portmacro.h:73, never called on the PC
                              '-Wno-asm-operand-widths'))


def test_custom_data(check_c):
    check_c(CUSTOM_DATA)
