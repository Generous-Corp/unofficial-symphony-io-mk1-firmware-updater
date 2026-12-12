# Stage 2: Apogee's host code against the simulated unit

Date: 2026-12-11. Private. No hardware was touched: the stage-2 binaries do not link IOKit and Apogee's updater was not run.

## Result

`make test` at the repository root, from `make clean`: exit 0.

| Suite | Tests | Failed |
|---|---|---|
| Stage 1, `build/sim-tests` | 56 | 0 |
| Stage 2, `build/ref-tests` | 24 | 0 |
| `ref-link-check` (not counted as a test; fails the build) | - | passes |

Apogee's five files compile unchanged on arm64. **Patched lines: none.**

Two things the run shows about the original, on the simulated unit:

1. With an interface object present, every flow completes and the flash holds exactly the shipped image bytes, padded as the bootloader pads.
2. With no interface object (current macOS), the original sends "enter update mode", then SET_CONFIGURATION twice per section, and nothing else. It counts each section as passed. For a plain Update it shows "Firmware updated succesfully" with nothing written and the unit left in update mode. A power cycle returns the unit to its previous image (tested).

## Done

- **Apogee's files compiled by path, unchanged**: `generic/USB/ApoUSB.cpp`, `generic/USB/SymphonyIOUSB.cpp`, `generic/USB/XMOSUSB.cpp`, `Software/Tools/DFU/DFU_functions.cpp`, `generic/IOReturnPrintUtil.c`. Flags: `-std=gnu++17` (C: `-std=gnu99`) `-O0 -g -w -DTARGET_IS_FIRMWAREUPDATER -finstrument-functions`, real SDK headers.
- **Link-time substitution**: `ref/shim/iokit_shim.cpp` defines every IOKit symbol those objects import, plus `mach_port_deallocate`, `sleep`, `usleep`. `ref-link-check` fails the build if a binary links IOKit, imports any of those symbols from the system, or lacks a definition for one of them.
- **Two shim modes**: interface objects present and absent. A third switch covers what a dead handle's `ResetDevice` / `USBDeviceReEnumerate` do.
- **Driver** (`ref/delegate.cpp`, `ref/flows.cpp`, `ref/ref_driver.cpp`): the window's logic re-stated in C++ with line citations, run on a virtual one-second timer; the worker thread body runs to completion and its result is applied at the simulated time it ended.
- **Flows, present mode, all complete**: plain Update needing only the secondary module; Force with Symphony, Standalone, HD and USB Audio as the running image; a unit needing all eight sections; start in update mode.
- **Flash content checked independently**: expected bytes are computed in the test from the file and the bootloader's padding rules (short last block's stale tail, 0x00 blocks to complete the group of four, 0xFF to the 528-byte page), not taken from a run. Flashes that should not change are compared with a snapshot taken before the flow. Mutating either padding rule in the test makes six tests fail (checked, then reverted).
- **Requests checked against SPEC tables**, byte for byte, for one FPGA section and three XMOS sections (SPEC B.3 to B.6), the per-file block numbers of SPEC B.5 for all nine files, the selection reads (SPEC B.2 with the corrections D-R1, D-R2), and the waits and port calls of a section against source lines.
- **Absent mode reproduced** for every flow: no class request, no vendor request to the bootloader, no flash byte changed, unit left in update mode.
- **`SymphonyIOSetImage`** run directly in both modes (the shipped window never calls it; its callers are `APFunctionalTest.mm:59, 80` and `APMacAddress.mm:79`).
- **Trace files**: `build/ref/traces/<flow>.<present|absent>.requests` (one request per line), `.calls`, `.summary`, for all 14 flow/mode pairs. Present-mode request counts: update-secondary 10719, each Force 38448, everything 59808, update-mode-start 19837. Absent: 25, 35, 39, 10.
- **DISCREPANCIES.md**: D-R1 (0xA0 reads use wLength 3), D-R2 (order and repetition of the board reads), D-R3 (order of discovery queries).
- Old sketch files in `ref/` removed (`build.sh`, `driver.cpp`, `Makefile`, `shim.hpp`, `README.md`, `.keep`) and replaced. `engine/` and `app/` were not touched. No defect was found in stage 1.

