import Foundation

// End-to-end tests of EngineBackend: the window's model, the backend and the real engine
// (engine/, through engine/app_facade.h), against the engine's SIMULATED unit (sim/). This
// binary links engine/real_transport_absent.cpp and no IOKit (tests.sh checks), so it cannot
// reach a USB device. The administrator step and the power assertion are replaced by recorders.
//
//   updater-engine-tests <firmware-dir> <work-dir>

// MARK: Harness

var checks = 0
var failures = 0
var testsRun = 0
var failedTests: [String] = []
var currentTest = ""
var currentTestFailed = false

func check(_ condition: @autoclosure () -> Bool, _ message: @autoclosure () -> String = "", line: Int = #line) {
    checks += 1
    if !condition() {
        failures += 1
        currentTestFailed = true
        print("  FAIL \(currentTest) (line \(line)): \(message())")
    }
}

func equal<T: Equatable>(_ actual: T, _ expected: T, _ what: String = "", line: Int = #line) {
    check(actual == expected, "\(what.isEmpty ? "" : what + ": ")got \(actual), expected \(expected)", line: line)
}

func test(_ name: String, _ body: () -> Void) {
    currentTest = name
    currentTestFailed = false
    testsRun += 1
    body()
    print("\(currentTestFailed ? "FAIL" : "ok  ") \(name)")
    if currentTestFailed { failedTests.append(name) }
}

guard CommandLine.arguments.count == 3 else {
    print("usage: updater-engine-tests <firmware-dir> <work-dir>")
    exit(2)
}
let firmwareDir = CommandLine.arguments[1]
let workDir = CommandLine.arguments[2]
try? FileManager.default.createDirectory(atPath: workDir, withIntermediateDirectories: true)
check(symfw_real_transport_linked() == 0, "this test binary must not contain the real transport")

// MARK: Recorders for the privileged parts

final class MockOwnSoftware: OwnSoftwareControl {
    var current: OwnSoftwareState
    /// What happened, in order: "state", "administrator prompt: stop helper", "restart helper".
    private(set) var calls: [String] = []
    var stopResult: OwnSoftwareStopResult = .stopped
    init(_ state: OwnSoftwareState = OwnSoftwareState()) { current = state }

    func state() -> OwnSoftwareState { current }
    func stopHelper() -> OwnSoftwareStopResult {
        calls.append("administrator prompt: stop helper")
        if stopResult == .stopped { current.helperLoaded = false; current.helperRunning = false }
        return stopResult
    }
    /// The watcher's restart brings the helper back (false: it stays unloaded, as on the first
    /// hardware run).
    var restartLoads = true
    /// The direct start (administrator prompt) brings it back.
    var startResult: OwnSoftwareStartResult = .ran(output: "helper com.danielraffel.Maestro.volumeproxy is loaded (try 1 of 3)\nresult: loaded")
    var startLoads = true
    func requestHelperRestart() {
        calls.append("restart helper")
        if restartLoads {
            current.helperLoaded = true
            current.helperRunning = true
        }
    }
    func startHelper() -> OwnSoftwareStartResult {
        calls.append("administrator prompt: start helper")
        if case .ran = startResult, startLoads {
            current.helperLoaded = true
            current.helperRunning = true
        }
        return startResult
    }
    func waitForHelper(running: Bool, timeout: Double) -> Bool {
        running ? current.helperLoaded : !current.helperRunning
    }
    func helperLogTail() -> [String] { ["2026-12-12 13:48:13 [99] watcher: app pid 1 ended; starting the helper"] }
    var prompts: Int { calls.filter { $0.hasPrefix("administrator prompt") }.count }
    var restarts: Int { calls.filter { $0 == "restart helper" }.count }
}

final class RecordingKeepAwake: KeepAwake {
    private let lock = NSLock()
    private var _calls: [Bool] = []
    var calls: [Bool] { lock.lock(); defer { lock.unlock() }; return _calls }
    func hold(_ on: Bool) -> String? {
        lock.lock(); _calls.append(on); lock.unlock()
        return nil
    }
}

// MARK: Rig

