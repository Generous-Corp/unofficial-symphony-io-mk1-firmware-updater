# Final review: faithfulness to the original

Reviewer lens: does the reference build really run Apogee's code, and do the reference and engine traces match what Apogee's source says the original sent.

Verdict: **accept**. No blocker and no major defect found. Six minor findings, listed in section 6.

Line references: `GUI:` is `FirmwareUpdateGUIAppDelegate.mm`, `DFUF:` is `DFU_functions.cpp`, `A:` is `ApoUSB.cpp`, `X:` is `XMOSUSB.cpp`, all under `/Users/danielraffel/Code/symphony-maestro/og_source/symphonymk1/ext/SymphonyIO`.

## 1. What was done, what is partial, what is missing

Done:

- `make test` run (result in section 2).
- Request sequence for a secondary module FPGA update and for an XMOS image update derived from Apogee's source alone, written as a script that generates the expected requests, and compared request by request with the reference trace and the engine trace.
- The same derivation extended to the whole Force Updates run in Symphony mode (five XMOS images, main FPGA), compared with both traces.
- Apogee's five files recompiled from `og_source` with the Makefile's flags and compared byte for byte with the objects the reference build links.
- Symbol check of who can reach the simulator and who defines Apogee's classes.
- `ref/delegate.cpp` (1289 lines) compared line by line with the `.mm` it restates.
- `ref/shim/iokit_shim.cpp` read in full and compared with how IOUSBLib behaves.
- Every difference between the engine trace and the original checked against the SPEC's D-numbers.

Partial:

- `make test` was not run from a clean tree. Three other reviewers were running `make test` in the same `build/` directory, so `make clean` would have broken their runs. The objects reused were from a clean build at 03:17 the same night. The recompile check above covers the Apogee objects independently.
- Only two flows were derived from source in full (secondary module FPGA, Force Updates in Symphony mode). The XMOS section was checked inside the Force run, not as a flow of its own. The other flows in `reports/COMPARISON.md` were not re-derived.
- `ref/delegate.cpp` was checked by reading, not by a mechanical comparison (none is possible: the original is Objective-C++ with AppKit).

Missing (not reviewed under this lens):

- `sim/` was not read. The traces are only as good as the simulated unit's answers; this review takes those answers as given.
- Most of `engine/` and all of `tests/` were not read. The engine was judged by its traces only.
- Nothing was checked against a real unit or a real bus capture. No such capture exists in the repository, and the task forbids hardware.

## 2. `make test`

Command: `make test` in `/Users/danielraffel/Code/symphony-firmware-updater`, log at `build/review-faithful-maketest.log`.

Result: **passed**, exit code 0. Four suites, 291 tests, 0 failed:

| Suite (in log order) | Tests | Failed |
|---|---|---|
| first | 56 | 0 |
| second | 24 | 0 |
| third | 113 | 0 |
| fourth (compare and fault injection) | 98 | 0 |

Last lines of the log:

```
ok   compare_update_mode_start_everything (73 checks)
tests: 98, failed: 0
EXIT=0
```

Not from a clean tree; see section 1.

## 3. The original's sequence, derived from source

### 3.1 Around an update

| Step | Requests | Source |
|---|---|---|
| Launch | `40 CD 00 00 34 12 01 00`, data `AB`; sleep 1 s | GUI:1793-1798 |
| Unit selected | `40 33 00 00 00 00 01 00`, data `01` | GUI identify |
| Read pass | `C0 A0` wIndex 0 and 1 (wLength 3), `C0 A1` wIndex 0 and 1 (wLength 1), `C0 F2`, `C0 F3` (wLength 1), then per installed slot hardware revision (wIndex 5 or 6) and FPGA version (wIndex 2 or 3), all wLength 3 | GUI:1071-1179, 1360, 1421 |
| At selection | the read pass is made twice | GUI:1536-1557 |
| After all sections | one read pass (10 requests with two modules) | GUI final check |
| Quit | `40 33`, data `00` | GUI |

### 3.2 Module FPGA section (DFUF:249-414)

1. `40 F1` to the unit in app mode, close, sleep 12 s.
2. Open `FFFF:FFFE`, SET_CONFIGURATION(1).
3. `40 F4` with the image type (3 for the secondary module).
4. DFU DETACH `21 00`, USBDeviceReEnumerate, ResetDevice, USBDeviceReEnumerate, close, sleep 7 s.
5. Open, SET_CONFIGURATION twice.
6. For each 64-byte block n: DNLOAD `21 01 n` through DeviceRequestTO (10000 ms / 10000 ms), then GETSTATUS `A1 03 .. 06 00`. One usleep per block.
7. Remainder block, zero-length block at n+1, GETSTATUS.
8. `40 F2`, `40 F0`, ResetDevice, USBDeviceReEnumerate, close.

