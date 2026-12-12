import Foundation

// The window talks only to `UpdaterBackend`. `DemoBackend` (demo build only) scripts it;
// `EngineBackend` (Sources/Engine) runs the flashing engine behind the same protocol.
//
// Every completion and event handler is called on the main thread.

// MARK: Units

/// The image a unit is running. `update` is the bootloader (factory image).
public enum UnitMode: String, Equatable, Sendable {
    case symphony, standalone, proToolsHD, usbAudio, update
}

/// One connected unit. `id` is stable for a unit while it stays connected (the engine keys it
/// by USB location); `ordinal` is the number shown to the user, counted from 1.
public struct UnitRef: Equatable, Hashable, Sendable {
    public let id: String
    public let ordinal: Int
    public let mode: UnitMode

    public init(id: String, ordinal: Int, mode: UnitMode) {
        self.id = id
        self.ordinal = ordinal
        self.mode = mode
    }
}

// MARK: Modules

/// Board type of an I/O module slot, with the values the unit reports.
public enum ModuleType: Int, Equatable, Sendable {
    case none = 0, micPre8 = 1, analogAES = 2, optical = 3, ad16 = 4, da16 = 5, adda16 = 6, twoBySix = 7

    /// True for the types that carry an FPGA image this updater can write.
    public var hasImage: Bool { rawValue >= 2 && rawValue <= 7 }

    public var displayName: String {
        switch self {
        case .none: return "Empty"
        case .micPre8: return "Mic Pre 8"
        case .analogAES: return "8x8 AES/Optical"
        case .optical: return "8x8 Optical"
        case .ad16: return "AD16"
        case .da16: return "DA16"
        case .adda16: return "16x16"
        case .twoBySix: return "2x6"
        }
    }
}

// MARK: Version snapshot

/// The four rows of both version boxes.
public enum Component: Int, CaseIterable, Equatable, Sendable {
    case firmware, mainFPGA, module1, module2
}

public enum RowDecision: Equatable, Sendable {
    /// The unit already has the version this updater would write.
    case upToDate
    /// The version differs (equality only, never "older than") and Update will write it.
    case needsUpdate
    /// Cannot be decided yet; it is decided after an earlier section has been written.
    case decidedLater
    /// Nothing to write: empty slot, or a module type without an image.
    case notApplicable
}

public struct VersionRow: Equatable, Sendable {
    public let component: Component
    /// Version in the unit, formatted as the original shows it: "1.6.48", "73", "33b", "TBD", "NA".
    public let current: String
    /// Version this updater would write, same formatting.
    public let updater: String
    public let decision: RowDecision
    /// Module rows only.
    public let moduleType: ModuleType?

    public init(component: Component, current: String, updater: String, decision: RowDecision, moduleType: ModuleType? = nil) {
        self.component = component
        self.current = current
        self.updater = updater
        self.decision = decision
        self.moduleType = moduleType
    }
}

/// Something the user is told before pressing Update.
public enum UnitNote: Equatable, Sendable {
    /// A module has 512-byte-page memory, so the Safe image set is used for the whole unit.
    /// `slots` are the module numbers (1 or 2) concerned.
    case safeImages(slots: [Int])
    /// A module FPGA will be written; the previous image cannot be put back.
    case moduleWriteIsOneWay
}

public struct UnitReport: Equatable, Sendable {
    public let unit: UnitRef
    /// Always four rows, in `Component` order.
    public let rows: [VersionRow]
    public let notes: [UnitNote]

    public init(unit: UnitRef, rows: [VersionRow], notes: [UnitNote] = []) {
        self.unit = unit
        self.rows = rows
        self.notes = notes
    }

    public func row(_ component: Component) -> VersionRow { rows[component.rawValue] }

    /// True when Update has something to do. "Decided later" counts, as in the original.
    public var anyUpdateNeeded: Bool {
        rows.contains { $0.decision == .needsUpdate || $0.decision == .decidedLater }
    }
}

// MARK: Sections

/// The eight images of an update, in no particular order here; see `order(for:)`.
public enum UpdateSection: String, CaseIterable, Equatable, Sendable {
    case hd, standalone, usbAudio, ethernet, symphony, mainFPGA, primaryIO, secondaryIO

    public var isFirmware: Bool {
        switch self {
        case .hd, .standalone, .usbAudio, .ethernet, .symphony: return true
        default: return false
        }
    }

    /// Order of the eight sections for a unit in `mode`. The image of the mode the unit is in
    /// goes last among the firmware images; "complete" is the ninth step.
    public static func order(for mode: UnitMode) -> [UpdateSection] {
        let firmware: [UpdateSection]
        switch mode {
        case .symphony, .update: firmware = [.hd, .standalone, .usbAudio, .ethernet, .symphony]
        case .standalone: firmware = [.symphony, .hd, .usbAudio, .ethernet, .standalone]
        case .proToolsHD: firmware = [.symphony, .standalone, .usbAudio, .ethernet, .hd]
        case .usbAudio: firmware = [.symphony, .hd, .standalone, .ethernet, .usbAudio]
        }
        return firmware + [.mainFPGA, .primaryIO, .secondaryIO]
    }
}

