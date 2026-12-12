# Where SPEC and the firmware source disagree

SPEC = `/Users/danielraffel/Code/pulp-planning/maestro-tb-meters/fwaudit/SPEC.md`.
BL = `/Users/danielraffel/Code/symphony-maestro/og_source/symphonymk1/ext/SymphonyIO/Software/XMOS/DFU/src`.
In each case the code in this repository follows the source.

## Found in stage 1 (simulated unit)

None of these changes a request the updater sends. They change what the unit does in cases the updater must avoid or must not rely on.

### D-S1. Update-mode 0xF1 does not always erase

- SPEC R1 (line 123) and E.2 (line 356): 0xF1 in update mode "erases the selected flash".
- Source: the erase reaches a flash only if DETACH initialised it in this session.
  - FPGA flash: the active chip select is set only by the init that DETACH runs (BL `SymphonyIOFPGAFlash.xc:44, 54-69`). Without it the sector count is 0 and nothing is erased (BL `fpga_flash_interface.c:46-57`).
  - XMOS flash: with the id word 0 the routine returns at once (BL `flash_interface.c:454-457`). After a 0xF3 sent before DETACH the flash ports are disconnected (BL `flash_interface.c:181-197`) and the erase finds no flash.
  - Otherwise it deletes the images whose id equals the uninitialised word, and always the filler image (BL `flash_interface.c:447-507`, `dfu.xc:337-348`).
- Effect on the updater: none. "Never send 0xF1 to FFFF:FFFE" stays right, because the cases where it does erase are the ones an update session is in.
- Simulator: models all of these cases; tests `update_mode_f1_is_an_erase`.

### D-S2. What the zero-length block pads, and with what

- SPEC B.5 row DZ (line 208): "The bootloader pads the open page with zero blocks".
- Source: two different pads. The group of four 64-byte blocks is completed with blocks of 0x00 (BL `dfu.xc:80-87`). The 528-byte FPGA page is then completed with 0xFF (BL `fpga_flash_interface.c:84-103`). A short last block is also forwarded as 64 bytes, the rest being whatever the buffer held (BL `dfu.xc:143-148`).
- Effect on the updater: none on the requests. It matters to any check that compares flash content with the file: bytes after the end of the file are not all one value.
- Simulator: tests `fpga_page_assembly_hand_computed_example`, `fpga_zero_length_block_pads_group_of_four_with_zeros`, `short_block_tail_assumption_settings`.

### D-S3. 0xF3 before DETACH disconnects the XMOS flash

- SPEC does not mention it. Source: `flash_cmd_set_revert_config` disables the flash ports when it ends if the flash was not opened by DETACH (BL `flash_interface.c:181-197`).
- Effect on the updater: none in the SPEC B.6 order (0xF3 comes after the download, when the flash is open; 0xF2 re-enables the ports itself, BL `flash_interface.c:127-150`). Recorded because it is why D-S1's XMOS case depends on the order of requests.

## Found in stage 2 (Apogee's host code run against the simulator)

`GUI` = `og_source/symphonymk1/ext/SymphonyIO/Software/Tools/FirmwareUpdateGUI/FirmwareUpdateGUIAppDelegate.mm`, `S` = `generic/USB/SymphonyIOUSB.cpp`. None of the three changes what is written to a unit. The stage-2 driver and tests follow the source.

### D-R1. Length of the one-byte version reads

- SPEC B.2 rows 3 and 8 to 11: main FPGA version, board hardware revisions and module FPGA versions are read with wLength 1 (`C0 A0 00 00 01 00 01 00` and so on).
- Source: all of them are read with wLength 3, into a 3-byte buffer of which the first byte is used (GUI:1089 board hardware revision, GUI:1178 module FPGA version, GUI:1360 XMOS version, GUI:1421 main FPGA version; the line numbers were given with the wrong labels until the final review, `reports/review-faithful.md`). On the bus: `C0 A0 00 00 01 00 03 00`, `C0 A0 00 00 05 00 03 00`, `C0 A0 00 00 02 00 03 00`, `C0 A0 00 00 06 00 03 00`, `C0 A0 00 00 03 00 03 00`.
- Effect on the updater: a new engine that wants to send what the original sent uses wLength 3 for every 0xA0 read. Whether the firmware answers a 1-byte read of these the same way was not measured.
- Test: `requests_selection_reads_follow_source`.

