# Final review: can the engine write the wrong target?

Reviewer lens: can any path of the engine erase or write a flash other than the intended one, write an image to the wrong board, slot or family, or continue after a failed or unconfirmed step.

Date: 2026-12-12. Nothing in `engine/`, `sim/`, `ref/`, `app/` or the existing tests was changed. No hardware was touched: `build/symfw` was never run, and every binary I built was checked to link no IOKit.

## Verdict

**Not accepted.** One blocker and one major defect, both demonstrated by failing tests that I added under `tests/review/`.

| # | Severity | Defect | Demonstrated by |
|---|---|---|---|
| 1 | Blocker | With a second Symphony I/O attached, the engine moves the run to the unit that was not selected, and writes its flashes | `two_units_*` (3 tests) |
| 2 | Major | The recovery flag writes another board's module image over a board type the unit itself reports | `recovery_values_that_contradict_a_board_type_the_unit_reports_are_refused` |
| 3 | Minor | "Bootloader session seen from its start" is concluded from a new enumeration, not from a restart | by source, no exploit found |
| 4 | Minor | Two `make test` runs in the same checkout break each other | my first run |
| 5 | Owner decision (already reported) | Status byte 0x00 leads to a Safe main FPGA write before the module is refused | `reports/stage-compare.md` |

With one unit attached and without the recovery flag I found no path that writes a flash other than the intended one.

## 1. Blocker: the run moves to a unit that was not selected

**Where.** `engine/engine.cpp:957`, in `Engine::waitReturn`:

```cpp
if (!cand && now.size() == 1 && now[0].sessionId != oldSession) cand = &now[0];  // one unit, new location
```

After every restart the engine waits for the unit to come back. If no device is at the unit's own locations and exactly one Symphony I/O is listed, that device is taken to be the unit. With two units attached, "exactly one listed" is true whenever the selected unit is off the bus, and the one listed is the other unit. `adopt()` then makes it `unit_`, and every later section is read from it and written to it.

SPEC A.6 and D11 say an update applies to the selected unit only and everything is keyed by location ID. SPEC B.8 V1 waits for a device "at the unit's location".

**What happens** (two simulated units on one transport, unit A named with `--location`; `tests/review/two_units.hpp`):

| Case | Fault | Result |
|---|---|---|
| Plain Update of A (main FPGA 72, slot 2 at version 6). A takes 15 s to enumerate after a restart | **None.** No request fails | After A's main FPGA section the engine takes unit B, checks B's versions, and writes **B's slot 2 module flash** (10 711 requests to B). It reports "Update finished. Every section written was verified." A's slot 2 was never written |
| Flash slot 2 of A; B already at version F | A loses power at its restart (one `Vanish` fault on `40 F0`) | The engine reads B and reports "Verified: optionfpga_ad16.bin on the secondary module flash." A is not on the bus |
| Force Updates of A | A loses power at the restart after the last XMOS image | The engine writes **B's main FPGA and B's slot 2 module** (29 312 requests to B) and reports the run as finished |

The first case needs nothing to go wrong. The engine decides at 12 s after `40 F0` (`returnMinMs`); SPEC B.8 V1 allows the unit up to 90 s, and how long a real unit takes after an FPGA write has not been measured. A module write is one-way (SPEC E.4), so the unit that was not selected loses an image that cannot be put back.

The same line is reached from `ensureFreshUpdateSession`, `recover`, `leaveAndReturn` and `startImage`. For a unit found in update mode, the leave-and-restart at the start of `update` could hand all five XMOS sections to the other unit the same way; I did not run that case.

**Why earlier stages missed it.** `reports/stage-engine.md` lists "More than one unit on the simulator" as missing, and it is: the simulator transport carries one unit. The line above is not untested behaviour that happens to be right, though; it is wrong whenever two units are attached.

**Control.** `control_two_units_update_touches_only_the_selected_unit` passes: with A returning in normal time, the same rig completes the update on A and B receives no request. So the failing tests fail because of the engine, not the rig.

## 2. Major: the recovery flag overrides a board type the unit reports