public enum UpdateProgress {
    /// Sections plus the final "complete" step.
    public static let stepCount = 9
    /// Percent shown when step `index` (0...8) begins: 0, 11, 22, 33, 44, 55, 66, 77, 100.
    public static func percent(atStep index: Int) -> Int {
        index >= stepCount - 1 ? 100 : index * 100 / stepCount
    }
}

// MARK: Update run

/// Why an update stopped. Three sentences, as the specification's section E.6 requires.
public struct UpdateFailure: Error, Equatable, Sendable {
    /// The section that was running; nil when the final check failed.
    public let section: UpdateSection?
    /// What was being done and which request failed.
    public let whatFailed: String
    /// The condition the unit is in now.
    public let unitCondition: String
    /// What to do next.
    public let nextStep: String

    public init(section: UpdateSection?, whatFailed: String, unitCondition: String, nextStep: String) {
        self.section = section
        self.whatFailed = whatFailed
        self.unitCondition = unitCondition
        self.nextStep = nextStep
    }

    public var sentences: [String] { [whatFailed, unitCondition, nextStep] }
    public var message: String { sentences.joined(separator: " ") }
}

public enum UpdateEvent: Equatable, Sendable {
    /// Step `index` (0...7) begins and its image will be written.
    case sectionStarted(UpdateSection, index: Int)
    /// Step `index` needs no write.
    case sectionSkipped(UpdateSection, index: Int)
    /// Fraction 0...1 of the running section.
    case sectionProgress(UpdateSection, fraction: Double)
    /// The section was written and its version read back; `report` is the unit as it reads now.
    case sectionVerified(UpdateSection, report: UnitReport)
    /// All sections are done; the final check of the whole unit follows.
    case allSectionsDone
    /// The person at the unit has to do something (for example switch the unit off and on).
    case instruction(String)
    /// Always the last event. Success carries the unit as it reads after the final check.
    case finished(Result<UnitReport, UpdateFailure>)
}

/// A version or type read failed; the unit has to be restarted before anything else.
public struct ReadFailure: Error, Equatable, Sendable {
    public let detail: String
    /// Set when the unit was not read because of a refusal (connected through a hub, other
    /// software, ...): the three sentences are shown instead of asking for a restart.
    public let refusal: UpdateFailure?
    public init(detail: String, refusal: UpdateFailure? = nil) {
        self.detail = detail
        self.refusal = refusal
    }
}

// MARK: Other software

public enum PreflightResult: Equatable, Sendable {
    /// Nothing else can hold the unit.
    case clear
    /// Apogee's software is present and able to hold the unit. This app reports it and never
    /// stops, unloads or changes it. `found` names what was found, for the user.
    case apogeeSoftwareFound([String])
    /// This project's Maestro app and/or its USB helper are running. The user is asked to quit
    /// Maestro; the app stops the helper (one administrator prompt) and starts it again at exit.
    case ownSoftwareRunning(maestroApp: Bool, helper: Bool)
    /// The check itself could not be made (the engine could not be started).
    case cannotContinue(UpdateFailure)
    /// Nothing holds the unit, but this project's Maestro USB helper is installed and not
    /// running (an earlier run did not start it again, or it was stopped by hand). The user is
    /// told and offered to start it.
    case helperNotLoaded
}

/// Whether the Maestro USB helper is running after the updater asked for it.
public enum HelperRestore: Equatable, Sendable {
    /// Running, or not installed, or never stopped.
    case done
    /// Installed and not running. The text says what happened, for the user.
    case notRunning(String)
}

public enum QuitPermission: Equatable, Sendable {
    case allowed
    /// An image is being written to the unit; quitting now could leave it incomplete.
    case refusedWriteInProgress
}

// MARK: The protocol

public protocol UpdaterBackend: AnyObject {
    /// Shown in the title bar when not nil, e.g. "DEMO - no unit is being touched".
    var titleBarNotice: String? { get }

    /// True when nothing real happens (no unit, no other software is touched).
    var isSimulation: Bool { get }

    /// A line for the session log (the user agreed to the Terms of Use, ...). Touches no unit.
    func note(_ text: String)

    /// Looks for other software that can hold the unit. Sends nothing to any unit.
    func preflight(_ completion: @escaping (PreflightResult) -> Void)

    /// Stops Maestro's USB helper (Maestro itself has been quit by the user). `false` when the
    /// user declined or it failed.
    func stopOwnSoftware(_ completion: @escaping (Bool) -> Void)

