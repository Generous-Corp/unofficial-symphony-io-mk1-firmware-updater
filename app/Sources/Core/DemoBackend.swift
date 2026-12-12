#if DEMO
// Demo and verification code: compiled only with -D DEMO (see build.sh).
import Foundation

// A scripted simulation. Nothing here touches USB, IOKit, other processes or the file system.

public enum DemoScenario: String, CaseIterable, Sendable {
    case secondaryOnly = "secondary-only"
    case upToDate = "up-to-date"
    case everything = "everything"
    case updateMode = "update-mode"
    case twoUnits = "two-units"
    case noUnit = "no-unit"
    case failSecondary = "fail-secondary"
    case apogeeSoftwareRunning = "apogee-software-running"
    case safeImages = "safe-images"
    case maestroRunning = "maestro-running"

    public var menuTitle: String {
        switch self {
        case .secondaryOnly: return "Module 2 Out of Date (owner's unit)"
        case .upToDate: return "Up to Date"
        case .everything: return "Everything Out of Date"
        case .updateMode: return "Unit in Update Mode"
        case .twoUnits: return "Two Units"
        case .noUnit: return "No Unit"
        case .failSecondary: return "Failure While Writing Module 2"
        case .apogeeSoftwareRunning: return "Apogee Software Running"
        case .safeImages: return "Safe Images (512-byte-page module)"
        case .maestroRunning: return "Maestro Running"
        }
    }
}

public final class DemoBackend: UpdaterBackend {
    public static let notice = "DEMO - no unit is being touched"

    /// Scripted durations in seconds at speed 1.
    public enum Timing {
        public static let preflight = 0.6
        public static let stopOwnSoftware = 2.0
        public static let restoreOwnSoftware = 1.5
        public static let findUnits = 0.4
        public static let readUnit = 0.5
        public static let sectionPrepare = 1.5
        public static let sectionWrite = 4.0
        public static let sectionRestart = 1.5
        public static let sectionSkip = 0.15
        public static let afterLastSection = 0.5
        public static let finalCheck = 1.5
        public static let writeTicks = 40
    }

    struct DemoUnit {
        var ref: UnitRef
        var facts: UnitFacts
        /// For a unit in update mode: what it reads once its firmware has been written.
        var factsAfterFirmware: UnitFacts?
    }

    public let scenario: DemoScenario
    public let speed: Double
    private let scheduler: Scheduler

    private var units: [DemoUnit]
    private var apogeeFindingsLeft: Int
    private var ownSoftwareRunning: Bool
    /// The demo's Maestro app: running until the user is asked to quit it (the next check finds it gone).
    private var maestroAppRunning = false
    private var maestroQuitRequested = false
    private var secondaryFailuresLeft: Int
    private var runToken = 0
    private var writing = false

    // Observable by tests.
    public private(set) var identifyLog: [String] = []
    public private(set) var ownSoftwareLog: [String] = []
    public private(set) var writtenSections: [UpdateSection] = []
    /// Tests set this to make the next reads fail (state R).
    public var readFailuresToInject = 0
    /// Tests set this to make the administrator step fail, as when the prompt is declined.
    public var declineOwnSoftwareStop = false
    /// Tests: the watcher's restart does not bring the helper back.
    public var helperRestartFails = false
    /// Tests: the helper is installed but was found not running.
    public var helperStoppedOutside = false
    /// Tests: the direct start (administrator prompt) fails too.
    public var helperStartFails = false
    /// Tests set this to make the final check find a mismatch.
    public var finalCheckMismatch = false

