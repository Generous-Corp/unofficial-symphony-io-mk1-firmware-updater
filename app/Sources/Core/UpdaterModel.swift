import Foundation

/// The states of the specification's section A.2, plus N for a build without an engine.
public enum Phase: String, Equatable, Sendable {
    case launch = "L"
    case preflight = "P"
    case detecting = "D"
    case selected = "S"
    case upToDate = "S1"
    case updateAvailable = "S2"
    case updating = "U"
    case finalCheck = "V"
    case failed = "F"
    case restart = "R"
    case exit = "X"
    case notConnected = "N"
}

public struct ButtonView: Equatable, Sendable {
    public let title: String
    public let enabled: Bool
}

public struct RowView: Equatable, Sendable {
    public let component: Component
    public let label: String
    /// Module type, modern style only.
    public let detail: String
    public let current: String
    public let updater: String
    /// "Up to date", "Update available"...; modern style only.
    public let marker: String
    /// nil until the unit has been read.
    public let decision: RowDecision?
}

/// Everything a window draws. Both styles draw from this and nothing else.
public struct ViewState: Equatable, Sendable {
    public var phase: Phase = .launch
    public var style: WindowStyle = .modern
    public var windowTitle = Wording.windowTitle
    public var titleBarNotice: String?
    public var unitTitles: [String] = []
    public var selectedUnitIndex: Int?
    public var pickerEnabled = false
    public var currentBoxTitle = ""
    public var updaterBoxTitle = ""
    public var rows: [RowView] = []
    public var notes: [String] = []
    public var progressVisible = false
    /// 0...100.
    public var progress: Double = 0
    public var percentText = ""
    public var status = ""
    public var leftButton: ButtonView?
    public var rightButton: ButtonView?
    public var alert: AlertView?

    public var pickerVisible: Bool { !unitTitles.isEmpty }
}

public final class UpdaterModel {
    public static let detectionAttempts = 6
    public static let detectionInterval = 2.0

    private let backend: UpdaterBackend?
    private let scheduler: Scheduler
    /// Multiplies the model's own waits (the demo's speed setting).
    private let pace: Double

    public var style: WindowStyle {
        didSet { if style != oldValue { publish() } }
    }

    /// Called after every change of `view`.
    public var onChange: (() -> Void)?
    /// Called once, when the app should terminate.
    public var onTerminate: (() -> Void)?

    public private(set) var view = ViewState()
    public private(set) var terminated = false

    // Semantic state; `view` is rendered from it.
    private var phase: Phase = .launch
    private var statusKey: StatusKey = .none
    private var alertKind: AlertKind?
    private var units: [UnitRef] = []
    private var selectedID: String?
    private var report: UnitReport?
    private var updateNeeded: Bool?
    private var step = 0
    private var fraction = 0.0
    private var progressVisible = false
    private var ownSoftwareStopped = false
    /// The user chose Continue on `.helperNotLoaded`; later checks do not ask again (the
    /// helper is still offered at quit).
    private var helperNotLoadedAcknowledged = false
    private var completedUpdates = 0
    private var detectionTries = 0
    private var generation = 0

    /// The Terms of Use the user must agree to first; nil: none (demo, tests of the flow).
    private let terms: TermsAgreement?

    public init(backend: UpdaterBackend?, style: WindowStyle = .modern, scheduler: Scheduler, pace: Double = 1,
                terms: TermsAgreement? = nil) {
        self.backend = backend
        self.terms = terms
        self.style = style
        self.scheduler = scheduler
        self.pace = pace
        publish()
    }

    // MARK: Inputs

    /// Asks for agreement to the Terms of Use when this version has not been agreed to; nothing
    /// is asked of the backend (no unit, no helper) until it is. Then the launch alert, or the
    /// "not connected" state when there is no engine.
    public func start() {
        if let terms, !terms.agreed {
            phase = .launch
            alertKind = .terms(version: terms.terms.version)
            publish()
            return
        }
        startAfterTerms(agreedNow: false)
    }

    /// True while the Terms of Use are waiting for "I Agree".
    public var termsPending: Bool {
        if case .terms? = alertKind { return true }
        return false
    }

    private func startAfterTerms(agreedNow: Bool) {
        if let terms {
            backend?.note(agreedNow ? "Terms of Use (version \(terms.terms.version)): agreed now"
                                    : "Terms of Use (version \(terms.terms.version)): agreed on an earlier run")
        }
        guard backend != nil else {
            phase = .notConnected
            statusKey = .notConnected
            publish()
            return
        }
        phase = .launch
        alertKind = .launch
        publish()
    }