/// The owner's unit (SPEC F): Symphony mode, 1.6.48, main FPGA 73, slot 1 8x8 AES/Optical rev 3 at
/// 33, slot 2 AD16 at version 6.
let ownerUnit = "# the owner's unit\nslot1 = analogaes:3:optionfpga_p3.bin\nslot2 = ad16:1:synthetic:6\n"

var rigCounter = 0

final class SessionHolder { var session: OpaquePointer? }

final class EngineRig {
    let clock = ManualScheduler()
    let own: MockOwnSoftware
    let awake: RecordingKeepAwake
    let backend: EngineBackend
    let model: UpdaterModel
    let logPath: String
    var logLines: [String] = []
    var terminations = 0
    var statuses: [String] = []
    var events: [String] = []
    /// Called for every log line as it arrives (inline: while the engine runs).
    var onLogLine: ((String) -> Void)?

    init(_ config: String, own: OwnSoftwareState = OwnSoftwareState(), executor: EngineExecutor = InlineEngineExecutor()) {
        rigCounter += 1
        let path = "\(workDir)/rig-\(rigCounter).log"
        try? FileManager.default.removeItem(atPath: path)
        logPath = path
        let ownMock = MockOwnSoftware(own)
        self.own = ownMock
        let awakeRecorder = RecordingKeepAwake()
        awake = awakeRecorder
        let made = SessionHolder()
        sessionHolder = made
        let engineBackend = EngineBackend(executor: executor, ownSoftware: ownMock, keepAwake: awakeRecorder) { callbacks in
            var error: UnsafeMutablePointer<CChar>?
            guard let s = symfw_session_new_sim(config, firmwareDir, path, callbacks, &error) else {
                let text = error.map { String(cString: $0) } ?? "?"
                symfw_string_free(error)
                return .failure(EngineSessionError(text))
            }
            made.session = s
            return .success(s)
        }
        backend = engineBackend
        model = UpdaterModel(backend: engineBackend, style: .modern, scheduler: clock)
        model.onTerminate = { [unowned self] in self.terminations += 1 }
        model.onChange = { [unowned self] in
            if self.statuses.last != self.model.view.status { self.statuses.append(self.model.view.status) }
        }
        backend.logHandler = { [unowned self] lines in
            for line in lines {
                self.logLines.append(line)
                self.onLogLine?(line)
            }
        }
    }

    private let sessionHolder: SessionHolder

    var view: ViewState { model.view }
    var settled: Bool { view.alert != nil || view.phase == .upToDate || view.phase == .updateAvailable || model.terminated }

    /// The simulated unit's state as text (engine/sim_transport.cpp describeSimUnit).
    func simReport() -> String {
        guard let s = sessionHolder.session, let text = symfw_sim_report(s) else { return "" }
        defer { symfw_string_free(text) }
        return String(cString: text)
    }

    func simValue(_ key: String) -> String? {
        for line in simReport().split(separator: "\n") where line.hasPrefix(key + ": ") {
            return String(line.dropFirst(key.count + 2))
        }
        return nil
    }

    @discardableResult
    func toUnit() -> EngineRig {
        model.start()
        model.answerAlert(0)
        clock.run(until: { self.settled })
        return self
    }

    func runToAlert() { clock.run(until: { self.view.alert != nil || self.model.terminated }) }
    func rows() -> [[String]] { view.rows.map { [$0.current, $0.updater] } }
    func decisions() -> [RowDecision?] { view.rows.map(\.decision) }
    func fileLog() -> String { (try? String(contentsOfFile: logPath, encoding: .utf8)) ?? "" }
}

func pump(until condition: () -> Bool, seconds: Double) -> Bool {
    let deadline = Date().addingTimeInterval(seconds)
    while !condition() && Date() < deadline {
        RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.01))
    }
    return condition()
}

let oneWayNote = "A module's present firmware cannot be read back from the unit, so it cannot be put back once the new one is written."

// MARK: Discovery and reading

