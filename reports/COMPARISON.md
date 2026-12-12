# Comparison of the engine with Apogee's code, and fault injection

Written by `build/compare-tests` (`make test`, then `make comparison-report` copies it to `reports/`). Every number below was measured by the tests of that run: 98 tests. All passed.

Both sides run against the simulator of `sim/`; no USB device is involved. "Original" is Apogee's host code compiled unchanged from the source tree and run through `ref/`.

## 1. Side by side: every flow

Request counts are requests that reached the simulated unit. "Absent" is the original run with no interface object for the update-mode device, as on current macOS (SPEC D4). The D columns count requests (D7: host port calls; D15, D16: equal requests whose wait or timeout is longer in the engine) attributed to that SPEC deviation. X1 and X2 are differences that SPEC section D does not number; see the notes under the table. "Unmatched" is every difference no rule accounts for; any such difference fails the test.

| Flow | Sections | Engine | Original | Original, absent | D2 | D3 | D5 | D6 | D7 | D8 | D14 | D15 | D16 | X1 | X2 | Unmatched | Flashes | Selector / restore id | Product id | Original | Original, absent | Two runs identical |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|---|---|---|---|---|
| `update-secondary` owner's unit, plain Update: secondary module only (AD16 6 to F) | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 5 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-slot1-optionfpga_p2` plain Update: optionfpga_p2.bin to slot 1 (board type 2, revision 7) | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 4 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-slot1-optionfpga_p3` plain Update: optionfpga_p3.bin to slot 1 (board type 3, revision 3) | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 4 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-slot1-ad16FPGA` plain Update: optionfpga_ad16.bin to slot 1 (board type 4, revision 1) | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 4 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-slot1-da16FPGA` plain Update: optionfpga_da16.bin to slot 1 (board type 5, revision 1) | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 4 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-slot1-adda16FPGA` plain Update: optionfpga_16x16.bin to slot 1 (board type 6, revision 1) | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 4 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-slot1-optionfpga_analog_2x6` plain Update: optionfpga_analog_2x6.bin to slot 1 (board type 7, revision 1) | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 4 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-slot1-analogaes_rev3_p3` plain Update: optionfpga_p3.bin to slot 1 (board type 2, revision 3) | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 4 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-slot1-optical_rev7_p2` plain Update: optionfpga_p2.bin to slot 1 (board type 3, revision 7) | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 4 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-slot2-optionfpga_p2` plain Update: optionfpga_p2.bin to slot 2 (board type 2, revision 7) | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 5 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-slot2-optionfpga_p3` plain Update: optionfpga_p3.bin to slot 2 (board type 3, revision 3) | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 5 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-slot2-ad16FPGA` plain Update: optionfpga_ad16.bin to slot 2 (board type 4, revision 1) | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 5 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-slot2-da16FPGA` plain Update: optionfpga_da16.bin to slot 2 (board type 5, revision 1) | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 5 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-slot2-adda16FPGA` plain Update: optionfpga_16x16.bin to slot 2 (board type 6, revision 1) | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 5 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-slot2-optionfpga_analog_2x6` plain Update: optionfpga_analog_2x6.bin to slot 2 (board type 7, revision 1) | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 5 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-slot2-analogaes_rev3_p3` plain Update: optionfpga_p3.bin to slot 2 (board type 2, revision 3) | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 5 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-slot2-optical_rev7_p2` plain Update: optionfpga_p2.bin to slot 2 (board type 3, revision 7) | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 5 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-safe-slot1-optionfpga_p2` plain Update: SafeFPGAoptionfpga_p2.bin to slot 1 (board type 2, revision 7), other slot reports 512-byte pages | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 4 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-safe-slot1-optionfpga_p3` plain Update: SafeFPGAoptionfpga_p3.bin to slot 1 (board type 3, revision 3), other slot reports 512-byte pages | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 4 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-safe-slot1-ad16FPGA` plain Update: SafeFPGAoptionfpga_ad16.bin to slot 1 (board type 4, revision 1), other slot reports 512-byte pages | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 4 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-safe-slot1-da16FPGA` plain Update: SafeFPGAoptionfpga_da16.bin to slot 1 (board type 5, revision 1), other slot reports 512-byte pages | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 4 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-safe-slot1-adda16FPGA` plain Update: SafeFPGAoptionfpga_16x16.bin to slot 1 (board type 6, revision 1), other slot reports 512-byte pages | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 4 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-safe-slot1-optionfpga_analog_2x6` plain Update: SafeFPGAoptionfpga_analog_2x6.bin to slot 1 (board type 7, revision 1), other slot reports 512-byte pages | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 4 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-safe-slot1-analogaes_rev3_p3` plain Update: SafeFPGAoptionfpga_p3.bin to slot 1 (board type 2, revision 3), other slot reports 512-byte pages | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 4 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-safe-slot1-optical_rev7_p2` plain Update: SafeFPGAoptionfpga_p2.bin to slot 1 (board type 3, revision 7), other slot reports 512-byte pages | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 4 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-safe-slot2-optionfpga_p2` plain Update: SafeFPGAoptionfpga_p2.bin to slot 2 (board type 2, revision 7), other slot reports 512-byte pages | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 5 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-safe-slot2-optionfpga_p3` plain Update: SafeFPGAoptionfpga_p3.bin to slot 2 (board type 3, revision 3), other slot reports 512-byte pages | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 5 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-safe-slot2-ad16FPGA` plain Update: SafeFPGAoptionfpga_ad16.bin to slot 2 (board type 4, revision 1), other slot reports 512-byte pages | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 5 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-safe-slot2-da16FPGA` plain Update: SafeFPGAoptionfpga_da16.bin to slot 2 (board type 5, revision 1), other slot reports 512-byte pages | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 5 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-safe-slot2-adda16FPGA` plain Update: SafeFPGAoptionfpga_16x16.bin to slot 2 (board type 6, revision 1), other slot reports 512-byte pages | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 5 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-safe-slot2-optionfpga_analog_2x6` plain Update: SafeFPGAoptionfpga_analog_2x6.bin to slot 2 (board type 7, revision 1), other slot reports 512-byte pages | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 5 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-safe-slot2-analogaes_rev3_p3` plain Update: SafeFPGAoptionfpga_p3.bin to slot 2 (board type 2, revision 3), other slot reports 512-byte pages | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 5 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `module-safe-slot2-optical_rev7_p2` plain Update: SafeFPGAoptionfpga_p2.bin to slot 2 (board type 3, revision 7), other slot reports 512-byte pages | 1 | 10712 | 10719 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 5 | 5339 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `main-normal` plain Update: main FPGA 72 to 73 | 1 | 18614 | 18621 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 4 | 9290 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `main-safe` plain Update: main FPGA 73 to Safe 74 (slot 2 reports 512-byte pages) | 1 | 18614 | 18621 | 25 | 1 | 0 | 0 | 2 | 4 | 2 | 0 | 4 | 9290 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `force-symphony` Force Updates, unit running its Symphony image | 6 | 38494 | 38448 | 35 | 1 | 0 | 0 | 12 | 24 | 7 | 62 | 19 | 19175 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | update loop still running (tick budget exhausted), wrote nothing | yes |
| `force-standalone` Force Updates, unit running its Standalone image | 6 | 38494 | 38448 | 35 | 1 | 0 | 0 | 12 | 24 | 7 | 62 | 19 | 19175 | 10 | 0 | 0 | identical | equal (2 / 2) | 000E | success reported | update loop still running (tick budget exhausted), wrote nothing | yes |
| `force-hd` Force Updates, unit running its Pro Tools HD image | 6 | 38494 | 38448 | 35 | 1 | 0 | 0 | 12 | 24 | 7 | 62 | 19 | 19175 | 10 | 0 | 0 | identical | equal (3 / 3) | 000F | success reported | update loop still running (tick budget exhausted), wrote nothing | yes |
| `force-usbaudio` Force Updates, unit running its USB Audio image | 6 | 38494 | 38448 | 35 | 1 | 0 | 0 | 12 | 24 | 7 | 62 | 19 | 19175 | 10 | 0 | 0 | identical | equal (4 / 4) | 0010 | success reported | update loop still running (tick budget exhausted), wrote nothing | yes |
| `force-safe` Force Updates, Safe family (slot 2 reports 512-byte pages) | 6 | 38494 | 38448 | 35 | 1 | 0 | 0 | 12 | 24 | 7 | 62 | 19 | 19175 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | update loop still running (tick budget exhausted), wrote nothing | yes |
| `xmos-symphony` plain Update: XMOS 1.6.45 to 1.6.48, unit running its Symphony image | 5 | 19893 | 19848 | 33 | 1 | 0 | 0 | 10 | 20 | 6 | 40 | 16 | 9885 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `xmos-standalone` plain Update: XMOS 1.6.45 to 1.6.48, unit running its Standalone image | 5 | 19893 | 19848 | 33 | 1 | 0 | 0 | 10 | 20 | 6 | 40 | 16 | 9885 | 10 | 0 | 0 | identical | equal (2 / 2) | 000E | success reported | success reported, wrote nothing | yes |
| `xmos-hd` plain Update: XMOS 1.6.45 to 1.6.48, unit running its Pro Tools HD image | 5 | 19893 | 19848 | 33 | 1 | 0 | 0 | 10 | 20 | 6 | 40 | 16 | 9885 | 10 | 0 | 0 | identical | equal (3 / 3) | 000F | success reported | success reported, wrote nothing | yes |
| `xmos-usbaudio` plain Update: XMOS 1.6.45 to 1.6.48, unit running its USB Audio image | 5 | 19893 | 19848 | 33 | 1 | 0 | 0 | 10 | 20 | 6 | 40 | 16 | 9885 | 10 | 0 | 0 | identical | equal (4 / 4) | 0010 | success reported | success reported, wrote nothing | yes |
| `xmos-cannot-report` plain Update: XMOS 1.6.40 (cannot report page size), FPGAs current | 5 | 19889 | 19856 | 29 | 1 | 0 | 0 | 10 | 20 | 6 | 50 | 15 | 9885 | 8 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | update loop still running (tick budget exhausted), wrote nothing | yes |
| `xmos-cannot-report-module` plain Update: XMOS 1.6.40 and the owner's secondary module (AD16 at 6) | 6 | 30588 | 30542 | 29 | 1 | 0 | 0 | 12 | 24 | 7 | 40 | 20 | 15224 | 8 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | update loop still running (tick budget exhausted), wrote nothing | yes |
| `everything` plain Update: five XMOS images, main FPGA 72, Optical rev 7 at 32, 2x6 at 5 | 8 | 59892 | 59808 | 39 | 1 | 0 | 0 | 16 | 32 | 9 | 70 | 28 | 29853 | 10 | 0 | 0 | identical | equal (1 / 1) | 000D | success reported | success reported, wrote nothing | yes |
| `update-mode-start` unit found in update mode, images otherwise current | 5 | 19896 | 19837 | 10 | 0 | 0 | 0 | 10 | 20 | 5 | 52 | 14 | 9885 | 0 | 16 | 0 | identical | equal (1 / 1) | 000D | success reported | update loop still running (tick budget exhausted), wrote nothing | yes |
| `update-mode-start-everything` unit found in update mode and needing everything | 8 | 59895 | 59797 | 10 | 0 | 0 | 0 | 16 | 32 | 8 | 62 | 27 | 29853 | 0 | 16 | 0 | identical | equal (1 / 1) | 000D | success reported | update loop still running (tick budget exhausted), wrote nothing | yes |
| **49 flows** | | 852926 | 852441 | | 47 | 0 | 0 | 234 | 468 | 164 | 744 | 420 | 424882 | 466 | 32 | 0 | 49 of 49 identical | | | | 49 of 49 wrote nothing | 49 of 49 |