    /// Starts the USB helper again if `stopOwnSoftware` stopped it (no prompt: the root watcher
    /// does it), after any flow that is still talking to the unit, then checks that its job is
    /// loaded. Also reports a helper that is installed and was found not running. Safe to call
    /// at any time.
    func restoreOwnSoftware(_ completion: @escaping (HelperRestore) -> Void)

    /// Starts the USB helper directly, with one administrator prompt, and reports the outcome.
    func startHelper(_ completion: @escaping (HelperRestore) -> Void)

    /// One discovery pass. An empty list means no unit was found this time.
    func findUnits(_ completion: @escaping ([UnitRef]) -> Void)

    /// Front-panel identify light of a unit in app mode. Ignored for a unit in update mode.
    func setIdentify(_ on: Bool, unit: UnitRef)

    /// Reads the versions of one unit and decides each row.
    func readUnit(_ unit: UnitRef, _ completion: @escaping (Result<UnitReport, ReadFailure>) -> Void)

    /// Runs the update of one unit. `force` is the confirmed "Force Updates".
    /// `acceptOneWayModuleWrites` is true when the window showed, before the user confirmed, that a
    /// module write is one-way (`UnitNote.moduleWriteIsOneWay`); without it a module write is refused.
    /// Events arrive in order and end with exactly one `.finished`.
    func startUpdate(unit: UnitRef, force: Bool, acceptOneWayModuleWrites: Bool, events: @escaping (UpdateEvent) -> Void)

    /// Receives the engine's log lines as they are written, in order, in batches. Set by the app.
    var logHandler: (([String]) -> Void)? { get set }

    /// Whether the app may quit right now.
    var quitPermission: QuitPermission { get }

    /// Stops a running update between writes. Only called when `quitPermission` is `.allowed`;
    /// no further events are delivered afterwards.
    func cancelUpdate()
}

// MARK: Time

public protocol Cancellable: AnyObject {
    func cancel()
}

/// Delayed work on the main thread. The app uses the main queue; tests and the snapshot mode
/// use a manual clock so that every state is reached deterministically.
public protocol Scheduler: AnyObject {
    @discardableResult
    func after(_ seconds: Double, _ work: @escaping () -> Void) -> Cancellable
}

public final class MainQueueScheduler: Scheduler {
    private final class Item: Cancellable {
        var work: DispatchWorkItem?
        func cancel() { work?.cancel(); work = nil }
    }

    public init() {}

    @discardableResult
    public func after(_ seconds: Double, _ work: @escaping () -> Void) -> Cancellable {
        let item = Item()
        let workItem = DispatchWorkItem(block: work)
        item.work = workItem
        DispatchQueue.main.asyncAfter(deadline: .now() + max(0, seconds), execute: workItem)
        return item
    }
}

/// A clock that only moves when told to.
public final class ManualScheduler: Scheduler {
    private final class Item: Cancellable {
        let due: Double
        let order: Int
        var work: (() -> Void)?
        init(due: Double, order: Int, work: @escaping () -> Void) {
            self.due = due
            self.order = order
            self.work = work
        }
        func cancel() { work = nil }
    }

    public private(set) var now: Double = 0
    private var items: [Item] = []
    private var counter = 0

    public init() {}

    @discardableResult
    public func after(_ seconds: Double, _ work: @escaping () -> Void) -> Cancellable {
        counter += 1
        let item = Item(due: now + max(0, seconds), order: counter, work: work)
        items.append(item)
        return item
    }

    public var hasPendingWork: Bool { items.contains { $0.work != nil } }

    private func popNext(notAfter limit: Double) -> Item? {
        items.removeAll { $0.work == nil }
        guard let next = items.min(by: { ($0.due, $0.order) < ($1.due, $1.order) }), next.due <= limit else { return nil }
        items.removeAll { $0 === next }
        return next
    }

    /// Runs everything due within the next `seconds`, in order, and moves the clock there.
    public func advance(by seconds: Double) {
        let target = now + seconds
        while let item = popNext(notAfter: target) {
            now = max(now, item.due)
            let work = item.work
            item.work = nil
            work?()
        }
        now = target
    }

    /// Runs pending work one item at a time until `condition` holds or nothing is left.
    /// Returns whether the condition holds.
    @discardableResult
    public func run(until condition: () -> Bool, limit: Int = 100_000) -> Bool {
        var steps = 0
        while !condition(), steps < limit, let item = popNext(notAfter: .infinity) {
            now = max(now, item.due)
            let work = item.work
            item.work = nil
            work?()
            steps += 1
        }
        return condition()
    }

    /// Runs until nothing is scheduled.
    public func runUntilIdle(limit: Int = 100_000) {
        run(until: { false }, limit: limit)
    }
}
