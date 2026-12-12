import Foundation

// The window's backend on the flashing engine (engine/, through engine/app_facade.h).
//
// Every engine flow blocks for seconds to minutes; flows run one at a time on one serial
// background queue and their results and events are delivered on the main thread. The engine
// keeps all of its guards: this class decides nothing about what is sent to a unit.
//
// - Discovery (findUnits) and preflight run the engine's `observe`, which sends nothing.
// - readUnit runs `plan` (SPEC B.2 reads, no write); the rows are the engine's own decision.
// - startUpdate runs `update` with the user's confirmation and, when the window showed that a
//   module write is one-way, with module writes accepted (otherwise the engine refuses them).
// - The identify light is not driven separately: a separate identify request would be one the
//   engine's flows do not send (the reads of `plan` turn it on and off themselves).
// - Quit is refused while an image is being written (SPEC D17: from block 0 to the end of the end
//   sequence) and the Mac is kept awake for every flow that sends requests.

/// Where engine work runs and how results reach the main thread.
public protocol EngineExecutor: AnyObject {
    /// Runs blocking engine work, one item at a time, in order.
    func background(_ body: @escaping () -> Void)
    /// Runs on the main thread, in order.
    func main(_ body: @escaping () -> Void)
}

public final class DispatchEngineExecutor: EngineExecutor {
    private let queue = DispatchQueue(label: "SymphonyFirmwareUpdater.engine", qos: .userInitiated)
    public init() {}
    public func background(_ body: @escaping () -> Void) { queue.async(execute: body) }
    public func main(_ body: @escaping () -> Void) { DispatchQueue.main.async(execute: body) }
}

/// Runs everything at once on the calling thread (tests).
public final class InlineEngineExecutor: EngineExecutor {
    public init() {}
    public func background(_ body: @escaping () -> Void) { body() }
    public func main(_ body: @escaping () -> Void) { body() }
}

/// The C callbacks' context. Lives as long as the backend.
final class EngineCallbackBox {
    var logLine: (String) -> Void = { _ in }
    var event: (String) -> Void = { _ in }
    var progress: (UInt32, UInt32) -> Void = { _, _ in }
    var keepAwake: (Bool) -> String? = { _ in nil }

    func callbacks() -> symfw_callbacks {
        var cb = symfw_callbacks()
        cb.ctx = Unmanaged.passUnretained(self).toOpaque()
        cb.log_line = { ctx, line in
            guard let ctx, let line else { return }
            Unmanaged<EngineCallbackBox>.fromOpaque(ctx).takeUnretainedValue().logLine(String(cString: line))
        }
        cb.event = { ctx, json in
            guard let ctx, let json else { return }
            Unmanaged<EngineCallbackBox>.fromOpaque(ctx).takeUnretainedValue().event(String(cString: json))
        }
        cb.download_progress = { ctx, block, blocks in
            guard let ctx else { return }
            Unmanaged<EngineCallbackBox>.fromOpaque(ctx).takeUnretainedValue().progress(UInt32(block), UInt32(blocks))
        }
        cb.keep_awake = { ctx, on, reason, size in
            guard let ctx else { return 1 }
            guard let problem = Unmanaged<EngineCallbackBox>.fromOpaque(ctx).takeUnretainedValue().keepAwake(on != 0) else { return 0 }
            if let reason, size > 0 {
                let bytes = Array(problem.utf8.prefix(Int(size) - 1))
                for (i, b) in bytes.enumerated() { reason[i] = CChar(bitPattern: b) }
                reason[bytes.count] = 0
            }
            return 1
        }
        return cb
    }
}

/// Makes the engine session; called once, on the background queue. Returns the session or the reason.
public typealias EngineSessionFactory = (_ callbacks: symfw_callbacks) -> Result<OpaquePointer, EngineSessionError>

public struct EngineSessionError: Error, Equatable {
    public let message: String
    public init(_ message: String) { self.message = message }
}

public final class EngineBackend: UpdaterBackend {
    private let executor: EngineExecutor
    private let makeSession: EngineSessionFactory
    private let ownSoftware: OwnSoftwareControl
    private let keepAwake: KeepAwake
    private let box = EngineCallbackBox()

