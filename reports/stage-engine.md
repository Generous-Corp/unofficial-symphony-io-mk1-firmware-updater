# Stage 3: the engine and the command-line tool

Date: 2026-12-11. Private. This is the report after the repair round that followed the independent review. No hardware was touched. `build/symfw` (the binary with the real USB transport) was built and never run. Apogee's updater was not run. Nothing was installed, signed, published or committed.

> **Corrected after the final reviews (2026-12-12).** Three reviews of the finished work found a blocker and two major defects in the engine that this report does not describe: with a second unit attached a run could move to the unit that was not selected and write it; the recovery flag overrode a board type the unit reports; SPEC D17 was not implemented and was missing from the lists below. All three are corrected. What changed, the tests, and the current `make test` numbers are in `reports/fixes-after-review.md`; where this report and that one differ, that one is current. Stop sentences quoted below may have been reworded since.

## Result

`make clean && make test` at the repository root: exit 0.

| Suite | Tests | Failed |
|---|---|---|
| Stage 1, `build/sim-tests` | 56 | 0 |
| Stage 2, `build/ref-tests` | 24 | 0 |
| Stage 3, `build/engine-tests` | 113 | 0 |
| `ref-link-check`, `engine-link-check` (not counted; they fail the build) | - | pass |

Total 193, failed 0. The whole run, built from clean, takes about 50 s. The output of the last run is in `build/repair-make-test.log`. No case is skipped; the harness fails a test that runs no check.

What the tests establish, on the simulated unit only:

- A clean run of every flow sends the requests of SPEC section B with the SPEC's timeouts and waits, with one stated exception: the 0xA0 version reads use wLength 3 and, per installed slot, the order revision then version, as the original does (GUI:1071-1179; DISCREPANCIES D-E1). They are not SPEC B.2's bytes.
- For seven flows, the requests that reach the bootloader equal what Apogee's own host code sends (stage 2), apart from the GETSTATE requests the SPEC adds, and the flashes end up byte for byte the same.
- If the image-type request is not confirmed, no block 0 is sent and no flash is touched. This is read from the simulator's record of erases, programs and flash contents, not from what the engine reports.
- The engine stops on a reply that completes but carries the wrong content: GETSTATUS at S0, Sn and SZ, a short DNLOAD data stage, and every comparison of the verification after a write. Before this round these checks existed in the engine and no test noticed their removal.

What they do not establish: anything about a real unit, the real transport, or the real host inspection. See Partial and Missing.

## What the repair round changed

The review's findings, each with what was done.