    public init(scenario: DemoScenario, speed: Double = 1, scheduler: Scheduler) {
        self.scenario = scenario
        self.speed = speed > 0 ? speed : 1
        self.scheduler = scheduler

        let target = VersionRules.firmwareTarget
        let owner = UnitFacts(firmware: target, mainFPGA: 0x73, slots: [
            SlotFacts(type: .analogAES, hardwareRevision: 7, fpgaVersion: 0x33),
            SlotFacts(type: .ad16, fpgaVersion: 0x06),
        ])
        var current = owner
        current.slots[1].fpgaVersion = 0x0F

        func unit(_ ordinal: Int, _ facts: UnitFacts, after: UnitFacts? = nil) -> DemoUnit {
            DemoUnit(ref: UnitRef(id: "demo-location-\(ordinal)", ordinal: ordinal, mode: facts.firmware == nil ? .update : .symphony),
                     facts: facts, factsAfterFirmware: after)
        }

        apogeeFindingsLeft = 0
        ownSoftwareRunning = false
        secondaryFailuresLeft = 0
        switch scenario {
        case .secondaryOnly:
            units = [unit(1, owner)]
        case .upToDate:
            units = [unit(1, current)]
        case .everything:
            units = [unit(1, UnitFacts(firmware: FirmwareVersion(0x01, 0x06, 0x45), mainFPGA: 0x71, slots: [
                SlotFacts(type: .analogAES, hardwareRevision: 7, fpgaVersion: 0x30),
                SlotFacts(type: .ad16, fpgaVersion: 0x06),
            ]))]
        case .updateMode:
            units = [unit(1, UnitFacts(firmware: nil), after: current)]
        case .twoUnits:
            units = [unit(1, owner), unit(2, UnitFacts(firmware: target, mainFPGA: 0x73, slots: [
                SlotFacts(type: .da16, fpgaVersion: 0x0A),
                .empty,
            ]))]
        case .noUnit:
            units = []
        case .failSecondary:
            units = [unit(1, owner)]
            secondaryFailuresLeft = 1
        case .apogeeSoftwareRunning:
            units = [unit(1, owner)]
            apogeeFindingsLeft = 2
        case .safeImages:
            units = [unit(1, UnitFacts(firmware: target, mainFPGA: 0x73, slots: [
                SlotFacts(type: .optical, hardwareRevision: 7, fpgaVersion: 0x31, pageSize: .bytes512),
                SlotFacts(type: .ad16, fpgaVersion: 0x0E),
            ]))]
        case .maestroRunning:
            units = [unit(1, owner)]
            ownSoftwareRunning = true
            maestroAppRunning = true
        }
    }

    public static let apogeeFindings = [
        "the background service com.SymphonyIOUSBDaemon",
        "the menu-bar item com.ApogeePopup",
    ]

    private func wait(_ seconds: Double, _ work: @escaping () -> Void) {
        scheduler.after(seconds / speed, work)
    }

    // MARK: UpdaterBackend

    public var titleBarNotice: String? { DemoBackend.notice }
    public var isSimulation: Bool { true }

    /// Lines given to `note(_:)`.
    public private(set) var notes: [String] = []
    public func note(_ text: String) { notes.append(text) }

    public func preflight(_ completion: @escaping (PreflightResult) -> Void) {
        wait(Timing.preflight) { [self] in
            if apogeeFindingsLeft > 0 {
                apogeeFindingsLeft -= 1
                completion(.apogeeSoftwareFound(DemoBackend.apogeeFindings))
            } else if ownSoftwareRunning {
                // The person quits Maestro when the alert asks them to; the next check finds it gone.
                if maestroAppRunning, maestroQuitRequested {
                    maestroAppRunning = false
                    ownSoftwareLog.append("simulated: the user quit Maestro")
                }
                if maestroAppRunning { maestroQuitRequested = true }
                completion(.ownSoftwareRunning(maestroApp: maestroAppRunning, helper: true))
            } else if helperStoppedOutside {
                completion(.helperNotLoaded)
            } else {
                completion(.clear)
            }
        }
    }

    public func stopOwnSoftware(_ completion: @escaping (Bool) -> Void) {
        if declineOwnSoftwareStop {
            wait(0.1) { completion(false) }
            return
        }
        ownSoftwareLog.append("simulated: administrator prompt")
        wait(Timing.stopOwnSoftware) { [self] in
            ownSoftwareLog.append("simulated: stop USB helper")
            ownSoftwareRunning = false
            completion(true)
        }
    }