    // Background queue only.
    private var session: OpaquePointer?
    private var sessionError: String?
    // Event tracking of the running update (background queue only).
    private var flowEvents: ((EngineEvent) -> Void)?
    private var flowProgress: ((UInt32, UInt32) -> Void)?

    // Shared between the engine's thread and the main thread.
    private let lock = NSLock()
    private var writeWindowOpen = false
    private var flowRunning = false
    /// From the moment Update is pressed until its result is delivered: Quit is refused for the
    /// whole update, not only inside a write, so that a quit can never land between the engine's
    /// last check and block 0, and the unit is never left in update mode without a message.
    private var updateRunning = false
    private var pendingLog: [String] = []
    private var logFlushScheduled = false

    // Main thread only.
    private var units: [UnitRef] = []
    private var helperStopped = false
    private var runToken = 0
    private var report: [String: UnitReport] = [:]

    public var logHandler: (([String]) -> Void)?
    /// The most recent log lines (at most `logLimit`), for a window opened later.
    public private(set) var recentLog: [String] = []
    public let logLimit = 5000

    public init(executor: EngineExecutor, ownSoftware: OwnSoftwareControl, keepAwake: KeepAwake,
                makeSession: @escaping EngineSessionFactory) {
        self.executor = executor
        self.ownSoftware = ownSoftware
        self.keepAwake = keepAwake
        self.makeSession = makeSession
        box.logLine = { [weak self] line in self?.appendLog(line) }
        box.event = { [weak self] json in
            guard let self, let event = EngineEvent.decode(json) else { return }
            if case .writeWindow(let inside) = event {
                // Takes effect at once, on the engine's thread: Quit is refused from this moment.
                self.lock.lock()
                self.writeWindowOpen = inside
                self.lock.unlock()
            }
            self.flowEvents?(event)
        }
        box.progress = { [weak self] block, blocks in self?.flowProgress?(block, blocks) }
        box.keepAwake = { [weak self] on in
            guard let self else { return "the updater is closing" }
            return self.keepAwake.hold(on)
        }
    }

    deinit {
        if let session { symfw_session_free(session) }
    }

    public static var engineVersion: String { String(cString: symfw_engine_version()) }

    /// The log file of this session, once the session exists.
    public var logPath: String? {
        guard let session else { return nil }
        return String(cString: symfw_session_log_path(session))
    }

    // MARK: Plumbing

    /// Runs `body` with the session on the background queue; `done` gets its JSON on the main thread.
    private func run(_ flow: String, onEvent: ((EngineEvent) -> Void)? = nil, onProgress: ((UInt32, UInt32) -> Void)? = nil,
                     _ body: @escaping (OpaquePointer) -> UnsafeMutablePointer<CChar>?,
                     done: @escaping (EngineResult) -> Void) {
        executor.background { [self] in
            flowEvents = onEvent
            flowProgress = onProgress
            defer {
                flowEvents = nil
                flowProgress = nil
            }
            if session == nil && sessionError == nil {
                switch makeSession(box.callbacks()) {
                case .success(let s):
                    session = s
                    // App lines from before the session existed go into its file (already shown).
                    for text in unwrittenNotes { symfw_session_note(s, text, 0) }
                    unwrittenNotes.removeAll()
                case .failure(let e): sessionError = e.message
                }
            }
            var result: EngineResult?
            if let session {
                lock.lock(); flowRunning = true; lock.unlock()
                let text = body(session)
                lock.lock(); flowRunning = false; writeWindowOpen = false; lock.unlock()
                if let text {
                    result = EngineResult.decode(String(cString: text))
                    symfw_string_free(text)
                }
            }
            let final = result ?? EngineBackend.failedResult(flow, sessionError ?? "The engine returned no result.")
            executor.main { done(final) }
        }
    }

    static func failedResult(_ flow: String, _ what: String) -> EngineResult {
        let reads = EngineReads(have: false, pid: 0, xmos: [0, 0, 0], mainFpga: 0, boardType: [0, 0], statusRead: [false, false],
                                status: [0, 0], revRead: [false, false], hwRev: [0, 0], moduleRead: [false, false],
                                moduleFpga: [0, 0], imageIdRead: false, imageId: 0, text: "")
        let decision = EngineDecision(canReport: false, safe: false, safeReason: "", xmos: "no", xmosReason: "", xmosImage: nil,
                                      mainImage: nil, main: "no", mainReason: "", module: [])
        return EngineResult(flow: flow, ok: false, summary: "",
                            log: "", stop: EngineStop(where: "refusal", what: what, condition: "Nothing was sent to the unit.",
                                                      next: "Quit the updater and open it again."),
                            devices: [], holders: [], findings: [], before: reads, after: reads, decision: decision,
                            haveAfterDecision: false, afterDecision: decision, sections: [], fullyVerified: false)
    }

