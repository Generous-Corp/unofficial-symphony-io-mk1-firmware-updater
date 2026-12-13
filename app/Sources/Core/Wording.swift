import Foundation

// Every text the window shows, per style. "classic" keeps the original's strings where the
// original had one; "modern" says the same thing at the same moment in plainer words.

public enum WindowStyle: String, CaseIterable, Sendable {
    case classic, modern
}

public enum StatusKey: Equatable, Sendable {
    case none
    case notConnected
    case looking
    case reading
    case apogeeFound
    case stoppingOwnSoftware
    case upToDate
    case pressUpdate
    case starting
    case updating(UpdateSection, moduleType: ModuleType?)
    case complete
    case restartingHelper
    case startingHelper
    /// Text from the engine for the person at the unit.
    case instruction(String)
}

public enum AlertKind: Equatable, Sendable {
    /// The Terms of Use (TERMS.md), shown in full by the window; "I Agree" or "Quit".
    case terms(version: String)
    case launch
    case apogeeSoftware([String])
    case ownSoftware(maestroApp: Bool, helper: Bool, simulated: Bool)
    case notFound
    case force
    case restart
    case success(unitTitle: String, otherUnits: Bool)
    case failed(UpdateFailure)
    case exit
    case quitRefused
    /// The updater refused to go on (the engine's three sentences): hub, other software, ...
    case cannotContinue(UpdateFailure)
    /// At quit: the Maestro USB helper is installed and not running. The text says why.
    case helperNotRestarted(String)
    /// At the start: the helper is installed and not running. `lastTry` is the outcome of a
    /// start that was just tried, if any.
    case helperNotLoaded(lastTry: String?)
}

public struct AlertView: Equatable, Sendable {
    public let kind: AlertKind
    public let title: String
    public let message: String
    /// The first button is the default one.
    public let buttons: [String]
}

public struct Wording: Sendable {
    public let style: WindowStyle
    public init(_ style: WindowStyle) { self.style = style }

    private var classic: Bool { style == .classic }

    public static let windowTitle = "Symphony I/O MK1 Firmware Updater"

    /// The first paragraph of `.helperNotRestarted`, from the backend.
    public static let helperNotRestartedDetail = "The updater stopped it for the update and asked for it to be started again, but it is still not running after 10 seconds."
    public static let helperFoundStoppedDetail = "It is installed but was not running when the updater started (an earlier run may not have started it again)."

    public var currentBoxTitle: String { classic ? "Current Versions in Symphony I/O" : "Current" }
    public var updaterBoxTitle: String { classic ? "Firmware Updater Versions for Symphony I/O" : "Updater" }

    public func rowLabel(_ component: Component) -> String {
        switch (component, classic) {
        case (.firmware, true): return "XMOS Symphony:"
        case (.mainFPGA, true): return "Main FPGA:"
        case (.module1, true): return "PrimaryIO FPGA:"
        case (.module2, true): return "SecondaryIO FPGA:"
        case (.firmware, false): return "Firmware"
        case (.mainFPGA, false): return "Main FPGA"
        case (.module1, false): return "Module 1"
        case (.module2, false): return "Module 2"
        }
    }

    public func unitTitle(_ unit: UnitRef) -> String {
        if classic {
            return unit.mode == .update ? "Symphony I/O  \(unit.ordinal)  (Update Mode)" : "Symphony I/O  \(unit.ordinal)"
        }
        return unit.mode == .update ? "Symphony I/O \(unit.ordinal) (update mode)" : "Symphony I/O \(unit.ordinal)"
    }

    /// A version as shown in a row. Modern shows a dash where the original shows NA or TBD;
    /// the marker beside it says why.
    public func version(_ text: String) -> String {
        if classic { return text }
        return text.isEmpty || text == "NA" || text == "TBD" ? "\u{2014}" : text
    }

    /// Secondary text of a module row (modern only).
    public func moduleDetail(_ row: VersionRow) -> String {
        guard !classic, row.component == .module1 || row.component == .module2 else { return "" }
        if let type = row.moduleType { return type.displayName }
        return row.decision == .notApplicable ? "Empty slot" : ""
    }

    /// The marker of a row (modern only).
    public func marker(_ row: VersionRow) -> String {
        guard !classic else { return "" }
        switch row.decision {
        case .upToDate: return "Up to date"
        case .needsUpdate: return "Update available"
        case .decidedLater: return "Checked after firmware"
        case .notApplicable: return "Nothing to update"
        }
    }

    public func percent(_ value: Double) -> String {
        classic ? "\(Int(value)) %" : "\(Int(value))%"
    }

    private func sectionName(_ section: UpdateSection) -> String {
        switch section {
        case .hd: return "HD"
        case .standalone: return "Standalone"
        case .usbAudio: return "USB Audio"
        case .ethernet: return "Ethernet"
        case .symphony: return "Symphony"
        case .mainFPGA: return "Main FPGA"
        case .primaryIO: return "PrimaryIO FPGA"
        case .secondaryIO: return "SecondaryIO FPGA"
        }
    }