**Where.** `engine/engine.cpp:1497-1510` (`Engine::flash`) and `refuseRecoveryImage` at `:96-110`.

With `recovery` set, the recorded board type, revision, status and version replace what the unit reports, without looking at what it reports. `engine.hpp:106` describes them as values "used in place of ones that can no longer be read". On a healthy unit they can be read, and the engine has just read them.

**What happens.** Owner's unit, slot 2 is an AD16 (board type 4, readable). `flash --target slot2 --recovery --recorded type=5,... --image optionfpga_da16.bin`: the engine enters update mode and writes the DA16 image to the AD16 board's flash (5 339 DNLOAD requests), then stops at verification with "reports slot 2 board type 4 where 5 was read before". The engine never read 5; the person typed it.

SPEC E.4 does allow the flag "together with the recorded pre-failure values", so this is the SPEC's text read literally. It is still a wrong-board write that the engine could refuse: by the simulator's model (`sim/sim.hpp:155-157`, from `SymphonyIOMainFPGA.cpp:296-379`) the board type comes from the main FPGA and stays readable after a failed module write, which is the one situation the flag exists for. A recorded type that disagrees with a type of 2 to 7 that the unit reports now should be a refusal. The existing tests cover a named image that disagrees with the recorded values, not recorded values that disagree with the unit.

Reach: the command-line tool only (`--recovery --recorded --image`, plus the confirmation flags), and the API for whoever builds on it.

## 3. Minor: "seen from its start" is not proven

`Guard` allows an XMOS download only in a bootloader session the run "saw start" (`guard.cpp:123`), because an image type set by an earlier, stopped run stays in force until the bootloader restarts. `ensureFreshUpdateSession`, `recover` and `awaitAppMode` set that flag whenever a FFFF:FFFE device with a new enumeration id appears (`engine.cpp:375, 995, 1139`). A re-enumeration without a restart (cable pulled and put back on a powered unit) also gives a new id.