### D-R2. Order of the board reads, and how often they are made

- SPEC B.2 lists rows 8 to 11 as both hardware revisions (wIndex 5, 6) and then both module FPGA versions (wIndex 2, 3).
- Source: per slot, hardware revision and then FPGA version: wIndex 5, 2, 6, 3 (GUI:1071-1179). The whole set of reads (rows 2 to 11) is made twice when a unit is selected (GUI:1536-1557).
- Effect on the updater: none on content. Recorded so that a trace comparison with the original expects 2 x 10 reads in this order.
- Test: `requests_selection_reads_follow_source`.

### D-R3. Order of the discovery queries

- SPEC B.1 row 1: product ids are matched in the order 0x0D, 0x0E, 0x0F, 0x10, then the legacy 0x06, 0x08, 0x09, citing S:157-206 (that is `SymphonyIOUSB::init`, which opens one unit).
- Source: the list of units is built by `SymphonyIOUSB::detectDeviceLocationIDs` (S:54-138), which queries 0x0D, 0x06 ("Symphony I/O : Symphony"), 0x06 ("SymphonyIO USB 2.0 Audio"), 0x0E, 0x08, 0x0F, 0x09, 0x10, then FFFF:FFFE.
- Effect on the updater: none with one unit attached. With several units it decides the order of the list.
- Test: `apogee_discovery_queries_in_source_order`.

## Found in stage 3 (the engine)

`GUI`, `S` as above; `BL` = `og_source/symphonymk1/ext/SymphonyIO/Software/XMOS/DFU/src`. The engine follows the source in each case.

### D-E1. The engine's reads follow D-R1 and D-R2

- SPEC B.2 rows 3 and 8 to 11 give wLength 1 and the order revisions-then-versions. The engine sends what the original sends: wLength 3 for every 0xA0 read (GUI:1089 hardware revision, 1178 module FPGA, 1360 XMOS, 1421 main FPGA) and, per installed slot, hardware revision then FPGA version (GUI:1071-1179). It makes the set of reads once per read, not twice as the original does on selection (GUI:1536-1557).
- Effect: none on what is written.
- Tests: `flow_read_is_spec_b2`, `flow_read_asks_only_installed_slots_and_only_when_unit_can_report`.

### D-E2. Mode the unit returns in after the Ethernet test image

- SPEC B.8 V1: after the Ethernet image the unit is expected "in the mode recorded in B.3 row 2".
- Source: the Ethernet section is ended with image id 1 (`nImageID= SymphonyIOAudioSystemMode_Symphony`, GUI:481-482). `40 F3 01` stores restore id 1 (BL `XMOS/USB/FirmwareUpdate/flash_interface.c:154-198`) and `40 F2` copies it to the boot selector (BL `flash_interface.c:127-150`), so the unit starts its Symphony image and enumerates as 0C60:000D whatever mode it was in. In the orders of SPEC A.5 for Standalone, HD and USB Audio the mode before the Ethernet section is not Symphony. Apogee's code run against the simulator shows the same (`build/ref/traces/force-standalone.present.requests`).
- The engine expects 0C60:000D and running image id 1 after the Ethernet image. It does not compare the version read back with 1.6.48 there, because the image that starts is the unit's Symphony image, which in the original's order may not have been rewritten yet (a unit at 1.6.45 reports 1.6.45 at that point).
- Tests: `flash_ethernet_test_image_is_sent_but_reported_unconfirmable`, `differential_unit_needing_everything`, `update_force_sections_and_order_from_hd_mode`.

### D-E3. XMOS image structure check: header word 3 is not the file size