    /// The user pressed button `index` of the alert on screen.
    public func answerAlert(_ index: Int) {
        guard let kind = alertKind, !terminated else { return }
        let first = index == 0
        alertKind = nil
        switch kind {
        case .terms:
            if first {
                terms?.record()
                startAfterTerms(agreedNow: true)
            } else {
                // Quit: nothing was started, so nothing is asked of the backend.
                phase = .exit
                publish()
                terminate()
            }
        case .launch, .apogeeSoftware:
            if first { beginPreflight() } else { exit() }
        case .ownSoftware(let maestroApp, _, _):
            // Maestro is quit by the user, then checked again; the helper is stopped by the app.
            if first { if maestroApp { beginPreflight() } else { stopOwnSoftware() } } else { exit() }
        case .notFound:
            if first { beginDetection() } else { exit() }
        case .force:
            if first { startUpdate(force: true) } else { publish() }
        case .cannotContinue:
            if first { beginPreflight() } else { exit() }
        case .restart:
            if first {
                phase = .detecting
                statusKey = .looking
                publish()
                let token = generation
                scheduler.after(UpdaterModel.detectionInterval * pace) { [weak self] in
                    guard let self, token == self.generation else { return }
                    self.beginDetection()
                }
            } else {
                exit()
            }
        case .success, .failed:
            if first { beginDetection() } else { exit() }
        case .exit:
            terminate()
        case .quitRefused:
            publish()
        case .helperNotRestarted:
            if first { startHelper(atExit: true) } else { finishExit() }
        case .helperNotLoaded:
            if first {
                startHelper(atExit: false)
            } else {
                helperNotLoadedAcknowledged = true
                beginDetection()
            }
        }
    }

    /// Left button: "Force Updates" or "Cancel".
    public func pressLeftButton() {
        guard alertKind == nil else { return }
        switch phase {
        case .upToDate:
            alertKind = .force
            publish()
        case .updateAvailable:
            exit()
        default:
            break
        }
    }

    /// Right button: "Quit" or "Update".
    public func pressRightButton() {
        guard alertKind == nil else { return }
        switch phase {
        case .upToDate, .notConnected:
            exit()
        case .updateAvailable:
            startUpdate(force: false)
        default:
            break
        }
    }

    public func selectUnit(at index: Int) {
        guard alertKind == nil, phase == .upToDate || phase == .updateAvailable, units.indices.contains(index) else { return }
        guard units[index].id != selectedID else { return }
        select(units[index])
    }

    /// Quit from the menu, Cmd-Q or the close button. Refused while an image is being written.
    public func requestQuit() {
        guard !terminated, phase != .exit else { return }
        if termsPending {
            answerAlert(1)
            return
        }
        if backend?.quitPermission == .refusedWriteInProgress {
            alertKind = .quitRefused
            publish()
            return
        }
        exit()
    }

    // MARK: Flow

    private func beginPreflight() {
        guard let backend else { return }
        phase = .preflight
        statusKey = .looking
        publish()
        generation += 1
        let token = generation
        backend.preflight { [weak self] result in
            guard let self, token == self.generation else { return }
            switch result {
            case .clear:
                self.beginDetection()
            case .apogeeSoftwareFound(let found):
                self.statusKey = .apogeeFound
                self.alertKind = .apogeeSoftware(found)
                self.publish()
            case .ownSoftwareRunning(let maestroApp, let helper):
                self.alertKind = .ownSoftware(maestroApp: maestroApp, helper: helper, simulated: backend.isSimulation)
                self.publish()
            case .cannotContinue(let failure):
                self.statusKey = .none
                self.alertKind = .cannotContinue(failure)
                self.publish()
            case .helperNotLoaded:
                if self.helperNotLoadedAcknowledged {
                    self.beginDetection()
                } else {
                    self.statusKey = .none
                    self.alertKind = .helperNotLoaded(lastTry: nil)
                    self.publish()
                }
            }
        }
    }

    /// One administrator prompt that starts the helper directly; the outcome is shown.
    private func startHelper(atExit: Bool) {
        guard let backend else { return }
        statusKey = .startingHelper
        publish()
        generation += 1
        let token = generation
        backend.startHelper { [weak self] result in
            guard let self, token == self.generation else { return }
            switch (result, atExit) {
            case (.done, true):
                self.finishExit()
            case (.done, false):
                self.beginPreflight()
            case (.notRunning(let why), true):
                self.statusKey = .none
                self.alertKind = .helperNotRestarted(why)
                self.publish()
            case (.notRunning(let why), false):
                self.statusKey = .none
                self.alertKind = .helperNotLoaded(lastTry: why)
                self.publish()
            }
        }
    }