test("owner's unit: preflight clear, one unit found, versions read through the engine") {
    let rig = EngineRig(ownerUnit).toUnit()
    equal(rig.view.phase, .updateAvailable)
    equal(rig.view.unitTitles, ["Symphony I/O 1"])
    equal(rig.rows(), [["1.6.48", "1.6.48"], ["73", "73"], ["33", "33"], ["6", "F"]])
    equal(rig.decisions(), [.upToDate, .upToDate, .upToDate, .needsUpdate])
    equal(rig.view.notes, [oneWayNote], "the window says the module write is one-way before Update")
    equal(rig.view.rows.map(\.detail), ["", "", "8x8 AES/Optical", "AD16"])
    // The engine's decision and the window's own rules agree for this unit.
    let facts = UnitFacts(firmware: VersionRules.firmwareTarget, mainFPGA: 0x73, slots: [
        SlotFacts(type: .analogAES, hardwareRevision: 3, fpgaVersion: 0x33), SlotFacts(type: .ad16, hardwareRevision: 1, fpgaVersion: 0x06)])
    let unit = UnitRef(id: "x", ordinal: 1, mode: .symphony)
    equal(VersionRules.report(unit: unit, facts: facts).rows.map { [$0.current, $0.updater] }, rig.rows(), "Rules.swift agrees with the engine")
    // Nothing was written: no flash was erased.
    equal(rig.simValue("slot2_block_erases"), "0")
    equal(rig.own.calls, [], "the helper was not touched (it was not running)")
    // The log file exists and the window received its lines as they were written.
    let file = rig.fileLog()
    check(file.contains("flow end: plan completed"), "plan in the log file")
    check(rig.logLines.contains { $0.contains("flow end: plan completed") }, "plan in the live log")
    let fileRequests = file.split(separator: "\n").filter { $0.hasPrefix("R ") }.count
    equal(rig.logLines.filter { $0.hasPrefix("R ") }.count, fileRequests, "every request line reached the window")
    check(fileRequests > 0, "the reads were sent to the simulated unit")
    // Every flow that sends requests holds the Mac awake and releases it (SPEC D17).
    check(!rig.awake.calls.isEmpty && rig.awake.calls.count % 2 == 0 && rig.awake.calls.last == false, "keep-awake balanced: \(rig.awake.calls)")
}

test("a unit in update mode: firmware written first, the rest decided later; the one-way note is shown") {
    let rig = EngineRig("running = update\nrestore = 1\n" + ownerUnit).toUnit()
    equal(rig.view.phase, .updateAvailable)
    equal(rig.view.unitTitles, ["Symphony I/O 1 (update mode)"])
    equal(rig.decisions(), [.needsUpdate, .decidedLater, .decidedLater, .decidedLater])
    equal(rig.view.notes, [oneWayNote])
}

test("an up-to-date unit: Force Updates is offered; no module write is accepted for it") {
    let rig = EngineRig("slot1 = analogaes:3:optionfpga_p3.bin\nslot2 = ad16:1:optionfpga_ad16.bin\n").toUnit()
    equal(rig.view.phase, .upToDate)
    equal(rig.rows(), [["1.6.48", "1.6.48"], ["73", "73"], ["33", "33"], ["F", "F"]])
    equal(rig.view.notes, [])
    equal(rig.view.leftButton?.title, "Force Updates")
}

// MARK: Update