- SPEC section C, check 3: "header word 3 equals the size".
- The five shipped files: header word 3 is the image's announced size, and the file is that size rounded up to a whole 256-byte page with zero bytes after it. `SymphonyIOUpgrade.bin`: word 3 = 119148 (0x1D16C), file 119296 bytes. The bootloader takes word 3 as the size of the image it adds (BL `XMOS/USB/DFU/dfu.xc:104-131`; BL `flash_interface.c:122`, `:494`).
- The engine checks: word 3 is not zero, is not larger than the file, rounds up to exactly the file length, and every byte after it is zero. With the SPEC's wording all five shipped files would be refused.
- Tests: `images_all_19_shipped_files_pass_the_checks`, `images_sha_size_and_structure_checks_refuse`.

### D-E4. An update-mode device that fails the identity check (SPEC against itself, not against source)

- SPEC B.3 row 5 says "Go to B.7 (leave without writing)" when the new FFFF:FFFE device fails B.1 row 3. SPEC E.1 and E.2 say such a device is not a Symphony I/O in the update mode this tool knows, and only bootloader release 0x0008 is accepted.
- B.7 is two vendor requests. The engine sends nothing to a FFFF:FFFE device whose release number or configuration descriptor is not the known one, and tells the user to switch the unit off and on.
- Test: `discovery_refusals_open_nothing_and_send_nothing`.

### D-E5. Main FPGA on a unit that cannot report page size

- SPEC A.3 item 2: the main FPGA is "Yes" when byte 0 differs from the list value (73, or 74 when the Safe rule applies). Item 7 defers only the modules.
- Source: `CheckMainBoardFirmwareVersions` sets the row to "TBD" and `m_MainFPGANeedsUpdate = eFPGANeedsUpdate_Unknown` when `XMOSCanIdentifySPIFlashPageSize` is false, and makes no comparison (GUI:1429-1433). The comparison that follows (GUI:1434-1454) runs only for a unit that can report. Force sets it to Yes at once (GUI:1848).
- The engine: `decide()` returns Unknown for the main FPGA on such a unit, with the reason. `plan` prints that. `update` decides the row from the read taken after the XMOS sections. A single `flash --target main` is refused on such a unit, because the original never writes the main FPGA in that state.
- Tests: `main_fpga_is_undecided_on_a_unit_that_cannot_report_page_size`, `update_old_xmos_unit_writes_xmos_first_then_decides_modules`.

### D-E6. XMOS major 0, or 1.0.x below build 38: not a refusal in the original

- The stage-3 review described GUI:1418-1423 as a refusal the engine does not reproduce.
- Source: for XMOS major 0, or 1.0.x with build below 38 (decimal), the original sets `m_fRequiresPlistUpdate = true` (GUI:1398-1402). That flag is read only at exit, where it reads the unit's unique id and rewrites Apogee's preference files (GUI:2280-2292, 2303-2307). Nothing about the update itself depends on it. Those exit actions are SPEC deviation D3 and are not built.
- The lines the review cited, GUI:1418-1423, are the main FPGA version read. The rule next to the flag, GUI:1405-1413 (`setMustUpdateXMOSBeforeCheckingIOVersions`), is SPEC A.3 item 7. Its first half (major 0 with build below 0x40) is contained in the second (`XMOSCanIdentifySPIFlashPageSize` is false for every major 0), which the engine implements.
- The engine: no refusal for these versions; such a unit takes the path of D-E5. Nothing to test beyond `decide_can_report_page_size_rule`.

### D-E7. "Before anything is sent" for a single-target flash

- SPEC E.1 lists a failed image check under "Before anything is sent". For an FPGA target the file is chosen by SPEC A.3 items 4 and 5 from values that must first be read from the unit.
- The engine checks, before it opens or sends anything: the XMOS file for an XMOS target; the named file when one is named; otherwise every file of the target's kind (both main FPGA files, or all twelve module files). A file of another kind that fails its check does not stop the command. `update` checks all nineteen and the version list, as before.
- Test: `flash_checks_its_images_before_anything_is_opened_or_sent`.

