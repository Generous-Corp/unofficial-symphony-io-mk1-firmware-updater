# Stage 4: side-by-side comparison and fault injection

> **Corrected after the final reviews (2026-12-12).** Three reviews of the finished work found a blocker and two major defects in the engine that this report does not describe: with a second unit attached a run could move to the unit that was not selected and write it; the recovery flag overrode a board type the unit reports; SPEC D17 was not implemented and was missing from the lists below either. All three are corrected. What changed, the tests, and the current `make test` numbers are in `reports/fixes-after-review.md`; where this report and that one differ, that one is current. Stop sentences quoted below may have been reworded since.

Date: 2026-12-12, revised twice the same day: an independent review rejected the first version, and a second review rejected the revision on one hole in the fault test. Private.

No hardware was touched: every run on both sides is against the simulator in `sim/`. `build/symfw` (the binary with the real transport) was compiled and never run. Apogee's updater was not run; its five source files are compiled by path, unchanged, as in stage 2. Nothing was committed, pushed, installed, signed or published. `app/` was not touched.

The tables with every flow are in `reports/COMPARISON.md`, which the test binary writes itself.

## Result

`make clean && make test` at the repository root: exit 0, **291 tests, 0 failed** (`build/repair3-make-test.log`).

| Suite | Tests | Failed |
|---|---:|---:|
| Stage 1, `build/sim-tests` | 56 | 0 |
| Stage 2, `build/ref-tests` | 24 | 0 |
| Stage 3, `build/engine-tests` | 113 | 0 |
| Stage 4, `build/compare-tests` | 98 | 0 |

The 98 stage 4 tests:

- 49 flow comparisons and 3 tests of the comparison itself
- 4 start-image comparisons (16 pairs) and 1 test that they can fail
- 9 negative tests
- 6 tests for the findings of the first round
- 5 tests of the stops that follow a restart (1 new: the clause about the restart)
- 18 fault-injection tests
- 3 tests of the fault check itself (new)

The run takes about 10 minutes on this machine, nearly all of it fault injection. Three link checks (not counted) fail the build if a test binary can reach IOKit.

## What the second review found, and what was done about each point

The second review ran everything again, found the numbers as reported, and rejected the stage on one hole in the fault test. It listed four smaller points. All five are below.

### A. The fault test accepted "erased or incomplete" said of a flash nothing had been sent to (major; fixed)

