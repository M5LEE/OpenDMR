# Contributing to OpenDMR

[中文](CONTRIBUTING.zh.md)

Thanks for helping. This firmware runs on radios people use on the air, so every code change has to be built and
tried on a radio before it is reviewed. These rules come from the reviews so far; following them saves you and us
rounds of review.

## 1. Issues help most

A clear bug report, an idea, a design suggestion or a description of a fix is usually worth more to us than a pull
request. We would rather have a good issue than an AI-generated pull request: we fix and test on our radios anyway,
and reviewing code nobody ran costs more than writing it. If you do send code, sections 2 to 7 apply.

- For a bug: radio model, firmware version (Firmware info), what you did, what you expected, what happened. A CPS
  log or a photo of the screen helps.
- For a fix you found (yourself or with an AI assistant): open a **Proposed fix** issue with the cause and a sample
  diff. We build it in, test it on our radios and credit you; no pull request needed.
- For a feature: what you want to do on the radio, not only how it should be built. A new feature is agreed in an
  issue before anyone writes the code; a pull request for a feature nobody agreed on is closed.
- Something declined in a review (a feature, a setting, a behaviour) stays out. Don't bring it back in another pull
  request; if you think it should be reconsidered, say why in an issue.

## 2. Only tested pull requests

- Open a pull request only when the checks in sections 3 and 4 are done, and say in the description how you tested
  it. Until then, keep the work on a branch of your fork.
- A pull request that was not tried on a radio is closed, whatever else it has (a build, host tests).
- Drafts are not reviewed, and a draft is closed automatically 7 days after it was opened. Open a new pull request
  when it is tested.
- Pull requests go to `develop`. `main` only takes the releases, merged by the maintainer; a pull request to `main`
  is closed automatically.

## 3. Build with the repository's toolchain

- Use the toolchain described in the [README](README.en.md#building) (GNU GCC 13.3.0 `csky-elfabiv2-gcc` from
  `tools/toolchain`, on Windows `toolchain/csky-gnu-win64`). The firmware is only built and tested with it.
- Run the whole build in `src/` (`make clean && make`), not just the files you changed. It must finish with **no new
  warnings** and print `CPU: ck803s, multilib ck803`.
- Don't change build files, `src/hal/newlib.c` or other shared code to make another toolchain work. If you need that,
  open an issue first.

## 4. Test on a radio

- Flash your build (`py tools\debug\fw_update.py src\build\opendmr.bin --port COMx`) and use the feature the way a
  user would: the keys, the screens, the result on the air.
- Check what your change touches nearby, for example the other modes, scanning, dual watch, or what the screen does
  after a power cycle.
- If something is saved (settings, channels, the codeplug), switch the radio off and on and check that it is still
  there.
- Write the test in the pull request: radio model, what you did and what you saw. If it needs traffic you don't have
  (a trunked system, a repeater, a reflector), say what you used instead, for example a hotspot or a second radio in
  direct mode.
- Host tests are welcome in addition, never instead. Put them next to the code they test (`dmr_soft/c/`, `nxdn/c/`,
  `m17/c/`, `p25/c/test/`); don't add a top-level `tests/` directory with stubs of the firmware.

## 5. One change per pull request

- Branch from the current `develop` and send the pull request to `develop`.
- One feature or one fix per pull request. Don't stack unrelated changes, and don't carry the commits of your other
  pull requests. If a change really needs another one first, say so and keep it as small as possible.
- Leave out changes that are not part of it: `.gitmodules`, the README, translations, formatting of untouched code.

## 6. What the change must keep

- **Code style**: [docs/coding-style.md](docs/coding-style.md); format with `clang-format -i <file>`
  (`.clang-format`, clang-format 19).
- **Texts on the screen**: new strings go into `tools/text/languages/en.json`, then run
  `py tools\text\gen_text.py`. Never write user-visible text straight into the C code. Translations live in
  [opendmr-languages](https://github.com/va3bpf/opendmr-languages), not in this repository.
- **Saved data**: say which settings bits or codeplug bytes you use and why they were free. Data saved by an older
  version must keep working (convert it); going back to an older firmware does not need to work.
- **Manuals**: a change users can see goes into both manuals, `docs/manual.en.md` and `docs/manual.md`.
- **CPS**: codeplug editor changes go to [opendmr-cps](https://github.com/va3bpf/opendmr-cps).

## 7. Licence and sources

- Contributions are accepted under this repository's licence ([LICENSE](LICENSE), [NOTICE](NOTICE)), including its
  no-commercial-use term.
- Don't add code or data you may not share under it: no code from the stock firmware, no vendor codec, nothing
  copied from projects with an incompatible licence. Name the source of anything you ported.