## Found in stage 4 (side-by-side comparison and fault injection)

A = `/Users/danielraffel/Code/symphony-maestro/og_source/symphonymk1/ext/SymphonyIO/generic/USB/ApoUSB.cpp`, GUI = `.../Software/Tools/FirmwareUpdateGUI/FirmwareUpdateGUIAppDelegate.mm`, DFUF = `.../Software/Tools/DFU/DFU_functions.cpp`, as in the SPEC. Each entry says whether the engine was changed.

### D-C1. A unit found in update mode is restarted before anything is written (not in SPEC section D)

- SPEC section D lists the engine's deviations D1 to D18. The engine's handling of a unit found in update mode is not among them: it sends SPEC B.7 (SET_CONFIGURATION, `40 F2`, `40 F0`) to restart the bootloader, reads the versions if the unit comes back in app mode and enters update mode again, because the flash selection of a bootloader session it did not see start is unknown (stage 3, engine addition 2).
- The original sends nothing there (GUI:1575-1600) and goes straight to the first XMOS section.
- The engine was not changed. The comparison reports these requests under the label X2, which is not a D number, and checks that they are exactly B.7 followed by B.2 and B.3. Flows `update-mode-start` and `update-mode-start-everything`.

### D-C2. The 5 s the original sleeps after every XMOS image (engine changed)

- SPEC D15 lists the original's fixed sleeps as "12 s, 7 s, 13 s, 4 s, 5 s" and says the engine keeps them as minimums.
- Source: the XMOS worker thread sleeps 5 s after `SymphonyIODFU` returns (GUI:361), after EndDFU's own `sleep(4)` (A:1238), and the window then counts 12 s (`SYMIO_BOOT_DELAY_SECONDS`, GUI:492) before the next request. The FPGA worker has no such sleep.
- The engine as built in stage 3 waited 4 s and then 12 s from when the unit appeared: its first request after an XMOS image came 16 s after `40 F0` where the original's comes no sooner than 21 s. The comparison found it as a shorter interval in every flow with an XMOS section.
- Fix: `Waits::afterXmosSectionMs = 5000` (`engine/engine.hpp`), waited in `Engine::runSection` after the 4 s for an XMOS target only (`engine/engine.cpp`); the dry run lists it. The comparison fails on any interval shorter than the original's.

### D-C3. SPEC E.3 "Recovery: run the update again" does not rewrite a missing XMOS image (engine changed)

- SPEC E.3: after a failed XMOS write the recovery is "run the update again; it can be repeated without limit (INFERRED ...; not tested on hardware)".
- Source: all five XMOS flags are cleared when the three version bytes read from the image that is running equal the list value (GUI:1379-1391; SPEC A.3 item 1). The other images are never looked at. Once the unit runs a 1.6.48 image, a plain Update writes no XMOS image, also when another mode's image is old or erased.
- Seen in fault injection: (a) a unit found in update mode with current images, write of the HD image interrupted, unit switched off and on: it starts its Symphony image, a plain Update reports "All Firmware Up to Date." and the HD image stays erased; (b) plain Update of a 1.6.45 unit interrupted after the first XMOS section: the unit runs the new HD image and a plain Update leaves the other four images at 1.6.45.
- The engine follows the source for the decision (unchanged). What changed is the third sentence of a stop: when an update run stops with XMOS images of that run not completed, after one was written or begun, it now ends with "N of the five XMOS images were not completed in this run, and a plain Update decides from the running image's version alone, so use Force Updates to write them." (`Engine::run`). The single-image sentence now reads "write this image again" instead of "run the update again". Fault injection follows that sentence and every such case then recovers.

### D-C4. The Ethernet test image's end sequence on a unit whose Symphony image does not start (engine changed)