    public func restoreOwnSoftware(_ completion: @escaping (HelperRestore) -> Void) {
        let stoppedHere = ownSoftwareLog.contains("simulated: stop USB helper") && !ownSoftwareLog.contains("simulated: start USB helper")
        guard stoppedHere || helperStoppedOutside else {
            completion(.done)
            return
        }
        wait(Timing.restoreOwnSoftware) { [self] in
            if stoppedHere && !helperRestartFails {
                ownSoftwareLog.append("simulated: start USB helper")
                completion(.done)
            } else {
                ownSoftwareLog.append("simulated: the USB helper is not running")
                completion(.notRunning(stoppedHere ? Wording.helperNotRestartedDetail : Wording.helperFoundStoppedDetail))
            }
        }
    }

    public func startHelper(_ completion: @escaping (HelperRestore) -> Void) {
        ownSoftwareLog.append("simulated: administrator prompt")
        wait(Timing.restoreOwnSoftware) { [self] in
            if helperStartFails {
                ownSoftwareLog.append("simulated: direct start failed")
                completion(.notRunning("Simulated: launchctl bootstrap failed 3 times (5: Input/output error)."))
            } else {
                ownSoftwareLog.append("simulated: start USB helper")
                helperStoppedOutside = false
                helperRestartFails = false
                completion(.done)
            }
        }
    }

    public func findUnits(_ completion: @escaping ([UnitRef]) -> Void) {
        wait(Timing.findUnits) { [self] in completion(units.map(\.ref)) }
    }

    public func setIdentify(_ on: Bool, unit: UnitRef) {
        guard unit.mode != .update else { return }
        identifyLog.append("\(unit.id) \(on ? "on" : "off")")
    }

    public func readUnit(_ unit: UnitRef, _ completion: @escaping (Result<UnitReport, ReadFailure>) -> Void) {
        wait(Timing.readUnit) { [self] in
            if readFailuresToInject > 0 {
                readFailuresToInject -= 1
                completion(.failure(ReadFailure(detail: "The unit did not answer a version request.")))
                return
            }
            guard let index = units.firstIndex(where: { $0.ref.id == unit.id }) else {
                completion(.failure(ReadFailure(detail: "The unit is no longer connected.")))
                return
            }
            completion(.success(VersionRules.report(unit: units[index].ref, facts: units[index].facts)))
        }
    }

    public var quitPermission: QuitPermission { writing ? .refusedWriteInProgress : .allowed }

    public func cancelUpdate() {
        runToken += 1
        writing = false
    }

    public var logHandler: (([String]) -> Void)?
    /// What the last `startUpdate` was given, for the tests.
    public private(set) var lastAcceptOneWay: Bool?