    private func stopOwnSoftware() {
        guard let backend else { return }
        statusKey = .stoppingOwnSoftware
        publish()
        generation += 1
        let token = generation
        backend.stopOwnSoftware { [weak self] stopped in
            guard let self, token == self.generation else { return }
            if stopped {
                self.ownSoftwareStopped = true
                self.beginDetection()
            } else {
                self.exit()
            }
        }
    }

    private func beginDetection() {
        phase = .detecting
        statusKey = .looking
        alertKind = nil
        report = nil
        updateNeeded = nil
        progressVisible = false
        step = 0
        fraction = 0
        detectionTries = 0
        generation += 1
        publish()
        detectOnce(token: generation)
    }

    private func detectOnce(token: Int) {
        backend?.findUnits { [weak self] found in
            guard let self, token == self.generation else { return }
            if found.isEmpty {
                self.detectionTries += 1
                if self.detectionTries >= UpdaterModel.detectionAttempts {
                    self.units = []
                    self.statusKey = .none
                    self.alertKind = .notFound
                    self.publish()
                } else {
                    self.scheduler.after(UpdaterModel.detectionInterval * self.pace) { [weak self] in
                        guard let self, token == self.generation else { return }
                        self.detectOnce(token: token)
                    }
                }
                return
            }
            self.units = found
            let unit = found.first { $0.id == self.selectedID } ?? found[0]
            self.select(unit)
        }
    }

    private func select(_ unit: UnitRef) {
        guard let backend else { return }
        if let previous = selectedID, previous != unit.id, let old = units.first(where: { $0.id == previous }) {
            backend.setIdentify(false, unit: old)
        }
        backend.setIdentify(true, unit: unit)
        selectedID = unit.id
        report = nil
        updateNeeded = nil
        progressVisible = false
        phase = .selected
        statusKey = .reading
        publish()
        generation += 1
        let token = generation
        backend.readUnit(unit) { [weak self] result in
            guard let self, token == self.generation else { return }
            switch result {
            case .success(let report):
                self.adopt(report)
                let needed = report.anyUpdateNeeded
                self.updateNeeded = needed
                self.phase = needed ? .updateAvailable : .upToDate
                self.statusKey = needed ? .pressUpdate : .upToDate
            case .failure(let failure):
                self.phase = .restart
                self.statusKey = .none
                self.alertKind = failure.refusal.map { .cannotContinue($0) } ?? .restart
            }
            self.publish()
        }
    }

    /// Takes a fresh report; a unit that left update mode keeps its place in the list.
    private func adopt(_ newReport: UnitReport) {
        report = newReport
        if let index = units.firstIndex(where: { $0.id == newReport.unit.id }) {
            units[index] = newReport.unit
        }
    }

    private func startUpdate(force: Bool) {
        guard let backend, let unit = units.first(where: { $0.id == selectedID }) else { return }
        phase = .updating
        statusKey = .starting
        alertKind = nil
        step = 0
        fraction = 0
        progressVisible = true
        publish()
        generation += 1
        let token = generation
        // The window has said that a module write is one-way before the user confirmed (SPEC E.4).
        let acceptOneWay = report?.notes.contains(.moduleWriteIsOneWay) ?? false
        backend.startUpdate(unit: unit, force: force, acceptOneWayModuleWrites: acceptOneWay) { [weak self] event in
            guard let self, token == self.generation else { return }
            self.handle(event)
        }
    }

    private func handle(_ event: UpdateEvent) {
        switch event {
        case .sectionStarted(let section, let index):
            step = index
            fraction = 0
            var moduleType: ModuleType?
            if section == .primaryIO { moduleType = report?.row(.module1).moduleType }
            if section == .secondaryIO { moduleType = report?.row(.module2).moduleType }
            statusKey = .updating(section, moduleType: moduleType)
        case .sectionSkipped(_, let index):
            step = index
            fraction = 0
        case .sectionProgress(_, let value):
            fraction = min(max(value, 0), 1)
        case .sectionVerified(_, let newReport):
            adopt(newReport)
        case .instruction(let text):
            statusKey = .instruction(text)
        case .allSectionsDone:
            phase = .finalCheck
            statusKey = .complete
            step = UpdateProgress.stepCount - 1
            fraction = 0
        case .finished(.success(let newReport)):
            adopt(newReport)
            phase = .finalCheck
            step = UpdateProgress.stepCount - 1
            completedUpdates += 1
            // The unit's title is filled in when the alert is rendered, so that it follows the style.
            alertKind = .success(unitTitle: "", otherUnits: units.count > 1)
        case .finished(.failure(let failure)):
            phase = .failed
            alertKind = .failed(failure)
        }
        publish()
    }