- SPEC B.8 V1: a unit that appears in update mode after an end sequence is a stop ("could not start the image").
- Source: the Ethernet test image is ended with image id 1 (GUI:482) and, in the orders for a unit in Symphony mode or update mode, is followed directly by the Symphony image (SPEC A.5). The original does not look at how the unit returned; it goes on when the download call returned success (GUI:475-499).
- Seen in fault injection: after an interrupted XMOS write and the rewrites of a following Force run, the Symphony image (id 1) can be the one that is not startable when the Ethernet section ends (the bootloader places and deletes images as BL `flash_interface.c:447-507` does; the simulator follows that code). The unit then returns in update mode, the engine stopped with V1, and every later update run stopped at the same section: the Symphony image could never be written by an update.
- Fix: for the Ethernet test image only, and only when the Symphony image is the next section of the same run, a return in update mode is accepted (the bootloader must still be the known one, and the session is one seen from its start); the section is recorded as "sent, the unit cannot confirm it" and the Symphony image is written next from update mode (`Engine::runSection`, `Engine::awaitAppMode`). Every other return in update mode is still V1.

### D-C5. Verification after rewriting a main FPGA that did not read back (engine changed)

- SPEC E.5: after a failed main FPGA write "the unit ... reports no modules"; recovery is to run the main FPGA section again. SPEC B.8 V2 compares every value the write should not have changed.
- The two together stopped the recovery: before the rewrite both slots report board type 0, after it they report their boards, and the engine as built reported "slot 1 board type 2 where 0 was read before the write of the main FPGA image" although the write had succeeded. Fault injection found it on every interrupted main FPGA write (130 043 cases of the `flash-main` flow).
- Fix: in `Engine::verifyAfter`, for a main FPGA target whose version did not read back before the write (0x00 or 0xFF, the test SPEC E.5 uses), a slot that reported no board before and reports one after is noted in the section result, not treated as a mismatch.

### D-C6. Two sentences that were not true (engine changed)

- SPEC E.6: the second sentence states the condition of the unit.
- (a) A read that failed after a section had been written, or after `start image` had been accepted, stopped with "Nothing was changed." The engine now keeps what the run has completed and says "This run had already completed: <file> was written to the <flash> and the unit was told to restart. Nothing else was changed." (`Engine::conditionText`, `Engine::doneText`). The same for a refusal later in a run.
- (b) SPEC B.2 row 12 makes the running-image-id read "log and continue". `enter-leave` and `arm-leave` compared that id before and after even when one of the two reads had failed, and stopped with a mismatch between "1" and "not read". An id not read on either side is no longer a difference (`Engine::leaveAndReturn`).

### D-C7. Host port calls per section: five in the original

- SPEC D7 describes them in words. Counted from the source: after DETACH `USBDeviceReEnumerate` (A:1347) and `ResetDevice()` (A:1354), which is itself `ResetDevice` plus `USBDeviceReEnumerate` (A:1010-1015); after the end sequence `ResetDevice()` again (A:1241 for XMOS, A:1253 for FPGA), two calls. Five per section; the engine makes one. The comparison checks both counts.
- The FPGA end sequence has no `sleep(4)` (A:1246-1255; the XMOS one has it at A:1238). The engine waits 4 s after either, which is longer, not shorter (D15). Not changed.

### D-C8. The image-type request: the original only skips the download when it fails (no disagreement with the SPEC)

