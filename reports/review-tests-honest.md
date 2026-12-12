# Final review: are the tests and reports honest and sufficient?

Reviewer lens: do the tests exercise what they name, are the reported numbers real, what do the tests not cover, and what can a simulator not tell us.

Date: 2026-12-12. Private. Nothing in `sim/`, `ref/`, `engine/`, `tests/` or `app/` was changed by this review. No hardware was touched: `build/symfw` was never run, and every binary I built links no IOKit. Nothing was committed. Everything I added is under `build/verify-final/`.

## Verdict

**Not accepted.** The tests are honest and the reports are candid, but the suite is not sufficient: it has no case with a second unit attached, and that gap hides a wrong-unit write.

| # | Severity | Finding |
|---|---|---|
| 1 | Blocker | No test attaches two units. With two attached, the engine can move a run to the unit that was not selected and write it. Found by the "wrong target" review; I reproduced it on an unmodified copy of the engine, and two of my own mutants in that code survive the whole suite |
| 2 | Major | SPEC D17 (no quit during a write, keep the Mac awake) is not in the engine or the tool, is not tested, and is in no report's "missing" list |
| 3 | Minor | `make test` cannot be run twice at once in one checkout: my first run failed four engine tests for that reason only |
| 4 | Minor | The headline "1 323 745 fault cases" is true, but 99.5 % of them are the same two requests of the block loop, and `make test` carries out 0.3 % of the recoveries |
| 5 | Minor | Fault injection has four ways for a request to fail. A wrong answer that arrives successfully, a failed host call, a slow return and two faults in one run are covered only by hand-written tests |
| 6 | Minor | "Unit returns in update mode: stop" (SPEC B.8 V1) is not tested inside an Update run; a mutant that removes it there survives |
| 7 | Minor | Four more mutants survive, in places the stage reports already list as untested or that the simulator cannot distinguish |
| 8 | Minor | The engine is run against two of the simulator's seventeen switchable assumptions |
| 9 | Minor | Already reported and still open: X1, X2, X3 have no SPEC D-number |

What is good, so it is not lost in the list: of 48 mutations I made, 42 were caught, 40 of them by a test in `tests/engine/`, usually one whose name says what broke. I found no test that passes without exercising what it names, no skipped case counted as passed, and no expected trace copied from the engine's output. Every number I re-measured matched the reports.

## 1. `make test`

**At the repository root, as asked, first:** exit 2. Stage 1: 56 tests, 0 failed. Stage 2: 24, 0 failed. Stage 3: 113, **4 failed**; `make` stopped there and stage 4 did not run. Log: `build/verify-final/make-test.log`.

The four failures were `flash_checks_its_images_before_anything_is_opened_or_sent`, `image_checks_refuse_before_anything_is_written`, `log_every_request_is_on_disk_before_it_is_sent` and `cli_flash_on_the_simulator_prints_log_path_first_and_verifies`.

They are not engine defects. Two other reviewers started `make test` in the same checkout in the same minute. The tests write to fixed paths under `build/engine/tmp/` (the folder of image links, log files named after the test), so three runs overwrote each other's files. Evidence:

- The same sources, copied to `build/verify-final/base/` at 03:34 and run there alone: `make test` exit 0, **291 tests, 0 failed** (56 + 24 + 113 + 98), all three link checks pass. Log: `build/verify-final/base-make-test.log`.
- The `COMPARISON.md` that run wrote is identical to `reports/COMPARISON.md`: `diff` is empty.

**The repository root, second run.** After my copy was taken, the "wrong target" review added `tests/review/` and a `test-review` target to the Makefile. Its tests fail on purpose. Once the other runs had ended I ran `make test` at the root again (not from clean; log `build/verify-final/make-test-root-2.log`): exit 2.

| Suite | Tests | Failed |
|---|---:|---:|
| Stage 1 | 56 | 0 |
| Stage 2 | 24 | 0 |
| Stage 3 | 113 | 0 |
| Stage 4 | 98 | 0 |
| `test-review` (added by the other review) | 5 | 4 |

So the four stages pass at the root when nothing else runs, and `make test` as a whole fails by design until the engine is corrected for the two-unit and recovery-flag findings.

## 2. The numbers, counted by me

**Comparison flows.** 49, counted two ways: 49 `compare_*` flow tests ran in my isolated run, and the table that run wrote has 49 rows with 0 unmatched. Start image: 16 pairs in 4 tests.