## Partial

- **The delegate is my re-statement, not Apogee's code.** `FirmwareUpdateGUIAppDelegate.mm` is Objective-C++ with AppKit and was not compiled. Only the five files above are Apogee's code running. The section order, ids and files are checked against SPEC A.5; the rest of the delegate logic rests on my reading of the source.
- **Absent mode, Force and update-mode-start do not report success.** Every section returns 0 and counts as passed, nothing is written and the unit is left in update mode, but the window then loops forever re-reading FPGA versions from a unit that is not there (progress 55 % and 44 %). The driver stops after 2000 ticks and reports "Stuck". "Success reported" holds for plain Update (one section and eight sections).
- **CoreFoundation is not shimmed.** The real framework supplies the value types. IOKit and IOUSBLib are fully substituted.
- **Running modes covered**: Symphony, Standalone, HD, USB Audio, and update mode. The Ethernet functional-test image as the running image is not a flow.
- **Stale-handle behaviour on old macOS is assumed**, not measured. Both settings give the same flash content and the same requests.
- **Steps of the original that the driver assumes rather than executes**: administrator authorization (GUI:1790), `KillDaemons.sh` and preference copying (GUI:1802-1804), `RestoreDaemons.sh` (GUI:2310-2312).

## Missing

- Units whose module flash has 512-byte pages (the "older FPGA images" path) and the old-XMOS path where the unit cannot report its page size.
- More than one unit attached; legacy product ids 0x06, 0x08, 0x09.
- The "Yes, try again" retry after a failed section and "Continue" on the restart alert.
- Fault injection through Apogee's code beyond the one enter-update-mode race test (no stalls, timeouts or mid-download disconnects).
- A comparison with a capture of the real updater on a real unit. None exists; nothing here was run on hardware.

## Apogee functions executed (44)

Recorded by the compiler's function-entry hook in Apogee's objects; written to `build/ref/apogee-functions-executed.txt` on every test run. The test `records_apogee_functions_executed_and_iokit_calls` requires 28 of them by name.

ApoUSB: `ApoUSB(unsigned int)`, `~ApoUSB()`, `init(int, int, int)`, `unInit()`, `detectDeviceLocationIDs(int, int, unsigned int*, unsigned int*, char const*)`, `DeviceAdded(void*, unsigned int)`, `DeviceRemoved(void*, unsigned int)`, `DeviceDetected()`, `GetLocationID()`, `OpenDevice()`, `CloseDevice()`, `ConfigureDevice(IOUSBDeviceStruct245**)`, `SupportsDFU()`, `SetFlashType(eSymphonyIOFlashType)`, `EnterDFU(int)`, `StartDFU(unsigned char*, unsigned int)`, `WriteDFUBlocks(unsigned char*, unsigned int)`, `WriteDFUBlock(unsigned int, unsigned char*, unsigned int)`, `ReadDFUStatus()`, `EndDFU()`, `EndDFU(unsigned int)`, `SelectFirmwareID(unsigned int)`, `VendorSpecificSetRevertId(unsigned int)`, `VendorSpecificFinalizeBootPartition()`, `VendorSpecificRevertNormal()`, `VendorSpecificReset()`, `ResetDevice()`, `sendUSBRequest(IOUSBDevRequest*)`

SymphonyIOUSB: `SymphonyIOUSB(unsigned int)`, `~SymphonyIOUSB()`, `detectDeviceLocationIDs(unsigned int*, unsigned int*)`, `init(int)`, `EraseFirmware()`, `getCurrentAIM()`

XMOSUSB: `XMOSUSB(unsigned int)`, `~XMOSUSB()`, `init(int, int)`, `USBRequest(unsigned char, unsigned char, unsigned int, void*, unsigned short)`

DFUClass and free functions: `DFUClass()`, `SymphonyIODFU(char const*, unsigned int, unsigned int)`, `SymphonyIODFUFPGA(char const*, ApoUSB::eSymphonyIOFlashType, unsigned int)`, `SymphonyIOSetImage(unsigned int, bool, unsigned int)`, `sendUSBCommand(unsigned char, bool, unsigned int, unsigned int, unsigned char*)`, `FindNewlyUpdateLocationID()`