test("Update writes module 2 end to end; quit is refused during the write; the Mac is kept awake") {
    let rig = EngineRig(ownerUnit).toUnit()
    var refusedDuringWrite = false
    var permissionDuringWrite: QuitPermission?
    var permissionAfterWrite: QuitPermission?
    rig.onLogLine = { line in
        if line.contains("D17: the write begins") {
            permissionDuringWrite = rig.backend.quitPermission
            // Cmd-Q / the close button while the image is being written.
            rig.model.requestQuit()
            if case .quitRefused? = rig.view.alert?.kind { refusedDuringWrite = true }
            check(!rig.model.terminated, "the app did not quit during the write")
            rig.model.answerAlert(0)
        }
        if line.contains("D17: the write has ended") { permissionAfterWrite = rig.backend.quitPermission }
    }
    let awakeBefore = rig.awake.calls.count
    rig.model.pressRightButton()
    rig.runToAlert()
    equal(permissionDuringWrite, .refusedWriteInProgress)
    check(refusedDuringWrite, "the quit-refused alert was shown during the write")
    equal(permissionAfterWrite, .refusedWriteInProgress, "still refused after the write: the update is not over")
    equal(rig.terminations, 0)
    if case .success? = rig.view.alert?.kind {} else { check(false, "success expected, got \(String(describing: rig.view.alert))") }
    equal(rig.backend.quitPermission, .allowed, "allowed once the result is shown")
    equal(rig.rows(), [["1.6.48", "1.6.48"], ["73", "73"], ["33", "33"], ["F", "F"]], "versions read back after the write")
    check(rig.statuses.contains("Updating Module 2 (AD16)\u{2026}"), "status named the module: \(rig.statuses)")
    // The simulated unit: slot 2 erased and programmed and now at F; nothing else written.
    check((Int(rig.simValue("slot2_page_programs") ?? "0") ?? 0) > 0, "slot 2 was programmed")
    equal(rig.simValue("slot2_fpga_version"), "0F")
    equal(rig.simValue("slot1_page_programs"), "0")
    equal(rig.simValue("main_page_programs"), "0")
    // (Entering update mode rewrites the boot-setting sector, selector 0 then restored: B.3.)
    equal(rig.simValue("factory_intact"), "1")
    equal(rig.simValue("xmos_version"), "01.06.48")
    let file = rig.fileLog()
    check(file.contains("module writes accepted as one-way"), "the user's acceptance is in the log")
    check(file.contains("B.8 V2/V3: optionfpga_ad16.bin: verified"), "verified after the write")
    check(file.contains("D17: the Mac is kept awake until this flow ends"), "kept awake")
    let update = Array(rig.awake.calls.dropFirst(awakeBefore))
    equal(update, [true, false], "the update held the Mac awake once and released it")
    // Quitting now is allowed: no helper was stopped, so nothing to restart.
    rig.model.answerAlert(1)
    check(rig.model.terminated || rig.view.alert != nil)
}

test("a module write is refused by the engine when the window did not say it is one-way") {
    let rig = EngineRig(ownerUnit).toUnit()
    var finished: Result<UnitReport, UpdateFailure>?
    var units: [UnitRef] = []
    rig.backend.findUnits { units = $0 }
    guard let unit = units.first else {
        check(false, "a unit expected")
        return
    }
    rig.backend.startUpdate(unit: unit, force: false, acceptOneWayModuleWrites: false) { event in
        if case .finished(let result) = event { finished = result }
    }
    guard case .failure(let failure)? = finished else {
        check(false, "a refusal expected, got \(String(describing: finished))")
        return
    }
    check(failure.whatFailed.contains("one-way"), failure.whatFailed)
    equal(failure.section, .secondaryIO)
    equal(rig.simValue("slot2_block_erases"), "0", "nothing was erased")
    equal(rig.simValue("slot2_fpga_version"), "06")
}

// MARK: Maestro's helper

test("Maestro and its helper: the user quits Maestro, one prompt stops the helper, it is started again at quit") {
    let rig = EngineRig(ownerUnit, own: OwnSoftwareState(maestroApp: true, helperLoaded: true, helperRunning: true))
    rig.model.start()
    rig.model.answerAlert(0)
    rig.runToAlert()
    equal(rig.view.alert?.title, "Maestro is running")
    equal(rig.view.alert?.buttons, ["Check Again", "Quit"])
    check(!(rig.view.alert?.message.contains("Demo") ?? true), "not a demo")
    // Not quit yet: asked again.
    rig.model.answerAlert(0)
    rig.runToAlert()
    equal(rig.view.alert?.title, "Maestro is running")
    rig.own.current.maestroApp = false
    rig.model.answerAlert(0)
    rig.runToAlert()
    equal(rig.view.alert?.title, "The Maestro USB helper is running")
    equal(rig.own.calls, [], "nothing stopped before the user agrees")
    rig.model.answerAlert(0)
    rig.clock.run(until: { rig.settled })
    equal(rig.view.phase, .updateAvailable)
    equal(rig.own.calls, ["administrator prompt: stop helper"])
    rig.model.pressRightButton()
    rig.runToAlert()
    if case .success? = rig.view.alert?.kind {} else { check(false, "success expected") }
    rig.model.answerAlert(1)
    rig.clock.run(until: { rig.model.terminated || rig.view.alert != nil })
    equal(rig.own.calls, ["administrator prompt: stop helper", "restart helper"])
    equal(rig.own.prompts, 1, "one administrator prompt in the whole run")
}

