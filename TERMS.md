# Unofficial Symphony I/O MK1 Firmware Updater — Terms of Use

Effective date: December 12, 2026

Please read all of this. You must agree to it before the updater will talk to your Symphony I/O.

## What this is

Symphony I/O MK1 Firmware Updater is an independent, unofficial tool for installing Apogee's last released firmware on an Apogee Symphony I/O (Mk I) from a current Mac. It is offered free of charge, as a courtesy to owners who need to update a unit and no longer have a Mac that can run Apogee's own updater.

It is not made, endorsed or supported by Apogee Electronics. Do not contact Apogee for help with it.

## Use Apogee's own updater if you can

If you have access to a Mac that can run Apogee's Symphony I/O Release 5.4c software, we recommend you use Apogee's own firmware updater from that release instead of this tool:

https://22712264.fs1.hubspotusercontent-na1.net/hubfs/22712264/Software%20Installers/Symphony%20IO/SymphonyIO_Release_5.4c.dmg

## Apogee's firmware and trademarks

The firmware files this tool installs were written by Apogee Electronics and are Apogee's property. They are the files from Apogee's Symphony I/O Release 5.4c, included unchanged, only so that owners of the hardware can update it. No ownership of, or licence to, Apogee's firmware is claimed or granted by this project.

"Apogee", "Symphony I/O", "Maestro" and related names and logos are trademarks of Apogee Electronics. They are used here only to identify the hardware this tool works with.

If you are a rights holder and have a concern about this tool, write to thegenerouscorp@gmail.com.

## What has been tested

This tool has been tested on **one** Symphony I/O (Mk I): firmware 1.6.48, main FPGA 73, an 8x8 optical module and an AD16 module, on macOS 27 on an Apple silicon Mac. On that unit it updated the AD16 module from version 6 to version F.

That one update worked well for us. It does not follow that it will work for you: think long and hard before you use this tool.

Nothing else has been tested on hardware. Updating the main firmware, the main FPGA and every other module type has only been tried against a software simulation. Your unit may behave differently.

## Risks you accept

- **A firmware update can permanently damage your hardware.** A write that fails or is interrupted (power loss, a pulled cable, the Mac going to sleep, a fault in this tool or in the unit) can leave a module or the whole unit unusable. This hardware is no longer made and may not be repairable.
- **Updating a module cannot be undone.** The unit cannot send its present firmware back to the Mac, so the version being replaced cannot be saved or put back.
- **The unit cannot report a failed write.** The tool only learns the result when the unit restarts.
- If your unit works and you have no specific reason to update it, do not update it.

## No warranty, no liability

This tool is provided "as is", without warranty of any kind, express or implied, including but not limited to warranties of merchantability, fitness for a particular purpose and non-infringement. No one promises that it will work, that it is free of errors, or that it is suitable for your unit.

**You use it entirely at your own risk.** To the fullest extent the law allows, the authors and contributors are not liable for any claim, damage or loss of any kind arising from this tool or its use, including damage to or loss of use of hardware, loss of data, loss of income and downtime, however caused.

## Licence for this project's own code

The source code written for this project (not Apogee's firmware) is released under the MIT License; see LICENSE.

## Agreement

By choosing "I Agree" you confirm that you have read and understood these terms, that you own or are authorised to update the unit, and that you accept all risk of using this tool.