What the labels mean in these traces:

- **D2** the original's `40 CD` to the first unit found; the engine does not send it.
- **D3** the original's `C0 D0` reads at exit; not sent.
- **D5** repeated "enter update mode"; 0 in every flow because the first one succeeds on the simulated unit.
- **D6** the engine's two GETSTATE requests per section (SPEC B.4 rows 4 and 11); the test requires exactly two per section, at those rows.
- **D7** host port calls: the original makes five per section (USBDeviceReEnumerate, ResetDevice and USBDeviceReEnumerate after DETACH; ResetDevice and USBDeviceReEnumerate after the end sequence), the engine one. The number is the original's calls minus the engine's; the test requires exactly five and one per section.
- **D8** the engine's `C0 A6` read of the running image id.
- **D14** version reads the engine makes after every section, and the original's single read pass at the end. The engine's side is counted exactly: in every stretch of app-mode requests it must make one pass of SPEC B.2 and no more, with exactly the rows the SPEC gives for what the unit answered (no row twice, none left out). The original's side is whatever Apogee's code sends; each of its requests must be a B.2 read, their number is not bounded.
- **D15** waits between two equal requests that are longer in the engine. A shorter wait fails the test.
- **D16** equal requests whose timeout is longer in the engine. A shorter timeout fails the test.
- **X1** (not in SPEC section D) the original reads its whole set of versions twice when a unit is selected (GUI:1536-1557); SPEC B.2 and the engine make one pass. IN requests only. DISCREPANCIES D-R2, D-E1.
- **X2** (not in SPEC section D) a unit found in update mode: the engine first restarts the bootloader with SPEC B.7 and enters update mode again; the original sends nothing there. DISCREPANCIES D-C1.

