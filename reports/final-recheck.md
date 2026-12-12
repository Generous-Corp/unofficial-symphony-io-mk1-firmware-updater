# Final re-check after the corrections

Date: 2026-12-12. Private. Independent check of `reports/fixes-after-review.md`. Nothing was fixed or changed in `engine/`, `sim/`, `ref/`, `tests/`, `Makefile` or `app/`. No hardware was touched: nothing was opened or sent to a USB device, `build/symfw` was not run, nothing was committed. Everything I added is scratch under `build/recheck/`.

## Verdict

**Not accepted yet, for one reason.** The blocker and the two major defects of the final reviews are corrected, as reported, and the tests that show it are real. One case next to the recovery-flag defect is still open: with the recovery flag the engine writes a module image to a slot that a healthy unit reports as **empty** or as a **MicPre8** (section 3). The builder's report lists this as a decision for the owner; I ran it, and it does write. Everything else below is minor.

## 1. `make clean && make test`

Run at the repository root on the tree as found, alone in the checkout: **exit 0, 312 tests, 0 failed**, 594 s.

| Suite | Tests | Failed |
|---|---|---|
| Stage 1, `build/sim-tests` | 56 | 0 |
| Stage 2, `build/ref-tests` | 24 | 0 |
| Stage 3, `build/engine-tests` | 113 | 0 |
| Stage 4, `build/compare-tests` | 98 | 0 |
| Review, `build/review-tests` | 21 | 0 |

Log: `build/recheck-make-test.log`. No test is reported as skipped. The four link checks pass (no test binary links IOKit; `build/symfw` does and is not run by any target).

Regressions looked for:

- `build/compare/COMPARISON.md` from this run is identical to `reports/COMPARISON.md`.
- The whole output of stage 4 (comparison, negative tests, stops, findings and all 21 fault-injection tests with their case counts) is identical, line for line, to the builder's final run and to the last run before the corrections (`build/repair3-make-test.log`).
- Stage 3 output differs from the run before the corrections in one line: `recovery_flag_refuses_recorded_values_that_have_no_module_image` has 8 checks where it had 4 (the changed test, below).

## 2. The three defects of the reviews

### Blocker: the run moved to the unit that was not selected. Corrected.

Code (`engine/engine.cpp`): one location per flow, `unitLocation_`, set in `selectUnit` (:539). `waitReturn` (:1052-1105) skips every device at another location and the "one unit listed" line is gone. `enterUpdateMode` (:736-787) takes only an update-mode device at the unit's location. `adopt` (:564-573) refuses any other location. The reopen after re-enumeration (:855) and the row 8 report (:867-883) use the same location. Every caller of `waitReturn` (`recover`, `awaitAppMode`, `ensureFreshUpdateSession`) and every flow goes through these.

Tests: the review's four two-unit tests (`tests/review/test_wrong_target.cpp`, last modified 03:41, before the corrections at 05:25 to 05:35) pass unchanged; the five `location_*` tests pass.

My own checks:

