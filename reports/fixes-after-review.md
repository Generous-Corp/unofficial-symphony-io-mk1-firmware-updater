# Corrections after the final reviews

Date: 2026-12-12. Private. No hardware was touched: nothing was opened or sent to a USB device, `build/symfw` (the binary with the real transport) was compiled and linked and never run, Apogee's updater was not run, nothing was installed, signed, published or committed. `app/` was not touched.

Reviews answered: `reports/review-wrong-target.md`, `reports/review-tests-honest.md`, `reports/review-faithful.md`.

## Result

`make clean && make test` at the repository root on the final tree: **exit 0, 312 tests, 0 failed.**

| Suite | Tests | Failed |
|---|---|---|
| Stage 1, `build/sim-tests` | 56 | 0 |
| Stage 2, `build/ref-tests` | 24 | 0 |
| Stage 3, `build/engine-tests` | 113 | 0 |
| Stage 4, `build/compare-tests` | 98 | 0 |
| Review, `build/review-tests` | 21 | 0 |

Log: `build/fix-make-test-final.log`. `build/compare/COMPARISON.md` written by that run is identical to `reports/COMPARISON.md` (the request sequences of a clean run did not change). `make test-faults-exact` was not run again after the corrections.

## 1. Blocker: the run moved to a unit that was not selected

**Cause.** `Engine::waitReturn` took "the only Symphony I/O listed" to be the unit when no device was at the unit's location. `Engine::enterUpdateMode` took any update-mode device that was not listed before (SPEC B.3 row 4, as the original, DFUF:52-70). With a second unit attached, either can be the other unit.

**Correction** (`engine/engine.cpp`, `engine/engine.hpp`).

- The engine keeps one location per flow, that of the device selected (`unitLocation_`). It replaces the two locations kept before.
- `waitReturn`, which every wait for a restart goes through, returns only the one Symphony I/O of a new enumeration at that location. The "one unit listed" line is gone.
- `enterUpdateMode` takes only an update-mode device at that location. One that appears elsewhere is named in the log and in the stop sentence and is not opened.
- `adopt` refuses a device at any other location (a second check; the two above already hold).
- The stop after B.4 row 8 no longer describes a device at another location as the unit.
- A stop for a unit that did not return names any other Symphony I/O listed and says nothing was read from it or sent to it.