test("a failed module write still starts the helper again") {
    // Block 100 of the module download fails (the unit stops answering it).
    let config = ownerUnit + "fault = mode=update type=21 request=01 value=100 action=fail\n"
    let rig = EngineRig(config, own: OwnSoftwareState(maestroApp: false, helperLoaded: true, helperRunning: true))
    rig.model.start()
    rig.model.answerAlert(0)
    rig.runToAlert()
    rig.model.answerAlert(0)
    rig.clock.run(until: { rig.settled })
    equal(rig.view.phase, .updateAvailable)
    rig.model.pressRightButton()
    rig.runToAlert()
    guard case .failed(let failure)? = rig.view.alert?.kind else {
        check(false, "failure expected, got \(String(describing: rig.view.alert))")
        return
    }
    equal(failure.section, .secondaryIO)
    check(failure.whatFailed.contains("Block 100"), failure.whatFailed)
    check(!failure.unitCondition.isEmpty && !failure.nextStep.isEmpty, "three sentences")
    equal(rig.backend.quitPermission, .allowed, "the write window closed with the stop")
    // The recovery step names the values recorded before the write (SPEC E.4).
    check(failure.nextStep.contains("board type 4") && failure.nextStep.contains("optionfpga_ad16.bin"), failure.nextStep)
    // Try Again: the unit is still in update mode (the simulated unit was not switched off and on).
    rig.model.answerAlert(0)
    rig.clock.run(until: { rig.settled })
    equal(rig.view.unitTitles, ["Symphony I/O 1 (update mode)"])
    equal(rig.decisions(), [.needsUpdate, .decidedLater, .decidedLater, .decidedLater])
    check(rig.fileLog().contains("E t="), "the stop is in the log")
    // Cancel: the updater quits and starts the helper again.
    rig.model.pressLeftButton()
    rig.clock.run(until: { rig.model.terminated || rig.view.alert != nil })
    equal(rig.own.calls, ["administrator prompt: stop helper", "restart helper"], "helper started again after the failure")
}

test("declining the administrator prompt touches nothing and looks for no unit") {
    let rig = EngineRig(ownerUnit, own: OwnSoftwareState(maestroApp: false, helperLoaded: true, helperRunning: true))
    rig.own.stopResult = .declined
    rig.model.start()
    rig.model.answerAlert(0)
    rig.runToAlert()
    rig.model.answerAlert(0)
    rig.clock.run(until: { rig.model.terminated })
    check(rig.model.terminated)
    equal(rig.own.calls, ["administrator prompt: stop helper"])
    check(!rig.fileLog().contains("flow start: plan"), "no unit was read")
}

test("Apogee's software is reported, never touched") {
    let rig = EngineRig(ownerUnit + "holder = Apogee launchd job com.SymphonyIOUSBDaemon\n")
    rig.model.start()
    rig.model.answerAlert(0)
    rig.runToAlert()
    equal(rig.view.alert?.title, "Apogee software is running")
    check(rig.view.alert?.message.contains("the background service com.SymphonyIOUSBDaemon") ?? false, rig.view.alert?.message ?? "")
    equal(rig.own.calls, [])
}

test("classification of what can hold the unit") {
    let apogee = [EngineHolder(what: "Apogee launchd job com.usbApogeeDaemon", detail: "/Library/LaunchDaemons/com.usbApogeeDaemon.plist"),
                  EngineHolder(what: "Apogee launchd job com.ApogeePopup", detail: "/Library/LaunchAgents/com.ApogeePopup.plist"),
                  EngineHolder(what: "running Apogee process SymphonyDaemon", detail: "process list")]
    equal(EngineBackend.classify(holders: apogee, own: OwnSoftwareState()),
          .apogeeSoftwareFound(["the background service com.usbApogeeDaemon", "the menu-bar item com.ApogeePopup", "the running program SymphonyDaemon"]))
    let helper = EngineHolder(what: "running process MaestroVolumeProxy (Maestro: quit it first)", detail: "process list")
    let app = EngineHolder(what: "running process Maestro (Maestro: quit it first)", detail: "process list")
    let ownApp = EngineHolder(what: "running process MaestroApp (Maestro: quit it first)", detail: "process list")
    equal(EngineBackend.classify(holders: [ownApp], own: OwnSoftwareState(maestroApp: true)),
          .ownSoftwareRunning(maestroApp: true, helper: false), "the owner's Maestro (executable MaestroApp)")
    equal(EngineBackend.classify(holders: [helper], own: OwnSoftwareState(helperLoaded: true, helperRunning: true)),
          .ownSoftwareRunning(maestroApp: false, helper: true))
    equal(EngineBackend.classify(holders: [helper, app], own: OwnSoftwareState(maestroApp: true, helperRunning: true)),
          .ownSoftwareRunning(maestroApp: true, helper: true))
    // Another app called Maestro (Apogee's has the same name) is reported, not treated as ours.
    equal(EngineBackend.classify(holders: [app], own: OwnSoftwareState(otherMaestroApps: ["Maestro 2 (com.apogee.Maestro2)"])),
          .apogeeSoftwareFound(["the running program Maestro", "the app Maestro 2 (com.apogee.Maestro2)"]))
    equal(EngineBackend.classify(holders: [], own: OwnSoftwareState()), .clear)
}

