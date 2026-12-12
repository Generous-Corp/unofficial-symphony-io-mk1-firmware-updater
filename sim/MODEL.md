# Simulated Symphony I/O mk1: what is modelled and where it comes from

Source trees (read in place, never copied):

- **BL** = bootloader 0.0.8, `/Users/danielraffel/Code/symphony-maestro/og_source/symphonymk1/ext/SymphonyIO/Software/XMOS/DFU/src`
- **APP** = application firmware, `/Users/danielraffel/Code/symphony-maestro/og_source/symphonymk1/ext/SymphonyIO/Software/XMOS/SymphonyIO/src`
- **SPEC** = `/Users/danielraffel/Code/pulp-planning/maestro-tb-meters/fwaudit/SPEC.md`; **03** = `03-unit-firmware.md` and **03.verify** = `03-unit-firmware.verify.md` in the same directory.

Files are cited by file name inside the tree, then line numbers. The same citations sit next to the code in `sim.cpp`, whose bootloader functions carry the firmware's function names.

## Interface

`symsim::Unit` (`sim.hpp`): `control(Request) -> Reply` (bmRequestType, bRequest, wValue, wIndex, wLength, data, timeout -> result, bytes, elapsed time), virtual time (`nowUs`, `advanceUs/Ms`), host actions (`hostBusReset`, `hostReEnumerate`, `powerOff/On/Cycle`, `frontPanelSelectMode`), what the host sees (`identity()`: present, VID, PID, bcdDevice, location, descriptors), fault rules (`addFault`), and the record (`trace()`, `events()`, `dump()`, `bootFlash()`, `fpgaFlash(id)`).

## Behaviour to source

### Update mode (bootloader)

| Behaviour | Source |
|---|---|
| Device descriptor `12 01 00 01 FE 01 00 40 FF FF FE FF 08 00 01 02 00 01` (bLength 12 as written), configuration descriptor of 25 bytes, strings "Unknown", language ids `09 04` | BL dfu.h:22-75; endpoint0.xc:24-29, 49-53, 167; measured bytes SPEC B.1 row 3 |
| Standard requests (GET_DESCRIPTOR, SET_ADDRESS, SET/GET_CONFIGURATION, GET_INTERFACE, SET_INTERFACE) | BL XUD_DoEnumReqs.xc:37-177; endpoint0.xc:215-230 |
| Dispatch on recipient and type only; direction bit ignored | BL endpoint0.xc:215-415 |
| Class requests served only when `wIndex == DFU_IF`; DFU_IF is 0 while the "DFU active" flag is set, 5 otherwise | BL endpoint0.xc:100, 388-399 |
| Bus reset: `DFUReportResetState` decides the flag and the next state | BL endpoint0.xc:184-209; dfu.xc:287-325 |
| `interfaceAlt[wIndex] != 0`: only 0xF0/0xF1/0xF2 decoded, DNLOAD acknowledged and dropped, GETSTATUS returns no bytes | BL endpoint0.xc:222-230; dfu.xc:404-482 |
| Vendor requests: reply first, wait 50 ms, then run; IN form returns zeros | BL endpoint0.xc:122-156; VendorSpecifics.xc:9-41 |
| 0xF0 restart | BL endpoint0.xc:122-156; flash_interface.c:509-515 |
| 0xF1 REVERTFACTORY: erase on the selected flash with an uninitialised id | BL dfu.xc:337-348 |
| 0xF2 copy restore id to boot selector if an image with that id exists | BL flash_interface.c:54-90, 94-113, 127-150 |
| 0xF3 store restore id unchecked, then disconnect the flash ports if the flash was not opened by DETACH | BL flash_interface.c:154-198 |
| 0xF4 image type: 1 main FPGA, 2 slot 1, 3 slot 2, anything else XMOS; default XMOS | BL dfu.xc:367-390; FlashCommandHandler.c:34, 52, 58-90 |
| 0xF5 create the filler image | BL flash_interface.c:517-614; buildheader.c:60-96 |
| DFU states 0, 1, 2, 3, 5, 6, 9, 10 and every transition | BL dfu.xc:28-284; dfu_types.h |
| DETACH: only from state 0; initialises the selected flash; starts the 2.5 s timer (250,000,000 ticks of 10 ns, 32-bit wrap at 42.9 s) | BL dfu.xc:24, 28-40, 287-325; FlashCommandHandler.c:111-114 |
| Flash init for XMOS: open, zero an invalid selector, protection off | BL flash_interface.c:200-234 |
| Flash init for FPGA: PROG_EN low, active chip select set here and nowhere else | BL SymphonyIOFPGAFlash.xc:44, 54-69, 177-211 |
| First DNLOAD block: image id = header word 4, size = header word 3, erase, then 250 ms | BL dfu.xc:104-131 |
| `block_num % 4 == 0` starts a page and sets subPagesLeft to 4; 64 bytes always forwarded whatever the block length | BL dfu.xc:136-149 |
| Zero-length block: pad the group of four with zero blocks, terminate; block number unused | BL dfu.xc:75-96 |
| subPagesLeft never set (first block number not a multiple of 4), then zero-length block: runaway pad loop | BL dfu.xc:83-86, 136-149; flash_interface.c:351-353 |
| GETSTATUS `00 00 00 00 ST 00`, with 3 -> 5 and 6 -> 2 | BL dfu.xc:218-248 |
| GETSTATE, CLRSTATUS, ABORT | BL dfu.xc:250-284 |
| UPLOAD: XMOS returns nothing; FPGA returns the first 64 bytes of the flash every time | BL dfu.xc:158-216; fpga_flash_interface.c:159-207; flash_interface.c:245-249 |
| FPGA erase: 128 block erases (opcode 0x50, address n << 13), ready poll with no timeout | BL fpga_flash_interface.c:46-57; SPIFlash.xc:67-83, 141-168; SymphonyIOFPGAFlash.xc:129-139 |
| 64-byte blocks into 528-byte pages, last page padded with 0xFF, program opcode 0x82 at page << 10 | BL fpga_flash_interface.c:71-157; SPIFlash.xc:234-258, 318-328; SymphonyIOFPGAFlash.xc:144-151 |
| XMOS erase per id: id 0 does nothing; images whose version equals the id, and the filler, are deleted; gap search; image add of the announced size | BL flash_interface.c:371-400, 422-445, 447-507 |
| XMOS page write: four 64-byte blocks per 256-byte page, close on terminate | BL flash_interface.c:299-331, 343-368 |
| Bootloader start: copy the restore id to the selector if valid (update mode is one-shot) | BL SymphonyIOCore0.xc:159-207 |
| Which image starts: selector 0 or no valid image with that id -> factory image (update mode); filler never started | BL loader.c (hooks); 03 sections 9.4-9.6 |