### Start image

The engine's `start image <id>` (SPEC B.7, B.9) against `DFUClass::SymphonyIOSetImage(id)` (DFU_functions.cpp:416-480), which the shipped window never calls and which is run directly through `ref/`. Both traces are first held against what the source and SPEC B.9 give; the four requests to the update-mode device (SET_CONFIGURATION, `40 F3 <id>`, `40 F2`, `40 F0`) and "enter update mode" must be the same on both sides. **X3** (not in SPEC section D): the engine's identify request and version reads before "enter update mode", which SPEC B.3 row 2 requires and SetImage does not make. "Absent": with no interface object the original sends nothing after SET_CONFIGURATION, returns 0 and leaves the unit in update mode.

| Running image | Image started | Engine | Original | Original, absent | X3 | D8 | D14 | D15 | D16 | Unmatched | Flashes, selector, restore id, product id | Selector / restore id | Product id | Original, absent | Two runs identical |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|---|---|---|---|
| 1 | 1 | 28 | 5 | 2 | 12 | 1 | 10 | 3 | 0 | 0 | identical | 1 / 1 | 000D | returned 0, unit left in update mode | yes |
| 1 | 2 | 28 | 5 | 2 | 12 | 1 | 10 | 3 | 0 | 0 | identical | 2 / 2 | 000E | returned 0, unit left in update mode | yes |
| 1 | 3 | 28 | 5 | 2 | 12 | 1 | 10 | 3 | 0 | 0 | identical | 3 / 3 | 000F | returned 0, unit left in update mode | yes |
| 1 | 4 | 28 | 5 | 2 | 12 | 1 | 10 | 3 | 0 | 0 | identical | 4 / 4 | 0010 | returned 0, unit left in update mode | yes |
| 2 | 1 | 28 | 5 | 2 | 12 | 1 | 10 | 3 | 0 | 0 | identical | 1 / 1 | 000D | returned 0, unit left in update mode | yes |
| 2 | 2 | 28 | 5 | 2 | 12 | 1 | 10 | 3 | 0 | 0 | identical | 2 / 2 | 000E | returned 0, unit left in update mode | yes |
| 2 | 3 | 28 | 5 | 2 | 12 | 1 | 10 | 3 | 0 | 0 | identical | 3 / 3 | 000F | returned 0, unit left in update mode | yes |
| 2 | 4 | 28 | 5 | 2 | 12 | 1 | 10 | 3 | 0 | 0 | identical | 4 / 4 | 0010 | returned 0, unit left in update mode | yes |
| 3 | 1 | 28 | 5 | 2 | 12 | 1 | 10 | 3 | 0 | 0 | identical | 1 / 1 | 000D | returned 0, unit left in update mode | yes |
| 3 | 2 | 28 | 5 | 2 | 12 | 1 | 10 | 3 | 0 | 0 | identical | 2 / 2 | 000E | returned 0, unit left in update mode | yes |
| 3 | 3 | 28 | 5 | 2 | 12 | 1 | 10 | 3 | 0 | 0 | identical | 3 / 3 | 000F | returned 0, unit left in update mode | yes |
| 3 | 4 | 28 | 5 | 2 | 12 | 1 | 10 | 3 | 0 | 0 | identical | 4 / 4 | 0010 | returned 0, unit left in update mode | yes |
| 4 | 1 | 28 | 5 | 2 | 12 | 1 | 10 | 3 | 0 | 0 | identical | 1 / 1 | 000D | returned 0, unit left in update mode | yes |
| 4 | 2 | 28 | 5 | 2 | 12 | 1 | 10 | 3 | 0 | 0 | identical | 2 / 2 | 000E | returned 0, unit left in update mode | yes |
| 4 | 3 | 28 | 5 | 2 | 12 | 1 | 10 | 3 | 0 | 0 | identical | 3 / 3 | 000F | returned 0, unit left in update mode | yes |
| 4 | 4 | 28 | 5 | 2 | 12 | 1 | 10 | 3 | 0 | 0 | identical | 4 / 4 | 0010 | returned 0, unit left in update mode | yes |
| **16 pairs** | | | | | | | | | | 0 | 16 of 16 identical | | | | |