test("the helper commands: the bundled script, quoted; unsafe paths refused; its result line") {
    let script = "/Applications/Symphony IO MK1 Firmware Updater.app/Contents/Resources/helper-control.sh"
    equal(MaestroHelper.stopCommand(script: script, pid: 4242, trigger: "/var/folders/ab/T/SymphonyFirmwareUpdater-4242.restart-helper"),
          "/bin/sh '\(script)' stop 4242 /var/folders/ab/T/SymphonyFirmwareUpdater-4242.restart-helper")
    equal(MaestroHelper.startCommand(script: script), "/bin/sh '\(script)' start")
    equal(MaestroHelper.stopCommand(script: script, pid: 1, trigger: "/tmp/a b"), nil)
    equal(MaestroHelper.stopCommand(script: script, pid: 1, trigger: "/tmp/x';rm"), nil)
    equal(MaestroHelper.stopCommand(script: script, pid: 1, trigger: ""), nil)
    equal(MaestroHelper.stopCommand(script: script, pid: 1, trigger: "relative"), nil)
    equal(MaestroHelper.startCommand(script: "/Apps/it's.app/x.sh"), nil)
    equal(MaestroHelper.startCommand(script: "/Apps/a\"b.app/x.sh"), nil)
    equal(MaestroHelper.startCommand(script: "/Apps/a\\b.app/x.sh"), nil)
    equal(MaestroHelper.startCommand(script: "relative/x.sh"), nil)
    equal(MaestroHelper.result(of: "stop: requested\nhelper stopped\nresult: stopped"), "stopped")
    equal(MaestroHelper.result(of: "nothing"), nil)
    equal(MaestroHelper.detail(of: "a\nresult: loaded\nb"), "a\nb")
}

test("the helper does not come back after the update: the user is told and offered a direct start") {
    let rig = EngineRig(ownerUnit, own: OwnSoftwareState(helperLoaded: true, helperRunning: true, helperInstalled: true))
    rig.own.restartLoads = false
    rig.model.start()
    rig.model.answerAlert(0)
    rig.runToAlert()
    rig.model.answerAlert(0)
    rig.clock.run(until: { rig.settled })
    rig.model.requestQuit()
    rig.clock.run(until: { rig.model.terminated || rig.view.alert != nil })
    check(!rig.model.terminated, "does not quit silently with the helper stopped")
    guard case .helperNotRestarted(let why)? = rig.view.alert?.kind else {
        check(false, "helper alert expected, got \(String(describing: rig.view.alert))")
        return
    }
    equal(why, Wording.helperNotRestartedDetail)
    equal(rig.view.alert?.buttons, ["Start Helper", "Quit Anyway"])
    check(rig.view.alert?.message.contains("administrator password") ?? false, "says a password is asked")
    check(rig.logLines.contains { $0.contains("helper.log: 2026-12-12") }, "the root log's last lines are in the Log window")
    check(rig.fileLog().contains("app: helper.log: 2026-12-12"), "and in the session log file")
    // The direct start fails first (launchctl's words are shown), then works.
    rig.own.startLoads = false
    rig.own.startResult = .ran(output: "/bin/launchctl bootstrap system /Library/LaunchDaemons/com.danielraffel.Maestro.volumeproxy.plist -> exit 5: Bootstrap failed: 5: Input/output error\nresult: not-loaded")
    rig.model.answerAlert(0)
    rig.clock.run(until: { rig.model.terminated || rig.view.alert != nil })
    guard case .helperNotRestarted(let again)? = rig.view.alert?.kind else {
        check(false, "helper alert again expected, got \(String(describing: rig.view.alert))")
        return
    }
    check(again.contains("exit 5: Bootstrap failed"), again)
    rig.own.startLoads = true
    rig.model.answerAlert(0)
    rig.clock.run(until: { rig.model.terminated || rig.view.alert != nil })
    check(rig.model.terminated, "quits once the helper is loaded")
    equal(rig.own.calls, ["administrator prompt: stop helper", "restart helper", "administrator prompt: start helper", "administrator prompt: start helper"])
}