- The hole: when the engine says "erased or incomplete" and the image is in fact whole, the test accepts it in three cases the host cannot tell apart. The third case was "the flash holds what it held when the section started". That is also true of a flash that was never touched, at any request, including before block 0. A stop that wrongly said "erased" after a failed DETACH passed (the reviewer's mutant M3).
- The engine as shipped makes no such statement. The defect was in the test, and the sentence in the report that "any other such case fails the test" was not true.
- Fixed in `tests/compare/test_faults.cpp` (`worseCaseAccepted`):
  - none of the three cases applies before block 0 of the section has been sent (SPEC B.4: after row 11 nothing has been erased or written);
  - the third case now also requires that the simulator in fact erased part of that flash since the section started, read from its erase counter.
- The counts did not change: 12 456 worse-case statements, as before. No case had relied on the hole.
- Tests added:
  - `faults_worse_case_rule`: the rule case by case, 170 checks.
  - `faults_reject_erased_stated_before_block_0`: on the flow and unit of `faults_flash_slot2`, the engine's own block-0 stop (taken from a real failed block 0) replaces the stop of every case whose fault is before block 0. 20 request positions, 140 cases, 128 stopped, and all 128 are reported. The other 12 complete, on requests the SPEC says to survive.
- The reviewer's mutant M3, unchanged, against `faults_flash_slot2`: now detected.

### B. X1, X2 and X3 have no SPEC D-number (minor; still open)

Not resolved, as before. It needs the owner of the SPEC; see point 5 below.

### C. D14 took any number of version reads (minor; fixed for the engine's side)

- Fixed in `tests/compare/common.hpp` (`enginePasses`). In every stretch of app-mode requests the engine must make exactly one pass of SPEC B.2: rows 2 to 5 in order, then exactly the rows the SPEC gives for what the unit answered in that pass, then row 12. No row twice, none missing, no second pass.
- The rows are worked out in the test from the SPEC text (A.3 item 3 for "can report", board types 2 to 7 for "installed"), not from the engine.
- Tests added to `compare_rules_reject_a_changed_trace`: a second pass after the section, one read repeated, one read left out. Each must be unmatched.
- All 49 flows pass with the stricter rule; no number in the table changed.
- Not bounded: the original's own extra reads. They are whatever Apogee's code sends; each must be a B.2 read, but their number is not checked against anything.

### D. "The unit was told to restart" when `40 F0` had not been acknowledged (minor; engine fixed, D-C12)

- The engine recorded a written section as "... and the unit was told to restart" whatever `40 F0` returned.
- Fixed in `engine/engine.cpp` (`restartClause`, `endSequence`, `sendLeave`, `recover`). The clause is now one of:
  - "and the unit was told to restart", only when the unit acknowledged `40 F0`;
  - "and the request to restart (40 F0) was sent but not acknowledged (<result>)".
- The host cannot tell a request that never arrived from one whose answer was lost, so the sentence says what the host saw.
- The same for "start image" and for the leave (SPEC B.7) that follows a stop with nothing written.
- No request, wait or decision changed. The traces are the same as before.
- Tests added:
  - `stops_restart_clause_is_what_the_host_saw`, 80 checks, including the reviewer's case;
  - in fault injection, every sentence that names completed work must carry the clause, and it must agree with the simulator's record of each `40 F0`.
- One branch is reached only by the `stops_` test, not by fault injection: the leave after a stop whose own `40 F0` is not acknowledged needs two failures in one run.

### E. The exact fault run had not been run again (minor; run again)

- `make test-faults-exact` was run again on the sources of this revision, after the last source change (`build/repair3-exact.log`).
- Result: exit 0, 21 tests (the 18 flows and the 3 tests of the check), 0 failed.
- 16 680 recoveries carried out, one for every distinct flash content; all 1 323 003 stopped cases recovered; 12 456 worse-case statements; 256 191 cases recovered in another mode; 139 041 with an FPGA flash that loads the same image. The same figures as the run of the first revision.
- It is still a separate target and not part of `make test`: it takes about 30 minutes here.

## What the first review found, and what was done about each point

### 1. A record that was not true: what the original does after a failed image-type request (the reason for the rejection)

- `DISCREPANCIES.md` entry D-C8 said the original sends no DETACH after a failed `40 F4` and offered that as a correction to SPEC D12. It was wrong, and it had not been measured: the test counted only data blocks on the original's side.
- What the source says (`DFU_functions.cpp:345-354`): a failed `SetFlashType` only sets the return code. `EnterDFU(0)` on line 354 is outside the `if`/`else`, so DETACH and the three port calls after it are made anyway. The download is skipped (line 366). SPEC B.4 row 5 and SPEC D12 already say this; the SPEC needs no correction.
- Fixed:
  - D-C8 is rewritten and says that its earlier text was wrong.
  - `negative_image_type_not_confirmed` now asserts, for each of the three FPGA targets on the original's side: one `40 F4`, which failed; one DETACH, after it, which succeeded; three port calls; no data block; no flash changed; failure reported.
  - The row in `reports/COMPARISON.md` section 2 now reads "different (SPEC D12, B.4 row 5)" with those numbers. It no longer says "same".
- The engine was right and is unchanged: it stops at the failed `40 F4` with no DETACH, no port call and no block.

### 2. Stops that fault injection never reached, and one that did not say what was written

Engine defect, fixed at its root (`Engine::conditionText`, D-C10):

- Four stops come after the unit was told to restart: not-returned, returned-in-update-mode, verify-mismatch and reset-not-taken. The first three said only where the unit was.
- In the case the review found, the module flash had been completely rewritten and the sentence was only "The unit has not come back on the bus."
- While fixing it I found a sentence that was false: reset-not-taken always said "The image was written", also after SPEC B.7 alone or `start image`, where no image is written. No single failed request reaches that case; a unit that acknowledges `40 F0` and does not restart does.
- Each of the four now starts with what the run has put on the unit, then says where the unit is. The three forms are:
  - "This run had already completed: <file> was written to the <flash> and the unit was told to restart." (The clause about the restart now depends on whether `40 F0` was acknowledged: point D above.)
  - "... the unit was told to start image N ..."
  - "Nothing was written."

Tests added:

- **Nobody at the unit.** Wherever the engine asks, during a faulted run, for the unit to be switched off and on, fault injection now runs that case a second time with nobody doing it. 66 such cases in the 18 flows:
  - all 66 stop as not-returned;
  - all 66 state the flashes as the simulator has them;
  - all 66 recover when the third sentence is followed, and each of those recoveries is carried out in full, without sharing.
- **Every stop must state the flashes.** In every fault case the condition sentence must say what was or was not written. A stop that only names a mode, or only says the unit is gone, fails the test.
- **Four tests in `tests/compare/test_stops.cpp`**, one per stop. Each produces the stop after a write and with nothing written, and holds the sentence against the simulator's flashes and mode.

What remains true: one failed request, with or without a person, never produces returned-in-update-mode or verify-mismatch. The fault table has no case of either. They are covered by the four `stops_*` tests, which use unit conditions instead: an image that does not start, a unit that answers another version, a unit that does not restart.

### 3. Start image was not compared with Apogee's `SymphonyIOSetImage`

The first report said the single-target flows had nothing to compare with. For start image that was wrong.

- Added: `compare_start_image_from_*`, 16 pairs (each of the four running modes to each of the four images).
- Apogee's `DFUClass::SymphonyIOSetImage` runs through `ref/` and the engine's `startImage` runs on an identical unit.
- Both traces are first held against what the source and SPEC B.9 give.
- Result in all 16 pairs:
  - "enter update mode" and the four requests to the update-mode device are the same on both sides, in the same order;
  - flashes, boot selector, restore id and product id end identical;
  - with no interface object the original returns 0 and leaves the unit in update mode;
  - two runs are identical.
- The engine sends 12 requests before "enter update mode" that the original does not (identify, ten version reads, running image id). SPEC B.3 row 2 requires them, but section D has no number for them. The test reports them as **X3** (D-C11).

### 4. "Ended as the clean run ends" overstated the recovery goal

The goal is now stricter where it can be, and counted where it is not.

- Every flow except an Update or Force run that writes XMOS images must end in exactly the clean run's mode, boot selector and restore id. Before, single-image flows were also allowed another mode.
- An Update or Force run that writes XMOS images ends in the mode the unit was in when that run started. A recovery that starts from another mode therefore ends in that other mode. **312 510** of the 1 323 003 recovered cases ended that way (Force 106 996, everything 111 372, from update mode 94 142).
- **139 041** recovered cases, all in the from-update-mode flow, ended with an FPGA flash that is not byte-identical to the clean run's but loads the same shipped image. The recovery there is a Force run, which rewrites a main FPGA the clean run never touched.
- Both numbers are known for the recoveries that were carried out. A case that shares a condition takes the numbers of the recovery it shares, so the first number is an estimate: the exact run, which shares less, counts 256 191 (see (c) below).

### 5. X1 and X2 have no SPEC deviation number: still open

Not resolved. This needs the owner of the SPEC. There are now three such labels; each is counted in `reports/COMPARISON.md` and checked for exactly the requests described.

| Label | Difference | Requests | What a decision would be |
|---|---|---:|---|
| X1 | The original reads its whole set of versions twice when a unit is selected (GUI:1536-1557); the engine reads once, as SPEC B.2 says. Read requests only. | 466 in 49 flows | Add a D-number, or have the engine read twice |
| X2 | A unit found in update mode: the engine first restarts the bootloader (SPEC B.7) and enters update mode again. This includes `40 F2`, `40 F0` and a second `40 F1`, which the original does not send. | 32 in 2 flows | Add a D-number, or remove the restart |
| X3 | Start image: the engine's reads before "enter update mode". | 12 in each of 16 pairs | Add a D-number |

I did not remove the X2 restart. Without it, an image-type selection left by an earlier, stopped run could send an XMOS image to an FPGA flash. That is a safeguard I will not drop on my own.

### 6. Small weaknesses in individual checks

- **Module slot.** The "holds the shipped file" check accepted either slot. Each flow now names the slot, from the unit's configuration. The test requires the file in that slot's flash, erase and program counts above zero for it, and zero for every FPGA flash the flow does not name, on both sides.
- **Comment.** The comment about slot 1 of the owner's unit is corrected: AnalogAES revision 3, which takes `optionfpga_p3.bin`.
- **D8.** A `C0 A6` read counts as D8 only as the last request of a pass of version reads. The number per flow must be one per pass: sections + 1, or sections for a unit found in update mode.
- **Board types 2 and 3.** Both are now written with revision 7 (p2) and with another revision (p3), in each slot, normal and Safe. That is 8 more flows; `compare_flows_cover_both_revisions_of_both_8x8_boards` checks the coverage.

## What was asked and what is done

### (a) Every flow and every image, original against engine: done

- 49 flows. Unmatched differences: **0 in all 49**.
- Totals: engine 852 926 requests, original 852 441.
- Differences by label: D2 47, D3 0, D5 0, D6 234, D7 468, D8 164, D14 744, D15 420, D16 424 882, X1 466, X2 32.
- Flashes, boot selector and restore id are byte-identical on both sides in 49 of 49.
- All 19 shipped images are written in at least one compared flow (`compare_flows_write_every_shipped_image`).
- Start image: 16 pairs, as in point 3 above.
- Not done as the task words it: X1, X2 and X3 are accepted without a D-number (point 5).

### (b) Original with no interface object: done

- In all 49 flows the original sent no DETACH and no data block and changed no flash, while reporting success or staying in its update loop.
- The engine, on the same unit, completed the write and verified it.
- The same holds for start image in all 16 pairs.

### (c) Fault injection at every request of every engine flow: done, with the limits below

- 18 flows, 189 097 request positions, 7 fault kinds each: error, timeout, stall, power loss, and error, timeout and power loss after the unit had executed the request.
- **1 323 745 cases** = 1 323 679 with a person at the unit + 66 with nobody switching it back on. 0 failed checks.
- Of the 1 323 679: 1 323 003 stopped, 676 completed. All 676 are on requests whose failure the SPEC says to survive.
- After the fault no case sent a request that can erase or write.
- The engine's sentence about the unit was compared with the simulator in every stopped case:
  - 1 310 547 stated it exactly;
  - 12 456 stated the worse of two cases the host cannot tell apart;
  - 0 made no statement about the flashes.
- Recovery: every stopped case was followed as its third sentence says. All recovered within 2 runs, to the goal described in point 4.

Limits:

- **Shared recoveries.** In `make test`, cases that stop in the same condition share one recovery run: 623 carried out, 3 253 more as a spot check. The 66 nobody-there recoveries are not shared.
- **The exact run.** `make test-faults-exact` carries out one recovery for every distinct flash content. It is not part of `make test` because of its length. Run again on this revision (`build/repair3-exact.log`): exit 0, 21 tests, 0 failed, 16 680 recoveries carried out, all 1 323 003 stopped cases recovered.
- **The other-mode count depends on the sharing.** The exact run counts 256 191 cases recovered in another mode (85 397 in each of the three flows); the default run counts 312 510. The difference is in cases that inherit the number from the recovery they share, so the default run's figure is an upper estimate, not a measurement. The FPGA figure is 139 041 in both runs.
- **Two stops are not reached by a single failed request** (point 2).

### (d) Negative tests: done, 9 of 9

| Test | Cases |
|---|---|
| Wrong image for the board | every other module image, both slots, and a wrong file under the right name |
| Wrong family | 5 requests, and the Safe choice compared with the original |
| Corrupted image byte | 57 |
| Empty slot | refusal, and the Update compared with the original |
| 512-byte-page module | both slots |
| Implausible status byte | 1 unit, both sides |
| Hub and low-speed refusal | 72 |
| Unknown bootloader version | 45 |
| Image type not confirmed | 18 engine cases, 3 runs of the original |

Where the original has a counterpart it was run in the same situation. Section 2 of `reports/COMPARISON.md` says what each side did.

### (e) Determinism: done

Each of the 49 flows and 16 start-image pairs is run twice on each side. Traces and flashes are identical both times.

## Defects found and fixed at their root

In the second revision:

1. **The restart clause** (D-C12, `engine/engine.cpp`): point D above.
2. **The fault test's third accepted case** (`tests/compare/test_faults.cpp`): point A above. A defect in the test, not in the engine.

In the first revision:

1. **Sentences after a restart** (D-C10, `engine/engine.cpp`): point 2 above. One of them was false in a case no test reached.
2. **D-C8** (`DISCREPANCIES.md`): a false record, corrected, with the assertions that would have caught it.

In the first round (all in `engine/`, unchanged since):

1. The missing 5 s wait after an XMOS image (D-C2).
2. Two untrue sentences (D-C6).
3. Main FPGA recovery reported as a failure (D-C5).
4. Recovery advice that did not recover (D-C3).
5. The Ethernet section on a unit whose Symphony image does not start (D-C4).

No defect was found in `sim/` or `ref/`.

Files changed in the second revision:

- `engine/engine.cpp`, `engine/engine.hpp` (the restart clause only)
- `tests/compare/test_faults.cpp`, `test_stops.cpp`, `common.hpp`, `test_compare.cpp`, `report.hpp`
- `DISCREPANCIES.md` (D-C12 added)
- `reports/COMPARISON.md`, and this report

Files changed in the first revision:

- `engine/engine.cpp` (`conditionText` only)
- `tests/compare/common.hpp`, `faults.hpp`, `report.hpp`, `test_compare.cpp`, `test_faults.cpp`, `test_negative.cpp`
- `tests/compare/test_stops.cpp` (new)
- `DISCREPANCIES.md` (D-C8 rewritten, D-C10 and D-C11 added)
- `reports/COMPARISON.md`, and this report

## Did the tests notice a wrong engine?

This revision (`build/repair3-mut/run.py`, results in `build/repair3-mut/result.txt`; controls pass):

| Error introduced | Test | Result |
|---|---|---|
| failed DETACH reported as "erased or incomplete" (the reviewer's M3) | `faults_flash_slot2` | detected |
| always "the unit was told to restart" (as it was) | `stops_restart_clause` | detected |
| the same | `faults_flash_xmos_hd`, `faults_flash_slot2` | detected, at `40 F0` |
| the leave after a stop always says "told to restart" | `stops_restart_clause` | detected |
| one version read more after a section | `compare_update_secondary` | detected |
| one version read fewer after a section | `compare_update_secondary` | detected |

Earlier rounds:

Each error was made in a copy of `engine/engine.cpp` under `build/`, and the test that should object was run. These are one-time checks, not part of `make test`. The controls (unchanged copies) pass.

New tests of this revision (`build/repair2-mut/run.py`, results in `build/repair2-mut/result.txt`):

| Error introduced | Test | Result |
|---|---|---|
| not-returned says only where the unit is (the sentence as it was) | `stops_not_returned` | detected |
| the same | `faults_flash_slot2` | detected, in the nobody-there case at `40 F0` |
| not-returned claims nothing was written | `faults_flash_slot2` | detected |
| reset-not-taken always says the image was written (as it was) | `stops_reset_not_taken` | detected |
| verify-mismatch says only the mode (as it was) | `stops_verify_mismatch` | detected |
| update-mode return says only the mode (as it was) | `stops_returned_in_update_mode` | detected |
| start image sends `40 F5` as well | `compare_start_image` | detected |
| start image does not wait after `40 F3` | `compare_start_image` | detected |
| running image id read twice | `compare_update_secondary` | detected |

The last-but-one was not detected at first: the original has no wait there, so "not shorter than the original" passed. I added an assertion of the SPEC's 200 ms.

The ten errors of the first round were run again against the current tests (`build/stage4-mut/run.py`). Nine are detected, as before. "Block 0 sent again after a timeout" is still not detected by the fault test, for the same reason: the engine's own guard refuses the second block 0, so the run stops correctly.

Not checked by mutation: the module-slot check and the D-C8 assertions. Both are about which flash or request the original and the engine use, which a change to `engine.cpp` alone does not reach.

## Partial

- **X1, X2 and X3 are not D-numbers** (point 5). A decision is needed. Task (a) asks that every difference match D1 to D18; 466 + 32 + 192 requests do not.
- **D14 is bounded on the engine's side only** (point C).
- **Trace comparison covers the update flows and start image.** These engine flows have no counterpart in Apogee's code and are covered by fault injection and by stage 3 only: flash one image, read, plan, enter and leave, arm and leave, leave.
- **The default fault run shares recoveries by condition.** The exact run is separate.
- **Recovery does not always end in the clean run's exact state** (point 4, with the counts).
- **Two stops are reached only by unit conditions**, not by fault injection (point 2).
- **Fault flows use one board type per slot.** There is no fault flow for the Safe family or for a 512-byte-page module.
- **Hub, speed and bootloader-version negatives have no original side**: the original checks none of them.
- **Force on a unit that needs updates is not compared** (D-C9): the original only offers Force when nothing is needed.

## Missing

- No fault injection into Apogee's code, except the one failing `40 F4` of the negative test. The task asks it of the engine only.
- `observe` sends no request, so it has no fault cases.
- Nothing here has been checked on a real unit. Every statement is about the simulator, and where the simulator rests on an assumption the result does too. The clearest case is the 512-byte-page module: in the simulator's model neither side ends with a working module.
- "Was written" in the engine's sentences means every block was acknowledged and the end sequence was sent. In the simulator that is the same as the flash holding the image. On a real unit the bootloader's status byte is always 0 (SPEC B.5), so it is not proof; only the version read after the restart is.

## Open points for a decision

Behaviours the comparison showed. I did not change them, because in each the engine follows the SPEC.

1. **X1, X2, X3**: number them in SPEC section D, or change the engine (point 5).
2. **Status byte 0x00 with a blank secondary module** (D9). The engine writes the Safe main FPGA image and then refuses the module sections. The original reads 0x00 as a normal chip, writes normal images to both modules and reports success. The two units end differently.
3. **A unit with no Symphony image at all.** The engine stops after the Ethernet section and needs a second run with Force; the original completes in one run.
4. **Plain Update after an interrupted XMOS run reports "up to date"** with an image still missing. This is the original's rule, kept; the stop sentence points to Force.

## Notes for the reader of the test output

- Lines such as "Unable to perform USB transaction." and "Trouble setting FPGA flash type..." are Apogee's code printing while it runs against the simulator shim. They are not real USB activity and not failures.
- `reports/stage-engine.md` (stage 3) quotes some stop sentences as they were before the fixes of stage 4. I did not edit that report.