## 2. Negative tests

| Situation | Engine | Original, same situation |
|---|---|---|
| interrupted write of the HD image on a unit whose other images are current, then plain Update | plain Update: "All Firmware Up to Date.", HD image still erased (the original's rule); the stop sentence names Force Updates, which rewrites all five | not run: the original would decide the same from the running image's version (GUI:1379-1391) |
| unit found in update mode because its Symphony image does not start (the Ethernet test image's end sequence starts image id 1) | Ethernet section recorded as unconfirmable, Symphony image written next from update mode; unit ends in Symphony mode with all five images | same five files, identical flashes; outcome success reported |
| unit found in update mode with no Symphony image at all | stops after the Ethernet section (the unit returned in the mode of the image written before it; verify-mismatch); the sentence names Force Updates, and that run completes the unit: two runs | goes on and writes the Symphony image in the same run; outcome success reported |
| wrong image for the board (file under the AD16 name holds the DA16 image) | refused before anything is opened: Image check failed: optionfpga_ad16.bin: sha256 does not match the table. | D13: wrote it to the AD16 module's flash; outcome failure reported |
| wrong family (a normal image named on a unit with a 512-byte-page module, and the reverse: 5 requests) | refused, nothing sent to update mode; plain Update of a Safe-family unit writes SafeFPGAoptionfpga_ad16.bin | same file: SafeFPGAoptionfpga_ad16.bin |
| corrupted image byte (57 cases: each of the 19 files, one bit at the first, middle and last byte) | every case refused before anything is opened | D13: wrote the changed AD16 file to the module's flash; outcome failure reported |
| empty slot | flash of the empty slot refused; plain Update writes optionfpga_p3.bin | same: optionfpga_p3.bin |
| 512-byte-page module in slot 1 holding an old image, plain Update | normal image refused; Update wrote SafeFPGAsymphonyiomainfpga.bin and the module's own Safe image, the module did not report a version afterwards (simulator's model of such a chip), stopped there: verify-mismatch | wrote SafeFPGAsymphonyiomainfpga.bin, SafeFPGAoptionfpga_p2.bin, SafeFPGAoptionfpga_ad16.bin (went on after the module that did not come back, D12/D14); outcome failure reported |
| 512-byte-page module in slot 2 holding an old image, plain Update | normal image refused; Update wrote SafeFPGAsymphonyiomainfpga.bin, SafeFPGAoptionfpga_p3.bin and the module's own Safe image, the module did not report a version afterwards (simulator's model of such a chip), stopped there: verify-mismatch | wrote SafeFPGAsymphonyiomainfpga.bin, SafeFPGAoptionfpga_p3.bin, SafeFPGAoptionfpga_ad16.bin (went on after the module that did not come back, D12/D14); outcome failure reported |
| implausible status byte (0x00 from a slot with no board object) | status 0x00 is "unknown", which selects the Safe family (SPEC A.3 item 4): wrote SafeFPGAsymphonyiomainfpga.bin to the main FPGA, then refused the module sections on the status byte; module flashes untouched | D9: read 0x00 as 528-byte pages; wrote optionfpga_p3.bin, optionfpga_ad16.bin; outcome success reported |
| hub or bus speed below high speed (72 cases: 4 host conditions, 2 units, 9 flows) | every flow refused, nothing opened, nothing sent | not run: the original never asks the host for either (SPEC E.1 is an engine check) |
| unknown bootloader (45 cases: bcdDevice 0x0009 and 0x0007, wrong interface class, wrong subclass, no descriptor) | stops with nothing sent to the update-mode device | not run here: the original has no release check; its class check is D4, exercised by the interface-absent runs |
| image type not confirmed (18 engine cases: 3 FPGA targets, 6 ways for 40 F4 to fail) | stops before DETACH: no DETACH, no port call, no block, no flash changed | different (SPEC D12, B.4 row 5): 3 of 3 runs (request failing with an error) still sent DETACH and made the three port calls after it (DFU_functions.cpp:354 calls EnterDFU(0) whatever SetFlashType returned), then skipped the download and reported failure; no block was sent and no flash changed |