test("Quit Anyway after a failed restart quits; a declined start prompt says so") {
    let rig = EngineRig(ownerUnit, own: OwnSoftwareState(helperLoaded: true, helperRunning: true, helperInstalled: true))
    rig.own.restartLoads = false
    rig.own.startResult = .declined
    rig.model.start()
    rig.model.answerAlert(0)
    rig.runToAlert()
    rig.model.answerAlert(0)
    rig.clock.run(until: { rig.settled })
    rig.model.requestQuit()
    rig.clock.run(until: { rig.model.terminated || rig.view.alert != nil })
    rig.model.answerAlert(0)
    rig.clock.run(until: { rig.model.terminated || rig.view.alert != nil })
    guard case .helperNotRestarted(let why)? = rig.view.alert?.kind else {
        check(false, "helper alert expected, got \(String(describing: rig.view.alert))")
        return
    }
    check(why.contains("cancelled"), why)
    rig.model.answerAlert(1)
    rig.clock.run(until: { rig.model.terminated })
    check(rig.model.terminated, "Quit Anyway quits")
}

test("a helper found installed but not running: said at the start, offered a start, asked again at quit") {
    // Continue: the update goes on without it; at quit the start is offered again.
    let rig = EngineRig(ownerUnit, own: OwnSoftwareState(helperInstalled: true))
    rig.model.start()
    rig.model.answerAlert(0)
    rig.runToAlert()
    equal(rig.view.alert?.kind, .helperNotLoaded(lastTry: nil))
    equal(rig.view.alert?.buttons, ["Start It Now", "Continue"])
    rig.model.answerAlert(1)
    rig.clock.run(until: { rig.settled })
    equal(rig.view.phase, .updateAvailable)
    equal(rig.own.calls, [], "no prompt when the user continues")
    rig.model.requestQuit()
    rig.clock.run(until: { rig.model.terminated || rig.view.alert != nil })
    equal(rig.view.alert?.kind, .helperNotRestarted(Wording.helperFoundStoppedDetail))
    rig.model.answerAlert(0)
    rig.clock.run(until: { rig.model.terminated || rig.view.alert != nil })
    check(rig.model.terminated, "started, then quit")
    equal(rig.own.calls, ["administrator prompt: start helper"])

    // Start It Now: started, then the usual flow asks to stop it for the update.
    let rig2 = EngineRig(ownerUnit, own: OwnSoftwareState(helperInstalled: true))
    rig2.own.startLoads = false
    rig2.own.startResult = .ran(output: "helper com.danielraffel.Maestro.volumeproxy is NOT loaded after 3 tries\nresult: not-loaded")
    rig2.model.start()
    rig2.model.answerAlert(0)
    rig2.runToAlert()
    rig2.model.answerAlert(0)
    rig2.runToAlert()
    guard case .helperNotLoaded(let lastTry?)? = rig2.view.alert?.kind else {
        check(false, "the failed start is shown, got \(String(describing: rig2.view.alert))")
        return
    }
    check(lastTry.contains("still not running"), lastTry)
    check(rig2.view.alert?.message.contains("It did not start:") ?? false, rig2.view.alert?.message ?? "")
    rig2.own.startLoads = true
    rig2.model.answerAlert(0)
    rig2.runToAlert()
    equal(rig2.view.alert?.title, "The Maestro USB helper is running")
    equal(rig2.own.calls, ["administrator prompt: start helper", "administrator prompt: start helper"])
}