    /// Confined to the engine's queue: app lines from before the session existed.
    private var unwrittenNotes: [String] = []

    /// An app line ("N t=... app: <text>") in the session log and the Log window. On the
    /// engine's queue, so it is written in order with the flows' own lines.
    public func note(_ text: String) {
        executor.background { [self] in
            if let session {
                symfw_session_note(session, text, 1)
            } else {
                unwrittenNotes.append(text)
                appendLog("N app: \(text)")
            }
        }
    }

    private func appendLog(_ line: String) {
        lock.lock()
        pendingLog.append(line)
        let schedule = !logFlushScheduled
        logFlushScheduled = true
        lock.unlock()
        if schedule { executor.main { [weak self] in self?.flushLog() } }
    }

    private func flushLog() {
        lock.lock()
        let lines = pendingLog
        pendingLog.removeAll(keepingCapacity: true)
        logFlushScheduled = false
        lock.unlock()
        guard !lines.isEmpty else { return }
        recentLog.append(contentsOf: lines)
        if recentLog.count > logLimit { recentLog.removeFirst(recentLog.count - logLimit) }
        logHandler?(lines)
    }

    // MARK: UpdaterBackend

    public var titleBarNotice: String? { nil }
    public var isSimulation: Bool { false }

    public func preflight(_ completion: @escaping (PreflightResult) -> Void) {
        run("observe", { symfw_observe($0) }) { [self] result in
            guard result.ok else {
                completion(.cannotContinue(EngineBackend.failure(result)))
                return
            }
            let own = ownSoftware.state()
            completion(EngineBackend.classify(holders: result.holders, own: own))
        }
    }

    /// Apogee's software (and anything else the engine finds that can hold the unit) is only
    /// reported; this project's Maestro is recognised by its bundle id and the helper by its name.
    static func classify(holders: [EngineHolder], own: OwnSoftwareState) -> PreflightResult {
        var others: [String] = []
        for holder in holders {
            if let name = EngineReport.maestroProcessName(holder) {
                if name == MaestroHelper.process { continue }
                if MaestroHelper.appProcesses.contains(name) && own.maestroApp && own.otherMaestroApps.isEmpty { continue }
            }
            others.append(EngineReport.describe(holder))
        }
        others.append(contentsOf: own.otherMaestroApps.map { "the app \($0)" })
        var unique: [String] = []
        for item in others where !unique.contains(item) { unique.append(item) }
        if !unique.isEmpty { return .apogeeSoftwareFound(unique) }
        if own.maestroApp || own.helper { return .ownSoftwareRunning(maestroApp: own.maestroApp, helper: own.helper) }
        if own.helperStoppedOutside { return .helperNotLoaded }
        return .clear
    }

    public func stopOwnSoftware(_ completion: @escaping (Bool) -> Void) {
        let state = ownSoftware.state()
        guard !state.maestroApp else {
            // Maestro is quit by the user; the model asks again.
            completion(false)
            return
        }
        guard state.helper else {
            completion(true)
            return
        }
        switch ownSoftware.stopHelper() {
        case .stopped:
            helperStopped = true
            note("the Maestro USB helper (\(MaestroHelper.label)) was stopped; it is started again when the updater quits")
            executor.background { [self] in
                let gone = ownSoftware.waitForHelper(running: false, timeout: 10)
                executor.main { [self] in
                    if !gone { note("the Maestro USB helper's process is still running 10 s after it was stopped") }
                    completion(gone)
                }
            }
        case .notLoaded:
            note("the Maestro USB helper's job was not loaded when the administrator prompt ran; nothing was stopped")
            completion(true)
        case .declined:
            note("the administrator prompt was declined; the Maestro USB helper was not stopped")
            completion(false)
        case .failed(let why):
            note("the Maestro USB helper could not be stopped: \(why)")
            completion(false)
        }
    }