I tried to exploit it: run 1 leaves the bootloader in appIDLE with the main FPGA flash selected (DETACH and the leave's `40 F2` both fail); in run 2 the leave's `40 F0` is lost and the port re-enumerates. The engine did declare the session fresh. Nothing was written, because the bus reset of that re-enumeration clears the bootloader's "DFU active" flag (BL `endpoint0.xc:184-207`, `dfu.xc:307-317`) and row 4's GETSTATE gets no answer.

By source I could not find a state in which this ends in a write:

- appIDLE plus a bus reset: class requests on wIndex 0 are no longer dispatched, so DETACH and DNLOAD never run.
- dfuIDLE plus a bus reset: back to appIDLE outside the window (`dfu.xc:298-301`), or still dfuIDLE inside it, and B.4 row 4 requires exactly `00`.
- any download state plus a bus reset: "DFU active" is cleared.

So the wrong-flash write is prevented by the bootloader and by row 4, not by the guard's flag. The flag's name promises more than the engine checks. Scratch: `build/review-wt/explore.cpp` (`stale`).

## 4. Minor: concurrent `make test` runs break each other

My first `make test` in the repository ended with engine stage 113 tests, 3 failed (`flash_checks_its_images_before_anything_is_opened_or_sent`, `log_every_request_is_on_disk_before_it_is_sent`, `cli_flash_on_the_simulator_prints_log_path_first_and_verifies`). Another review's `make test` was running in the same checkout at that moment (visible in the process list). The tests share fixed file names under `build/engine/tmp`. I then ran the suite from an isolated copy of the tree; see the next section.

## 5. Owner decision, already on record

A status byte of 0x00 for an installed module makes the engine choose the Safe family for the whole unit (SPEC D9 and A.3 item 4), write the Safe main FPGA image, and then refuse the module. This is what the SPEC text says and `reports/stage-compare.md` already reports it. Under this lens it is worth repeating: the engine acts on a byte it considers too implausible to write the module by. SPEC E.5 ("refuse when the Safe decision cannot be made") could be read to cover it. I did not write a test, because the behaviour follows the SPEC as written.

## What I checked and found sound

Every path from an entry point to the first DNLOAD, for one unit attached:

- **Entry points.** `flash`, `update` and the tool's argument handling (`symfw.cpp`). `enterLeave`, `armLeave`, `leave` and `startImage` never call `download`.
- **Image choice.** `decide.cpp` against GUI:949-974 (Safe rule), GUI:1104-1157 (module key by board type and revision) and GUI:1320-1344. Same decisions. The image table against SPEC section C. An explicit image must be the one the rule gives (`refuseMainWrite`, `refuseModuleWrite`); an XMOS file must be the table's file for its header id, and the end-sequence id must be the header id, or 1 for the Ethernet image.
- **Image type.** `imageTypeOf`: main 1, slot 1 is 2, slot 2 is 3. Same as A:1390-1407 with GUI:649, 707, 756, and as BL `dfu_types.h:21-24` and `dfu.xc:367-390`. Slot index 0 is used with `A1` index 0, status request `F2`, version index 2, revision index 5; slot index 1 with the other set.
- **Before block 0.** Row 4 must answer `00`, the image type must be acknowledged, DETACH is sent once, row 11 must answer `02`. Each failure stops. The guard independently refuses a DNLOAD to an FPGA flash without an acknowledged image type of that value, refuses an image kind that does not belong on the selected flash, and refuses an XMOS DNLOAD in a session in which an image type was sent.
- **When the selection is missing, by source.** `current_flash` starts as the XMOS flash (BL `FlashCommandHandler.c:52`). If the bootloader restarts after the image type was set, it is back in appIDLE, and DNLOAD outside dfuIDLE and dnload-idle goes to the error state without touching a flash (`dfu.xc:51-59`). So an FPGA image cannot land in the XMOS flash through a lost selection: row 11 and the bootloader's own state check both stand in the way.
- **During the download.** Block 0 that times out is not resent; a GETSTATUS that answers anything but state 5 stops the flow; a failed block is not resent and the zero-length block is not sent after it; a short data stage stops the flow.
- **Open handle.** Every request checks the handle's vendor and product id first, and a handle from an earlier enumeration reports no device, so nothing is sent through it.

## Tests added

- `tests/review/two_units.hpp`: two simulated units behind one transport, virtual time kept equal.
- `tests/review/test_wrong_target.cpp`: one passing control and four failing tests (defects 1 and 2).
- `Makefile`: target `test-review` (builds `build/review-tests`, checks it cannot reach IOKit, runs it), added as the last step of `make test`. The four earlier stages run and report first.

`make test` therefore exits non-zero until defects 1 and 2 are corrected. That is intended.

## `make test`

Three runs, all by me:

| Run | Where | Result |
|---|---|---|
| 1 | The repository, while another review's `make test` ran in it | Exit 2. Sim 56/0, ref 24/0, engine 113 with 3 failed, compare not reached. See defect 4 |
| 2 | An isolated copy of the tree as the stages left it (`build/review-wt/tree`, made before my additions), built from nothing | **Exit 0. 291 tests, 0 failed**: sim 56, ref 24, engine 113, compare 98. Log: `build/review-wt/make-test-clean.log` |
| 3 | `make test-review` in the repository, after my additions | Exit 2. 5 tests, 4 failed, as intended; the link check passes |

I did not run the whole of `make test` again in the repository after adding `test-review`. From runs 2 and 3 it will run the four stages and then exit non-zero at `test-review`.

## Not done

- No fix was made or proposed in code.
- The update-mode-start variant of defect 1 (leave, then the other unit taken for the XMOS sections) was reasoned from the code, not run.
- `engine/real_transport.cpp` was read, not run. Whether its registry entry id changes exactly when the simulator's enumeration id does is not known without hardware.
- I did not re-derive the stage 2 `ref/` layer or the simulator against source beyond the bootloader files named above.
- `make test-faults-exact` was not run.

## Scratch left in place

`build/review-wt/`: `explore.cpp`, `two_units.hpp`, `build.sh`, `run/` (binaries and logs), `tree/` (isolated copy of the repository used for the clean run), `make-test-clean.log`. `build/review-wt-make-test.log` is the first, disturbed run.