test("app lines reach the session log file once, including those from before the session existed") {
    let rig = EngineRig(ownerUnit)
    rig.backend.note("Terms of Use (version December 12, 2026): agreed now")
    rig.toUnit()
    rig.backend.note("after the read")
    let file = rig.fileLog()
    equal(file.components(separatedBy: "app: Terms of Use (version December 12, 2026): agreed now").count - 1, 1, "once in the file")
    check(file.range(of: "N t=[0-9]+ app: after the read", options: .regularExpression) != nil, "an N line with a time")
    equal(rig.logLines.filter { $0.contains("agreed now") }.count, 1, "once in the Log window")
    equal(rig.logLines.filter { $0.contains("after the read") }.count, 1, "once in the Log window")
}

// MARK: Threads

test("on the background queue: events on the main thread; Quit refused for the whole update; helper restarted after it") {
    let rig = EngineRig(ownerUnit, own: OwnSoftwareState(helperLoaded: true, helperRunning: true), executor: DispatchEngineExecutor())
    rig.model.start()
    rig.model.answerAlert(0)
    check(pump(until: { rig.view.alert != nil }, seconds: 60), "helper alert")
    rig.model.answerAlert(0)
    check(pump(until: { rig.settled }, seconds: 120), "unit read on the background queue")
    equal(rig.rows(), [["1.6.48", "1.6.48"], ["73", "73"], ["33", "33"], ["6", "F"]])
    var mainThreadOnly = true
    rig.model.onChange = { if !Thread.isMainThread { mainThreadOnly = false } }
    rig.model.pressRightButton()
    equal(rig.backend.quitPermission, .refusedWriteInProgress, "refused from the moment Update is pressed")
    // Quit while the engine is entering update mode: no image is being written yet, but the
    // unit is between modes, so Quit is refused too.
    check(pump(until: { rig.logLines.contains { $0.contains("enter update mode sent") } }, seconds: 120), "the update started")
    rig.model.requestQuit()
    if case .quitRefused? = rig.view.alert?.kind {} else { check(false, "quit refused expected, got \(String(describing: rig.view.alert))") }
    check(!rig.model.terminated)
    rig.model.answerAlert(0)
    check(pump(until: { if case .success? = rig.view.alert?.kind { return true }; return false }, seconds: 300), "the update finished")
    equal(rig.backend.quitPermission, .allowed, "allowed again once the result is shown")
    equal(rig.own.restarts, 0, "the helper stays stopped until the updater quits")
    rig.model.answerAlert(1)
    check(pump(until: { rig.model.terminated || rig.view.alert != nil }, seconds: 30), "quit")
    equal(rig.own.calls, ["administrator prompt: stop helper", "restart helper"])
    check(mainThreadOnly, "the window was only changed on the main thread")
}

test("a refusal while reading shows the engine's sentences, not 'restart the unit'") {
    let rig = EngineRig(ownerUnit + "hub = yes\n").toUnit()
    guard case .cannotContinue(let failure)? = rig.view.alert?.kind else {
        check(false, "cannot-continue expected, got \(String(describing: rig.view.alert))")
        return
    }
    equal(failure.whatFailed, "The unit is connected through a hub.")
    check(failure.nextStep.contains("directly"), failure.nextStep)
    equal(rig.view.alert?.buttons, ["Check Again", "Quit"])
}

test("an engine that cannot start is reported at the first check") {
    let own = MockOwnSoftware()
    let backend = EngineBackend(executor: InlineEngineExecutor(), ownSoftware: own, keepAwake: RecordingKeepAwake()) { _ in
        .failure(EngineSessionError("The log folder /nowhere cannot be created."))
    }
    var got: PreflightResult?
    backend.preflight { got = $0 }
    guard case .cannotContinue(let failure)? = got else {
        check(false, "cannot-continue expected, got \(String(describing: got))")
        return
    }
    check(failure.whatFailed.contains("/nowhere"), failure.whatFailed)
}

print("\(testsRun) tests, \(checks) checks, \(failures) failed")
if failures > 0 {
    print("FAILED: \(failedTests.joined(separator: "; "))")
    exit(1)
}