- Mutants (scratch copies of the corrected engine, `build/recheck/mut/`): the location test removed from `waitReturn` (with and without `adopt`'s check) fails 7 and 5 of the 21 review tests; removed from `enterUpdateMode` fails 2.
- Seven new two-unit scenarios (`build/recheck/probe.cpp`), none of them in the repository's tests, all pass with 0 requests to the other unit and none of its flashes changed:
  - Force Updates of A (seven written sections), A taking 30 s to enumerate after every restart, no fault.
  - The other unit already in update mode when A is flashed.
  - Two units and no `--location`: refused with nothing sent to either.
  - The unit in update mode named while the other is in app mode.
  - A failed B.4 row 4 followed by power loss at `40 F0` (the B.7 recovery path).
  - `arm-leave` with power loss at DETACH.
  - `leave` with power loss.

Not covered, and stated by the builder: a unit swapped onto the same port during a restart cannot be told from the selected one, because no serial number is read.

### Major: the recovery flag overrode a board type the unit reports. Corrected for board types 2 to 7; see section 3 for 0 and 1.

Code: `recordedContradictsUnit` (`engine/engine.cpp:125-143`), called in `Engine::flash` before the recorded values are used (:1636-1642), so before "enter update mode". Tests: the review's test passes unchanged; four added tests pass. Mutants: the whole check switched off fails 4 tests; the board-type line alone fails 1 (the blank-module test).

### Major: SPEC D17. Implemented in the engine and the tool, within the limits the builder states.

Code: `Engine::run` (:362-400) asks the host to keep the Mac awake for every flow except `observe`. `runSection` (:1343-1346) opens the window immediately before block 0 and closes it after `40 F0`; `run` closes it after a stop. `requireAwake` (:636-645) refuses `flash` and `update`. `engine/symfw.cpp` refuses SIGINT, SIGTERM, SIGHUP and SIGQUIT inside the window. Tests: seven `d17_*` tests pass, two of them by running `build/symfw-nohw` with the simulator. Mutants: window never opened fails 2; window closed before the end sequence fails 1; awake refusal removed fails 1.

Confirmed limits (all stated by the builder): `hostKeepAwake` is linked into `build/symfw` only and has never run; SIGTSTP handling is untested; whether `app/` supplies the two callbacks is unknown.

### Changed test expectations

Only one existing test file changed (`tests/engine/test_engine_checks.cpp`, compared with the copy from before the corrections in `build/review-wt/tree`). Neither change weakens a test:

- The row 8 sentence now requires that a device at another location is named and not taken as the unit.
- `recovery_flag_refuses_recorded_values_that_have_no_module_image` keeps its old assertion on a unit that reports no type for the slot, and adds the old unit as a contradiction case.

`sim/`, `ref/`, `tests/sim`, `tests/ref` and `tests/compare` are byte-identical to that copy.

## 3. Still open: the recovery flag writes to a slot the unit reports as empty or as a MicPre8 (major)

`recordedContradictsUnit` treats only a reported board type of 2 to 7 as the unit's answer (`boardInstalled`, `engine/decide.cpp:81`). Two scratch runs on a healthy simulated unit (main FPGA 73, primary board present), `flash --target slot2 --recovery --recorded type=4,rev=1,status=B4,version=06 --image optionfpga_ad16.bin`:

| Slot 2 of the unit | Unit reports | What the engine did |
|---|---|---|
| Empty, no flash | board type 0 | Entered update mode, sent `40 F4 03`, DETACH and block 0. The bootloader never answered again; stop after 180 s with "the secondary module's FPGA image is erased or incomplete", which is not what happened |
| MicPre8 | board type 1 | Sent all 5339 DNLOAD requests of the AD16 image, then stopped at verification |

Why it matters:

- SPEC E.4: "Refuse when the slot's board type is not 2..7" and "An empty slot is never selected for writing: with no flash present the bootloader's erase loop has no timeout and can hang it."
- The firmware decodes board types from the main FPGA's BoardCfg1 register (APP `SymphonyIOMainFPGA.cpp:296-379`, read for this check). MicPre8 is a decoded value of its own (`case 0x50`), and "none" is what an empty slot gives. By the builder's own argument in D-F2 these are as much the unit's answer as 2 to 7 while the main FPGA runs.
- `DISCREPANCIES.md` D-F2 is titled "The recovery flag never overrides what the unit reports" and `engine/engine.hpp:107-110` says "the unit's own answer is never overridden". For types 0 and 1 that is not so. The body of D-F2 and the builder's notes do say 0 and 1 are accepted, as the SPEC's "may no longer be readable" case.

The other side, for the owner: what a real unit reports for a slot after a failed module write is open (SPEC G.1-2). If hardware reports 0 there, refusing type 0 would block the only recovery over USB. By source it would not report 0, and a secondary slot reads 0 only when the primary board is absent. Type 1 has no such argument.

It needs the recovery flag and wrong recorded values on a unit with an empty or MicPre8 slot. The owner's unit (AnalogAES, AD16) is not in that case.

## 4. Minor findings

| Finding | Where | Evidence |
|---|---|---|
| A refused quit is not acted on later | `engine/symfw.cpp` (`writeWindow`) | After the window closes the tool prints "quitting is possible again" and continues with the next section of an Update; the person must ask again between two writes |
| The window closes at `40 F0`, before the 4 s wait of B.6 E5 | `engine/engine.cpp:1345-1350` | SPEC D17 says "the end of B.6". The unit restarts 50 ms after `40 F0` whatever the host does, so nothing is at risk |
| A quit between sections can leave the unit in update mode | `engine/symfw.cpp` | Outside the window a signal ends the tool at once, also between "enter update mode" and block 0. Nothing is written; `leave` recovers |
| Test hook in the shipped tool | `engine/symfw.cpp:75-85` | `SYMFW_SIM_TEST_SIGNAL`, read with `--transport sim` only (stated by the builder) |
| Single-stage targets are not locked | `Makefile` | Only `make test` takes the lock (stated). A second `make test` during mine was refused: "another make test is running", exit 2, nothing run |

Unchanged and stated by the builder, not re-examined: status byte 0x00 leading to a Safe main FPGA write; X1 to X3 without a SPEC D-number; mutants s50, m08, m21; the simulator's other switchable assumptions; fault injection kinds; the `ref/` findings; `make test-faults-exact` not run after the corrections (I did not run it either).

## 5. Claims checked

| Claim | Result |
|---|---|
| 312 tests, 0 failed, exit 0 from a clean tree | True |
| `COMPARISON.md` unchanged | True |
| The review's failing tests pass unchanged | True (file time and content; they fail again with the correction removed) |
| Other unit receives 0 requests in every location test | True, and in seven more scenarios |
| Second `make test` refused | True |
| D-R1 line labels corrected | True (GUI:1089 hardware revision, 1178 module FPGA, 1360 XMOS, 1421 main FPGA, all wLength 3) |
| Correction notes in `stage-engine.md` and `stage-compare.md` | Present |
| "The recovery flag never overrides what the unit reports" (D-F2 title, `engine.hpp`) | Not true for reported board types 0 and 1 (section 3) |
| 14 mutations, 13 caught | Not re-run; my own 8 mutations of the same three corrections are all caught |

## 6. Scratch files

All under `build/recheck/`: `probe.cpp` and `probe` (nine scenarios; the two recovery ones fail by design, see section 3), `mut.py`, `linkmut.sh`, `mut/k1..k8` (mutated engine copies and their test output), `cmp-*.txt` and `eng-*.txt` (stage output extracted from the logs). `build/recheck-make-test.log` and `build/recheck-make-clean.log` are at `build/`. I re-ran `build/review-tests` on the real engine after the mutants so that `build/review/*.log` are from the real engine again.