## 3. Fault injection: every request of every engine flow

One case is one flow run in which one request fails in one way. Cases = requests of the clean run x 7 kinds: the four required (error, timeout, stall, unit loses power; the request never reaches the unit) and three more in which the unit executes the request and only the answer is lost (error, timeout, power loss afterwards). No index is skipped or sampled.

"Stopped": the engine stopped with its three sentences. "Completed": the failed request is one the SPEC says to survive and the unit ended exactly as in the clean run. "Stated exactly": the sentence about the unit matched the simulator's flashes and mode. "Stated worse case": the engine said "erased or incomplete" while the flash in fact held a whole image; accepted only where the host cannot know: the failed request is block 0 or its status request (did the erase run?); or every block that carries data had been sent and only 0xFF or the closing requests were missing; or the same image was being rewritten (Force), the simulator had in fact erased part of that flash in this section, the erased part had been written back and the flash held again exactly what it held before the section. None of the three applies before block 0 has been sent: there nothing can have been erased, and "erased or incomplete" said of an untouched flash fails the test (`faults_worse_case_rule`, `faults_reject_erased_stated_before_block_0`). Any other such case fails the test. Where the sentence names completed work it also says whether the unit acknowledged the request to restart (40 F0); that clause is held against the simulator's record of that request. "Recovery runs": recoveries carried out in full, by doing what the engine's third sentence says (switch the unit off and on where told to, Force Updates where told to, the recorded module values where told to) and running again, up to five runs. One is carried out per condition and worker process; a condition is: the section of the flow, the kind of stop, the recovery sentence, the mode, and for every flash and every XMOS image whether it is as at the start of the section, as after the clean run, or neither. The other stopped cases are in a condition already tried and take its result; one in 400 of them is carried out anyway and must agree. So the exact partial content of a flash (how many blocks had been written) is NOT tried case by case in this run; `make test-faults-exact` (SYMFW_FAULT_RECOVERY=state) does that, with one recovery for every distinct flash content, and takes several times as long (reports/stage-compare.md has the result of that run). "Recovered": the unit ended as after a clean run: every FPGA flash byte-identical or loading the same shipped image, every XMOS image of the clean run present with the same bytes and startable, factory image intact, app mode. This is NOT always the clean run's exact state, in two ways, both counted in the second table below: (1) an Update or Force run that writes XMOS images ends in the mode the unit was in when that run started, so a recovery that starts from another mode ends in that other mode (boot selector, restore id and product id must then agree with each other); every other flow must end in exactly the clean run's mode, selector and restore id. (2) A recovery may rewrite an FPGA flash that the clean run never touched, or rewrite one over other remains; the bytes after the end of the image then differ from the clean run's, and the flash is accepted when the simulator loads the same shipped image from it. Both numbers are known for the recoveries carried out; a case that shares a condition takes the numbers of the recovery it shares.