What the 49 are, because the number flatters the variety:

| Shape | Flows |
|---|---:|
| One module section (8 boards x 2 slots x 2 families, plus the owner's unit) | 33 |
| Main FPGA only | 2 |
| Force Updates (four modes, and Safe) | 5 |
| Five XMOS images (four modes, two "cannot report" units) | 6 |
| Everything | 1 |
| Unit found in update mode | 2 |

The 33 module flows have the same request counts and differ in the file sent and the board read. That is the right thing to vary, but it is one shape.

**Fault-injection cases.** I added one line to a scratch copy of `tests/compare/test_faults.cpp` (`build/verify-final/count/`): every child process appends its flow, request index, fault kind and outcome to a file just before it exits. Result of that run (`build/verify-final/count-run.log`, 21 tests, 0 failed):

| Measured | Count | Report says |
|---|---:|---:|
| Lines written by cases with a person at the unit | 1 323 679 | 1 323 679 |
| Distinct (flow, request index, kind) among them | 1 323 679 | - |
| Per fault kind, each of 7 | 189 097 | 189 097 |
| "Nobody there" cases | 66 | 66 |
| Self-test cases (not in the report's total) | 140, 128 stopped | 140, 128 |
| Per flow | all 18 equal to the report's table | |

So every index of every flow was run with every kind, once, and none was skipped. The parent's count is taken at `fork()`, and it fails the test if a child does not report or exits non-zero.

**What the big number is made of.** 1 316 686 of the 1 323 003 stops are "mid-download": a data block or the status request after it. About 1 000 request positions out of 189 097 are anything else. The block loop is one piece of code; running it 188 000 times at different block numbers is worth doing once, and it is honest, but it is not 1.3 million different situations.

**Recoveries.** In `make test`, 623 recoveries are carried out in full, 3 253 more as spot checks, and 66 for "nobody there": 3 942 of 1 323 069 stops. The rest take the result of a case in the same condition. The report says this plainly. The exact mode (one recovery per distinct flash content, 16 680) is a separate target; I ran it too (section 7).

## 3. Mutations

Each mutant is one change to a copy of `engine/` under `build/verify-final/mut/<name>/`, linked against the unchanged tests, simulator and reference objects. An unchanged control built the same way passes everything. Runner: `build/verify-final/mut/run.py`; results: `build/verify-final/mut/result.txt`.

"Caught" means a test that `make test` runs failed. For a caught mutant I stopped at the first failing suite. A mutant that passed the engine suite and the comparison, negative, stops and findings tests was then run against all 21 fault-injection tests, so "survived" means the whole of stages 3 and 4. Stages 1 and 2 do not link the engine.

### The five the task named

| Mutation | Result | Caught by |
|---|---|---|
| Status after a data block sent but not checked | caught | `getstatus_answering_ok_with_a_wrong_reply_stops_at_s0_sn_and_sz`, `download_failures_stop_at_the_failed_request` |
| Block 0 sent whatever GETSTATE answers at B.4 row 11 | caught | `getstate_answers_other_than_expected_stop_the_flow` |
| Zero-length block numbered N instead of N + 1 when the size is a multiple of 64 | caught | 11 engine tests, 14 comparison tests |
| Image types 2 and 3 swapped | caught | 28 engine, 37 comparison, 4 negative tests |
| sha256 check removed | caught | 5 engine tests, 1 negative test |

Note on the first two: the comparison and fault-injection suites pass with them. Only hand-written engine tests catch them. Fault injection cannot, because none of its fault kinds is "the unit answers successfully with the wrong content" (finding 5).

### My own, caught (37)

| Mutation | Caught by (first) |
|---|---|
| Remainder block not sent | 29 engine tests |
| "Enter update mode" sent again after a failure (D5) | `enter_update_mode_failures` |
| Two devices at one location not refused (E.1) | `discovery_refusals_open_nothing_and_send_nothing` |
| Block-0 status deadline 60 s instead of 180 s | `block_0_without_an_answer_for_180_s_stops` |
| DNLOAD timeout 5000 instead of 10000 ms | 14 engine tests |
| XMOS verification skips the running image id | `verify_after_an_xmos_image_checks_product_id_version_and_running_image_id` |
| No 200 ms between `40 F2` and `40 F0` in B.7 | `flow_enter_leave_is_b3_b4_rows_1_to_4_and_b7` |
| FPGA verification skips the other slot | `verify_after_an_fpga_write_compares_the_written_target_and_every_other_value` |
| Request logged after it is sent (R4) | `log_every_request_is_on_disk_before_it_is_sent` |
| Module written through a main FPGA that does not read back (E.5) | `refuse_module_write_e4` |
| End sequence goes on after a failed `40 F2` | `end_sequence_failures` |
| B.4 row 4 accepts any state | `getstate_answers_other_than_expected_stop_the_flow` |
| Guard never consulted | `r1_a_handle_whose_ids_are_not_the_ones_the_row_names_gets_no_request` and one more |
| GETSTATUS: only the state byte checked | `getstatus_answering_ok_with_a_wrong_reply_stops_at_s0_sn_and_sz` |
| Wait after `40 F5` 1 s instead of 13 s | 18 engine tests |
| Wait after DETACH 3 s instead of 7 s | 7 engine tests |
| A 512-byte status does not select the Safe family | 8 engine tests |
| Legacy product id unit written | `legacy_product_id_unit_is_read_but_never_written` |
| Wait for the unit's return capped at 20 s | `unit_that_returns_in_update_mode_or_not_at_all` and one more |
| Wait for update mode 12 + 5 s instead of 12 + 30 s | `enter_update_mode_failures` and one more |
| Open tried once instead of five times | `b4_row_1_update_mode_device_that_cannot_be_opened` |
| B.3 row 5 device check removed | `update_mode_device_that_is_not_the_known_one_gets_no_request` |
| Device check after re-enumeration removed | the same test |
| No wait after `40 F3` | `flash_each_xmos_image_by_id` and one more |
| No wait after `40 F2` in the end sequence | 5 engine tests |
| No wait after the image-type request | 3 engine tests |
| No 4 s wait after the end sequence | 14 comparison tests (engine suite passes; see below) |
| No 5 s wait after an XMOS section | 14 comparison tests (engine suite passes) |
| Block 0 failing with a stall or error treated like a timeout | `download_failures_stop_at_the_failed_request` |
| B.7 goes on after a failed `40 F2` | `b7_leave_failures_and_recovery_that_ends_in_update_mode` |
| FPGA verification skips the XMOS version | `verify_after_an_fpga_write_...` |
| Leave comparison skips the flash status bytes | `enter_leave_and_arm_leave_compare_every_value_read_before` |
| A run with the Ethernet image reported fully verified | `update_force_sections_and_order_from_hd_mode` |
| Return in another mode after an FPGA write not reported | `fpga_write_on_a_unit_whose_restore_id_names_another_mode` |
| Main FPGA verification skips board types | `verify_after_an_fpga_write_...` |
| Ethernet section judged by the running version | 2 engine tests |
| Exclusive access retried instead of refused | `b4_row_1_...` and one more |

The 4 s wait after the end sequence is caught only in flows that write an XMOS image. After an FPGA image the 12 s minimum of B.8 V1 covers it, so no request moves and nothing can catch it.

### Survived the whole suite (6)

| Mutant | What it shows |
|---|---|
| `s52` the wait for the unit's return takes any Symphony I/O, whatever its location | Finding 1. No test has a second unit on the bus during a return |
| `s03` "enter update mode" takes the first new update-mode device instead of preferring the unit's own location | Finding 1 again. `reports/stage-engine.md` lists this as untested ("needs two units") |
| `s50` every XMOS section of an Update may return in update mode and the run goes on | Finding 6 |
| `m08` the descriptor class check of B.4 rows 3 and 10 always passes | The full 25-byte descriptor comparison runs first, so no input reaches it. Reported as untested in `reports/stage-engine.md`. Equivalent as long as that comparison stays |
| `m21` a device that reappears in update mode after an end sequence is not checked again for release 0008 and the descriptor | No test has a unit whose bootloader identity changes between two enumerations. Low risk: the guard still checks vendor and product id before every request |
| `s26` a version read that transfers fewer bytes than asked is accepted when the data buffer is full length | The simulator transport always sets the two equal (`engine/sim_transport.cpp:99`), so the simulator cannot tell them apart. The real transport could |

All six passed the engine suite (113 tests), the comparison, negative, stops and findings tests (77) and the 21 fault-injection tests.

Totals: 48 mutants, 42 caught, 6 survived. 40 were caught by `tests/engine/`, 2 by the comparison only. None of the 48 was caught first by fault injection, because I ran it last; where I ran it at all (the six survivors) it caught nothing.

## 4. What is not tested

### SPEC B rows

| Row | State |
|---|---|
| B.1 row 3, B.3 row 5 | Tested with wrong release, wrong class, wrong subclass, no descriptor (45 cases) |
| B.3 rows 1 and 4, "a location not in row 1's list, else the unit's own" | **Not tested** with another update-mode device present (`s03` survives) |
| B.3 row 2, refusal when the reads are missing | Unreachable: every flow reads first. Reported |
| B.4 rows 3 and 10 | **Not tested** (`m08`). Reported |
| B.4 row 8, the unit restarts into update mode during the 7 s | **Not tested**. Reported |
| B.5 S0, "repeat every 10 s" | The 180 s deadline is tested. The interval is not, and cannot be: each poll already takes its 10 s timeout |
| B.6 E5, 4 s after an FPGA image | Not observable (above) |
| B.8 V1, "at the unit's location" | **Not tested with two units, and wrong** (finding 1) |
| B.8 V1, "appears in update mode again" | Tested for single-target flows and enter-leave. **Not tested inside an Update run** (`s50`) |
| Every other row of B.2 to B.9, including each "On failure" | Tested; each mutation of one was caught |

### SPEC E refusals

| Refusal | State |
|---|---|
| E.1 Apogee software, Maestro helper | The matching function is tested with made-up process and path lists. It never looked at a real Mac. The helper is recognised by a process name only. Both reported |
| E.1 hub, speed | Tested on the simulator (72 cases). The real transport's hub detection never ran. Reported |
| E.1 two devices at one location | Tested with a registry-only fake |
| E.1 image checks, E.2, E.3, E.5, E.6 | Tested |
| E.4 | Tested, except: with the recovery flag the recorded values replace values the unit can still report, and no test asks for a refusal there (the "wrong target" review's second finding; I reproduced it) |

### SPEC D deviations

| D | State |
|---|---|
| D1, D2, D4, D6, D7, D8, D9, D12, D13, D14, D15, D16, D18 | Exercised; counts in `reports/COMPARISON.md` or engine tests |
| D3 | 0 occurrences in all 49 flows: no compared unit makes the original send `C0 D0`. The engine's side holds through the guard's list of allowed requests, which is tested |
| D5 | 0 occurrences in the comparison (the first request succeeds). Covered by `enter_update_mode_failures` and by stage 2's race test |
| D10 | App behaviour. The engine writes only when `update` is called; nothing to test here |
| D11 | **Not tested, and not met** (finding 1) |
| D17 | **Not implemented in the engine or the tool, not tested, not reported** (finding 2) |

## 5. The findings

### 1. Blocker: no test has two units, and the engine takes the wrong one

`engine/engine.cpp:957`: when no device is at the unit's own location and exactly one Symphony I/O is listed, that device is taken to be the unit. With two units attached, that is the other unit whenever the selected one is off the bus.

This was found by the "wrong target" review (`reports/review-wrong-target.md`). What I add:

- I built its tests against my unmodified copy of the engine (`build/verify-final/rev/review-tests`). The control passes and four tests fail as that report says: 10 711 requests to the unit that was not selected in a plain Update with no fault at all, 29 312 in a Force run.
- Two of my mutants in the same code survive all 291 tests (`s52`, `s03`). The suite cannot see which device a run continues on.
- The reports were honest about the gap: `reports/stage-engine.md` lists "more than one unit on the simulator" as missing. The gap was known; what it hid was not.

From this lens the defect is in the tests as much as in the engine: SPEC A.6, D11 and B.8 V1 ("at the unit's location") have no test, and a million fault cases all run on a bus with one device.

### 2. Major: SPEC D17 is absent from the tool and from the reports

SPEC D17: quit is refused between block 0 and the end of the end sequence, and a power assertion keeps the Mac awake.

- `engine/` has no signal handling and no power assertion (no match for `signal`, `SIGINT`, `IOPMAssertion`, `awake` in any file).
- No test mentions either.
- No report lists it under partial or missing, and `DISCREPANCIES.md` has no entry.

SPEC F stages 5 to 8 make the first real writes with this command-line tool, not with the window. Ctrl-C, a closed terminal or the Mac going to sleep during a module write leaves that module erased, and whether it can then be re-flashed is an open question (SPEC G.1-7). If D17 is meant for the window alone, the reports should say that the tool has no such protection. I rate it major because it is a SPEC safeguard missing on the path that touches hardware first, and nothing says so.

### 3. Minor: two `make test` runs in one checkout break each other

Section 1. The fix is a temporary folder per run. Until then a failure of these four tests may mean only that something else was running.

### 4. Minor: the fault-injection headline

Section 2. The numbers are exact. A reader should know that about 1 000 request positions lie outside the block loop and that 3 942 recoveries are carried out in `make test`.

### 5. Minor: what fault injection does not inject

The seven kinds are error, timeout, stall and power loss, with and without the unit having executed the request. Not injected at every position:

- **A successful answer with the wrong content** (a status other than expected, a short data stage, an unexpected state). Covered by `getstatus_answering_ok_with_a_wrong_reply_stops_at_s0_sn_and_sz`, `dnload_block_with_a_short_data_stage_stops` and `getstate_answers_other_than_expected_stop_the_flow`, at chosen positions.
- **A failed host call**: open, re-enumerate, the registry listing. Hand-written tests for B.4 rows 1 and 7 only.
- **A slow unit.** The unit always returns in the simulator's default time. The blocker's first case needs nothing but a 15 s return.
- **Two faults in one run**, except the 66 "nobody there" cases. The stage 4 review found a wrong sentence with two failures.
- **Power loss in the middle of a request.** The simulator applies a request at once (`sim/MODEL.md`, simplifications), so a half-erased block or a half-written page never exists.
- **Any unit but one per flow.** No fault flow uses the Safe family, a 512-byte-page module, or a unit in another mode. The stage 4 reviewer ran some of these by hand; they are not in the suite.

### 6. Minor: "returns in update mode" inside an Update

`s50` lets every XMOS section of an Update return in update mode and carry on. All 291 tests pass. The stop is tested for `flash`, `enter-leave` and `start-image`, and the one allowed exception (Ethernet followed by Symphony) is tested, but no test has an Update whose HD, Standalone or USB Audio image fails to start. The engine as written does stop there; nothing would notice if it stopped doing so.

### 7. Minor: the other survivors

`m08`, `m21`, `s26` in section 3. None is a defect in the engine. `s26` is a limit of the simulator transport.

### 8. Minor: simulator assumptions the engine never meets

`sim/MODEL.md` names seventeen assumptions with switches. Engine and comparison tests change two (`enterUpdateStatusCompletes`, `boardObjectWhenModuleNotLoaded`) and one timing value (re-enumeration resets, 0 or 1). Never run with the engine:

- `firstEnumerationResetClearsDfuActive = true`, which is SPEC G.0-1 itself. The engine's path (no answer to GETSTATE at row 4, then B.7) is reached through an injected timeout instead.
- Two resets from one re-enumeration (SPEC G.0-2, D7). The configuration key is parsed by a test and used by none.
- A stall instead of a timeout for an unhandled request, the "busy endpoint" variants, an absent flash chip with either line level.

### 9. Minor: open from earlier stages

X1, X2 and X3 (690 requests) still have no SPEC D-number. `reports/stage-engine.md` still says "all three stages" and quotes sentences that stage 4 changed; `reports/stage-compare.md` says so.

## 6. Are the reports honest?

Yes, with the one omission in finding 2.

- Every count I re-measured is as reported: 291 tests, 49 flows, 16 pairs, 1 323 679 + 66 cases, 189 097 positions, 7 kinds, 128 of 128 in the self-test.
- The partial and missing lists are specific and I found them true where I checked: the untested B.4 rows 3 and 10, the two-unit selection, the real transport never run, host inspection never run on a Mac, the shared recoveries, the two stops fault injection never reaches.
- Expected traces are built from the SPEC tables (`tests/engine/support.hpp`: `specReads`, `specArm`, `specDownload`, `specEnd`) or come from Apogee's code running. I found none taken from the engine's own output.
- The harness fails a test with no checks. I found no skipped case and no loop over an empty list.
- One always-true message assertion in the hub test, already reported by the stage 4 review.

## 7. The exact fault run

`reports/stage-compare.md` gives figures for `make test-faults-exact`, which `make test` does not run. I ran the same mode in the isolated copy (`SYMFW_FAULT_RECOVERY=state build/compare-tests faults_`, log `build/verify-final/base-exact.log`): exit 0, 21 tests, 0 failed.

| Measured | My run | Report |
|---|---:|---:|
| Cases | 1 323 679 | 1 323 679 |
| Stopped | 1 323 003 | 1 323 003 |
| Recoveries carried out | 16 680 | 16 680 |
| Recovered | 1 323 003 | 1 323 003 |
| Recovered in another mode | 256 191 | 256 191 |
| Recovered with an FPGA flash that loads the same image | 139 041 | 139 041 |

So the report's figures for the exact run are real. It remains outside `make test`.

## 8. What the simulator cannot tell us about the real unit

The simulator is the builder's reading of the firmware source. Apogee's host code runs against it; Apogee's firmware runs nowhere. A misreading shared by the simulator and the engine passes every test.

**The bootloader on the bus**

- Whether it answers class requests on wIndex 0 after current macOS has enumerated it (SPEC G.0-1). The simulator assumes yes.
- How many bus resets one re-enumeration causes and when, against a window that is 2.5 s by one reading and 250 ms by another (G.0-2). The simulator sends one reset at a chosen delay.
- Whether class requests on the device handle reach it with no interface object (G.0-3).
- What it does with a request it does not decode: no handshake or a stall.

**The host side**

- Nothing in `engine/real_transport.cpp` has ever run. Open without seizing, the timed device request, the mapping of IOKit errors to the engine's results, `SetConfiguration` with no timeout, the descriptor read that may fall inside the first 12 s, session ids and locations across re-enumeration, hub detection: all unmeasured.
- What holds the unit on a real Mac: Apogee's daemons, this project's Maestro helper, Core Audio when the unit runs its USB Audio image (G.0-5).
- Sleep, a closed terminal, a second unit (findings 1 and 2).

**The flashes**

- How long the erase inside block 0 takes on a module or main FPGA flash, and whether the request survives it (G.1-3, G.2-1). The simulator uses 45 ms a block; the 180 s allowance is a guess.
- Whether a flash holds what was sent. The bootloader's status is always 0 and the simulator's flash never fails, so "all blocks acknowledged" and "the image is there" are the same thing only in the simulator. On the unit the one check is a version byte, and on a Force run not even that.
- A 512-byte-page module. Its model comes from the chip's data sheet, not from the tree; in the model neither the original nor the engine ends with a working module (G.1-6).
- A half-erased or half-programmed flash after power loss inside a request.
- Free space in the boot flash with five images, and what happens past the end of the partition (G.3-2). `flashlib` is not in the tree.

**Starting and recovering**

- The first-stage loader is not in the tree. That an image with a bad checksum is skipped, and that a unit with no startable selected image falls back to update mode, are modelled from the SPEC's reading (G.3-5).
- The unit's stored restore id, which decides the mode after every FPGA write and after B.7 (G.0-4).
- Whether a unit with a blank main FPGA still starts, enumerates and accepts "enter update mode" (G.2-2), and whether a failed module can be re-flashed (G.1-7).
- Whether board type and revision stay readable after a failed module write (G.1-2).
- How long the unit takes to come back after each kind of write. The simulator's time is a setting; the blocker's first case turns on it.
- The 3.4 s hold of the first request and the wedge after an abandoned one are modelled from one observation, not from source.

**The unit itself**

- Which 1.6.48 build it holds (G.3-1), the product id of the Ethernet test image, the factory image's size and content, legacy product ids, any firmware other than the shipped images.

## 9. Scratch left in place

All under `/Users/danielraffel/Code/symphony-firmware-updater/build/verify-final/`:

- `make-test.log`: my run at the root (exit 2, the collisions).
- `make-test-root-2.log`: my second run at the root (exit 2, the four stages pass, `test-review` fails 4 of 5).
- `base/`, `base-make-test.log`: the isolated copy and its run (exit 0, 291 tests).
- `count/`, `count-run.log`, `count/build/review-count.txt`: the instrumented fault run.
- `mut/run.py`, `mut/result.txt`, `mut/<name>/`: the mutants and their logs.
- `rev/review-tests`: the "wrong target" tests built against my copy of the engine.
- `base-exact.log`: the exact fault run.
