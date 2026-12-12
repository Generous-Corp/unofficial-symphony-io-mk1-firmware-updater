# Stage 1 report: the simulated unit

Date: 2026-12-11. Repository: `/Users/danielraffel/Code/symphony-firmware-updater` (local, nothing committed).

## Result

`make test` at the repository root builds the simulator and runs its tests from a clean state: **56 tests, 0 failed**, exit status 0 (last run after `make clean`). The run takes a few seconds.

No hardware was touched. Nothing here opens a USB device; the simulator is plain C++17 with no IOKit use. Apogee's updater was not run. Nothing was installed, signed, published or committed.

## What exists

| File | Content |
|---|---|
| `sim/sim.hpp`, `sim/sim.cpp` | The unit: control-transfer interface, virtual time, host events, bootloader and application models, faults, trace and dump |
| `sim/bootflash.hpp/.cpp` | XMOS boot flash with a model of flashlib and of the first-stage loader |
| `sim/at45.hpp/.cpp` | AT45DB321D FPGA flash, 528- and 512-byte page modes |
| `sim/images.hpp/.cpp`, `sim/sha256.hpp/.cpp` | Image headers and CRCs, the registry of the 19 shipped images (hash -> version), synthetic image builders |
| `sim/MODEL.md` | Behaviour -> firmware file:line table, named assumptions, simplifications |
| `tests/sim/test_sim.cpp`, `tests/sim/harness.hpp` | 56 tests; a test with no checks counts as failed |
| `Makefile` | `make test` builds and runs `build/sim-tests`; replaced the earlier sketch's Makefile, which referred to files that do not exist |
| `DISCREPANCIES.md` | Three SPEC/source differences (D-S1 to D-S3); none changes a request the updater sends |

Firmware images are read by path at test time (the mounted volume first, then the source tree; `SYMFW_IMAGE_DIR` overrides). None is in the repository. A test that needs a file fails if the file is missing; it is not skipped.

## Done

Each item is modelled from source and has at least one test.

- Application mode: the four mode images and their PIDs, bcdDevice, running image id; every read of SPEC B.2; identify; 0xCD per image; option-board combinations and hardware revisions; module flash status bytes including 0xB5; absent module, blank module FPGA, blank and partial main FPGA; enter update mode (selector write, settings preserved, restart, events with VID/PID/bcdDevice/location, one-shot behaviour); IN form of 0xF1; 0xA6 write; front-panel mode change and the stale restore id; first-request hold and the short-timeout wedge.
- Update mode: measured descriptors; wIndex dispatch and the "DFU active" flag; all 64 state/request transitions; DETACH window (inside, outside, no reset, second reset, 32-bit wrap, host re-enumeration); SET_INTERFACE alt 1; image type not sent, sent twice before DETACH, sent after DETACH; erase-all in block 0 with configurable duration; page assembly against a hand-computed example; zero-length block and ignored block number; DNLOAD without GETSTATUS; GETSTATUS/GETSTATE; end sequences; restore id and boot selector rules and which image starts; XMOS multi-image flash with per-id erase and untouched factory image; interrupted XMOS download (same id, other id) and recovery; header id 0; three FPGA flashes on separate chip selects; broken UPLOAD; update-mode 0xF1 in five situations; vendor requests ignoring direction; 0xF0 timing.
- FPGA "configures from flash" by sha256; module update changes the reported version; partial write leaves the module unconfigured; write to a 512-byte-page module.
- Faults: fail the Nth matching request, timeout, stall, executed-but-reported-failed, fail everything, device vanishes, no flash on a chip select (both MISO settings), slow erase, lost or deferred request while busy.
- Records: request trace with virtual timestamps, events, text dump, final flash contents.
- Real files: all 19 shipped images checked against SPEC section C (size, sha256, version, header). `optionfpga_ad16.bin` downloaded to slot 2 with SPEC B.5's block numbers and read back identical; `SymphonyIOHDUpgrade.bin` downloaded, started, reports 1.6.48.

## Partial

- **Not checked against Apogee's code running.** The simulator re-states the firmware; it does not execute it. The expected values in the tests come from SPEC tables, from my reading of the source and from the shipped files, so a misreading shared by simulator and test would pass. The reference stage is what closes this.
- **Four expectations were corrected to the simulator after the first run.** I re-checked each against source before changing the test: three were counters that include the settings-page write the bootloader makes at start; the fourth was my wrong belief that 0xF1 after an early 0xF3 erases (source: `flash_interface.c:181-197` disconnects the flash; recorded as D-S3). The corrected tests still assert source-derived values.
- **flashlib and the first-stage loader are not in the source tree.** Their behaviour is modelled under named assumptions (A-FLASHLIB-*, A-LOADER, A-LOADER-CRC). Only the image CRC rule is verified, against the five shipped XMOS files.
- **Request effects are atomic.** Power loss between requests is modelled; power loss inside one request (for example halfway through the block-0 erase) is not.
- **Application start-up is instantaneous.** FPGA and board state is computed at enumeration, not over the real bring-up.
- **512-byte-page behaviour is inferred** from the chip, not proven by source or hardware (A-AT45).
- **Assumption coverage is uneven.** Tested in both settings: A-ENUM-RESET, A-UNHANDLED, A-BUSY, A-STALE, A-MISO, A-UNCONFIGURED, A-APP-STALE, A-F1-RACE, A-FLASHLIB-OVERRUN, and A-F1-ID's word value. Present but with no test of the non-default setting: `revertFactoryReusesSetRevertSlot`, `boardObjectWhenModuleNotLoaded`, `unloadedMainFpgaVersionByte`, `abandonedRequestAtBootWedges`, `ethernetTestImagePid`, `flashlib.headerWrittenFirst`, `flashlib.protectionBlocksWrites`.
- **Line numbers in MODEL.md** were taken while reading the source; I did not re-open every cited range at the end. One file's directory was mis-stated in a code comment (`flash_interface.c` lives under `XMOS/USB/FirmwareUpdate/`, not `XMOS/Core0/`); MODEL.md cites by file name.

## Missing

- Application vendor requests other than 0x33, 0xA0, 0xA1, 0xA6, 0xCD, 0xF1, 0xF2, 0xF3 (OUT acknowledged, IN returns the unchanged buffer).
- Full application descriptors, including the USB Audio image's audio interfaces.
- Legacy product ids (0x06, 0x08, 0x09) and firmware older than 1.6.48.
- The Ethernet test image as a running mode (its PID is an assumption).
- No mutation testing was done to measure how much of the simulator the tests pin down.

## Left alone

- `engine/` and `ref/`: the earlier sketch. Not read, not changed, not built; both depend on a `sim/simulator.hpp` that no longer exists. They are untrusted and belong to later stages.
- `app/`: owned by another build; untouched.
- Audit documents read: SPEC.md, 03-unit-firmware.md, 03-unit-firmware.verify.md. Not read: 01, 02, 04, 05, 06, 07.

## How to run

```
cd /Users/danielraffel/Code/symphony-firmware-updater
make test                      # all tests
build/sim-tests detach         # only tests whose name contains "detach"
```