"Nobody there": wherever the engine asks, during the faulted run, for the unit to be switched off and on (SPEC B.8 V1), the case is also run with nobody doing it. Those are counted separately from the cases above. Each must stop, its sentence must say what the run had written and that the unit is not on the bus (both checked against the simulator), and its own recovery is carried out in full, without sharing.

| Flow | Requests | Cases | Stopped | Completed | Stated exactly | Stated worse case | Recovery runs | Sharing a condition already tried | of those run again | Recovered | Most runs needed | Failed checks |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `read` SPEC B.2 on the owner's unit | 13 | 91 | 72 | 19 | 72 | 0 | 2 | 70 | 0 | 72 | 1 | 0 |
| `plan` read and decide, owner's unit | 13 | 91 | 72 | 19 | 72 | 0 | 2 | 70 | 0 | 72 | 1 | 0 |
| `enter-leave` B.3, B.4 rows 1 to 4, B.7 | 28 | 196 | 175 | 21 | 175 | 0 | 11 | 164 | 0 | 175 | 1 | 0 |
| `arm-leave` B.3, B.4 complete, B.7 | 32 | 224 | 203 | 21 | 203 | 0 | 11 | 192 | 0 | 203 | 1 | 0 |
| `leave` B.7 on a unit found in update mode | 14 | 98 | 89 | 9 | 89 | 0 | 5 | 84 | 0 | 89 | 1 | 0 |
| `start-image-3` start image 3 (HD), owner's unit | 28 | 196 | 175 | 21 | 175 | 0 | 14 | 161 | 0 | 175 | 1 | 0 |
| `flash-xmos-1` Symphony image (the running one), owner's unit | 3764 | 26348 | 26322 | 26 | 26294 | 28 | 25 | 26297 | 64 | 26322 | 1 | 0 |
| `flash-xmos-2` Standalone image, owner's unit | 4116 | 28812 | 28786 | 26 | 28758 | 28 | 27 | 28759 | 67 | 28786 | 1 | 0 |
| `flash-xmos-3` HD image, owner's unit | 3940 | 27580 | 27554 | 26 | 27526 | 28 | 27 | 27527 | 64 | 27554 | 1 | 0 |
| `flash-xmos-4` USB Audio image, owner's unit | 4092 | 28644 | 28618 | 26 | 28590 | 28 | 27 | 28591 | 64 | 28618 | 1 | 0 |
| `flash-xmos-6` Ethernet test image (ended with id 1), owner's unit | 4028 | 28196 | 28170 | 26 | 28142 | 28 | 25 | 28145 | 64 | 28170 | 1 | 0 |
| `flash-main` main FPGA 72 to 73 | 18613 | 130291 | 130265 | 26 | 130251 | 14 | 24 | 130241 | 320 | 130265 | 1 | 0 |
| `flash-slot1` primary module, Optical revision 3, 01 to 33 | 10711 | 74977 | 74951 | 26 | 74937 | 14 | 24 | 74927 | 184 | 74951 | 1 | 0 |
| `flash-slot2` secondary module, AD16 6 to F, owner's unit | 10711 | 74977 | 74951 | 26 | 74937 | 14 | 24 | 74927 | 184 | 74951 | 1 | 0 |
| `update-owner` plain Update, owner's unit: secondary module only | 10712 | 74984 | 74951 | 33 | 74937 | 14 | 24 | 74927 | 184 | 74951 | 1 | 0 |
| `update-force` Force Updates from Symphony mode: five XMOS images and the main FPGA | 38494 | 269458 | 269355 | 103 | 257413 | 11942 | 113 | 269242 | 672 | 269355 | 2 | 0 |
| `update-everything` plain Update of a unit needing all eight sections | 59892 | 419244 | 419113 | 131 | 418935 | 178 | 138 | 418975 | 1042 | 419113 | 2 | 0 |
| `update-from-update-mode` plain Update of a unit found in update mode | 19896 | 139272 | 139181 | 91 | 139041 | 140 | 100 | 139081 | 344 | 139181 | 2 | 0 |
| **18 flows** | 189097 | **1323679** | 1323003 | 676 | 1310547 | 12456 | 623 | 1322380 | 3253 | 1323003 | 2 | 0 |

