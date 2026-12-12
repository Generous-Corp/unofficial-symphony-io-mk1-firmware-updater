# ref/ - Apogee's host code run against the simulated unit

Stage 2. Private. Nothing here opens a USB device: the binaries do not link IOKit (`make ref-link-check` proves it on every `make test`).

## What is built

| Part | Where | Whose code |
|---|---|---|
| `ApoUSB.cpp`, `SymphonyIOUSB.cpp`, `XMOSUSB.cpp`, `DFU_functions.cpp`, `IOReturnPrintUtil.c` | compiled by path from `og_source`, unchanged, into `build/ref/apogee/` | Apogee |
| `shim/iokit_shim.cpp` | defines the IOKit, IOUSBLib, `mach_port_deallocate`, `sleep` and `usleep` symbols those objects import, and sends every request to `symsim::Unit` | ours |
| `delegate.cpp` | C++ re-statement of `FirmwareUpdateGUIAppDelegate.mm` (the window's logic: what it reads, which sections it runs, in which order, with which waits). Each method cites the lines it mirrors | ours |
| `flows.cpp` | the simulated units and the flows; trace files | ours |
| `ref_driver.cpp` | command line: `build/ref-driver <flow> <present|absent>` | ours |

No source line of Apogee's is patched; there is no `ref/patches/`. The files compile on arm64 with the current SDK using `-std=gnu++17` (C: `-std=gnu99`), `-w`, `-DTARGET_IS_FIRMWAREUPDATER` and `-finstrument-functions` (the last records which of their functions ran).

Apogee's objects are compiled against the real SDK headers, so the structure layouts are Apple's. Substitution is at link time: the executables link `-framework CoreFoundation` only. CoreFoundation itself is the real one (strings, numbers, dictionaries, UUIDs); it is not shimmed.

## Shim modes

- `InterfaceObjects::Present`: after SET_CONFIGURATION the device has one interface object (class 0xFE, subclass 1), as on the macOS versions the original was written for. `ApoUSB::SupportsDFU` returns TRUE.
- `InterfaceObjects::Absent`: `CreateInterfaceIterator` succeeds and lists nothing, as measured on current macOS. `SupportsDFU` returns FALSE.
- `StaleHandle::NoDevice` (default) / `ActsOnPort`: what `ResetDevice` and `USBDeviceReEnumerate` do through a handle whose device has left the bus. Not known for old macOS; the flash result is the same either way (tested).

A device handle belongs to one enumeration of the unit. After the unit re-enumerates, requests through the old handle return `kIOReturnNoDevice` and send nothing. `sleep` and `usleep` advance the simulator's clock and return at once. Matching notifications are never delivered later (Apogee's code only uses the iterator the registration returns).

## Flows

`update-secondary`, `force-symphony`, `force-standalone`, `force-hd`, `force-usbaudio`, `everything`, `update-mode-start`. `build/ref-driver list` describes them.

## Outputs (under `build/ref/`)

- `traces/<flow>.<mode>.requests`: one control request per line, `VID:PID  bm rq vl vh il ih ll lh | OUT data | result n | IN data`
- `traces/<flow>.<mode>.calls`: every shimmed call, with simulated time
- `traces/<flow>.<mode>.summary`: status lines, sections, alerts, final state of the unit
- `apogee-functions-executed.txt`, `iokit-calls-shimmed.txt`, `apogee-imports.txt`

Firmware images are read from `/Volumes/Symphony 5.4 C/SymphonyIO Firmware Updater.app/Contents/Resources` when mounted, else from the `Updater Bin Files` folder in `og_source`; `SYMFW_IMAGE_DIR` overrides. Nothing of Apogee's is copied into the repository.

Results, limits and what is not modelled: `reports/stage-ref.md`.