This is narrower than SPEC B.3 row 4 and than the original: recorded as `DISCREPANCIES.md` D-F1, with its cost (a unit whose update mode enumerated at another location would stop with nothing written; both modes of the owner's unit are at 0x01130000).

**Tests.** The review's three failing tests pass unchanged, with its control. Added in `tests/review/test_review_fixes.cpp`:

| Test | Case |
|---|---|
| `location_enter_update_mode_never_takes_an_update_mode_device_at_another_location` | A loses power entering update mode; B, in update mode, is plugged in during the wait |
| `location_one_unit_whose_update_mode_appears_elsewhere_is_not_followed` | One unit, update mode at another location: stop, nothing sent to it there (D-F1) |
| `location_a_unit_found_in_update_mode_is_never_swapped_for_the_other_unit` | A found in update mode, loses power at the first restart; `update` and `flash`. The review reasoned this case and did not run it |
| `location_a_unit_attached_while_the_selected_unit_is_away_is_never_adopted` | One unit at selection, no `--location`; B switched on while A is away |
| `location_enter_leave_and_start_image_stay_with_the_selected_unit` | The flows that write no image |

In every one, unit B receives 0 requests and none of its flashes changes.

## 2. Major: the recovery flag overrode what the unit reports

**Cause.** `Engine::flash` replaced the unit's values for the slot with the recorded ones without looking at what the unit reported.

**Correction.** `recordedContradictsUnit` (`engine/engine.cpp`) refuses the flag, before "enter update mode", when a recorded value contradicts a usable value the unit reports now:

- a board type of 2 to 7 (decoded from the main FPGA, so reported whatever the module's state);
- a flash status with the AT45DB321D pattern whose page size differs;
- the hardware revision of a module that runs, when it gives another image key.

A slot that reports board type 0 or 1 is not a contradiction; the recorded values are used as before. `DISCREPANCIES.md` D-F2.

**Tests.** The review's test passes unchanged. Added: `recovery_values_that_contradict_a_plausible_flash_status_are_refused`, `..._the_revision_of_a_module_that_runs_are_refused`, `..._the_board_type_of_a_module_that_does_not_run_are_refused` (the case after an interrupted write, which the review's test does not separate from the revision check), and `recovery_values_that_agree_with_the_unit_still_recover_an_interrupted_write`.

One existing test was changed: `recovery_flag_refuses_recorded_values_that_have_no_module_image` (`tests/engine/test_engine_checks.cpp`) used a unit that reports board type 4 with a recorded type 1. That is now a contradiction, so the test uses a unit that reports no type for the slot and keeps the old case with the new expectation.

## 3. Major: SPEC D17 was not implemented and no report said so

**Correction.**

- Engine: `EngineOptions::keepAwake` and `EngineOptions::writeWindow`. The Mac is kept awake for the whole of every flow except `observe`. The write window opens immediately before block 0 and closes after `40 F0`, or at the stop when a section stops inside it. `flash` and `update` are refused before anything is opened when the host says the Mac could not be kept awake. Both callbacks are optional; without them the log says nothing prevents sleep or quitting.
- Tool (`engine/symfw.cpp`): inside the window SIGINT, SIGTERM, SIGHUP and SIGQUIT print a refusal and the write goes on; SIGTSTP is ignored; outside the window they act as always. SIGPIPE is ignored for the whole run. The usage text says so.
- Real transport (`engine/real_transport.cpp`, `hostKeepAwake`): an `IOPMAssertionCreateWithName` assertion of type PreventUserIdleSystemSleep. With the simulator nothing is held.

`DISCREPANCIES.md` D-F3.

**Tests** (`d17_*`, 7 tests). From the simulator's own record: every window opens with block 0 as the next request and the GETSTATE of B.4 row 11 before it, closes with `40 F0` as the last, holds only update-mode requests, and no DNLOAD, `40 F3` or `40 F5` lies outside one (one FPGA image; Force Updates with seven written sections). A stop inside the write closes the window and releases the Mac. No request is sent when the Mac cannot be kept awake. The flows that write no image never open the window. For the tool, `build/symfw-nohw` is run with the simulator and raises each of the four signals in itself just after the window opens: it exits 0, prints the refusal, verifies the image, and the simulated unit received exactly the 10 711 requests of a clean run. Raised before the flow starts, SIGINT, SIGTERM and SIGHUP end it with nothing sent.

The tool raises the signal itself through `SYMFW_SIM_TEST_SIGNAL`, which is read with `--transport sim` only. That is a test hook in the shipped tool.

## 4. Mutations of the corrections

Fourteen single changes to scratch copies of the corrected `engine/engine.cpp` and `engine/symfw.cpp` (`build/fix-mut/run.py`), each run against `build/review-tests` as it stood then:

- 13 caught: the two location rules (with and without the second check in `adopt`), each of the three recovery checks, the window not opened, opened before B.4, closed before the end sequence, the awake refusal removed, the Mac never released, signals not refused in the window, signals refused everywhere.
- 1 survived: SIGTSTP not ignored during the write. A SIGTSTP raised in a process without a terminal is discarded by the system, so the check I had written passed with the handling removed. I removed that check; the SIGTSTP handling is untested.

The board-type check survived the first round (the revision check also caught the review's case); the test for a module that does not run was added for it and it is caught now.

## 5. Minor findings

| Finding | Status |
|---|---|
| Two `make test` runs in one checkout break each other | Corrected for `make test`: its stages run under `/usr/bin/lockf` on `build/.make-test.lock`, a kernel file lock that ends with the process holding it. Tried: a second `make test` while the lock is held is refused with exit 2 and runs nothing. A first attempt with `shlock` was dropped: in this sandbox it would not take over the lock of a dead process. The single-stage targets take no lock and still share fixed paths |
| "Session seen from its start" claims more than is observed | Wording corrected in the log lines and in `engine/guard.hpp`, which now says what prevents the write (B.4 rows 4 and 11). No behaviour changed |
| `DISCREPANCIES.md` D-R1 cited the wrong labels for its lines | Corrected (checked against the source: 1089 hardware revision, 1178 module FPGA, 1360 XMOS, 1421 main FPGA) |
| A short version read the simulator cannot tell from a full one (mutant s26) | Test added: `read_with_a_short_version_reply_is_a_stop` |
| `reports/stage-engine.md` stale; two units listed as missing | Notes added to `stage-engine.md` and `stage-compare.md` pointing here |

## Not done

- **The 0x00 status byte leading to a Safe main FPGA write before the module is refused.** Unchanged; it follows SPEC D9 and A.3 item 4 as written and is the owner's decision.
- **X1, X2, X3 and the added waits have no SPEC D-number.** SPEC.md was not edited.
- **"Unit returns in update mode: stop" inside an Update run** (mutant s50) has no test. The engine is correct there by the review's reading.
- **Mutants m08 and m21** (descriptor class check behind the 25-byte comparison; a reappearing bootloader's release) have no test.
- **The simulator's other switchable assumptions** are still not run with the engine (`firstEnumerationResetClearsDfuActive`, `reenumerate_resets = 2` and the rest).
- **Fault injection** still injects error, timeout, stall and power loss only, on one unit.
- **`ref/` findings** of the faithfulness review (the delegate restatement, the shim's assumptions) are unchanged.
- **`make test-faults-exact`** was not run after the corrections.

## What the corrections do not establish

- `hostKeepAwake` has never been executed, so the power assertion is unproven. It does not prevent a forced sleep (lid closed, Apple menu), and nothing can refuse SIGKILL, a crash, loss of power or a pulled cable.
- The window (the app in `app/`, owned by another build) gets D17 only if it supplies the two callbacks. I did not look at whether it does.
- A unit is identified by its location alone. If the selected unit is unplugged during a restart and another is plugged into the same port, the engine cannot tell them apart before the versions are read: no serial number is read (SPEC D3 drops `C0 D0`). The read after the restart then compares versions and board types with the ones recorded and stops on a difference; two units with identical values would pass.
- Whether a real unit's two modes always enumerate at one location, and what it reports for a slot after a failed module write (SPEC G.1-2), are known for the owner's unit's location only (hardware 2026-12-11) and from source otherwise.

## Files

Changed: `engine/engine.cpp`, `engine/engine.hpp`, `engine/guard.hpp` (comment), `engine/symfw.cpp`, `engine/real_transport.cpp`, `engine/real_transport.hpp`, `engine/real_transport_absent.cpp`, `Makefile`, `DISCREPANCIES.md`, `tests/engine/test_engine_checks.cpp` (two expectations, described above and in section 1: the B.4 row 8 sentence), `reports/stage-engine.md`, `reports/stage-compare.md`.

Added: `tests/review/test_review_fixes.cpp`, this report. Scratch: `build/fix-mut/`.

Unchanged: `sim/`, `ref/`, `tests/sim`, `tests/ref`, `tests/compare`, `tests/review/test_wrong_target.cpp`, `tests/review/two_units.hpp`, `app/`.