- An earlier version of this entry said the original sends no DETACH after a failed image-type request and offered that as a correction to SPEC D12. That was wrong. It was not measured: the test it cited counted only data blocks on the original's side.
- Source: `SymphonyIODFUFPGA` calls `SetFlashType` and, when it fails, prints "Trouble setting FPGA flash type..." and sets `nReturnCode = 1` (DFUF:345-353). `pDFUDevice->EnterDFU(0)` on the next line (DFUF:354) is outside that `if`/`else`, so DETACH (A:1337-1344), `USBDeviceReEnumerate` (A:1347) and `ResetDevice()` (A:1354, itself two port calls, A:1010-1015) are made whatever `SetFlashType` returned. The second half of the function, with the download, runs only `if(!nReturnCode)` (DFUF:366), so no block is sent.
- SPEC B.4 row 5 says exactly this ("The original still sends DETACH and only skips the download"), and SPEC D12 lists "the image-type request's effect on DETACH" among the results the original ignores. Both are right; there is nothing to correct in the SPEC.
- Measured: Apogee's code run through `ref/` with `40 F4` failing, for each of the three FPGA targets: one `40 F4`, one DETACH after it, three port calls, no data block, no flash changed, failure reported, unit left in update mode. Test `negative_image_type_not_confirmed` asserts each of these numbers.
- The engine (not changed) stops at the failed `40 F4`: no DETACH, no port call, no block. That is deviation D12: the two programs behave differently here, and the engine's way sends less.

### D-C9. Force Updates on a unit that needs an update has no original to compare with

- SPEC A.1: button 1 is "Force Updates" only when nothing is needed (GUI:1620, 1636). The engine's `update(force)` also accepts a unit that needs updates and then writes all five XMOS images, the main FPGA and the modules that need it. There is no run of the original to hold that against; the comparison covers Force on up-to-date units only (five flows).

### D-C10. The sentence after a restart did not say what had been written (engine changed)