| Flow | Recovered in another mode than the clean run | Recovered with an FPGA flash not byte-identical (same image loads) | Nobody there: cases | stopped as not-returned | stated exactly | stated worse case | recovered | most runs needed |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `read` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `plan` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `enter-leave` | 0 | 0 | 2 | 2 | 2 | 0 | 2 | 1 |
| `arm-leave` | 0 | 0 | 2 | 2 | 2 | 0 | 2 | 1 |
| `leave` | 0 | 0 | 2 | 2 | 2 | 0 | 2 | 1 |
| `start-image-3` | 0 | 0 | 2 | 2 | 2 | 0 | 2 | 1 |
| `flash-xmos-1` | 0 | 0 | 2 | 2 | 2 | 0 | 2 | 1 |
| `flash-xmos-2` | 0 | 0 | 2 | 2 | 2 | 0 | 2 | 1 |
| `flash-xmos-3` | 0 | 0 | 2 | 2 | 2 | 0 | 2 | 1 |
| `flash-xmos-4` | 0 | 0 | 2 | 2 | 2 | 0 | 2 | 1 |
| `flash-xmos-6` | 0 | 0 | 2 | 2 | 2 | 0 | 2 | 1 |
| `flash-main` | 0 | 0 | 2 | 2 | 2 | 0 | 2 | 1 |
| `flash-slot1` | 0 | 0 | 2 | 2 | 2 | 0 | 2 | 1 |
| `flash-slot2` | 0 | 0 | 2 | 2 | 2 | 0 | 2 | 1 |
| `update-owner` | 0 | 0 | 2 | 2 | 2 | 0 | 2 | 1 |
| `update-force` | 106996 | 0 | 12 | 12 | 12 | 0 | 12 | 1 |
| `update-everything` | 111372 | 0 | 16 | 16 | 16 | 0 | 16 | 1 |
| `update-from-update-mode` | 94142 | 139041 | 12 | 12 | 12 | 0 | 12 | 1 |
| **18 flows** | 312510 | 139041 | 66 | 66 | 66 | 0 | 66 | 1 |