### 3.3 XMOS image section (DFUF:91-245)

Same as 3.2 without step 3. The end is `40 F3` with the image id, `40 F5` then sleep 13 s (A:1004), `40 F2`, `40 F0`, sleep 4 s (A:1238), ResetDevice and USBDeviceReEnumerate. The worker thread then sleeps 5 s (GUI:361) and looks the unit up again.

### 3.4 Totals from the derivation

| Flow | Requests |
|---|---|
| Secondary module FPGA update, interface objects present | 10719 |
| Same, interface objects absent (stops after SET_CONFIGURATION) | 25 |
| Force Updates, Symphony mode | 38448 |

## 4. Comparison

Script: `build/verify-faithful/derive.py`, output `build/verify-faithful/derive.out` (scratch files, mine). Final run: exit 0, 17 checks, all passed.

### 4.1 Reference trace against the derivation

| Trace | Result |
|---|---|
| `update-secondary.present` | identical, all 10719 requests: device, eight setup bytes, OUT data |
| Download data in that trace | concatenation equals `optionfpga_ad16.bin`, 341618 bytes |
| `update-secondary.absent` | identical, 25 requests |
| `force-symphony.present` | identical, all 38448 requests; images in the order HD (3), Standalone (2), USB (4), Ethernet (1), Symphony (1), then main FPGA type 1 |
| Host calls and sleeps (`.calls`) | same order as the source for both section types; DNLOAD is the only request through DeviceRequestTO; 5338 usleep calls, one per data block |
| Timer arithmetic | worker starts at 25.967 s, "Update Complete!!" at 78.967 s, 69 ticks, as the reference summary states |

No difference found between the reference traces and the source.

### 4.2 Engine trace against the original

Engine traces: `build/engine/tmp/cmp-e-update-secondary.log` (10712 requests) and `cmp-e-force-symphony.log` (38494 requests).

The download (every DNLOAD and GETSTATUS, in order, with data) is identical to the original in both flows. The whole engine trace equals the original after exactly these edits, and no others:

| Difference | Engine | Original | SPEC number |
|---|---|---|---|
| Daemon-disable request at launch | not sent | `40 CD` | D2 |
| Read passes at selection | one | two | none (X1) |
| DFU GETSTATE `A1 05` | two per section | none | D6 |
| Mode read `C0 A6` | after every read pass | never | D8 |
| Reads after a section | one pass after every section | refresh and final passes only | D14 |
| USBDeviceReEnumerate after DETACH | once | twice, with ResetDevice between | D7 |
| Timeouts | 5000 ms, DNLOAD and GETSTATUS 10000 ms | 5000 ms, DNLOAD 10000 ms | none needed: never shorter than the original |

Differences in waits and host calls that carry no D-number:

| Difference | Where the engine cites it | Comment |
|---|---|---|
| 200 ms wait after `40 F4` | SPEC B.4 row 5 | the original has no wait there |
| 200 ms waits after `40 F3` and after `40 F2` | SPEC B.6 E1, E3 | the original has no wait there |
| 4 s wait after the FPGA end sequence | A:1238 | that line is on the XMOS path only; noted in `DISCREPANCIES.md` D-C7 |
| Open without seize and without the five tries | D1 in spirit | the original uses USBDeviceOpenSeize in places |
| Poll timeout must be 0 | none | the original honours bwPollTimeout; the engine is stricter |
| Restart of a unit found in update mode | none (X2) | engine addition |
| Reads before the start-image request | none (X3) | engine addition |

All of these add waiting or checking; none removes a request the original sends during a write, and none shortens a wait or a timeout.

## 5. Audit of `ref/`

### 5.1 Is Apogee's code compiled unchanged

Yes.

- The Makefile compiles `ApoUSB.cpp`, `SymphonyIOUSB.cpp`, `XMOSUSB.cpp`, `DFU_functions.cpp` and `IOReturnPrintUtil.c` by path from `og_source` with `-O0 -g -w -DTARGET_IS_FIRMWAREUPDATER -finstrument-functions`. `TARGET_IS_FIRMWAREUPDATER` is what the original Xcode project's Release configuration defines.
- Recompiling the five files from `og_source` with those flags (`build/verify-faithful/recompile.sh`) gives objects byte-identical to `build/ref/apogee/*.o`.
- Headers outside the SDK all come from `og_source`. There is no `ref/patches/` directory.
- No Apogee source file, `.mm` or firmware image is in the repository outside `app/` (not inspected, owned by another build) and `build/`.