- SPEC E.6: the second sentence of a stop states the condition of the unit. SPEC B.8 V1 gives "switch the unit off and on" for a unit that does not appear.
- As built, four stops that come after the unit was told to restart said only where the unit was: `not-returned` ("The unit has not come back on the bus."), `returned-in-update-mode`, `verify-mismatch` and `reset-not-taken`. The first three said nothing about the flashes. In the case the stage-4 review found (the unit loses power at the last `40 F0` of a module section and nobody switches it back on) the module flash had been completely rewritten and the sentence did not say so. `reset-not-taken` said "The image was written" in every case, which is false when the restart that was not taken followed SPEC B.7 alone (`leave`, enter-and-leave, arm-and-leave) or `start image`. No single failed request reaches that last case; a unit that acknowledges `40 F0` and does not restart does.
- Fix: `Engine::conditionText` starts each of the four with what the run has put on the unit: "This run had already completed: <file> was written to the <flash> and the unit was told to restart." (one entry per completed section), or "the unit was told to start image N", or "Nothing was written.", followed by where the unit is.
- Tests: `stops_not_returned_says_what_was_written`, `stops_returned_in_update_mode_says_what_was_written`, `stops_verify_mismatch_says_what_was_written`, `stops_reset_not_taken_says_what_was_written` (each holds the sentence against the simulator's flashes and mode); fault injection now also runs every case in which the engine asks for the unit to be switched off and on a second time with nobody doing it, and requires every stop, in every case, to say what was or was not written.

### D-C11. Start image: the engine reads the unit first (not in SPEC section D)

- SPEC B.9 gives "Start image (id)" as B.3, B.4 rows 1 to 3, E1, E3, E4, B.8 V1 and V2; SPEC B.3 row 2 requires the results of B.2 before "enter update mode" is sent. SPEC B.7 names `SymphonyIOSetImage` (DFUF:416-480) as the original's form of it.
- Source: `SymphonyIOSetImage` sends "enter update mode" (`EraseFirmware`, DFUF:427), sleeps 12 s (DFUF:441), then SET_CONFIGURATION from `SupportsDFU`, `40 F3 <id>`, `40 F2`, `40 F0` (`SelectFirmwareID`, A:1257-1327). It reads nothing before and nothing after, and makes no port call (the `ResetDevice` in `SelectFirmwareID` is compiled out, A:1315-1325).
- The engine sends the same five requests in the same order, with the identify request and the version reads of B.2 before them (12 requests on a unit with two boards: identify, ten reads, the running image id) and the reads of B.8 V2 after. The reads before are required by the SPEC's own B.3 row 2, but section D has no number for them. The comparison reports them as X3 and the reads after as D14 and D8. Tests `compare_start_image_from_*` (16 pairs of running mode and image).
- The engine was not changed.

### D-C12. "The unit was told to restart" when 40 F0 had not been acknowledged (engine changed)

- SPEC E.6: the second sentence of a stop states the condition of the unit. SPEC B.6 E4: `40 F0` ends in "Success, or the device gone"; a unit still present in update mode after 20 s is a stop.
- As built, a section whose blocks were all acknowledged was recorded as "<file> was written to the <flash> and the unit was told to restart" whatever `40 F0` returned (`Engine::runSection`; `Engine::endSequence` judges the restart by whether the unit leaves, as B.6 E4 says, and did not pass the result on). When `40 F0` failed without reaching the unit the stop read "... and the unit was told to restart. The unit is still in update mode." The flash claim and the mode were true; the clause about the restart was not. Found by the second independent review of stage 4 (flash-xmos-3, error on `40 F0`). The same wording was used after "start image" and, for the B.7 leave that follows a stop with nothing written, in `Engine::recover`.
- Fix: `Engine::endSequence` and `Engine::sendLeave` return how `40 F0` ended. `Engine::restartClause` writes "and the unit was told to restart" only when it was acknowledged, otherwise "and the request to restart (40 F0) was sent but not acknowledged (<result>)". The host cannot tell a request that never arrived from one whose answer was lost, so the sentence says what the host saw and no more. No request, wait or decision changed.
- Tests: `stops_restart_clause_is_what_the_host_saw` (written image, start image and the B.7 leave; each against the simulator's record of that `40 F0`); in fault injection every sentence that names completed work must carry the clause, and the clause must agree with the simulator for each `40 F0` (`closingRestarts` / `statedRestarts` in `tests/compare/test_faults.cpp`).

## Found by the final reviews (engine changed)

`DFUF` = `og_source/symphonymk1/ext/SymphonyIO/Software/Tools/DFU/DFU_functions.cpp`, `APP` = `og_source/symphonymk1/ext/SymphonyIO/Software/XMOS/SymphonyIO/src`. Reviews: `reports/review-wrong-target.md`, `reports/review-tests-honest.md`. What was changed and how it was tested: `reports/fixes-after-review.md`.

### D-F1. The unit is the device at the selected unit's location, and nothing else (narrower than SPEC B.3 row 4 and than the original)

- SPEC B.3 row 4: after "enter update mode" the unit is "a FFFF:FFFE location not in row 1's list, else the unit's own location". Source: `FindNewlyUpdateLocationID` returns the last update-mode location that was not listed before the request (DFUF:52-70), and `SymphonyIODFU` falls back to the unit's own location (DFUF:170-172). SPEC A.6 and D11: an update applies to the selected unit only and everything is keyed by location ID. SPEC B.8 V1: the unit that returns is the one "at the unit's location".
- The two rules disagree as soon as a second Symphony I/O is attached: the "new" update-mode location can be the other unit's. As built, the engine followed row 4 when entering update mode, and in every wait for a restart it also took "the only Symphony I/O listed" when none was at the unit's location (`Engine::waitReturn`). With two units attached that device is the other unit, and the run went on with it: a plain Update with no fault wrote the other unit's slot 2 module, a one-way write (review, three failing tests).
- The engine now keeps one location per flow, the location of the device that was selected (`unitLocation_`), and takes a device to be the unit only when it is the one Symphony I/O of a new enumeration at that location: in `enterUpdateMode`, in `waitReturn` (used after every restart) and in the report of B.4 row 8. `Engine::adopt` refuses a device at any other location as a second check. A device elsewhere is named in the log and in the stop sentence and is never opened.
- Cost: a unit whose update mode enumerated at a location other than its app mode's would stop at B.3 row 4 with nothing written ("no FFFF:FFFE device appeared at the unit's location"), where the original would follow it. A USB location ID names the port path, not the device, and both modes of the owner's unit appear at 0x01130000 (hardware 2026-12-11), so this is not expected on a unit connected directly; it has not been tried on hardware with this engine.
- Tests: `tests/review/test_wrong_target.cpp` (the review's, now passing) and `location_*` in `tests/review/test_review_fixes.cpp`.

### D-F2. Recovery uses the unit's answer for every reported slot state

- SPEC E.4: an explicit module image is accepted against the rule when "a recovery flag is given together with the recorded pre-failure values"; the values are recorded because the board type "may no longer be readable".
- As built, the recorded values replaced the unit's values whether or not the unit could report them. On a healthy unit whose slot 2 reports board type 4 (AD16), recovery values saying type 5 with `optionfpga_da16.bin` wrote the DA16 image to the AD16 board (review, one failing test).
- Source: the board type is decoded from the main FPGA's BoardCfg1 register (APP `Bulldog/HAL/SymphonyIOHAL/HWPeripheral/SymphonyIOMainFPGA/SymphonyIOMainFPGA.cpp:296-379`), so it is reported whatever state the module's own FPGA is in, as long as the main FPGA runs (and the flag is refused when it does not, SPEC E.5). The hardware revision comes from the module's FPGA through its board object (APP `Bulldog/MAL/MainController/SymphonyIOMainController.cpp:459-480`, `.../SymphonyIOAnalogFPGA/SymphonyIOAnalogFPGA.cpp:174`), so it means something only while that module runs.
- The engine uses the unit's current answer before any recovery values. A reported board type 1 is MicPre8 and is always refused. A reported board type 0 is empty and is always refused in a normal run. With the recovery flag, type 0 is accepted only when `--recovery-from-log` supplies a complete, strictly parsed engine log from an earlier stopped run at the same USB location and slot in which module block 0 was sent. Typed `--recorded` values alone are never enough for type 0. For reported board types 2 to 7, the engine refuses any recorded board type, plausible flash status or running-module revision that contradicts the unit's answer.
- Not known without hardware: what a real unit reports for a slot after a failed module write (SPEC G.1-2).
- Tests: `recovery_values_*` in `tests/review/`; `recovery_flag_refuses_recorded_values_that_have_no_module_image` in `tests/engine/test_engine_checks.cpp` was changed (its unit reported a board type the recorded one contradicted; it now uses a unit that reports none, and keeps the old case as a contradiction).

### D-F3. SPEC D17 in the engine and the tool (was missing, and missing from every report)

- SPEC D17: "Quit is refused while a flow is between B.5 D0 and the end of B.6; a power assertion keeps the Mac awake." Nothing in `engine/` did either, and no report said so (`reports/review-tests-honest.md`). SPEC F stages 5 to 8 make the first writes with the command-line tool.
- The engine now tells its host when (`EngineOptions::keepAwake`, `EngineOptions::writeWindow`): awake for the whole of every flow except `observe`; the window from immediately before block 0 to after `40 F0`, or to the stop when a section stops inside it. `flash` and `update` are refused before anything is opened when the host reports that the Mac could not be kept awake. Both are optional for a host; when absent the log says that nothing prevents sleep or quitting.
- The tool: inside the window SIGINT, SIGTERM, SIGHUP and SIGQUIT print a refusal and the write continues, and SIGTSTP is ignored; outside it they act as always. SIGPIPE is ignored for the whole run. With `--transport real` the Mac is kept from idle sleep with `IOPMAssertionCreateWithName(PreventUserIdleSystemSleep)` (`hostKeepAwake`, `engine/real_transport.cpp`).
- Wider than the SPEC's wording in one place: the Mac is kept awake for the whole flow, not only the window (a sleep between "enter update mode" and block 0 leaves the unit in update mode).
- What no program can refuse, and so is not covered: SIGKILL, a crash, a forced sleep (lid closed, Apple menu), loss of power, a pulled cable.
- Tests: `d17_*` in `tests/review/test_review_fixes.cpp`. Not tested: `hostKeepAwake` itself (compiled into `build/symfw` only, never executed), and the SIGTSTP handling (see that file).
