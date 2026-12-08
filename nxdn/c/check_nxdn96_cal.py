"""Host regression for a genuine, in-band pair of digital/PA calibration points."""
import argparse
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('--cc', default='gcc')
    p.add_argument('--zig', action='store_true')
    a = p.parse_args()
    services = a.source.resolve() / 'src' / 'services'
    source = (services / 'factory_cal.c').read_text(encoding='utf-8')
    start = source.index('static int point_of(')
    fragment = source[start:source.index('void factory_cal_pa_drive(', start)]
    if 'bool factory_cal_nxdn96_tx_supported(' not in fragment:
        # Negative control: nx96tx2 admitted based on the interpolated value.
        fragment += '''static bool factory_cal_nxdn96_tx_supported(uint32_t freq, uint8_t max_bias) {
            unsigned bias = factory_cal_mod_bias(freq) & 255u;
            return cal.valid && cal.source != FACTORY_CAL_FROM_DEFAULT && bias && bias <= max_bias;
        }'''
    test = r'''
#include <stdio.h>
#include <string.h>
#include "factory_cal.h"
#define DEFAULT_MOD_BIAS 0x4d4d
#define DEFAULT_ANALOG_RX 13
#define DEFAULT_DIGITAL_RX 39
static factory_cal_t cal;
static uint8_t digital_freq_digit_mask[FACTORY_CAL_BANDS];
static bool nx96_factory_origin;
#include "factory_check.inc"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "calibration test line %d: %s\n", __LINE__, #x); errors++; } } while (0)
int main(void) {
    unsigned errors = 0;
    cal.valid = true;
    cal.source = FACTORY_CAL_FROM_FACTORY;
    nx96_factory_origin = true;
    for (int band = 0; band < FACTORY_CAL_BANDS; band++) {
        unsigned base = band == FACTORY_CAL_UHF ? 40000000 : 13600000;
        unsigned step = band == FACTORY_CAL_UHF ? 1750000 : 950000;
        digital_freq_digit_mask[band] = (1u << FACTORY_CAL_POINTS) - 1u;
        for (unsigned i = 0; i < FACTORY_CAL_POINTS; i++) {
            cal.freqs[band][i] = base + step * i;
            cal.bias[band][i] = 65;
            cal.power[band][i] = 90;
            cal.power[band][FACTORY_CAL_POINTS + i] = 120;
        }
    }
    const unsigned frequency = 43000000;
    CHECK(factory_cal_nxdn96_tx_supported(frequency, 206));
    CHECK(factory_cal_nxdn96_tx_supported(14500000, 206));
    cal.osc_tune = 0xff;
    CHECK(!factory_cal_nxdn96_tx_supported(frequency, 206));
    cal.osc_tune = 110;
    CHECK(!factory_cal_nxdn96_tx_supported(22300000, 206));
    CHECK(!factory_cal_nxdn96_tx_supported(39999999, 206));
    CHECK(!factory_cal_nxdn96_tx_supported(47000001, 206));
    cal.bias[FACTORY_CAL_UHF][1] = 0xff;
    CHECK(!factory_cal_nxdn96_tx_supported(frequency, 206));
    cal.bias[FACTORY_CAL_UHF][1] = 0;
    CHECK(!factory_cal_nxdn96_tx_supported(frequency, 206));
    cal.bias[FACTORY_CAL_UHF][1] = 220;
    cal.bias[FACTORY_CAL_UHF][2] = 220;
    CHECK(!factory_cal_nxdn96_tx_supported(frequency, 206));
    cal.bias[FACTORY_CAL_UHF][1] = 65;
    cal.bias[FACTORY_CAL_UHF][2] = 65;
    cal.freqs[FACTORY_CAL_UHF][2]++;
    CHECK(!factory_cal_nxdn96_tx_supported(frequency, 206));
    cal.freqs[FACTORY_CAL_UHF][2]--;
    cal.power[FACTORY_CAL_UHF][FACTORY_CAL_POINTS + 1] = 0xff;
    CHECK(!factory_cal_nxdn96_tx_supported(frequency, 206));
    cal.power[FACTORY_CAL_UHF][FACTORY_CAL_POINTS + 1] = 120;
    cal.source = FACTORY_CAL_FROM_COPY;
    CHECK(!factory_cal_nxdn96_tx_supported(frequency, 206));
    cal.source = FACTORY_CAL_FROM_DEFAULT;
    CHECK(!factory_cal_nxdn96_tx_supported(frequency, 206));
    if (!errors) puts("NXDN96 calibration: supported grid and both digital/PA endpoints checked.");
    return errors != 0;
}
'''
    cc = [a.cc, 'cc'] if a.zig else [a.cc]
    if a.zig and os.name == 'nt':
        cc += ['-target', 'x86_64-windows-gnu']
    with TemporaryDirectory(dir=HERE, prefix='nx96-cal-') as tmp:
        d = Path(tmp)
        source = d / 'factory_check.c'
        source.write_text(test, encoding='utf-8')
        (d / 'factory_check.inc').write_text(fragment, encoding='utf-8')
        exe = d / ('factory_check.exe' if os.name == 'nt' else 'factory_check')
        subprocess.run([*cc, '-O2', '-Wall', '-Wextra', '-Werror', '-I', str(services), str(source), '-o', str(exe)], check=True)
        return subprocess.run([str(exe)], timeout=5).returncode


if __name__ == '__main__':
    raise SystemExit(main())