    public func restoreOwnSoftware(_ completion: @escaping (HelperRestore) -> Void) {
        guard helperStopped else {
            // Not stopped by this run: still never quit silently while it is installed and not
            // running (an earlier run's restart may have failed).
            let own = ownSoftware.state()
            if own.helperStoppedOutside {
                note("the Maestro USB helper is installed (\(MaestroHelper.plist)) but its job is not loaded")
                completion(.notRunning(Wording.helperFoundStoppedDetail))
            } else {
                completion(.done)
            }
            return
        }
        note("asking the watcher to start the Maestro USB helper again")
        // On the engine's serial queue, so it runs after any flow still talking to the unit
        // (Quit while the versions are being read): the helper and the engine never talk to
        // the unit at once.
        executor.background { [self] in
            ownSoftware.requestHelperRestart()
            let loaded = ownSoftware.waitForHelper(running: true, timeout: MaestroHelper.restartWait)
            let tail = loaded ? [] : ownSoftware.helperLogTail()
            executor.main { [self] in
                helperStopped = false
                if loaded {
                    note("the Maestro USB helper's job is loaded again")
                    completion(.done)
                    return
                }
                note("the Maestro USB helper's job is not loaded \(Int(MaestroHelper.restartWait)) s after the restart was asked for; the last lines of \(MaestroHelper.rootLog):")
                for line in tail { note("helper.log: \(line)") }
                completion(.notRunning(Wording.helperNotRestartedDetail))
            }
        }
    }

    public func startHelper(_ completion: @escaping (HelperRestore) -> Void) {
        note("starting the Maestro USB helper directly (administrator prompt)")
        switch ownSoftware.startHelper() {
        case .declined:
            note("the administrator prompt was declined; the Maestro USB helper was not started")
            completion(.notRunning("The administrator prompt was cancelled, so the helper was not started."))
        case .failed(let why):
            note("the Maestro USB helper could not be started: \(why)")
            completion(.notRunning("The start could not be run: \(why)"))
        case .ran(let output):
            for line in output.split(whereSeparator: \.isNewline) { note("helper-control: \(line)") }
            if ownSoftware.state().helperLoaded {
                helperStopped = false
                note("the Maestro USB helper's job is loaded")
                completion(.done)
                return
            }
            note("the Maestro USB helper's job is still not loaded")
            let last = output.split(whereSeparator: \.isNewline).last(where: { $0.contains("-> exit") }).map(String.init)
            completion(.notRunning("The administrator prompt ran, but the helper is still not running."
                + (last.map { " launchctl reported: \($0)." } ?? "")))
        }
    }

    public func findUnits(_ completion: @escaping ([UnitRef]) -> Void) {
        run("observe", { symfw_observe($0) }) { [self] result in
            let devices = result.devices.sorted { $0.location < $1.location }
            units = devices.enumerated().map { index, d in
                UnitRef(id: EngineReport.unitID(location: d.location), ordinal: index + 1, mode: EngineReport.mode(pid: d.pid, vid: d.vid))
            }
            completion(units)
        }
    }

    public func setIdentify(_ on: Bool, unit: UnitRef) {
        // Not sent on its own: see the comment at the top of this file.
    }

    public func readUnit(_ unit: UnitRef, _ completion: @escaping (Result<UnitReport, ReadFailure>) -> Void) {
        let location = EngineReport.location(of: unit)
        run("plan", { symfw_plan($0, location, 0) }) { [self] result in
            guard result.ok else {
                // A refusal (hub, speed, other software, an unknown update-mode device) or a unit
                // that is gone is shown with the engine's three sentences; anything else that
                // stopped the reads asks for a restart of the unit, as the original does.
                let refused = ["refusal", "discovery", "update-device-unknown"].contains(result.stop.where)
                completion(.failure(ReadFailure(detail: result.stop.text, refusal: refused ? EngineBackend.failure(result) : nil)))
                return
            }
            var ref = unit
            if let d = result.devices.first(where: { $0.location == location }) {
                ref = UnitRef(id: unit.id, ordinal: unit.ordinal, mode: EngineReport.mode(pid: d.pid, vid: d.vid))
            }
            let made = EngineReport.make(unit: ref, reads: result.before, decision: result.decision)
            report[unit.id] = made
            completion(.success(made))
        }
    }

