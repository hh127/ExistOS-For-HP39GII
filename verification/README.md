# Verification chain (EMU-01 / EMU-02 / EMU-03 / EMU-04)

Reproducible, headless smoke + visual regression for the ExistOS firmware, built on the
external **EmuGII** QEMU fork. Everything here used to live only outside the repository
(`out/emu02`, `out/emu03`, `out/phase0`); these files make the chain reviewable and
re-runnable from a clean checkout.

| Piece | What it proves | Entry point |
| :--- | :--- | :--- |
| **EMU-02** | Build + joint boot of `rom.bin` (loader) and `ExistOS.sys` (system) reaches `SYSTEM STATUS` with no panic/timeout/psense errors, with a machine-readable verdict | `emugii_gate.py` |
| **EMU-01** | Same as EMU-02 but as the reference full-chain boot (flash injection into the NAND fixture makes loader+system a single emulator run) | `emugii_gate.py` |
| **EMU-03** | Headless LCD capture and QMP key/click injection; optional pixel diff against golden frames | `emu03_visual.py` |
| **EMU-04** | The external emulator's local display-timing patch is registered, so display conclusions can be read with the deviation in mind | `emugii-local-diff.patch`, `emulator-lock.json` |

Firmware source is **not** modified by this chain; all artifacts go to a directory outside
the repository (`<repo parent>/out/...` by default).

## Pinned external assets

See `emulator-lock.json`. Pinned: EmuGII commit `c1d2400`, QEMU submodule `29e39cbd`
(QEMU 10.1.5), NAND fixture size + SHA-256, NAND page layout (2 KiB pages, system at page
1984, offset 4,063,232, magic `EF E0 5A EF DE AF CD FE`), and the launcher/qemu binary
hashes for traceability.

`emugii_gate.py` treats a **fixture** mismatch as fatal (the injection contract would
change) and a **qemu binary/version** mismatch as a warning (a rebuilt qemu may differ);
pass `--strict-lock` to make the version check fatal as well.

`emugii-local-diff.patch` is the complete diff of the external checkout's uncommitted
change (`src/hw/display/stmp3770_lcdif.c`, +4 lines). Any conclusion about display timing
must be read with that patch applied.

## Prerequisites

* Windows host with the EmuGII checkout (default `D:\tools\existos-dev\EmuGII`) built.
* `C:\msys64\mingw64\bin` on `PATH` at run time (QEMU DLLs), or set
  `EXISTOS_PATH_PREPEND`.
* Firmware built into `<repo>/build` (or pass `--build-dir`); `emugii_gate.py` can build
  it for you when `cmake` + `make` + the `arm-none-eabi` toolchain are reachable.
* Python 3 with Pillow for `emu03_visual.py` (only used for PPM -> PNG and frame diffs).

Environment overrides (all optional):

| Variable | Default | Purpose |
| :--- | :--- | :--- |
| `EXISTOS_EMUGII_ROOT` | `D:\tools\existos-dev\EmuGII` | external emulator checkout |
| `EXISTOS_REPO` | parent directory of this script's directory | firmware repository |
| `EXISTOS_VERIFY_OUT` | `<repo parent>/out/emu02/runs` (gate) / `out/emu03/runs` (visual) | artifact root |
| `EXISTOS_PATH_PREPEND` | empty | `;`-separated PATH entries for toolchain/DLLs |
| `EXISTOS_CMAKE` / `EXISTOS_MAKE` | `cmake` / `make` | build tools for `emugii_gate.py` |

## EMU-02: serial gate

```
python verification/emugii_gate.py --check-env
python verification/emugii_gate.py --tag emu02-local --seconds 90
python verification/emugii_gate.py --skip-build --tag emu02-final --seconds 90
```

Steps: provenance -> optional cmake build (0 errors, warnings <= `--expected-warnings`,
default 9, the historical baseline) -> inject `build/System/ExistOS.sys` into a copy of the
NAND fixture at page 1984 -> boot `build/OSLoader/rom.bin` for `--seconds` with a hard
timeout -> assert serial markers -> write `result.json`.