    public func startUpdate(unit: UnitRef, force: Bool, acceptOneWayModuleWrites: Bool, events: @escaping (UpdateEvent) -> Void) {
        lastAcceptOneWay = acceptOneWayModuleWrites
        runToken += 1
        let token = runToken
        guard let unitIndex = units.firstIndex(where: { $0.ref.id == unit.id }) else {
            wait(0.1) {
                events(.finished(.failure(UpdateFailure(
                    section: nil,
                    whatFailed: "The update could not start because the unit is no longer connected.",
                    unitCondition: "Nothing was sent to the unit, so it is as it was.",
                    nextStep: "Check the USB cable and that the unit is switched on, then run the update again."))))
            }
            return
        }
        let order = UpdateSection.order(for: units[unitIndex].ref.mode)
        let firmwareNeeded = force || units[unitIndex].facts.firmware != VersionRules.firmwareTarget
        var mainForced = force

        func alive() -> Bool { token == runToken }
        func report() -> UnitReport { VersionRules.report(unit: units[unitIndex].ref, facts: units[unitIndex].facts) }

        func needsWrite(_ section: UpdateSection) -> Bool {
            let facts = units[unitIndex].facts
            switch section {
            case .hd, .standalone, .usbAudio, .ethernet, .symphony:
                return firmwareNeeded
            case .mainFPGA:
                return mainForced || facts.mainFPGA != VersionRules.mainFPGATarget(safe: VersionRules.usesSafeImages(facts))
            case .primaryIO, .secondaryIO:
                let slot = facts.slots[section == .primaryIO ? 0 : 1]
                guard let target = VersionRules.moduleTarget(slot.type, safe: VersionRules.usesSafeImages(facts)) else { return false }
                return slot.fpgaVersion != target
            }
        }

        func applyWrite(_ section: UpdateSection) {
            switch section {
            case .hd, .standalone, .usbAudio, .ethernet, .symphony:
                // The image of the running mode is last; from then on the unit reads the new version.
                if section == order.last(where: \.isFirmware) {
                    if let after = units[unitIndex].factsAfterFirmware {
                        units[unitIndex].facts = after
                        units[unitIndex].factsAfterFirmware = nil
                        let old = units[unitIndex].ref
                        units[unitIndex].ref = UnitRef(id: old.id, ordinal: old.ordinal, mode: .symphony)
                    } else {
                        units[unitIndex].facts.firmware = VersionRules.firmwareTarget
                    }
                }
            case .mainFPGA:
                let facts = units[unitIndex].facts
                units[unitIndex].facts.mainFPGA = VersionRules.mainFPGATarget(safe: VersionRules.usesSafeImages(facts))
                mainForced = false
            case .primaryIO, .secondaryIO:
                let slotIndex = section == .primaryIO ? 0 : 1
                let facts = units[unitIndex].facts
                if let target = VersionRules.moduleTarget(facts.slots[slotIndex].type, safe: VersionRules.usesSafeImages(facts)) {
                    units[unitIndex].facts.slots[slotIndex].fpgaVersion = target
                }
            }
        }

        func finish() {
            wait(Timing.afterLastSection) { [self] in
                guard alive() else { return }
                events(.allSectionsDone)
                wait(Timing.finalCheck) { [self] in
                    guard alive() else { return }
                    if finalCheckMismatch {
                        finalCheckMismatch = false
                        events(.finished(.failure(UpdateFailure(
                            section: nil,
                            whatFailed: "The final check read the unit's versions back and they do not all match the versions in this updater.",
                            unitCondition: "Every write completed, so the unit starts and works with the versions shown under Current.",
                            nextStep: "Restart the Symphony I/O (power off, then on) and run the update again."))))
                    } else {
                        events(.finished(.success(report())))
                    }
                }
            }
        }

        func write(_ section: UpdateSection, at index: Int, then next: @escaping () -> Void) {
            events(.sectionStarted(section, index: index))
            wait(Timing.sectionPrepare) { [self] in
                guard alive() else { return }
                writing = true
                events(.sectionProgress(section, fraction: 0.1))
                let ticks = Timing.writeTicks
                func tick(_ n: Int) {
                    wait(Timing.sectionWrite / Double(ticks)) { [self] in
                        guard alive() else { return }
                        if section == .secondaryIO, secondaryFailuresLeft > 0, n == ticks / 2 {
                            secondaryFailuresLeft -= 1
                            writing = false
                            units[unitIndex].facts.slots[1].fpgaVersion = 0
                            events(.finished(.failure(DemoBackend.secondaryWriteFailure)))
                            return
                        }
                        events(.sectionProgress(section, fraction: 0.1 + 0.8 * Double(n) / Double(ticks)))
                        if n < ticks {
                            tick(n + 1)
                            return
                        }
                        writing = false
                        writtenSections.append(section)
                        wait(Timing.sectionRestart) {
                            guard alive() else { return }
                            applyWrite(section)
                            events(.sectionProgress(section, fraction: 1))
                            events(.sectionVerified(section, report: report()))
                            next()
                        }
                    }
                }
                tick(1)
            }
        }

        func step(_ index: Int) {
            guard alive() else { return }
            guard index < order.count else {
                finish()
                return
            }
            let section = order[index]
            if needsWrite(section) {
                write(section, at: index) { step(index + 1) }
            } else {
                events(.sectionSkipped(section, index: index))
                wait(Timing.sectionSkip) { step(index + 1) }
            }
        }

        wait(0.3) { step(0) }
    }

    /// The failure of the fail-secondary scenario: half-way through the module write.
    public static let secondaryWriteFailure = UpdateFailure(
        section: .secondaryIO,
        whatFailed: "Writing the SecondaryIO FPGA (Module 2) stopped at block 2,669 of 5,339 because the unit did not answer a download request.",
        unitCondition: "That module's FPGA image is now incomplete, so Module 2 will not work until it is written again; the firmware, the main FPGA and Module 1 were not touched.",
        nextStep: "Restart the Symphony I/O (power off, then on) and run the update again.")
}
#endif