    private func exit() {
        guard phase != .exit, !terminated else { return }
        generation += 1
        backend?.cancelUpdate()
        if let backend, let unit = units.first(where: { $0.id == selectedID }) {
            backend.setIdentify(false, unit: unit)
        }
        phase = .exit
        alertKind = nil
        guard let backend else {
            finishExit()
            return
        }
        // Never quits silently with the helper stopped: the restart is checked, and a helper
        // that is installed and not running is offered a direct start.
        if ownSoftwareStopped { statusKey = .restartingHelper }
        publish()
        generation += 1
        let token = generation
        backend.restoreOwnSoftware { [weak self] result in
            guard let self, token == self.generation else { return }
            self.ownSoftwareStopped = false
            switch result {
            case .done:
                self.finishExit()
            case .notRunning(let why):
                self.statusKey = .none
                self.alertKind = .helperNotRestarted(why)
                self.publish()
            }
        }
    }

    private func finishExit() {
        if completedUpdates > 0 {
            alertKind = .exit
            publish()
        } else {
            publish()
            terminate()
        }
    }

    private func terminate() {
        guard !terminated else { return }
        terminated = true
        onTerminate?()
    }

    // MARK: Rendering

    private func publish() {
        let wording = Wording(style)
        var next = ViewState()
        next.phase = phase
        next.style = style
        next.titleBarNotice = backend?.titleBarNotice
        next.unitTitles = units.map(wording.unitTitle)
        next.selectedUnitIndex = units.firstIndex { $0.id == selectedID }
        next.pickerEnabled = alertKind == nil && (phase == .upToDate || phase == .updateAvailable)
        next.currentBoxTitle = wording.currentBoxTitle
        next.updaterBoxTitle = wording.updaterBoxTitle
        next.rows = Component.allCases.map { component in
            guard let row = report?.row(component) else {
                return RowView(component: component, label: wording.rowLabel(component), detail: "",
                               current: wording.version(""), updater: wording.version(""), marker: "", decision: nil)
            }
            return RowView(component: component, label: wording.rowLabel(component), detail: wording.moduleDetail(row),
                           current: wording.version(row.current), updater: wording.version(row.updater),
                           marker: wording.marker(row), decision: row.decision)
        }
        if phase == .notConnected {
            next.notes = [wording.notConnectedNote]
        } else {
            next.notes = (report?.notes ?? []).map(wording.note)
        }
        next.progressVisible = progressVisible
        let exact = step >= UpdateProgress.stepCount - 1 ? 100 : (Double(step) + (style == .modern ? fraction : 0)) * 100 / Double(UpdateProgress.stepCount)
        next.progress = style == .classic ? Double(UpdateProgress.percent(atStep: step)) : exact
        next.percentText = progressVisible ? wording.percent(next.progress) : ""
        next.status = wording.status(statusKey)

        let buttonsLive = alertKind == nil
        switch phase {
        case .notConnected:
            next.rightButton = ButtonView(title: "Quit", enabled: buttonsLive)
        case .upToDate, .updateAvailable:
            let needed = phase == .updateAvailable
            next.leftButton = ButtonView(title: wording.leftButton(updateNeeded: needed), enabled: buttonsLive)
            next.rightButton = ButtonView(title: wording.rightButton(updateNeeded: needed), enabled: buttonsLive)
        case .updating, .finalCheck, .failed, .exit:
            if let needed = updateNeeded {
                next.leftButton = ButtonView(title: wording.leftButton(updateNeeded: needed), enabled: false)
                next.rightButton = ButtonView(title: wording.rightButton(updateNeeded: needed), enabled: false)
            }
        case .launch, .preflight, .detecting, .selected, .restart:
            break
        }

        if var kind = alertKind {
            if case .success(_, let otherUnits) = kind {
                let title = units.first { $0.id == selectedID }.map(wording.unitTitle) ?? "The unit"
                kind = .success(unitTitle: title, otherUnits: otherUnits)
            }
            next.alert = wording.alert(kind)
        }
        let changed = next != view
        view = next
        if changed { onChange?() }
    }
}