### Application mode

| Behaviour | Source |
|---|---|
| VID 0x0C60; PID 0x0D Symphony (id 1), 0x0E Standalone (2), 0x0F HD (3), 0x10 USB Audio (4); bcdDevice from the image's version | APP ApogeeUSBProductID.h:33-36; SymphonyIOUSBDescriptor.h:23-74 |
| Vendor request path, wLength capped at 64, `nValue = wValue << 16 \| wIndex`, IN reply is wLength bytes of a buffer the handler fills from byte 0 | APP SymphonyIOVendorSpecifics.xc:8-119; SymphonyIOCore2.xc:95-101 |
| 0xF1 (either direction): selector 0, restart | APP SymphonyIOCore0.xc:385-398; flash_interface.c:231-255, 329-335 |
| 0xA0 index 0 version, 1 main FPGA, 2/3 module FPGA (register 3), 5/6 hardware revision (register 1 bits 6..4) | APP SymphonyIOMainController.cpp:417-490; SymphonyIOAnalogFPGA.cpp:174-196 |
| 0xA1 board types, from the main FPGA's BoardCfg1; secondary decoded only if a primary is present | APP SymphonyIOMainFPGA.cpp:296-379 |
| 0xF2/0xF3 module flash status byte (0xB4 = 528-byte pages, 0xB5 = 512), 0 when the board object does not exist | APP SymphonyIOCore0.xc:1212-1252; SymphonyIOMainController.cpp:369; SymphonyIOAnalogFPGA.cpp:20-25 |
| 0xA6 read running image id; write sets the restore id and restarts | APP SymphonyIOMainController.cpp:526-531; flash_interface.c:303-327 |
| 0x33 identify | APP SymphonyIOCore3MainController.cpp:1804-1816 |
| 0xCD disable-daemon, absent from the Symphony-mode image | APP SymphonyIOCore3MainController.cpp:1026-1056 |
| Board objects; MicPre in slot 2 hidden from the board lookup; secondary's first run only after the primary is ready | APP SymphonyIOHAL.cpp:38-119, 189-217 |
| Main FPGA configures from its flash; modules after it; slot 2 only after slot 1 loaded | APP SymphonyIOMainBoard.cpp:124-263 |
| Front-panel mode change writes the selector only, and only if the image exists | APP flash_interface.c:268-299 |
| First request after start held about 3.4 s; a request abandoned in that window wedges EP0 | hardware observation 2026-12-08 (project memory), SPEC R2; not from source |

### FPGA "configures from flash"

The linear content of an FPGA flash is compared by sha256 with the registry (`images.cpp`: the 19 files of SPEC section C with their versions, plus whatever a test registers). A match for the right kind of FPGA means "configured, reports that version". Anything else (blank, partial, corrupted, wrong kind) means "not configured". The firmware source has no bitstream check of its own; the FPGA either raises its done line or not (APP SymphonyIOMainBoard.cpp:124-263).

## Named assumptions (all switchable in `UnitConfig::assume`)