**Total number of fault-injection cases run: 1323745** = 1323679 (one request failing in one way, a person at the unit: error 189097, timeout 189097, stall 189097, power loss 189097, error after execution 189097, timeout after execution 189097, power loss after execution 189097) + 66 (the same failure with nobody switching the unit back on when asked).

Where the stopped cases stopped (the engine's own classification; "nobody there" cases in the second column):

| Stop | Cases | Nobody there |
|---|---:|---:|
| app-read | 3464 | 0 |
| before-write | 1316 | 0 |
| block-0 | 308 | 0 |
| end-of-data | 392 | 0 |
| end-sequence | 476 | 0 |
| enter-gone | 124 | 0 |
| enter-not-left | 93 | 0 |
| leave-failed | 60 | 0 |
| mid-download | 1316686 | 0 |
| not-returned | 0 | 66 |
| reset-not-taken | 84 | 0 |

Stops of the engine that are not in this table: `returned-in-update-mode` (no case) and `verify-mismatch` (no case). `not-returned` is reached only with nobody at the unit, and `reset-not-taken` only after a written image. None of the 1323745 cases, each one failed request, left a unit that came back in update mode or came back reporting something else than was written. Those stops, and `reset-not-taken` after SPEC B.7 alone, are produced by unit conditions instead (an image that does not start, a unit that answers another version, a unit that acknowledges `40 F0` and does not restart), and their sentences are held against the simulator's flashes and mode in the four tests `stops_*` (tests/compare/test_stops.cpp).

