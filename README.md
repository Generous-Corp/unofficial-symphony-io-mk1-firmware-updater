# Unofficial Symphony I/O MK1 Firmware Updater

A native macOS firmware updater for the Apogee Symphony I/O (mk1). It installs the last firmware Apogee released for this unit (the set shipped with the Symphony I/O 5.4c installer) and runs on Apple silicon without Rosetta.

<img src="docs/updater-window.png" alt="The updater window: current and bundled versions of the firmware, main FPGA and each module, all up to date" width="560">

This project is not made by, endorsed by, or supported by Apogee Electronics. "Apogee" and "Symphony I/O" are trademarks of their owner.

## Read this before using it

**Use it at your own risk. There is no warranty and no promise that it will work on your unit.**

We used it to update one of our own modules and it worked well. Your unit may not behave the same way. Think long and hard before you use it, and use Apogee's own updater from the [Symphony I/O Release 5.4c installer](https://22712264.fs1.hubspotusercontent-na1.net/hubfs/22712264/Software%20Installers/Symphony%20IO/SymphonyIO_Release_5.4c.dmg) instead if you have an older Intel Mac that can run it. This tool is a courtesy for owners who do not have access to an Intel Mac and need to run the firmware updates on an Apple Silicon (ARM) Mac.

- It has been tested on one Symphony I/O (mk1), on macOS 27.2.1 on an Apple silicon MacBook Pro (M5 Max), in December 2026. That unit has firmware 1.6.48, main FPGA 73, an 8x8 optical module (version 33) and an AD16 module. The updater moved the AD16 module from version 6 to F; the write took about 14 seconds, the unit restarted by itself and reported F, the other versions were unchanged, and the 192 kHz noise on the AD16 inputs was gone. Other module types, the main firmware and the main FPGA have only been tested against a simulator built from Apogee's firmware source, not on hardware.
- **Writing a module is one-way.** The unit cannot send its current firmware back to the Mac, so the version it replaces cannot be saved or restored. Only the versions bundled here can be written.
- **The unit cannot report a failed write.** The updater learns the result when the unit restarts and reports its versions. A write that is interrupted (power, cable, sleep) can leave a module or the unit unusable.
- Firmware updates can damage hardware that cannot be repaired or replaced. If your unit works and you have no specific reason to update, do not update.
- The authors accept no liability for any damage or loss. See TERMS.md.

## Related

This is a companion to [Unofficial Symphony Maestro](https://github.com/danielraffel/unofficial-symphony-maestro-mk1), independent software for using the Symphony I/O MK1 on current Macs. Maestro itself does not update firmware.

## Why it exists

Apogee's own updater (1.6.48) reports success on current macOS without writing anything: in update mode the unit shows no USB interface to macOS, the updater's check for one fails, and it skips the write silently. This tool sends the same update requests directly to the device, which does not need that interface.

One known reason to update: an AD16 module on version 6 produces noise on its inputs at 192 kHz only. Version F fixes it. We updated ours with this and it worked flawlessly.

## Requirements

- Apple silicon Mac, current macOS.
- The Symphony I/O switched on and connected by USB **directly to the Mac** (no hub). This applies even if you normally use ThunderBridge or a PCIe card for audio.
- It is designed for use alongside the unofficial Maestro software. It stops Maestro's USB helper while it works (one administrator prompt) and starts it again afterwards. It does not remove or change any Apogee software; if Apogee's software is holding the unit it tells you and stops.

## What is here

- `engine/` — the update engine and the `symfw` command-line tool. `symfw --help` lists every step; every run writes a full log of each USB request.
- `app/` — the window (current versus new versions, Update, live log).
- `sim/`, `ref/`, `tests/` — a simulated unit, Apogee's own updater code built against it for comparison, and the test suites (`make test`). `ref/` needs a copy of Apogee's source, which is not included.
- `reports/`, `DISCREPANCIES.md` — how this tool differs from Apogee's updater and why.

`firmware/` holds Apogee's compiled firmware images, the versions originally included with the Symphony I/O Release 5.4c installer, unchanged. The updater checks each by SHA-256 before use. They are Apogee's property and are not covered by this project's licence.

## Terms and licence

You must agree to [TERMS.md](TERMS.md) before the app will talk to a unit. In short: tested on one unit only, the firmware and trademarks are Apogee's, use Apogee's own 5.4c updater if you can, and you use this entirely at your own risk with no warranty and no liability on the authors.

This project's own source code is under the MIT License ([LICENSE](LICENSE)). That licence does not cover Apogee's firmware files in `firmware/`.