| Finding | Change | Test that now fails if the check is removed |
|---|---|---|
| GETSTATUS reply content untested at S0, Sn, SZ (major) | No engine change; the check was there | `getstatus_answering_ok_with_a_wrong_reply_stops_at_s0_sn_and_sz` (12 cases), `getstatus_wrong_state_on_an_xmos_image_stops_before_the_end_sequence` |
| Verification after a write (B.8 V2) almost untested (major) | No engine change | `verify_after_an_fpga_write_compares_the_written_target_and_every_other_value` (16 cases), `verify_after_an_xmos_image_checks_product_id_version_and_running_image_id` (6), `verify_notes_a_slot_that_reported_no_version_before_and_reports_one_after`, `verify_after_a_module_write_when_the_slot_reports_no_board`, `enter_leave_and_arm_leave_compare_every_value_read_before` (28 runs) |
| R1 not enforced by any flow test | No engine change | `r1_a_handle_whose_ids_are_not_the_ones_the_row_names_gets_no_request` |
| Short DNLOAD data stage; product id against image id | No engine change | `dnload_block_with_a_short_data_stage_stops`, `a_unit_whose_running_image_id_disagrees_with_its_product_id_is_not_written` |
| Wrong unit-condition sentence after B.4 row 8 | Fixed in `Engine::arm`: the sentence is built from what the registry lists at that moment (unit back in app mode, unit absent, or an update-mode device elsewhere) | `b4_row_8_condition_sentence_says_where_the_unit_is_now` (9 runs, the review's three scenarios on three targets) |
| Real transport created a device interface for every Apogee device on every poll | Fixed: only for FFFF:FFFE, once per registry entry (`engine/descriptor_cache.hpp`, used by `real_transport.cpp`) | `descriptor_cache_reads_only_update_mode_devices_and_once_per_enumeration`; `real_transport_source_uses_the_descriptor_cache_and_nothing_else_for_descriptors` reads the source file. The transport itself is still never run |
| `flash` checked images after requests had been sent | Fixed: checked before anything is opened or sent (DISCREPANCIES D-E7) | `flash_checks_its_images_before_anything_is_opened_or_sent`; `image_checks_refuse_before_anything_is_written` now also requires an empty bus |
| `plan` misstated the main FPGA mark on a unit that cannot report page size | Fixed in `decide()`: Unknown, as GUI:1429-1433 (DISCREPANCIES D-E5). A single main FPGA write is refused on such a unit | `main_fpga_is_undecided_on_a_unit_that_cannot_report_page_size` |
| "The original's refusal of XMOS major 0 or 1.0.x below build 38 is not reproduced" | Not changed. By source it is not a refusal: GUI:1398-1402 sets a flag that only drives the exit-time preference-file rewrite (GUI:2280-2307), which is SPEC deviation D3 (DISCREPANCIES D-E6) | - |

How the "wrong content" cases are produced: the simulator's fault rules can only fail a request. The new tests put a `Tamper` transport (`tests/engine/support.hpp`) between the engine and the simulator's transport. The simulated unit answers as stage 1 models it; the test then changes one reply, the ids the handle reports, or the registry listing, before the engine sees it. `tamper_rig_without_hooks_changes_nothing` shows a flow through an unhooked Tamper completes and verifies.

**Mutation check.** I ran the review's eleven surviving changes again, plus thirty of my own, one at a time on copies of `engine.cpp` and `decide.cpp` (the files in `engine/` were not modified). Each was built and run against the suite in its own working directory. The suite had 110 engine tests at that point; the last three tests (`recovery_flag_is_refused_while_the_main_fpga_does_not_read_back`, `xmos_flash_refuses_a_named_file_that_is_not_the_table_file_for_the_id`, `guard_remaining_app_and_update_mode_refusals`) were added afterwards and were not part of it.

- All eleven of the review's now fail at least one test: GETSTATUS state at S0 and at Sn/SZ, main FPGA version, XMOS version, XMOS product id, every "unchanged" comparison, the other-slot comparison, the enter-leave comparison, R1, the short data stage, the product id against image id refusal.
- Of mine, one survives: removing the stop for "main FPGA still undecided after the XMOS sections" in `update`. I could not construct a run that reaches it (see Missing).
- The unchanged control passes. The list and results are in `build/repair-mut/run.py` and `build/repair-mut/result.txt`.
- The review's own check (`build/verify-engine/check.cpp`: 76 image-and-target pairs, and a power cycle at three moments on three targets) was rebuilt against the repaired engine in `build/repair-mut/vcheck/` and passes; the row 8 sentence it printed is now the corrected one.

## Done

**Library (`engine/`), C++17, no third-party code, no warnings with `-Wall -Wextra -Wpedantic`.**

- `transport.hpp`: the abstract transport. Device-level only: no interface object, no pipe, no SET_INTERFACE in the interface at all. Both timeouts explicit on every request.
- `engine.cpp`: flows `observe`, `read` (B.2), `enterLeave` (B.3, B.4 rows 1 to 4, B.7), `armLeave` (B.3, B.4 complete, B.7), `plan`, `flash` (one target), `update` (plain and Force), `leave`, `startImage`. Every request result is checked. A flow stops at the first failure with the three sentences of E.6, built from where it stopped and what had been sent.
- `enterLeave` downloads no image and touches no firmware image, but rewrites the boot-setting sector with selector 0 and then the restored selector. `armLeave` has the same boot-setting writes and also runs flash init. Their summaries and logs state those effects explicitly.
- `guard.cpp`: one chokepoint every request passes before it is sent. It is a whitelist of the SPEC's requests per mode. It refuses 0xF1 to FFFF:FFFE, any IN vendor request there, UPLOAD, CLRSTATUS, ABORT, SET_INTERFACE, a second DETACH, a second image-type request, a repeated or backward DNLOAD block, any timeout below 5000 ms, and any request inside 12 s of the unit appearing. A DNLOAD is refused unless the bootloader answered dfuIDLE and, for an FPGA flash, the image-type request for that same flash was acknowledged in this bootloader session and the image kind belongs on that flash.
- `decide.cpp`: the original's decisions as pure functions: can-report-page-size rule, D9 status check, Safe rule, module image by board type and revision, equality-only comparison, main FPGA undecided on a unit that cannot report page size, Force rules including "do not force", XMOS order per running mode, and the refusals of E.3 to E.5.
- `images.cpp`: the 19-row table of SPEC section C. Each file is checked for sha256, size and structure before use; the version list file is checked by hash. No image bytes are in the repository.
- `log.cpp`: one plain-text log per run, flushed after every line. A request line is written and flushed before the request is sent and completed when the reply arrives. `parseLog` reads a log back.
- `sim_transport.cpp`: transport over the stage-1 simulator, and the text format for `--sim-config`.
- `real_transport.cpp`: IOUSBLib at device level (`IOUSBDeviceInterface320`, `USBDeviceOpen` never `Seize`, `DeviceRequestTO`). Compiled and linked into `build/symfw` only.
- `descriptor_cache.hpp`: which registry entries get their configuration descriptor read by the real transport, and how often.
- `host_inspect.cpp`: finds Apogee's launchd job files, audio plug-in folder and processes, and any process with "maestro" in its name. Detection only.

**Tool (`build/symfw`, and `build/symfw-nohw` without the real transport).** Subcommands `observe`, `read`, `enter-leave`, `arm-leave`, `plan`, `flash`, `update`, `leave`, `start-image`. All take `--dry-run` and `--transport sim|real`. The log path is the first line printed. Refused with exit status 2 before anything is created or touched: `--transport real` without `--i-have-owner-approval` (also for a dry run); `flash` without `--confirm-target <same text>`; a module target without `--accept-one-way-write`; `update` without `--confirm-update`; `start-image` without `--confirm-start-image`. Exit status 0 completed, 1 stopped, 2 refused.

**Tests (`tests/engine/`, 113).** Expected requests are built in `support.hpp` from the SPEC tables and from Apogee's files read in place; none is copied from the engine's output. Every clean-flow test also runs an audit that is independent of the engine's guard: it walks the simulator's trace and reports any breach of R1, R2, R3 or E.2.

- Decisions (10 tests), refusals E.3 to E.5 (3), image table and checks (6), guard (7), host inspection (1), log format (1), descriptor policy (2), `--sim-config` keys (1).
- Clean flows (25): observe, read in four unit configurations and four modes, enter-leave, arm-leave, leave, start-image, each of the eight single-target writes, Safe family, plain Update, Force, an old-XMOS unit, and the seven differential runs against Apogee's code.
- Failures, refusals, discovery and plan (51): transport failures on every row (round 1), and replies with wrong content, identity changes, registry changes and the paths listed below (this round).
- Logging on whole flows (3). Tool (3): through `build/symfw-nohw` only.

**The module-image safeguard, as asked.**

- `image_type_not_confirmed_stops_before_block_0_and_touches_no_flash`: for main FPGA, slot 1 and slot 2, with the image-type request failing six ways (fails, times out, stalls, fails after the unit acted on it, times out after the unit acted on it, unit loses power). 18 runs. Each must show zero DNLOAD requests, zero DETACH, one image-type request, zero erases and programs on all three FPGA flashes, unchanged XMOS boot partition, and the exact request list.
- `control_a_dnload_after_an_unconfirmed_image_type_lands_in_the_xmos_flash`: drives the simulator directly, without the engine, through the same failure and then sends block 0 anyway. The record shows the module flash untouched and the XMOS flash changed. This proves the record used above can tell a misdirected write.
- `control_an_xmos_dnload_after_a_stale_image_type_lands_in_the_module_flash` and `unit_found_in_update_mode_is_restarted_before_any_write`: a selection left by an earlier, stopped run.
- `a_module_image_is_never_accepted_for_the_other_slot_or_another_flash`: ten wrong image-and-target pairs, and six with the recovery flag.
- `guard_dnload_needs_confirmed_selection_for_the_declared_flash`: all nine declared-and-selected pairs of the three FPGA flashes.
- `update_refuses_a_module_whose_image_choice_changed_since_the_start` (new): the rule gives another file for a module after an earlier section than it gave at the start; the module is not written with either.
- `b4_row_8_condition_sentence_says_where_the_unit_is_now` (new): unit restarted or switched off between the image-type acknowledgement and block 0, three targets; zero DNLOAD, nothing written.

**"On failure" rows of SPEC section B, and what covers each.**

| Row | Request fails (transport) | Request completes with the wrong content |
|---|---|---|
| B.2 reads | `app_read_failures` | product id against image id: `a_unit_whose_running_image_id_disagrees...` |
| B.3 row 3, 4 | `enter_update_mode_failures` | acknowledged but the unit stays: `enter_update_mode_acknowledged_but_the_unit_stays_in_app_mode` |
| B.3 row 5 | - | `update_mode_device_that_is_not_the_known_one_gets_no_request` |
| B.4 row 1 | `b4_row_1_update_mode_device_that_cannot_be_opened` | - |
| B.4 rows 2, 5, 6, 9 | `arm_failures_stop_before_block_0_and_leave_with_b7`, `image_type_not_confirmed...` | - |
| B.4 rows 4, 11 | same | `getstate_answers_other_than_expected_stop_the_flow` |
| B.4 row 7 | `b4_row_7_reenumerate_failing_stops_before_block_0` | - |
| B.4 row 8 | `b4_row_8_condition_sentence_says_where_the_unit_is_now` | device unknown or elsewhere after re-enumeration: `update_mode_device_that_is_not_the_known_one...` |
| B.4 rows 3, 10 | not reachable, see Missing | - |
| B.5 D0, Dn, DN, DZ | `download_failures_stop_at_the_failed_request`, `block_0_*` | short data stage: `dnload_block_with_a_short_data_stage_stops` |
| B.5 S0, Sn, SZ | same | `getstatus_answering_ok_with_a_wrong_reply...` |
| B.6 E1 to E4 | `end_sequence_failures` | - |
| B.7 | `b7_leave_failures_and_recovery_that_ends_in_update_mode` | - |
| B.8 V1 | `unit_that_returns_in_update_mode_or_not_at_all` | `unit_returning_with_a_product_id_outside_the_four_modes` |
| B.8 V2 | - | the verification tests named above |

**E.6 sentences.** The condition and recovery sentences are now read by a test for every target: secondary module (round 1), main FPGA and primary module (`e6_sentences_for_an_interrupted_main_fpga_and_primary_module_write`), XMOS (`getstatus_wrong_state_on_an_xmos_image...`).

**Logging.** `log_alone_reconstructs_the_trace` rebuilds all 10715 requests of a module write from the log file alone and compares each with the simulator's record (ids, setup bytes, data out, data in, result, timeouts, start time, duration). `log_every_request_is_on_disk_before_it_is_sent` reads the file from inside the transport before each request.

**DISCREPANCIES.md**: D-E1 to D-E7. D-E5 (main FPGA undecided on an old XMOS), D-E6 (the version rule the review took for a refusal) and D-E7 (what "before anything is sent" means for a single-target flash) are new.

## Engine behaviour that is not in the original or the SPEC

These are my additions. Each is tested on the simulator; none is confirmed on hardware.

1. **12 s wait at the start of every flow that sends.** The tool cannot know when the unit appeared, so it treats its own start as the appearance time (R2).
2. **A unit found in update mode is restarted with B.7 before any write** (SET_CONFIGURATION, `40 F2`, `40 F0`). Its flash selection is unknown: an image-type request from an earlier run stays in force until the unit restarts. The original sends nothing here. The guard refuses an XMOS DNLOAD in a bootloader session this run did not see start.
3. **Such a unit then gets all five XMOS images**, as the original would, even when it comes back in app mode with every version current.
4. **Force on a unit that cannot report page size**: the original marks the modules "Yes" at once (GUI:1859-1864). The engine decides them from a fresh read after the XMOS sections, like every other undecided row.
5. **Nothing is sent to an update-mode device that fails the identity check** (D-E4).
6. **Recovery flag**: an explicitly named module image is judged by the recorded board type, revision and status, not by the rule applied to what the unit reports now. It still refuses another board's image, a non-module image, an implausible recorded status, the normal file when the recorded status says 512-byte pages, and any module write while the main FPGA version does not read back.
7. **After a module write, a slot that reported no version before (00 or FF) and reports one now is noted, not treated as a mismatch.**
8. **Legacy product ids 0x06, 0x08, 0x09** are found by name as in the original; writes to them are refused.
9. **The identify light** is switched on before the reads and off at the end of flows that do not restart the unit. After a refusal that follows the reads it stays on: the engine sends nothing after a stop.
10. **A single main FPGA write is refused on a unit that cannot report page size** (new, D-E5).
11. **`flash` checks every file it could send before it opens the unit** (new, D-E7).

## Partial

- **Real transport: compiled, never executed.** Nothing in it has run, against a device or otherwise.
  - `SetConfiguration` in IOUSBLib takes no timeout, so that one call is not bounded by R2.
  - The configuration descriptor of an update-mode device is read once per enumeration by creating a device interface and calling `GetConfigurationDescriptorPtr`. That one read can fall inside the first 12 s after the device appears. Whether it stays off the bus on current macOS is not measured. No device interface is created for a device in app mode.
  - What `USBDeviceReEnumerate` does to the registry entry on current macOS is not known (SPEC G.0-2).
- **A unit that restarts into update mode during the 7 s wait of B.4 row 8** cannot be told from the re-enumerated device by the registry. The engine reopens it and sends SET_CONFIGURATION twice and GETSTATE, possibly inside 12 s of that restart, then stops because GETSTATE answers 00. No block is sent. Not tested as a scenario of its own.
- **Hub detection** uses the USB parent facts in the IOService plane. A USB-device parent is classified as an external hub, while a root hub or host-controller parent is retained as built-in infrastructure. The real transport was not run on a Mac.
- **Host inspection on a real Mac never ran.** The matching function is tested with made-up process and path lists. This project's Maestro helper is recognised only by a process name containing "maestro"; whether it holds the unit open is not checked (SPEC G.0-5).
- **512-byte-page modules.** The engine follows the original (Safe set for the whole unit) and sends the Safe file. What that write does on a real module is unknown (SPEC G.1-6). In the simulator's model the module does not load afterwards, and the engine stops with a verification mismatch; the test asserts that it does not report success.
- **Verification after an XMOS image** proves a startable image with that id and version runs. It cannot prove the bytes. When the version before equals the version written, the result says so. The Ethernet test image is reported as "sent, the unit cannot confirm it" and makes the run "not fully verified".
- **`--dry-run` for `update`** prints the reads and a description; the sections depend on what the unit reports, so they are not listed. `plan` lists them but sends the reads.
- **Differential tests** compare with Apogee's five compiled files driven by the stage-2 re-statement of the window logic, not with the real application.
- **`make clean`** removes named files only. The folders of symbolic links under `build/engine/tmp/` are emptied, not removed. `build/` is not in a `.gitignore`. The scratch folders `build/verify-engine/` (the review's) and `build/repair-mut/` (mine) are left in place.
- **The Tamper tests change what the engine is told, not what the simulated unit does.** They show the engine's reaction to a reply; they say nothing about whether a real unit can give that reply.

## Missing

- **Any run on hardware.** None of SPEC F stages 1 to 7 was done; this stage is stage 0 only.
- **Engine lines no test executes.** From a line-coverage run of the suite over `engine.cpp`, `decide.cpp` and `guard.cpp` (92 % of lines executed; list in `build/repair-mut/cov/uncovered.txt`). Apart from `default:` branches and `toString` cases, these are:
  - B.4 rows 3 and 10, the descriptor and identity checks after the device was accepted. A device reaches them only after its descriptor matched the known 25 bytes exactly and the guard checked the handle's ids, so I found no input that fails them. They are kept as a second check and are untested.
  - `update`: "the main FPGA section cannot be decided" and "the module section cannot be decided" after the XMOS sections. Reaching them needs a unit that passes XMOS verification and still cannot report page size, or whose revision cannot be read on an installed slot. Not constructed. The first is the one mutation that survives.
  - `enterUpdateMode`: choosing among several FFFF:FFFE devices when one was already present at the unit's location before the request (DFUF:52-70). Needs two units; the simulator has one.
  - `enterUpdateMode` refusing because no versions were read first (B.3 row 2). Every flow reads before it enters, so no flow reaches it.
  - SET_CONFIGURATION when the handle has just gone stale (the request is not sent). The same path for vendor requests is exercised.
  - `flash`: the second check that a named XMOS file is the table's file, now unreachable because the same check runs earlier.
  - `plannedRequests` (the `--dry-run` text) runs only inside `build/symfw-nohw`, where `cli_dry_run_prints_the_requests_and_sends_nothing` reads its output.
- **Line coverage is not check coverage.** The mutation run covers the checks the review named and thirty more; I did not mutate every comparison in the engine.
- **The original's "Yes, try again" retry and its alerts** (SPEC A.2). They belong to the app, which another build owns; the engine returns the three sentences and stops.
- **More than one unit on the simulator.** Selection by `--location` is tested with a registry-only fake transport. (This gap hid the blocker of the final review. Two simulated units on one transport are now in `tests/review/`; see `reports/fixes-after-review.md`.)
- **SPEC D17** (quit refused during a write, the Mac kept awake) was not implemented and was not listed here. It is now, see `reports/fixes-after-review.md`.
- **Stopping or unloading anything.** By design the tool only reports what may hold the unit.

## Files

- `/Users/danielraffel/Code/symphony-firmware-updater/engine/` : `transport.hpp`, `engine.hpp`, `engine.cpp`, `guard.hpp`, `guard.cpp`, `decide.hpp`, `decide.cpp`, `images.hpp`, `images.cpp`, `log.hpp`, `log.cpp`, `sim_transport.hpp`, `sim_transport.cpp`, `host_inspect.hpp`, `host_inspect.cpp`, `descriptor_cache.hpp`, `real_transport.hpp`, `real_transport.cpp`, `real_transport_absent.cpp`, `symfw.cpp`
- `/Users/danielraffel/Code/symphony-firmware-updater/tests/engine/` : `support.hpp`, `test_main.cpp`, `test_engine_units.cpp`, `test_engine_flows.cpp`, `test_engine_faults.cpp`, `test_engine_checks.cpp`
- `/Users/danielraffel/Code/symphony-firmware-updater/Makefile` : stage-3 targets `build/symfw`, `build/symfw-nohw`, `build/engine-tests`, `engine-link-check`, `test-engine`; `test` runs every stage (at the time of this report: three; now also stage 4 and `tests/review`)
- `/Users/danielraffel/Code/symphony-firmware-updater/DISCREPANCIES.md` : D-E1 to D-E7

Changed in the repair round: `engine/engine.cpp` (B.4 row 8 sentence, image checks first in `flash`, stop on an undecided main FPGA in `update`), `engine/decide.cpp` (main FPGA undecided, refusal), `engine/real_transport.cpp` and the new `engine/descriptor_cache.hpp`, `tests/engine/support.hpp` (Tamper), `tests/engine/test_engine_faults.cpp` (two checks added to one test), the new `tests/engine/test_engine_checks.cpp` (33 tests), `DISCREPANCIES.md`, this report. No test was removed or weakened.

`sim/`, `ref/`, `tests/sim/`, `tests/ref/` and `app/` were not changed.

## How to run

```
make test                      # every stage (now also stage 4 and tests/review)
build/engine-tests <substring> # one test or a group
build/symfw-nohw flash --target slot2 --dry-run --transport sim
python3 build/repair-mut/run.py   # the mutation check (scratch; about 5 minutes, needs a built tree)
```

`build/symfw --transport real` must not be run without the owner's go-ahead.
