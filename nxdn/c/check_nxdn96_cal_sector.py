"""Run real boot-time calibration reads with synthetic sectors, no handset access."""
import argparse
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent

HARNESS = r'''
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "factory_cal.h"
#define FLASH_WINDOW_BASE 0x700000u
#define CLAMP(x,lo,hi) ((x)<(lo)?(lo):((x)>(hi)?(hi):(x)))
static uint8_t primary[4096], copy[4096];
static bool present;
static unsigned copy_writes;
static bool flash_read_raw(uint32_t at, uint8_t *data, uint32_t n)
{
    const uint32_t owner = 0xb1000u, saved = FLASH_WINDOW_BASE + FACTORY_CAL_COPY;
    if (n > sizeof(primary)) return false;
    if (present && at >= owner && at - owner <= sizeof(primary) - n) {
        memcpy(data, primary + at - owner, n);
    } else if (at >= saved && at - saved <= sizeof(copy) - n) {
        memcpy(data, copy + at - saved, n);
    } else {
        memset(data, 0xff, n);
    }
    return true;
}
static void flash_batch_start(void) {}
static bool flash_batch_end(void) { return true; }
static bool flash_write(uint32_t at, const uint8_t *data, uint32_t n)
{
    if (at < FACTORY_CAL_COPY || n > sizeof(copy) || at - FACTORY_CAL_COPY > sizeof(copy) - n) return false;
    if (memcmp(copy + at - FACTORY_CAL_COPY, data, n)) copy_writes++;
    memcpy(copy + at - FACTORY_CAL_COPY, data, n);
    return true;
}
#include "factory_impl.inc"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "Calibration fixture line %d: %s\n", __LINE__, #x); ++fails; } } while (0)
int main(void)
{
    unsigned fails = 0;
    // Construct stable synthetic input from the existing firmware table, not an owner's calibration.
    CHECK(write_default());
    memcpy(primary, copy, sizeof(primary));
    primary[AT_SOURCE] = 0xff;
    memcpy(primary + AT_UHF_TX_FREQS, primary + AT_UHF_FREQS, FACTORY_CAL_POINTS * 4);
    memcpy(primary + AT_VHF_TX_FREQS, primary + AT_VHF_FREQS, FACTORY_CAL_POINTS * 4);
    memcpy(copy, primary, sizeof(copy));
    present = true;
    copy_writes = 0;
    factory_cal_init();
    CHECK(factory_cal_get()->valid && factory_cal_get()->source == FACTORY_CAL_FROM_FACTORY);
    CHECK(factory_cal_nxdn96_tx_supported(43000000u, 254u));
    CHECK(factory_cal_nxdn96_tx_supported(14530000u, 254u));
    CHECK(copy_writes == 0);

    // The malformed digital endpoint 0x42F00000 decodes to the same value as 0x43500000
    // in the older reader. It must not authorize NXDN96 even though legacy mode reading still works.
    const uint32_t endpoint = AT_UHF_FREQS + 2 * 4;
    primary[endpoint + 2] = 0xf0;
    primary[endpoint + 3] = 0x42;
    factory_cal_init();
    CHECK(factory_cal_get()->valid && factory_cal_get()->freqs[FACTORY_CAL_UHF][2] == 43500000u);
    CHECK(!factory_cal_nxdn96_tx_supported(43000000u, 254u));
    CHECK(factory_cal_nxdn96_tx_supported(14530000u, 254u));
    primary[endpoint + 2] = 0x50;
    primary[endpoint + 3] = 0x43;
    factory_cal_init();
    CHECK(factory_cal_nxdn96_tx_supported(43000000u, 254u));
    primary[AT_SOURCE] = SOURCE_DEFAULT;
    factory_cal_init();
    CHECK(factory_cal_get()->valid && factory_cal_get()->source == FACTORY_CAL_FROM_FACTORY);
    CHECK(!factory_cal_nxdn96_tx_supported(43000000u, 254u));
    primary[AT_SOURCE] = 0xff;
    factory_cal_init();
    CHECK(factory_cal_nxdn96_tx_supported(43000000u, 254u));

    // Legacy modes can still use a fallback, but the copy alone is not proof of
    // factory provenance for experimental NXDN96 TX (including an erased marker).
    present = false;
    copy_writes = 0;
    factory_cal_init();
    CHECK(factory_cal_get()->valid && factory_cal_get()->source == FACTORY_CAL_FROM_COPY);
    CHECK(!factory_cal_nxdn96_tx_supported(43000000u, 254u));
    CHECK(copy_writes == 0);
    CHECK(write_default());
    copy_writes = 0;
    factory_cal_init();
    CHECK(factory_cal_get()->valid && factory_cal_get()->source == FACTORY_CAL_FROM_DEFAULT);
    CHECK(!factory_cal_nxdn96_tx_supported(43000000u, 254u));
    copy[AT_SOURCE] = 0x00;
    factory_cal_init();
    CHECK(factory_cal_get()->valid);
    CHECK(!factory_cal_nxdn96_tx_supported(43000000u, 254u));
    copy[AT_SOURCE] = 0xff;
    factory_cal_init();
    CHECK(factory_cal_get()->valid);
    CHECK(!factory_cal_nxdn96_tx_supported(43000000u, 254u));
    CHECK(copy_writes == 0);
    if (!fails) puts("NXDN96: canonical primary factory grid accepted; malformed endpoints and copy-only/default data refused.");
    return fails != 0;
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('--cc', default='gcc')
    p.add_argument('--zig', action='store_true')
    a = p.parse_args()
    services = a.source.resolve() / 'src' / 'services'
    source = (services / 'factory_cal.c').read_text(encoding='utf-8')
    for include in ('#include "util.h"\n', '#include "flash.h"\n'):
        if source.count(include) != 1:
            raise ValueError(f'Changed dependency: {include}')
        source = source.replace(include, '')
    cc = [a.cc, 'cc'] if a.zig else [a.cc]
    if a.zig and os.name == 'nt':
        cc += ['-target', 'x86_64-windows-gnu']
    with TemporaryDirectory(dir=HERE, prefix='nx96-cal-sectors-') as tmp:
        d = Path(tmp)
        (d / 'factory_impl.inc').write_text(source, encoding='utf-8')
        harness = d / 'test.c'
        harness.write_text(HARNESS, encoding='utf-8')
        exe = d / ('test.exe' if os.name == 'nt' else 'test')
        subprocess.run([*cc, '-O2', '-Wall', '-Wextra', '-Werror', '-I', str(services), str(harness), '-o', str(exe)],
                       check=True)
        return subprocess.run([str(exe)], cwd=d, timeout=5).returncode


if __name__ == '__main__':
    raise SystemExit(main())