    public func status(_ key: StatusKey) -> String {
        switch key {
        case .none:
            return ""
        case .notConnected:
            return classic ? "Engine not connected in this build." : "The update engine is not connected in this build."
        case .looking:
            return classic ? "Looking for a connected Symphony I/O..." : "Looking for a Symphony I/O\u{2026}"
        case .reading:
            return classic ? "Looking for a connected Symphony I/O..." : "Reading the unit's versions\u{2026}"
        case .apogeeFound:
            return "Apogee software is running."
        case .stoppingOwnSoftware:
            return classic ? "Stopping the Maestro USB helper..." : "Stopping the Maestro USB helper\u{2026}"
        case .upToDate:
            return classic ? "All Firmware Up to Date." : "All firmware is up to date."
        case .pressUpdate:
            return classic ? "Press Update to Proceed." : "Press Update to continue."
        case .starting:
            return classic ? "Starting Update..." : "Starting the update\u{2026}"
        case .updating(let section, let moduleType):
            if classic { return "Updating \(sectionName(section))..." }
            switch section {
            case .hd: return "Updating the firmware: Pro Tools HD mode\u{2026}"
            case .standalone: return "Updating the firmware: Standalone mode\u{2026}"
            case .usbAudio: return "Updating the firmware: USB Audio mode\u{2026}"
            case .ethernet: return "Updating the firmware: Ethernet test\u{2026}"
            case .symphony: return "Updating the firmware: Symphony mode\u{2026}"
            case .mainFPGA: return "Updating the main FPGA\u{2026}"
            case .primaryIO, .secondaryIO:
                let name = section == .primaryIO ? "Module 1" : "Module 2"
                if let moduleType, moduleType != .none { return "Updating \(name) (\(moduleType.displayName))\u{2026}" }
                return "Updating \(name)\u{2026}"
            }
        case .complete:
            return classic ? "Update Complete!!" : "Update complete. Checking the unit\u{2026}"
        case .restartingHelper:
            return classic ? "Starting the Maestro USB helper again..." : "Starting the Maestro USB helper again\u{2026}"
        case .startingHelper:
            return classic ? "Starting the Maestro USB helper..." : "Starting the Maestro USB helper\u{2026}"
        case .instruction(let text):
            return text
        }
    }

    public func note(_ note: UnitNote) -> String {
        switch note {
        case .safeImages(let slots):
            let which: String
            switch slots.count {
            case 0:
                return classic
                    ? "A module's memory type could not be read: Safe images are used for the whole unit."
                    : "A module's memory type could not be read, so the Safe firmware set is used for the whole unit."
            case 1: which = "Module \(slots[0]) has"
            default: which = "Modules 1 and 2 have"
            }
            return classic
                ? "\(which) 512-byte-page memory (b): Safe images are used for the whole unit."
                : "\(which) 512-byte-page memory (marked b), so the Safe firmware set is used for the whole unit."
        case .moduleWriteIsOneWay:
            return classic
                ? "A module's present firmware cannot be read back from the unit, so it cannot be put back once the new one is written."
                : "A module's present firmware cannot be read back from the unit, so it cannot be put back once the new one is written."
        }
    }

    public var notConnectedNote: String {
#if DEMO
        "Run with --demo to see the simulated update. Nothing is sent to any unit."
#else
        "This build cannot update a unit. Nothing is sent to any unit."
#endif
    }

    public func leftButton(updateNeeded: Bool) -> String { updateNeeded ? "Cancel" : "Force Updates" }
    public func rightButton(updateNeeded: Bool) -> String { updateNeeded ? "Update" : "Quit" }

    private func list(_ items: [String]) -> String {
        switch items.count {
        case 0: return ""
        case 1: return items[0]
        default: return items.dropLast().joined(separator: ", ") + " and " + items[items.count - 1]
        }
    }