### 5.2 Is Apogee's code executed for every request

Yes, with one qualification.

- Only `iokit_shim.o` references `symsim::Unit::control`. `delegate.o` and `flows.o` define no Apogee class symbols and call only Apogee's entry points (`sendUSBCommand`, `sendUSBRequest`, `USBRequest`, `SymphonyIODFU`, `SymphonyIODFUFPGA`, `init`, `detectDeviceLocationIDs`, constructors and destructors). Every traced request therefore leaves through Apogee's compiled functions and the shim's `DeviceRequest`.
- The update sections (everything in 3.2 and 3.3) are built and sent entirely inside Apogee's functions.
- Qualification: for 33 of the 10719 requests in flow 1 (the `40 CD`, the two identify requests and the 30 version reads) the request parameters are filled in by `ref/delegate.cpp`, which is a C++ restatement of the Objective-C++ delegate, not Apogee's code. I compared it with the `.mm` and found no behavioural difference. `ref/README.md` and `reports/stage-ref.md` disclose this.

### 5.3 Is the shim faithful to IOUSBLib

Faithful where it can be checked from documentation; four assumptions are not measured:

- A handle is stale immediately after USBDeviceReEnumerate. Two modes are offered (NoDevice, ActsOnPort); which one old macOS showed is not known.
- DeviceRequest is modelled with a single 5000 ms timeout. The legacy call used 5000 ms no-data and no completion timeout.
- USBDeviceOpen never returns kIOReturnExclusiveAccess, so the original's seize-and-retry path never runs.
- "Present" mode assumes old macOS created an interface object for the bootloader's alternate-setting-only descriptor. The "Absent" mode trace (25 requests, update never starts) shows what happens otherwise.

Also: the simulated unit answers `40 CD` and `40 33` with success, so the 100-try retry loops in `XMOSUSB::USBRequest` (X:53-68) and in EraseFirmware never run in any trace. If real firmware stalls an unhandled `0xCD`, the original would have sent it up to 100 times; the traces show it once.

## 6. Defects

All minor.

1. **Section order, timers and reads rest on a restatement.** `ref/delegate.cpp` is not Apogee's code. Alert answers are scripted; `if (finished_) return`, the Button2 fall-through (D17) and quitting in AlertUserToRestartTheUnit are driver choices, stated in code comments. GetUniqueID (`C0 D0`, D3) is never executed in any flow; it applies only to units below 1.0.38 and no flow covers one.
2. **Three engine differences have no SPEC number** (X1, X2, X3), and five wait or open differences in 4.2 have none either. They are recorded in `DISCREPANCIES.md` or code comments, not in the SPEC.
3. **`DISCREPANCIES.md` D-R1 cites the wrong lines.** It says GUI:1089 main FPGA, GUI:1178 module FPGA, GUI:1360 and 1421 hardware revision. The source has GUI:1089 hardware revision, GUI:1178 module FPGA, GUI:1360 XMOS overall version, GUI:1421 main FPGA. The wLength 3 claim itself is correct for all of them.
4. **Shim assumptions are unmeasured** (section 5.3). The reports say so; a reader should not take the reference traces as a bus capture.
5. **FPGA path, post-`F0` reset.** In the shim the original's ResetDevice and USBDeviceReEnumerate after `40 F0` reach a unit that is still attached (92 ms after `F0`), unlike the XMOS path where they follow a 4 s sleep. Results are identical; it is a simulation detail.
6. **This review's `make test` was not from a clean tree** (section 1).

## 7. Claims checked and found untrue

None in `reports/stage-ref.md`: five files, flags, no patches, the counts 10719, 38448, 25 and 35, and the list of 44 executed functions (matches `build/ref/apogee-functions-executed.txt`) all hold. The D-R1 line labels (defect 3) are a documentation slip, not a false result.

## 8. Files

- This review: `/Users/danielraffel/Code/symphony-firmware-updater/reports/review-faithful.md`
- Scratch, created by this review: `/Users/danielraffel/Code/symphony-firmware-updater/build/verify-faithful/` (`derive.py`, `derive.out`, `recompile.sh`, `apogee/*.o`) and `/Users/danielraffel/Code/symphony-firmware-updater/build/review-faithful-maketest.log`

No source, test or other report was changed. Nothing was committed. No device was opened and `build/symfw` was not run.