Assertions (all must hold): `Booting...` >= 1, `System Booting...` >= 1,
`SYSTEM STATUS` >= 1, `Virtual Memory Enable.` >= 1, and zero occurrences of
`System Panic`, `Access Invalid Address`, `MTD Waiting Timeout`, `psense compare ERROR`,
`No System Installed`, `Boot Interrupted`.

`Access Invalid Address` was added 2026-12-26: an injected OOM wild-free prints
`Access Invalid Address:...` on the serial line and `System Panic![MEMORY UNMAP]` only on
the screen, so a gate relying on the literal `System Panic` marker would miss it.

Exit codes: `0` PASS, `1` assertion FAIL, `2` setup/build/inject/environment error.

Artifacts per tag: `serial.log`, `serial.log.stderr.txt`, optional `build.log`,
`result.json` (tag, git head/dirty, build stats, injection hashes, run stats, markers,
checks, verdict).

`--baseline-rom/--baseline-sys` optionally boots a second (reference) image in the same
run and records its markers for A/B tables.

## EMU-03: visual + input gate

```
python verification/emu03_visual.py --tag emu03-local --seconds 250 \
  --schedule "f2@142,200,230" --golden-set desktop2 \
  --diff-crop "22,190,553,409" --key-hold-ms 600
```

Screenshots are captured with QMP `screendump` at the requested guest-seconds; keys/clicks
are injected with QMP input events. With `--golden-set`, each captured frame is compared
against `golden/<set>/shot-<t>.png` (changed-pixel ratio must stay under
`--max-diff-ratio`, default 0.005) and `--diff-crop` restricts the comparison to the
desktop region. `--update-golden` rewrites a golden set (only for intentional UI changes;
commit the new PNGs together with `golden/manifest.json`).

Golden sets shipped: `desktop2` (boot to desktop, 3 frames) and `e03-khicas-260`
(4 frames: desktop 200/230/260 + KhiCAS banner 300). After the 2026-12-26 OP-009d
follow-up (clean first-boot frame + full-window resume repaint) the goldens are the
clean frames and the resume diff is 0.0000; the old 0.001462 (170/116,289 px) value is
historical (pre-cleanup).

Opt-in evidence helpers (default behaviour unchanged when unused):

* `--expect-marker TEXT=N` (repeatable) asserts a count of a serial marker, e.g.
  `--expect-marker "KhiCAS STACK ADDR=1"`; rows land in `result.json` under `expect`
  (`null` when unused) and a miss fails the run.
* `combo:K1+K2@<sec>` holds `K1` down, presses `K2` `--combo-gap-ms` (default 1200)
  later, then releases both; the second key is held for `--key-hold-ms`. This is needed
  for loader chords such as ON+F5 (Device Maintenance Menu), which require ON held while
  F5 goes down; a plain `<key>@<sec>` press cannot express that.

The 4-frame `e03-khicas-260` set is shipped under `verification/golden/e03-khicas-260/`
(manifest hashes updated). Reproduce the verification run with:

```
python verification/emu03_visual.py --tag e03-inrepo --seconds 315 \
  --schedule "f2@142,200,230,260,enter@265,300" \
  --golden-set e03-khicas-260 --diff-crop "22,190,553,409" --key-hold-ms 600
```

Generation history and earlier verification runs are recorded in
`audit/04-emu-harness-E01E02E03E06.md`.

## Refreshing the pins

Pins change only when the external emulator or the NAND fixture changes:

1. Update `emulator-lock.json` (commit ids, fixture size/SHA-256, binary hashes).
2. If the fixture changed, re-capture `golden/*` with `--update-golden` and refresh
   `golden/manifest.json`.
3. Record the change in `audit/03-design-OP-044.md` and `audit/09-device-pending.md` if it
   changes what a gate can conclude.