`SelectFirmwareID` and `SymphonyIOSetImage` are reached only by the direct test, not by any updater flow.

Compiled but never executed: `ApoUSB::ApoUSB(IOUSBDeviceStruct245**)`, `ApoUSB::EraseFirmware`, `GetDescriptor`, `GetDeviceReleaseNumber`, `GetVersion`, `HardwareOneTimeInit`, `init(int)`, `PrintUSBErr`, `ResetFactorySettingsNVRAM`, `ResetStalledPipe`, `SetSerialName`, `VendorSpecificSetImageType`, `waitForConfigurationNotZero`; `DFUClass::printHelp`; `IOReturnPrintUtil`; `SymphonyIOUSB(IOUSBDeviceStruct245**)`; `XMOSUSB::EndDFU`, `init(int)`, `SendScreenData`, `SendScreenDataStart`, `SendScreenFill`, `XMOSDFUSetUpdateType`, `XMOSResetFromDFU`, `XMOSResetIntoDFU`, `XMOSUSB(IOUSBDeviceStruct245**)`.

## IOKit calls shimmed

Called by Apogee's code in the tests (32, `build/ref/iokit-calls-shimmed.txt`):

- Functions: `IOMasterPort`, `IOServiceMatching`, `IONotificationPortCreate`, `IONotificationPortGetRunLoopSource`, `IONotificationPortDestroy`, `IOServiceAddMatchingNotification`, `IOIteratorNext`, `IOObjectRelease`, `IORegistryEntryCreateCFProperty`, `IOCreatePlugInInterfaceForService`, `IODestroyPlugInInterface`, `mach_port_deallocate`, `sleep`, `usleep`
- `IOCFPlugInInterface`: `QueryInterface`
- `IOUSBDeviceInterface245`: `Release`, `USBDeviceOpen`, `USBDeviceClose`, `GetDeviceVendor`, `GetDeviceProduct`, `GetDeviceReleaseNumber`, `GetNumberOfConfigurations`, `GetConfigurationDescriptorPtr`, `SetConfiguration`, `CreateInterfaceIterator`, `DeviceRequest`, `DeviceRequestTO`, `ResetDevice`, `USBDeviceReEnumerate`
- `IOUSBInterfaceInterface`: `GetInterfaceClass`, `GetInterfaceSubClass`, `Release`

Implemented but not called in any test: `USBDeviceOpenSeize`, `GetLocationID`, `GetConfiguration`, and `QueryInterface` / `AddRef` on the device and interface objects, `AddRef` / `Release` on the plug-in object. Every other member of the three tables is null; a call to one would crash the test, and none occurs.

## Modelling choices

- A handle belongs to one enumeration of the unit; through an old handle every call returns `kIOReturnNoDevice` and sends nothing.
- `DeviceRequest` uses a 5000 ms timeout; `DeviceRequestTO` uses the caller's completion timeout (10000 ms for DNLOAD).
- Matching notifications are never delivered after registration. The run-loop source is real and never signalled.
- One unit, at location 0x01130000.
- The worker thread runs synchronously. The shim counts main-thread calls made while a worker is in flight; the tests require 0.

## Files

- `/Users/danielraffel/Code/symphony-firmware-updater/ref/shim/iokit_shim.hpp`, `iokit_shim.cpp`
- `/Users/danielraffel/Code/symphony-firmware-updater/ref/delegate.hpp`, `delegate.cpp`, `flows.hpp`, `flows.cpp`, `ref_driver.cpp`, `README.md`
- `/Users/danielraffel/Code/symphony-firmware-updater/tests/ref/test_ref.cpp`
- `/Users/danielraffel/Code/symphony-firmware-updater/Makefile` (stage-2 targets added: `build/ref-tests`, `build/ref-driver`, `ref-link-check`, `test-ref`, `ref-traces`)
- `/Users/danielraffel/Code/symphony-firmware-updater/DISCREPANCIES.md` (D-R1 to D-R3 added)

Nothing was committed.