| Name | Field | Default | Why it is an assumption |
|---|---|---|---|
| A-ENUM-RESET | `firstEnumerationResetClearsDfuActive` | false | Whether the bus reset of first enumeration reaches `DFUReportResetState` in appIDLE and clears the flag. SPEC's hardware trace shows wIndex 0 answering in update mode, so false. |
| A-UNHANDLED | `unhandledRequest` | Timeout | What the host sees for a request the bootloader does not decode (no handshake vs STALL). |
| A-BUSY | `busyEp0` | Lost | A request abandoned by the host while the EP0 thread is busy: lost, or runs when the thread is free. |
| A-STALE | `shortBlockTail` | PreviousFrame | The bytes after a short block in the 64 forwarded: previous block's tail, zeros, or a 0xEE marker. |
| A-F1-ID | `vendorStackWord`, `revertFactoryReusesSetRevertSlot` | 0xFFFFFFFF, true | Value of the uninitialised id in REVERTFACTORY, and whether an earlier 0xF3 leaves its value there. |
| A-MISO | `absentFlashMisoHigh` | false | Level read with no chip on the chip select: low makes the ready poll hang, high makes writes report success. |
| A-BOARD-OBJECT | `boardObjectWhenModuleNotLoaded` | true | Whether the board object exists when its FPGA did not configure. |
| A-UNCONFIGURED | `unconfiguredModuleReadByte` | 0x00 | Register byte read from a module FPGA that is not configured. |
| A-MAIN-UNLOADED | `unloadedMainFpgaVersionByte` | 0x00 | Version byte read from a main FPGA that is not configured. |
| A-BOOT-WEDGE | `abandonedRequestAtBootWedges` | true | The wedge seen on hardware; mechanism not in source. |
| A-APP-STALE | `appReplyTail` | Stale | Reply bytes the handler did not fill: previous buffer content, or zeros. |
| A-F1-RACE | `enterUpdateStatusCompletes` | true | Whether the status stage of the application's 0xF1 completes before the restart. |
| A-ETH-PID | `ethernetTestImagePid` | 0x000D | PID of the Ethernet functional-test image (id 6); its source is not in the tree. |
| A-FLASHLIB-HEADER | `flashlib.headerWrittenFirst` | true | flashlib is not in the tree: whether the first page is written at once or held until the image is closed. |
| A-FLASHLIB-OVERRUN | `flashlib.addBeyondPartitionOverruns` | false | Whether an image add larger than the boot partition fails or erases on into the data partition. |
| A-FLASHLIB-PROTECT | `flashlib.protectionBlocksWrites` | false | Whether writes fail before `fl_setProtection(0)`. |
| A-LOADER, A-LOADER-CRC | not switchable | | The first-stage loader is not in the tree. Modelled: scan sector starts for the header magic and a valid page CRC; an image is startable only if its whole-image CRC matches header word 2. The CRC rule is checked against all five shipped files by the tests. |
| A-AT45 | not switchable | | 512-byte-page mode of the AT45DB321D (page number one bit lower, buffer wraps at 512) is from the chip's documented behaviour, not from firmware source. |

Timing values (`UnitConfig::timing`, `FpgaFlashConfig`) are configurable: restart to enumeration, first-request hold, block erase 45 ms, page program 17 ms, host re-enumeration reset count and delay.

## Fault injection

`FaultRule`: any combination of mode, bmRequestType, bRequest, wValue, wIndex as the pattern (all unset = any request), `nth` matching request, `count` (0 = from then on), action Fail / Timeout / Stall / Vanish, and `deviceExecutes` (the unit runs the request, the host sees the failure). Configuration faults: `FpgaFlashConfig::present = false` (no flash on a chip select), `page512`, empty `image` (blank module or main FPGA), `blockEraseUs` (slow erase).

## Simplifications (not modelled, or modelled coarsely)

- The effects of one request are applied at the moment it starts; the unit is then busy for the computed time. Power loss between requests is modelled, power loss in the middle of one request is not.
- A bus reset while the EP0 thread is busy is processed at once.
- Application mode answers only the standard requests enumeration needs; the USB Audio image reports the same control-only descriptor as the others.
- Application vendor requests other than 0x33, 0xA0, 0xA1, 0xA6, 0xCD, 0xF1, 0xF2, 0xF3 are not modelled: OUT is acknowledged, IN returns the unchanged buffer.
- Vendor IN longer than 64 bytes returns zeros beyond 64.
- The application's FPGA and board state is computed at enumeration, not over the real bring-up of a few seconds (including the 60 x 50 ms give-up for a module).
- An IN 0xF1 in application mode reports "no device" at the end of the timeout, not at the instant of disconnect.
- The runaway pad loop is modelled as a hang (after at most four pad blocks on the XMOS flash).
- The factory image is a synthetic pattern of an assumed size (0x28000); its real size and content are not in the tree.
- Legacy product ids (0x06, 0x08, 0x09) and firmware versions other than the shipped 1.6.48 images are not modelled, except that a test may register any image with any version.
- The simulator does not run Apogee's code; it is a re-statement of it. Agreement with Apogee's code running is the job of the reference stage.
