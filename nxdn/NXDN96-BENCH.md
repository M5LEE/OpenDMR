# Experimental NXDN96 simplex — `nx96ptt6`

This branch is based on OpenDMR `v0.12.2` (`b3f9fa87b566353fc988f95a03fa001b72291b55`). It is a source-only bench snapshot, not an official release or a recommendation to flash a radio.

- Clear conventional 12.5 kHz NXDN96 EHR voice. The main PTT alone is the intended TX control on eligible simplex memories and VFO A/B; no side-button chord.
- An explicitly selected **Rx Only** remains authoritative. The quick-menu rate preview is receive-only. Deliberately selecting the wide rate in Channel Details on an eligible configuration preserves an existing TX permission rather than enabling saved channels in bulk.
- Wide TX requires a valid primary factory calibration table. Other modes retain their existing calibration fallback. NXDN96 trunking, encryption and EFR are outside this work.

## Verification status

A clean C-SKY CK803S build of this source reproduced the reference image byte-for-byte after replaying its recorded compile timestamps. The host suite passed 32 tests (one POSIX-only skip on Windows), and the standalone NXDN96 probes passed with synthetic fixtures.

The `nx96ptt6` reference image, build `20261208205310`, was programmed and booted on one DM-32UV with the FD6818B RF chip. Program readback matched all 223 firmware sectors. After reboot, the running build matched, all 56 checked settings sectors matched their pre-install snapshot, and factory calibration was unchanged. These are installation checks, **not** an RF test.

The earlier `nx96rx5` build received clear voice from an AnyTone in an operator test. That result does not establish RF performance of `nx96ptt6`. On-air or bench TX voice, deviation, bandwidth, and interoperability for this build remain **unverified**. No private radio data, recordings, firmware binary, or installation wrapper are included.

## Building and testing

Use the C-SKY GCC toolchain and recursive submodules described in [Building](../README.en.md#building). For the host suite, see [Testing](../README.en.md#testing). Additional offline probes are in [`nxdn/c`](c); `check_nxdn96_*.py` take the repository root as their first positional argument. Run `--help` for options. The included fixtures are synthetic; optional local PCM replay inputs are not distributed.