    public var quitPermission: QuitPermission {
        lock.lock()
        defer { lock.unlock() }
        return writeWindowOpen || updateRunning ? .refusedWriteInProgress : .allowed
    }

    public func cancelUpdate() {
        // The engine cannot be stopped between two requests; no further events are delivered.
        runToken += 1
    }

    public func startUpdate(unit: UnitRef, force: Bool, acceptOneWayModuleWrites: Bool, events: @escaping (UpdateEvent) -> Void) {
        lock.lock(); updateRunning = true; lock.unlock()
        runToken += 1
        let token = runToken
        let location = EngineReport.location(of: unit)
        let executor = self.executor
        let deliver: (UpdateEvent) -> Void = { [weak self] event in
            executor.main {
                guard let self, token == self.runToken else { return }
                events(event)
            }
        }
        // Background queue only, from here to the end of the flow.
        var current: UpdateSection?
        var step = -1
        var lastPercent = -1
        var lastReport = report[unit.id]
        let onEvent: (EngineEvent) -> Void = { event in
            switch event {
            case .status(_, let text):
                if text == "Update Complete!!" {
                    current = nil
                    deliver(.allSectionsDone)
                } else if let section = EngineBackend.section(forStatus: text) {
                    current = section
                    step += 1
                    lastPercent = -1
                }
            case .sectionWrite:
                if let current { deliver(.sectionStarted(current, index: max(step, 0))) }
            case .sectionDone(let section, let reads, let decision):
                guard let current else { return }
                if section.outcome == "skipped" {
                    deliver(.sectionSkipped(current, index: max(step, 0)))
                } else {
                    deliver(.sectionProgress(current, fraction: 1))
                    let made = EngineReport.make(unit: unit, reads: reads, decision: decision)
                    lastReport = made
                    deliver(.sectionVerified(current, report: made))
                }
            case .tell(let text):
                deliver(.instruction(text))
            case .writeWindow:
                break
            }
        }
        let onProgress: (UInt32, UInt32) -> Void = { block, blocks in
            guard let current, blocks > 0 else { return }
            // Erase and download are most of a section; the restart and the reads take the rest.
            let fraction = 0.05 + 0.85 * Double(block) / Double(blocks)
            let percent = Int(fraction * 100)
            guard percent != lastPercent else { return }
            lastPercent = percent
            deliver(.sectionProgress(current, fraction: fraction))
        }
        let flags = symfw_update_flags(confirm_update: 1, accept_one_way_write: acceptOneWayModuleWrites ? 1 : 0)
        run(force ? "force-update" : "update", onEvent: onEvent, onProgress: onProgress,
            { symfw_update($0, location, force ? 1 : 0, flags) }) { [weak self] result in
            guard let self else { return }
            self.lock.lock(); self.updateRunning = false; self.lock.unlock()
            guard token == self.runToken else { return }
            if result.ok {
                let final = result.after.have ? EngineReport.make(unit: unit, reads: result.after, decision: result.afterDecision)
                    : lastReport ?? EngineReport.make(unit: unit, reads: result.after, decision: result.afterDecision)
                self.report[unit.id] = final
                events(.finished(.success(final)))
            } else {
                events(.finished(.failure(EngineBackend.failure(result, section: current))))
            }
        }
    }

    static func failure(_ result: EngineResult, section: UpdateSection? = nil) -> UpdateFailure {
        UpdateFailure(section: section, whatFailed: result.stop.what, unitCondition: result.stop.condition, nextStep: result.stop.next)
    }

    /// The section named by a status line of SPEC A.5.
    static func section(forStatus text: String) -> UpdateSection? {
        switch text {
        case "Updating HD...": return .hd
        case "Updating Standalone...": return .standalone
        case "Updating USB Audio...": return .usbAudio
        case "Updating Ethernet...": return .ethernet
        case "Updating Symphony...": return .symphony
        case "Updating Main FPGA...": return .mainFPGA
        case "Updating PrimaryIO FPGA...": return .primaryIO
        case "Updating SecondaryIO FPGA...": return .secondaryIO
        default: return nil
        }
    }
}