    public func alert(_ kind: AlertKind) -> AlertView {
        let title: String, message: String, buttons: [String]
        switch kind {
        case .terms(let version):
            title = "Terms of Use"
            message = "Effective date: \(version). Read the terms in full. The updater does nothing with a Symphony I/O or the Maestro USB helper until you agree."
            buttons = ["I Agree", "Quit"]
        case .launch:
            if classic {
                title = "Symphony I/O MK1 Firmware Updater"
                message = "Please quit the following programs if they are open: Maestro, Logic, Audio Midi Setup.\nConnect Symphony I/O(s) to USB port(s) on your Mac and power on the Symphony I/O(s)."
                buttons = ["OK", "Cancel"]
            } else {
                title = "Before you start"
                message = "Quit Maestro, Logic, Audio MIDI Setup and any other audio software.\n\nConnect the Symphony I/O to this Mac with a USB cable, directly (not through a hub), and switch it on. This works whichever connection, USB or ThunderBridge, you normally use for audio."
                buttons = ["Continue", "Cancel"]
            }
        case .apogeeSoftware(let found):
            title = "Apogee software is running"
            message = "Found \(list(found)). It can hold the Symphony I/O during an update.\n\nQuit or remove it yourself, then choose Check Again. This updater never stops or changes Apogee's software."
            buttons = ["Check Again", "Quit"]
        case .ownSoftware(let maestroApp, let helper, let simulated):
            var text: String
            if maestroApp {
                title = "Maestro is running"
                text = "Quit Maestro, then choose Check Again. Nothing else may talk to the unit during the update."
                if helper {
                    text += " After that the updater stops the Maestro USB helper: macOS asks for an administrator password once, and the helper is started again when the updater quits."
                }
                buttons = ["Check Again", "Quit"]
            } else {
                title = "The Maestro USB helper is running"
                text = "The updater will stop the Maestro USB helper so that nothing else talks to the unit during the update. macOS asks for an administrator password once. The helper is started again when the updater quits."
                buttons = ["Continue", "Quit"]
            }
            if simulated { text += "\n\nDemo: nothing is stopped and no password is asked." }
            message = text
        case .notFound:
            if classic {
                title = "Could not find a Symphony I/O connected."
                message = "Make sure you have connected the Symphony I/O's USB port to a USB port on your Mac, and power cycle the Symphony I/O."
                buttons = ["OK", "Quit"]
            } else {
                title = "No Symphony I/O found"
                message = "Check that the Symphony I/O's USB port is connected to a USB port on this Mac, then switch the unit off and on again."
                buttons = ["Try Again", "Quit"]
            }
        case .force:
            if classic {
                title = "Force Firmware Update?"
                message = "Are you sure you want to force all firmware to be updated?"
                buttons = ["Update", "Cancel"]
            } else {
                title = "Force a firmware update?"
                message = "This unit is already up to date. Forcing writes its firmware and main FPGA again anyway. Are you sure?"
                buttons = ["Force Update", "Cancel"]
            }
        case .restart:
            if classic {
                title = "Restart Symphony I/O(s)"
                message = "The Symphony I/O unit(s) need to be restarted in order to proceed. Press Continue when done"
            } else {
                title = "Restart the Symphony I/O"
                message = "The updater could not read the unit. Switch the Symphony I/O off and on again, then choose Continue."
            }
            buttons = ["Continue", "Quit"]
        case .success(let unitTitle, let otherUnits):
            if classic {
                title = "Would you like to continue updating other unit(s)?"
                message = "Firmware updated successfully"
            } else {
                title = "Firmware updated"
                message = "\(unitTitle) is up to date." + (otherUnits ? " Choose Continue to update another unit." : "")
            }
            buttons = ["Continue", "Quit"]
        case .failed(let failure):
            if classic {
                title = "Failed to Update: \(failure.section.map(sectionName) ?? "Symphony I/O")"
                message = failure.message + "\n\nWould you like to try to update Symphony I/O again?"
                buttons = ["Yes, try again", "No and Quit"]
            } else {
                title = "The update did not finish"
                message = failure.message + "\n\nTry again?"
                buttons = ["Try Again", "Quit"]
            }
        case .exit:
            if classic {
                title = "Symphony I/O MK1 Firmware Updater"
                message = "Update finished. Restart the unit's software if it does not see the unit."
            } else {
                title = "Update finished"
                message = "If Maestro does not see the unit, quit Maestro and open it again."
            }
            buttons = ["OK"]
        case .cannotContinue(let failure):
            title = classic ? "Symphony I/O MK1 Firmware Updater" : "The updater cannot continue"
            message = failure.message
            buttons = ["Check Again", "Quit"]
        case .helperNotRestarted(let detail):
            title = "The Maestro USB helper is not running"
            message = detail + " Until it runs, Maestro cannot reach the Symphony I/O over USB.\n\nChoose Start Helper to start it now; macOS asks for an administrator password. If you quit anyway, macOS starts it the next time the Mac restarts."
            buttons = ["Start Helper", "Quit Anyway"]
        case .helperNotLoaded(let lastTry):
            title = "The Maestro USB helper is not running"
            var text = "It is installed but not running, so Maestro cannot reach the Symphony I/O over USB. An earlier run of the updater may not have started it again.\n\nThe update does not need it. Choose Start It Now to start it (macOS asks for an administrator password), or Continue and the updater offers to start it when it quits."
            if let lastTry { text += "\n\nIt did not start: " + lastTry }
            message = text
            buttons = ["Start It Now", "Continue"]
        case .quitRefused:
            title = "The firmware is being written"
            message = "Quitting now could leave the Symphony I/O unable to start. Wait until this step has finished."
            buttons = ["OK"]
        }
        return AlertView(kind: kind, title: title, message: message, buttons: buttons)
    }
}
