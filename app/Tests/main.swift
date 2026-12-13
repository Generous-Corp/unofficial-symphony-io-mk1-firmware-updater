import Foundation

// Tests of the state machine against DemoBackend, on a manual clock. No window, no USB.
// Run with ../tests.sh. Exits non-zero when any check fails.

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
    if currentTestFailed { failedTests.append(name) }
}

/// One model with its demo backend and clock, and a record of what the window was told to show.
final class Rig {
    let clock = ManualScheduler()
    let backend: DemoBackend?
    let model: UpdaterModel
    var statuses: [String] = []
    var percents: [Int] = []
    var progressValues: [Double] = []
    var phases: [Phase] = []
    var terminations = 0

    init(_ scenario: DemoScenario?, _ style: WindowStyle, speed: Double = 1) {
        let clock = self.clock
        backend = scenario.map { DemoBackend(scenario: $0, speed: speed, scheduler: clock) }
        model = UpdaterModel(backend: backend, style: style, scheduler: clock, pace: 1 / speed)
        model.onChange = { [unowned self] in self.record() }
        model.onTerminate = { [unowned self] in self.terminations += 1 }
        record()
    }

    var view: ViewState { model.view }

    private func record() {
        let view = model.view
        if statuses.last != view.status { statuses.append(view.status) }
        if phases.last != view.phase { phases.append(view.phase) }
        if view.progressVisible {
            progressValues.append(view.progress)
            if percents.last != Int(view.progress) { percents.append(Int(view.progress)) }
        }
    }

    func resetRecord() {
        statuses = []
        percents = []
        progressValues = []
        phases = []
    }

    var settled: Bool { view.alert != nil || view.phase == .upToDate || view.phase == .updateAvailable || model.terminated }

    /// Start, accept the launch alert, run until a unit is shown or an alert is up.
    @discardableResult
    func toUnit() -> Rig {
        model.start()
        model.answerAlert(0)
        clock.run(until: { self.settled })
        return self
    }

    func runToAlert() {
        clock.run(until: { self.view.alert != nil || self.model.terminated })
    }

    func runUntilWriting() {
        clock.run(until: { self.backend?.quitPermission == .refusedWriteInProgress })
    }

    func rows() -> [[String]] { view.rows.map { [$0.current, $0.updater] } }
    func decisions() -> [RowDecision?] { view.rows.map(\.decision) }
}

let styles = WindowStyle.allCases
func each(_ name: String, _ body: (WindowStyle, Bool) -> Void) {
    for style in styles {
        test("\(name) [\(style.rawValue)]") { body(style, style == .classic) }
    }
}

// The original's strings, written out here so that a change to Wording.swift is caught.
let classicSectionStatus = [
    "Updating HD...", "Updating Standalone...", "Updating USB Audio...", "Updating Ethernet...", "Updating Symphony...",
    "Updating Main FPGA...", "Updating PrimaryIO FPGA...", "Updating SecondaryIO FPGA...",
]
let modernSectionStatus = [
    "Updating the firmware: Pro Tools HD mode\u{2026}", "Updating the firmware: Standalone mode\u{2026}",
    "Updating the firmware: USB Audio mode\u{2026}", "Updating the firmware: Ethernet test\u{2026}",
    "Updating the firmware: Symphony mode\u{2026}", "Updating the main FPGA\u{2026}",
    "Updating Module 1 (8x8 AES/Optical)\u{2026}", "Updating Module 2 (AD16)\u{2026}",
]
let failureSentences = [
    "Writing the SecondaryIO FPGA (Module 2) stopped at block 2,669 of 5,339 because the unit did not answer a download request.",
    "That module's FPGA image is now incomplete, so Module 2 will not work until it is written again; the firmware, the main FPGA and Module 1 were not touched.",
    "Restart the Symphony I/O (power off, then on) and run the update again.",
]

// MARK: Terms of Use

/// Forwards to a DemoBackend and records every member used, properties included.
final class RecordingBackend: UpdaterBackend {
    let inner: DemoBackend
    private(set) var used: [String] = []
    init(_ inner: DemoBackend) { self.inner = inner }
    var titleBarNotice: String? { used.append("titleBarNotice"); return inner.titleBarNotice }
    var isSimulation: Bool { used.append("isSimulation"); return inner.isSimulation }
    func note(_ text: String) { used.append("note"); inner.note(text) }
    func preflight(_ c: @escaping (PreflightResult) -> Void) { used.append("preflight"); inner.preflight(c) }
    func stopOwnSoftware(_ c: @escaping (Bool) -> Void) { used.append("stopOwnSoftware"); inner.stopOwnSoftware(c) }
    func restoreOwnSoftware(_ c: @escaping (HelperRestore) -> Void) { used.append("restoreOwnSoftware"); inner.restoreOwnSoftware(c) }
    func startHelper(_ c: @escaping (HelperRestore) -> Void) { used.append("startHelper"); inner.startHelper(c) }
    func findUnits(_ c: @escaping ([UnitRef]) -> Void) { used.append("findUnits"); inner.findUnits(c) }
    func setIdentify(_ on: Bool, unit: UnitRef) { used.append("setIdentify"); inner.setIdentify(on, unit: unit) }
    func readUnit(_ unit: UnitRef, _ c: @escaping (Result<UnitReport, ReadFailure>) -> Void) { used.append("readUnit"); inner.readUnit(unit, c) }
    func startUpdate(unit: UnitRef, force: Bool, acceptOneWayModuleWrites: Bool, events: @escaping (UpdateEvent) -> Void) {
        used.append("startUpdate")
        inner.startUpdate(unit: unit, force: force, acceptOneWayModuleWrites: acceptOneWayModuleWrites, events: events)
    }
    var logHandler: (([String]) -> Void)? {
        get { used.append("logHandler"); return inner.logHandler }
        set { used.append("logHandler="); inner.logHandler = newValue }
    }
    var quitPermission: QuitPermission { used.append("quitPermission"); return inner.quitPermission }
    func cancelUpdate() { used.append("cancelUpdate"); inner.cancelUpdate() }
    /// Everything but the title-bar text, which only labels the window.
    var calls: [String] { used.filter { $0 != "titleBarNotice" } }
}

let termsText = "# Terms\n\nEffective date: December 12, 2026\n\nRead all of this.\n"

func termsRig(_ store: SettingsStore, text: String = termsText) -> (UpdaterModel, RecordingBackend, ManualScheduler, () -> Int) {
    let clock = ManualScheduler()
    let backend = RecordingBackend(DemoBackend(scenario: .maestroRunning, speed: 1, scheduler: clock))
    let agreement = TermsAgreement(terms: Terms(text: text)!, store: store)
    let model = UpdaterModel(backend: backend, style: .modern, scheduler: clock, terms: agreement)
    var terminations = 0
    model.onTerminate = { terminations += 1 }
    return (model, backend, clock, { terminations })
}

test("terms: the version is the Effective date line; none without it") {
    equal(Terms(text: termsText)?.version, "December 12, 2026")
    equal(Terms.version(of: "# T\nEffective date:   \n"), nil)
    check(Terms(text: "# no date") == nil)
}

test("terms: shown first; no backend use of any kind until I Agree; Quit quits without any") {
    let store = MemorySettingsStore()
    let (model, backend, clock, terminations) = termsRig(store)
    model.start()
    equal(model.view.alert?.kind, .terms(version: "December 12, 2026"))
    equal(model.view.alert?.buttons, ["I Agree", "Quit"])
    check(model.termsPending)
    clock.run(until: { false })
    // Cmd-Q / close while the terms are up: quits, asks nothing of the backend.
    model.requestQuit()
    equal(terminations(), 1)
    equal(backend.calls, [], "nothing asked of the backend before agreement")
    equal(store.string(forKey: TermsAgreement.key), nil, "nothing remembered")
    equal(backend.inner.ownSoftwareLog, [], "the helper was not touched")

    let (model2, backend2, _, terminations2) = termsRig(store)
    model2.start()
    model2.answerAlert(1)
    equal(terminations2(), 1)
    equal(backend2.calls, [])
}

test("terms: I Agree is remembered per version, logged, then the usual start") {
    let store = MemorySettingsStore()
    let (model, backend, clock, _) = termsRig(store)
    model.start()
    model.answerAlert(0)
    equal(store.string(forKey: TermsAgreement.key), "December 12, 2026")
    equal(backend.calls.first, "note", "the agreement is the first thing the backend hears")
    equal(backend.inner.notes, ["Terms of Use (version December 12, 2026): agreed now"])
    equal(model.view.alert?.kind, .launch)
    model.answerAlert(0)
    clock.run(until: { model.view.alert != nil })
    check(backend.calls.contains("preflight"), "the flow goes on")

    // Next run, same version: not asked again, logged as agreed earlier.
    let (again, backendAgain, _, _) = termsRig(store)
    again.start()
    equal(again.view.alert?.kind, .launch)
    equal(backendAgain.inner.notes, ["Terms of Use (version December 12, 2026): agreed on an earlier run"])

    // A new text (new date): asked again, nothing used before.
    let newer = termsText.replacingOccurrences(of: "December 12, 2026", with: "January 5, 2027")
    let (changed, backendChanged, _, _) = termsRig(store, text: newer)
    changed.start()
    equal(changed.view.alert?.kind, .terms(version: "January 5, 2027"))
    equal(backendChanged.calls, [])
    changed.answerAlert(0)
    equal(store.string(forKey: TermsAgreement.key), "January 5, 2027")
}

test("terms: the demo and the flow tests have none") {
    let rig = Rig(.secondaryOnly, .modern)
    rig.model.start()
    equal(rig.view.alert?.kind, .launch)
}

// MARK: Rules

test("version table") {
    equal(VersionRules.firmwareTarget.text, "1.6.48")
    equal(VersionRules.mainFPGATarget(safe: false), 0x73)
    equal(VersionRules.mainFPGATarget(safe: true), 0x74)
    let table: [(ModuleType, UInt8?, UInt8?)] = [
        (.analogAES, 0x33, 0x31), (.optical, 0x33, 0x31), (.ad16, 0x0F, 0x0E), (.da16, 0x0A, 0x09),
        (.adda16, 0x0A, 0x08), (.twoBySix, 0x06, 0x05), (.none, nil, nil), (.micPre8, nil, nil),
    ]
    for (type, normal, safe) in table {
        equal(VersionRules.moduleTarget(type, safe: false), normal, "\(type) normal")
        equal(VersionRules.moduleTarget(type, safe: true), safe, "\(type) safe")
    }
}

test("which firmware can report the page size") {
    let cases: [(UInt8, UInt8, UInt8, Bool)] = [
        (1, 6, 0x48, true), (1, 6, 0x43, true), (1, 6, 0x42, false), (1, 5, 0x10, true), (1, 7, 0x03, false),
        (1, 5, 0x06, false), (2, 0, 0, true), (0, 9, 0x50, false),
    ]
    for (major, minor, build, expected) in cases {
        equal(VersionRules.canReportPageSize(FirmwareVersion(major, minor, build)), expected, "\(major).\(minor).\(build)")
    }
}

test("safe rule") {
    let target = VersionRules.firmwareTarget
    let both528 = UnitFacts(firmware: target, mainFPGA: 0x73, slots: [SlotFacts(type: .optical, fpgaVersion: 0x33), SlotFacts(type: .ad16, fpgaVersion: 0x0F)])
    check(!VersionRules.usesSafeImages(both528))
    var one512 = both528
    one512.slots[1].pageSize = .bytes512
    check(VersionRules.usesSafeImages(one512))
    var unknownInstalled = both528
    unknownInstalled.slots[0].pageSize = .unknown
    check(VersionRules.usesSafeImages(unknownInstalled))
    let unknownEmpty = UnitFacts(firmware: target, mainFPGA: 0x73, slots: [SlotFacts(type: .none, pageSize: .unknown), SlotFacts(type: .ad16, fpgaVersion: 0x0F)])
    check(!VersionRules.usesSafeImages(unknownEmpty))
    check(VersionRules.usesSafeImages(UnitFacts(firmware: FirmwareVersion(1, 6, 0x40), mainFPGA: 0x73)))
    check(VersionRules.usesSafeImages(UnitFacts(firmware: nil)))
}

test("rows: equality only, never 'older than'") {
    let unit = UnitRef(id: "u", ordinal: 1, mode: .symphony)
    let newer = UnitFacts(firmware: FirmwareVersion(1, 6, 0x49), mainFPGA: 0x75, slots: [SlotFacts(type: .optical, fpgaVersion: 0x34), .empty])
    let report = VersionRules.report(unit: unit, facts: newer)
    equal(report.row(.firmware).decision, .needsUpdate)
    equal(report.row(.mainFPGA).decision, .needsUpdate)
    equal(report.row(.module1).decision, .needsUpdate)
    equal(report.row(.module2).decision, .notApplicable)
    equal(report.row(.module2).current, "NA")
    equal(report.row(.module2).updater, "NA")
    check(report.anyUpdateNeeded)
}

test("rows: firmware too old to report page size") {
    let unit = UnitRef(id: "u", ordinal: 1, mode: .symphony)
    let old = UnitFacts(firmware: FirmwareVersion(1, 6, 0x40), mainFPGA: 0x70, slots: [SlotFacts(type: .optical, fpgaVersion: 0x30), .empty])
    let report = VersionRules.report(unit: unit, facts: old)
    equal(report.rows.map(\.current), ["1.6.40", "TBD", "TBD", "TBD"])
    equal(report.rows.map(\.updater), ["1.6.48", "TBD", "TBD", "TBD"])
    equal(report.rows.map(\.decision), [.needsUpdate, .decidedLater, .decidedLater, .decidedLater])
    check(report.anyUpdateNeeded)
}

test("rows: forced") {
    let unit = UnitRef(id: "u", ordinal: 1, mode: .symphony)
    let current = UnitFacts(firmware: VersionRules.firmwareTarget, mainFPGA: 0x73, slots: [SlotFacts(type: .optical, fpgaVersion: 0x33), SlotFacts(type: .ad16, fpgaVersion: 0x0F)])
    equal(VersionRules.report(unit: unit, facts: current).rows.map(\.decision), [.upToDate, .upToDate, .upToDate, .upToDate])
    // Force never rewrites a module that is already at the list version.
    equal(VersionRules.report(unit: unit, facts: current, forced: true).rows.map(\.decision), [.needsUpdate, .needsUpdate, .upToDate, .upToDate])
}

test("section order per mode") {
    equal(UpdateSection.order(for: .symphony), [.hd, .standalone, .usbAudio, .ethernet, .symphony, .mainFPGA, .primaryIO, .secondaryIO])
    equal(UpdateSection.order(for: .update), [.hd, .standalone, .usbAudio, .ethernet, .symphony, .mainFPGA, .primaryIO, .secondaryIO])
    equal(UpdateSection.order(for: .standalone), [.symphony, .hd, .usbAudio, .ethernet, .standalone, .mainFPGA, .primaryIO, .secondaryIO])
    equal(UpdateSection.order(for: .proToolsHD), [.symphony, .standalone, .usbAudio, .ethernet, .hd, .mainFPGA, .primaryIO, .secondaryIO])
    equal(UpdateSection.order(for: .usbAudio), [.symphony, .hd, .standalone, .ethernet, .usbAudio, .mainFPGA, .primaryIO, .secondaryIO])
}

test("progress steps") {
    equal((0..<9).map(UpdateProgress.percent(atStep:)), [0, 11, 22, 33, 44, 55, 66, 77, 100])
}

test("manual clock") {
    let clock = ManualScheduler()
    var order: [String] = []
    clock.after(2) { order.append("b") }
    clock.after(1) { order.append("a"); clock.after(0.5) { order.append("a2") } }
    let cancelled = clock.after(1.2) { order.append("x") }
    cancelled.cancel()
    clock.advance(by: 1.6)
    equal(order, ["a", "a2"])
    equal(clock.now, 1.6)
    clock.runUntilIdle()
    equal(order, ["a", "a2", "b"])
    check(!clock.hasPendingWork)
}

test("module names") {
    equal(ModuleType.analogAES.displayName, "8x8 AES/Optical")
    equal(ModuleType.ad16.displayName, "AD16")
    equal(ModuleType(rawValue: 4), .ad16)
    check(ModuleType.ad16.hasImage && !ModuleType.micPre8.hasImage && !ModuleType.none.hasImage)
}

// MARK: No engine

each("without --demo: engine not connected") { style, classic in
    let rig = Rig(nil, style)
    rig.model.start()
    equal(rig.view.phase, .notConnected)
    equal(rig.view.status, classic ? "Engine not connected in this build." : "The update engine is not connected in this build.")
    equal(rig.view.notes, ["Run with --demo to see the simulated update. Nothing is sent to any unit."])
    check(rig.view.alert == nil, "no alert")
    check(rig.view.leftButton == nil, "no left button")
    equal(rig.view.rightButton, ButtonView(title: "Quit", enabled: true))
    check(rig.view.titleBarNotice == nil)
    check(!rig.view.pickerVisible && !rig.view.progressVisible)
    rig.model.pressLeftButton()
    rig.clock.runUntilIdle()
    equal(rig.view.phase, .notConnected, "nothing else happens")
    rig.model.pressRightButton()
    check(rig.model.terminated)
    equal(rig.terminations, 1)
}

// MARK: Launch (L)

each("L: launch alert") { style, classic in
    let rig = Rig(.secondaryOnly, style)
    equal(rig.view.windowTitle, "Symphony I/O MK1 Firmware Updater")
    equal(rig.view.titleBarNotice, "DEMO - no unit is being touched")
    rig.model.start()
    equal(rig.view.phase, .launch)
    let alert = rig.view.alert
    if classic {
        equal(alert?.title, "Symphony I/O MK1 Firmware Updater")
        equal(alert?.message, "Please quit the following programs if they are open: Maestro, Logic, Audio Midi Setup.\nConnect Symphony I/O(s) to USB port(s) on your Mac and power on the Symphony I/O(s).")
        equal(alert?.buttons, ["OK", "Cancel"])
    } else {
        equal(alert?.title, "Before you start")
        equal(alert?.message, "Quit Maestro, Logic, Audio MIDI Setup and any other audio software.\n\nConnect the Symphony I/O to this Mac with a USB cable, directly (not through a hub), and switch it on. This works whichever connection, USB or ThunderBridge, you normally use for audio.")
        equal(alert?.buttons, ["Continue", "Cancel"])
    }
    check(rig.view.leftButton == nil && rig.view.rightButton == nil, "no buttons before a unit is found")
    check(!rig.view.pickerVisible, "no picker before a unit is found")
    check(!rig.view.progressVisible)
    equal(rig.view.status, "")
    equal(rig.rows(), Array(repeating: classic ? ["", ""] : ["\u{2014}", "\u{2014}"], count: 4))
    equal(rig.view.rows.map(\.label), classic
        ? ["XMOS Symphony:", "Main FPGA:", "PrimaryIO FPGA:", "SecondaryIO FPGA:"]
        : ["Firmware", "Main FPGA", "Module 1", "Module 2"])
    equal(rig.view.currentBoxTitle, classic ? "Current Versions in Symphony I/O" : "Current")
    equal(rig.view.updaterBoxTitle, classic ? "Firmware Updater Versions for Symphony I/O" : "Updater")
    // Buttons do nothing while the alert is up.
    rig.model.pressRightButton()
    rig.model.pressLeftButton()
    equal(rig.view.phase, .launch)
}

each("L: Cancel quits without an exit alert") { style, _ in
    let rig = Rig(.secondaryOnly, style)
    rig.model.start()
    rig.model.answerAlert(1)
    check(rig.model.terminated)
    equal(rig.terminations, 1)
    equal(rig.view.phase, .exit)
    check(rig.view.alert == nil)
    rig.clock.runUntilIdle()
    equal(rig.backend?.identifyLog ?? [], [], "nothing was asked of any unit")
}

// MARK: The owner's unit (secondary-only)

each("L -> P -> D -> S -> S2 on the owner's unit") { style, classic in
    let rig = Rig(.secondaryOnly, style)
    rig.model.start()
    rig.model.answerAlert(0)
    equal(rig.view.phase, .preflight)
    let looking = classic ? "Looking for a connected Symphony I/O..." : "Looking for a Symphony I/O\u{2026}"
    equal(rig.view.status, looking)
    check(rig.view.alert == nil)
    rig.clock.advance(by: DemoBackend.Timing.preflight)
    equal(rig.view.phase, .detecting)
    equal(rig.view.status, looking)
    rig.clock.advance(by: DemoBackend.Timing.findUnits)
    equal(rig.view.phase, .selected)
    equal(rig.view.status, classic ? looking : "Reading the unit's versions\u{2026}")
    equal(rig.view.unitTitles, [classic ? "Symphony I/O  1" : "Symphony I/O 1"])
    equal(rig.view.selectedUnitIndex, 0)
    check(!rig.view.pickerEnabled)
    check(rig.view.leftButton == nil && rig.view.rightButton == nil)
    rig.clock.advance(by: DemoBackend.Timing.readUnit)
    equal(rig.view.phase, .updateAvailable)
    equal(rig.phases, [.launch, .preflight, .detecting, .selected, .updateAvailable])

    // The exact versions of the owner's unit: 1.6.48 / 73 / 33 / 6 against 1.6.48 / 73 / 33 / F.
    equal(rig.rows(), [["1.6.48", "1.6.48"], ["73", "73"], ["33", "33"], ["6", "F"]])
    equal(rig.decisions(), [.upToDate, .upToDate, .upToDate, .needsUpdate])
    equal(rig.view.rows.map(\.detail), classic ? ["", "", "", ""] : ["", "", "8x8 AES/Optical", "AD16"])
    equal(rig.view.rows.map(\.marker), classic ? ["", "", "", ""] : ["Up to date", "Up to date", "Up to date", "Update available"])
    equal(rig.view.status, classic ? "Press Update to Proceed." : "Press Update to continue.")
    equal(rig.view.leftButton, ButtonView(title: "Cancel", enabled: true))
    equal(rig.view.rightButton, ButtonView(title: "Update", enabled: true))
    check(rig.view.pickerVisible && rig.view.pickerEnabled)
    check(!rig.view.progressVisible)
    equal(rig.view.percentText, "")
    equal(rig.view.notes, ["A module's present firmware cannot be read back from the unit, so it cannot be put back once the new one is written."])
    _ = classic
    equal(rig.backend?.identifyLog ?? [], ["demo-location-1 on"])
    check(rig.view.alert == nil)
}

each("S2 -> U -> V: only the SecondaryIO FPGA is written") { style, classic in
    let rig = Rig(.secondaryOnly, style).toUnit()
    rig.resetRecord()
    rig.model.pressRightButton()
    equal(rig.view.phase, .updating)
    equal(rig.view.status, classic ? "Starting Update..." : "Starting the update\u{2026}")
    check(rig.view.progressVisible)
    equal(rig.view.progress, 0)
    equal(rig.view.percentText, classic ? "0 %" : "0%")
    equal(rig.view.leftButton, ButtonView(title: "Cancel", enabled: false))
    equal(rig.view.rightButton, ButtonView(title: "Update", enabled: false))
    check(!rig.view.pickerEnabled, "picker disabled during the update")
    // Buttons and picker do nothing now.
    rig.model.pressRightButton()
    rig.model.pressLeftButton()
    rig.model.selectUnit(at: 0)
    equal(rig.view.phase, .updating)

    rig.clock.run(until: { rig.view.phase == .finalCheck })
    equal(rig.view.status, classic ? "Update Complete!!" : "Update complete. Checking the unit\u{2026}")
    equal(rig.view.progress, 100)
    equal(rig.view.percentText, classic ? "100 %" : "100%")
    check(rig.view.alert == nil, "the final check is still running")
    equal(rig.rows()[3], ["F", "F"], "module 2 read back after its section")

    rig.runToAlert()
    equal(rig.view.phase, .finalCheck)
    equal(rig.backend?.writtenSections ?? [], [.secondaryIO])
    equal(rig.statuses, classic
        ? ["Starting Update...", "Updating SecondaryIO FPGA...", "Update Complete!!"]
        : ["Starting the update\u{2026}", "Updating Module 2 (AD16)\u{2026}", "Update complete. Checking the unit\u{2026}"])
    if classic {
        equal(rig.percents, [0, 11, 22, 33, 44, 55, 66, 77, 100], "the bar steps through the nine sections")
        check(rig.progressValues.allSatisfy { [0, 11, 22, 33, 44, 55, 66, 77, 100].contains($0) }, "only the original's values")
    } else {
        check(zip(rig.progressValues, rig.progressValues.dropFirst()).allSatisfy { $0 <= $1 }, "never goes back")
        equal(rig.progressValues.first, 0)
        equal(rig.progressValues.last, 100)
        check(rig.progressValues.contains { $0 > 78 && $0 < 88.9 }, "moves within the section being written")
        check(rig.progressValues.allSatisfy { $0 <= 88.9 || $0 == 100 }, "a section never runs into the next step")
    }
    equal(rig.rows(), [["1.6.48", "1.6.48"], ["73", "73"], ["33", "33"], ["F", "F"]], "ends with module 2 at F")
    equal(rig.decisions(), [.upToDate, .upToDate, .upToDate, .upToDate])
    equal(rig.view.notes, [])
    let alert = rig.view.alert
    if classic {
        equal(alert?.title, "Would you like to continue updating other unit(s)?")
        equal(alert?.message, "Firmware updated successfully")
    } else {
        equal(alert?.title, "Firmware updated")
        equal(alert?.message, "Symphony I/O 1 is up to date.")
    }
    equal(alert?.buttons, ["Continue", "Quit"])
    equal(rig.view.leftButton?.enabled, false)
    equal(rig.view.rightButton?.enabled, false)
}

each("V -> Continue -> D -> S1, then Quit -> X with the exit alert") { style, classic in
    let rig = Rig(.secondaryOnly, style).toUnit()
    rig.model.pressRightButton()
    rig.runToAlert()
    rig.resetRecord()
    rig.model.answerAlert(0)
    equal(rig.view.phase, .detecting)
    check(!rig.view.progressVisible, "the bar is hidden again")
    rig.clock.run(until: { rig.settled })
    equal(rig.phases, [.detecting, .selected, .upToDate])
    equal(rig.view.status, classic ? "All Firmware Up to Date." : "All firmware is up to date.")
    equal(rig.view.leftButton, ButtonView(title: "Force Updates", enabled: true))
    equal(rig.view.rightButton, ButtonView(title: "Quit", enabled: true))
    equal(rig.rows()[3], ["F", "F"])
    equal(rig.view.rows.map(\.marker), classic ? ["", "", "", ""] : Array(repeating: "Up to date", count: 4))

    rig.model.pressRightButton()
    equal(rig.view.phase, .exit)
    check(!rig.model.terminated, "waits for the exit alert")
    let alert = rig.view.alert
    if classic {
        equal(alert?.title, "Symphony I/O MK1 Firmware Updater")
        equal(alert?.message, "Update finished. Restart the unit's software if it does not see the unit.")
    } else {
        equal(alert?.title, "Update finished")
        equal(alert?.message, "If Maestro does not see the unit, quit Maestro and open it again.")
    }
    equal(alert?.buttons, ["OK"])
    check(!(alert?.message ?? "").contains("Installer"), "nothing about Apogee's installer")
    equal(rig.backend?.identifyLog.last, "demo-location-1 off")
    rig.model.requestQuit()
    check(!rig.model.terminated, "a second quit request changes nothing")
    rig.model.answerAlert(0)
    check(rig.model.terminated)
    equal(rig.terminations, 1)
}

each("V -> Quit -> X") { style, _ in
    let rig = Rig(.secondaryOnly, style).toUnit()
    rig.model.pressRightButton()
    rig.runToAlert()
    rig.model.answerAlert(1)
    equal(rig.view.phase, .exit)
    if case .exit? = rig.view.alert?.kind {} else { check(false, "exit alert expected, got \(String(describing: rig.view.alert))") }
    rig.model.answerAlert(0)
    check(rig.model.terminated)
}

each("S2 -> Cancel -> X: quits at once") { style, _ in
    let rig = Rig(.secondaryOnly, style).toUnit()
    rig.model.pressLeftButton()
    equal(rig.view.phase, .exit)
    check(rig.model.terminated)
    check(rig.view.alert == nil, "no 'update finished' when nothing was updated")
    equal(rig.backend?.identifyLog ?? [], ["demo-location-1 on", "demo-location-1 off"])
    equal(rig.backend?.writtenSections ?? [], [])
}

// MARK: Quit (D17)

each("U: quit is refused while an image is being written") { style, _ in
    let rig = Rig(.secondaryOnly, style).toUnit()
    rig.model.pressRightButton()
    rig.runUntilWriting()
    equal(rig.backend?.quitPermission, .refusedWriteInProgress)
    rig.model.requestQuit()
    check(!rig.model.terminated)
    equal(rig.view.phase, .updating)
    equal(rig.view.alert?.title, "The firmware is being written")
    equal(rig.view.alert?.message, "Quitting now could leave the Symphony I/O unable to start. Wait until this step has finished.")
    equal(rig.view.alert?.buttons, ["OK"])
    // The write goes on underneath.
    let before = rig.view.progress
    rig.clock.advance(by: 1)
    if style == .modern { check(rig.view.progress > before, "the update continues") }
    rig.model.answerAlert(0)
    check(rig.view.alert == nil)
    equal(rig.view.phase, .updating)
    check(!rig.model.terminated)
    // Refused again, then the update finishes and its result replaces the refusal.
    rig.model.requestQuit()
    rig.clock.run(until: { if case .success? = rig.view.alert?.kind { return true } else { return false } })
    equal(rig.view.phase, .finalCheck)
    equal(rig.backend?.writtenSections ?? [], [.secondaryIO])
    equal(rig.terminations, 0)
}

each("U: quit is allowed between writes and stops the update") { style, _ in
    let rig = Rig(.secondaryOnly, style).toUnit()
    rig.model.pressRightButton()
    let wanted = Wording(style).status(.updating(.secondaryIO, moduleType: .ad16))
    rig.clock.run(until: { rig.view.status == wanted })
    equal(rig.backend?.quitPermission, .allowed, "the unit is being prepared, nothing is written yet")
    rig.model.requestQuit()
    check(rig.model.terminated)
    check(rig.view.alert == nil)
    rig.clock.runUntilIdle()
    equal(rig.backend?.writtenSections ?? [], [], "nothing was written after the quit")
    equal(rig.backend?.quitPermission, .allowed)
    equal(rig.terminations, 1)
}

each("quit is allowed in every state without a write") { style, _ in
    // L
    var rig = Rig(.secondaryOnly, style)
    rig.model.start()
    rig.model.requestQuit()
    check(rig.model.terminated, "L")
    // P
    rig = Rig(.secondaryOnly, style)
    rig.model.start()
    rig.model.answerAlert(0)
    rig.model.requestQuit()
    check(rig.model.terminated, "P")
    rig.clock.runUntilIdle()
    equal(rig.view.phase, .exit, "late answers from the backend are ignored")
    equal(rig.backend?.identifyLog ?? [], [])
    // D
    rig = Rig(.noUnit, style)
    rig.model.start()
    rig.model.answerAlert(0)
    rig.clock.advance(by: 3)
    equal(rig.view.phase, .detecting)
    rig.model.requestQuit()
    check(rig.model.terminated, "D")
    rig.clock.runUntilIdle()
    check(rig.view.alert == nil, "no 'not found' alert after quitting")
    // S
    rig = Rig(.secondaryOnly, style)
    rig.model.start()
    rig.model.answerAlert(0)
    rig.clock.run(until: { rig.view.phase == .selected })
    rig.model.requestQuit()
    check(rig.model.terminated, "S")
    // S1, S2
    for scenario in [DemoScenario.upToDate, .secondaryOnly] {
        rig = Rig(scenario, style).toUnit()
        rig.model.requestQuit()
        check(rig.model.terminated, "\(scenario.rawValue)")
    }
    // V, while the final check is still running
    rig = Rig(.secondaryOnly, style).toUnit()
    rig.model.pressRightButton()
    rig.clock.run(until: { rig.view.phase == .finalCheck })
    rig.model.requestQuit()
    check(rig.model.terminated, "V")
    // F, with the failure alert up
    rig = Rig(.failSecondary, style).toUnit()
    rig.model.pressRightButton()
    rig.runToAlert()
    equal(rig.view.phase, .failed)
    rig.model.requestQuit()
    check(rig.model.terminated, "F")
    // With the Force alert up
    rig = Rig(.upToDate, style).toUnit()
    rig.model.pressLeftButton()
    rig.model.requestQuit()
    check(rig.model.terminated, "force alert")
}

// MARK: Up to date and Force (S1, A.4)

each("S1: up to date") { style, classic in
    let rig = Rig(.upToDate, style).toUnit()
    equal(rig.view.phase, .upToDate)
    equal(rig.view.status, classic ? "All Firmware Up to Date." : "All firmware is up to date.")
    equal(rig.view.leftButton, ButtonView(title: "Force Updates", enabled: true))
    equal(rig.view.rightButton, ButtonView(title: "Quit", enabled: true))
    equal(rig.rows(), [["1.6.48", "1.6.48"], ["73", "73"], ["33", "33"], ["F", "F"]])
    equal(rig.decisions(), [.upToDate, .upToDate, .upToDate, .upToDate])
    equal(rig.view.notes, [])
    rig.model.pressRightButton()
    check(rig.model.terminated, "Quit quits")
    check(rig.view.alert == nil)
}

each("S1 -> Force Updates alert -> Cancel") { style, classic in
    let rig = Rig(.upToDate, style).toUnit()
    rig.model.pressLeftButton()
    equal(rig.view.phase, .upToDate)
    let alert = rig.view.alert
    if classic {
        equal(alert?.title, "Force Firmware Update?")
        equal(alert?.message, "Are you sure you want to force all firmware to be updated?")
        equal(alert?.buttons, ["Update", "Cancel"])
    } else {
        equal(alert?.title, "Force a firmware update?")
        equal(alert?.message, "This unit is already up to date. Forcing writes its firmware and main FPGA again anyway. Are you sure?")
        equal(alert?.buttons, ["Force Update", "Cancel"])
    }
    equal(rig.view.leftButton, ButtonView(title: "Force Updates", enabled: false))
    equal(rig.view.rightButton, ButtonView(title: "Quit", enabled: false))
    check(!rig.view.pickerEnabled)
    rig.model.answerAlert(1)
    equal(rig.view.phase, .upToDate)
    check(rig.view.alert == nil)
    equal(rig.view.leftButton, ButtonView(title: "Force Updates", enabled: true))
    equal(rig.view.rightButton, ButtonView(title: "Quit", enabled: true))
    rig.clock.runUntilIdle()
    equal(rig.backend?.writtenSections ?? [], [])
}

each("S1 -> Force confirmed -> U: firmware and main FPGA, never an up-to-date module") { style, classic in
    let rig = Rig(.upToDate, style).toUnit()
    rig.model.pressLeftButton()
    rig.resetRecord()
    rig.model.answerAlert(0)
    equal(rig.view.phase, .updating)
    equal(rig.view.status, classic ? "Starting Update..." : "Starting the update\u{2026}")
    equal(rig.view.leftButton, ButtonView(title: "Force Updates", enabled: false))
    equal(rig.view.rightButton, ButtonView(title: "Quit", enabled: false))
    rig.runToAlert()
    equal(rig.backend?.writtenSections ?? [], [.hd, .standalone, .usbAudio, .ethernet, .symphony, .mainFPGA])
    let names = classic ? classicSectionStatus : modernSectionStatus
    equal(rig.statuses, [classic ? "Starting Update..." : "Starting the update\u{2026}"] + names.prefix(6)
        + [classic ? "Update Complete!!" : "Update complete. Checking the unit\u{2026}"])
    if classic { equal(rig.percents, [0, 11, 22, 33, 44, 55, 66, 77, 100]) }
    if case .success? = rig.view.alert?.kind {} else { check(false, "success expected") }
    equal(rig.rows(), [["1.6.48", "1.6.48"], ["73", "73"], ["33", "33"], ["F", "F"]])
}

// MARK: Everything

each("everything: nine sections in the order for a unit in Symphony mode") { style, classic in
    let rig = Rig(.everything, style).toUnit()
    equal(rig.view.phase, .updateAvailable)
    equal(rig.rows(), [["1.6.45", "1.6.48"], ["71", "73"], ["30", "33"], ["6", "F"]])
    equal(rig.decisions(), [.needsUpdate, .needsUpdate, .needsUpdate, .needsUpdate])
    rig.resetRecord()
    rig.model.pressRightButton()
    rig.runToAlert()
    equal(rig.backend?.writtenSections ?? [], [.hd, .standalone, .usbAudio, .ethernet, .symphony, .mainFPGA, .primaryIO, .secondaryIO])
    equal(rig.statuses, [classic ? "Starting Update..." : "Starting the update\u{2026}"]
        + (classic ? classicSectionStatus : modernSectionStatus)
        + [classic ? "Update Complete!!" : "Update complete. Checking the unit\u{2026}"])
    if classic {
        equal(rig.percents, [0, 11, 22, 33, 44, 55, 66, 77, 100])
    } else {
        check(zip(rig.progressValues, rig.progressValues.dropFirst()).allSatisfy { $0 <= $1 }, "never goes back")
        equal(rig.progressValues.last, 100)
    }
    equal(rig.phases, [.updating, .finalCheck])
    if case .success? = rig.view.alert?.kind {} else { check(false, "success expected") }
    equal(rig.rows(), [["1.6.48", "1.6.48"], ["73", "73"], ["33", "33"], ["F", "F"]])
    equal(rig.decisions(), [.upToDate, .upToDate, .upToDate, .upToDate])
}

each("everything: percent text at each section") { style, classic in
    let rig = Rig(.everything, style).toUnit()
    rig.model.pressRightButton()
    var seen: [String: String] = [:]
    rig.model.onChange = { if seen[rig.view.status] == nil { seen[rig.view.status] = rig.view.percentText } }
    rig.runToAlert()
    let names = classic ? classicSectionStatus : modernSectionStatus
    let expected = classic
        ? ["0 %", "11 %", "22 %", "33 %", "44 %", "55 %", "66 %", "77 %"]
        : ["0%", "11%", "22%", "33%", "44%", "55%", "66%", "77%"]
    equal(names.map { seen[$0] ?? "missing" }, expected)
}

// MARK: Update mode

each("update mode: versions unavailable, firmware first") { style, classic in
    let rig = Rig(.updateMode, style).toUnit()
    equal(rig.view.phase, .updateAvailable)
    equal(rig.view.unitTitles, [classic ? "Symphony I/O  1  (Update Mode)" : "Symphony I/O 1 (update mode)"])
    if classic {
        equal(rig.rows(), [["NA", "1.6.48"], ["NA", "TBD"], ["NA", "NA"], ["NA", "NA"]])
    } else {
        equal(rig.rows(), [["\u{2014}", "1.6.48"], ["\u{2014}", "\u{2014}"], ["\u{2014}", "\u{2014}"], ["\u{2014}", "\u{2014}"]])
        equal(rig.view.rows.map(\.marker), ["Update available", "Checked after firmware", "Checked after firmware", "Checked after firmware"])
    }
    equal(rig.decisions(), [.needsUpdate, .decidedLater, .decidedLater, .decidedLater])
    equal(rig.view.status, classic ? "Press Update to Proceed." : "Press Update to continue.")
    equal(rig.view.leftButton?.title, "Cancel")
    equal(rig.view.rightButton?.title, "Update")
    equal(rig.backend?.identifyLog ?? [], [], "no identify request to a unit in update mode")
    rig.model.pressRightButton()
    rig.runToAlert()
    equal(rig.backend?.writtenSections ?? [], [.hd, .standalone, .usbAudio, .ethernet, .symphony])
    if case .success? = rig.view.alert?.kind {} else { check(false, "success expected") }
    equal(rig.view.unitTitles, [classic ? "Symphony I/O  1" : "Symphony I/O 1"], "the unit left update mode")
    equal(rig.rows(), [["1.6.48", "1.6.48"], ["73", "73"], ["33", "33"], ["F", "F"]])
}

// MARK: Two units

each("two units: picker, selection, identify") { style, classic in
    let rig = Rig(.twoUnits, style).toUnit()
    equal(rig.view.unitTitles, classic ? ["Symphony I/O  1", "Symphony I/O  2"] : ["Symphony I/O 1", "Symphony I/O 2"])
    equal(rig.view.selectedUnitIndex, 0)
    equal(rig.view.phase, .updateAvailable)
    equal(rig.rows()[3], ["6", "F"])
    rig.model.selectUnit(at: 5)
    equal(rig.view.selectedUnitIndex, 0, "an index outside the list is ignored")
    rig.model.selectUnit(at: 1)
    equal(rig.view.phase, .selected)
    equal(rig.view.selectedUnitIndex, 1)
    check(rig.view.leftButton == nil && rig.view.rightButton == nil, "no buttons while reading")
    equal(rig.rows(), Array(repeating: classic ? ["", ""] : ["\u{2014}", "\u{2014}"], count: 4), "per-unit state cleared on selection")
    rig.clock.run(until: { rig.settled })
    equal(rig.view.phase, .upToDate)
    if classic {
        equal(rig.rows(), [["1.6.48", "1.6.48"], ["73", "73"], ["A", "A"], ["NA", "NA"]])
    } else {
        equal(rig.rows(), [["1.6.48", "1.6.48"], ["73", "73"], ["A", "A"], ["\u{2014}", "\u{2014}"]])
        equal(rig.view.rows.map(\.detail), ["", "", "DA16", "Empty slot"])
        equal(rig.view.rows.map(\.marker), ["Up to date", "Up to date", "Up to date", "Nothing to update"])
    }
    equal(rig.decisions(), [.upToDate, .upToDate, .upToDate, .notApplicable])
    equal(rig.backend?.identifyLog ?? [], ["demo-location-1 on", "demo-location-1 off", "demo-location-2 on"])
    // Back to unit 1 and update it: only the selected unit is written, and the alert offers the next.
    rig.model.selectUnit(at: 0)
    rig.clock.run(until: { rig.settled })
    equal(rig.view.phase, .updateAvailable)
    rig.model.pressRightButton()
    rig.model.selectUnit(at: 1)
    equal(rig.view.selectedUnitIndex, 0, "no change of unit during an update")
    rig.runToAlert()
    equal(rig.backend?.writtenSections ?? [], [.secondaryIO])
    if !classic { equal(rig.view.alert?.message, "Symphony I/O 1 is up to date. Choose Continue to update another unit.") }
    rig.model.answerAlert(0)
    rig.clock.run(until: { rig.settled })
    equal(rig.view.selectedUnitIndex, 0, "the same unit stays selected after Continue")
    equal(rig.view.phase, .upToDate)
}

// MARK: No unit (D)

each("no unit: six tries two seconds apart, then the alert") { style, classic in
    let rig = Rig(.noUnit, style)
    rig.model.start()
    rig.model.answerAlert(0)
    rig.runToAlert()
    let expected = DemoBackend.Timing.preflight + 6 * DemoBackend.Timing.findUnits + 5 * UpdaterModel.detectionInterval
    check(abs(rig.clock.now - expected) < 0.001, "took \(rig.clock.now) s, expected \(expected) s")
    equal(rig.view.phase, .detecting)
    equal(rig.view.status, "")
    let alert = rig.view.alert
    if classic {
        equal(alert?.title, "Could not find a Symphony I/O connected.")
        equal(alert?.message, "Make sure you have connected the Symphony I/O's USB port to a USB port on your Mac, and power cycle the Symphony I/O.")
        equal(alert?.buttons, ["OK", "Quit"])
    } else {
        equal(alert?.title, "No Symphony I/O found")
        equal(alert?.message, "Check that the Symphony I/O's USB port is connected to a USB port on this Mac, then switch the unit off and on again.")
        equal(alert?.buttons, ["Try Again", "Quit"])
    }
    check(!rig.view.pickerVisible)
    check(rig.view.leftButton == nil && rig.view.rightButton == nil)
    // Retry looks again, six more times.
    let before = rig.clock.now
    rig.model.answerAlert(0)
    equal(rig.view.phase, .detecting)
    equal(rig.view.status, classic ? "Looking for a connected Symphony I/O..." : "Looking for a Symphony I/O\u{2026}")
    check(rig.view.alert == nil)
    rig.runToAlert()
    check(abs(rig.clock.now - before - (6 * DemoBackend.Timing.findUnits + 5 * UpdaterModel.detectionInterval)) < 0.001, "second round timing")
    rig.model.answerAlert(1)
    check(rig.model.terminated)
    check(rig.view.alert == nil)
}

each("demo speed scales the waits") { style, _ in
    let rig = Rig(.noUnit, style, speed: 10)
    rig.model.start()
    rig.model.answerAlert(0)
    rig.runToAlert()
    let expected = (DemoBackend.Timing.preflight + 6 * DemoBackend.Timing.findUnits + 5 * UpdaterModel.detectionInterval) / 10
    check(abs(rig.clock.now - expected) < 0.001, "took \(rig.clock.now) s, expected \(expected) s")
}

// MARK: Failure (F, E.6)

each("fail-secondary: failure in the middle of the module write") { style, classic in
    let rig = Rig(.failSecondary, style).toUnit()
    equal(rig.view.phase, .updateAvailable)
    rig.resetRecord()
    rig.model.pressRightButton()
    rig.runToAlert()
    equal(rig.view.phase, .failed)
    equal(rig.phases, [.updating, .failed])
    let alert = rig.view.alert
    guard case .failed(let failure)? = alert?.kind else {
        check(false, "failure alert expected")
        return
    }
    // E.6: three sentences: what failed, the unit's condition, what to do next.
    equal(failure.sentences, failureSentences)
    equal(failure.section, .secondaryIO)
    check(failure.sentences.allSatisfy { $0.hasSuffix(".") && !$0.dropLast().contains(". ") }, "each part is one sentence")
    if classic {
        equal(alert?.title, "Failed to Update: SecondaryIO FPGA")
        equal(alert?.message, failureSentences.joined(separator: " ") + "\n\nWould you like to try to update Symphony I/O again?")
        equal(alert?.buttons, ["Yes, try again", "No and Quit"])
        equal(rig.view.progress, 77)
        equal(rig.view.percentText, "77 %")
    } else {
        equal(alert?.title, "The update did not finish")
        equal(alert?.message, failureSentences.joined(separator: " ") + "\n\nTry again?")
        equal(alert?.buttons, ["Try Again", "Quit"])
        check(rig.view.progress > 77.7 && rig.view.progress < 88.9, "stopped inside the section: \(rig.view.progress)")
    }
    equal(rig.statuses.last, classic ? "Updating SecondaryIO FPGA..." : "Updating Module 2 (AD16)\u{2026}")
    equal(rig.backend?.writtenSections ?? [], [])
    equal(rig.backend?.quitPermission, .allowed, "no write is in progress after the failure")
    equal(rig.view.leftButton?.enabled, false)
    equal(rig.view.rightButton?.enabled, false)

    // Try again: back to detection, the module still needs its image, the second run succeeds.
    rig.resetRecord()
    rig.model.answerAlert(0)
    equal(rig.view.phase, .detecting)
    check(rig.view.alert == nil)
    rig.clock.run(until: { rig.settled })
    equal(rig.phases, [.detecting, .selected, .updateAvailable])
    equal(rig.rows()[3], ["0", "F"])
    equal(rig.decisions()[3], .needsUpdate)
    rig.model.pressRightButton()
    rig.runToAlert()
    if case .success? = rig.view.alert?.kind {} else { check(false, "success expected on the second attempt") }
    equal(rig.backend?.writtenSections ?? [], [.secondaryIO])
    equal(rig.rows()[3], ["F", "F"])
}

each("F -> No and Quit") { style, _ in
    let rig = Rig(.failSecondary, style).toUnit()
    rig.model.pressRightButton()
    rig.runToAlert()
    rig.model.answerAlert(1)
    check(rig.model.terminated)
    check(rig.view.alert == nil, "no 'update finished' after a failed update")
    equal(rig.view.phase, .exit)
}

each("V: a mismatch at the final check is a failure") { style, classic in
    let rig = Rig(.secondaryOnly, style).toUnit()
    rig.backend?.finalCheckMismatch = true
    rig.resetRecord()
    rig.model.pressRightButton()
    rig.runToAlert()
    equal(rig.phases, [.updating, .finalCheck, .failed])
    guard case .failed(let failure)? = rig.view.alert?.kind else {
        check(false, "failure alert expected")
        return
    }
    equal(failure.sentences.count, 3)
    check(failure.section == nil)
    if classic { equal(rig.view.alert?.title, "Failed to Update: Symphony I/O") }
    rig.model.answerAlert(0)
    rig.clock.run(until: { rig.settled })
    equal(rig.view.phase, .upToDate)
}

// MARK: Restart (R)

each("R: a failed read asks for a restart of the unit") { style, classic in
    let rig = Rig(.secondaryOnly, style)
    rig.backend?.readFailuresToInject = 1
    rig.model.start()
    rig.model.answerAlert(0)
    rig.runToAlert()
    equal(rig.view.phase, .restart)
    equal(rig.phases, [.launch, .preflight, .detecting, .selected, .restart])
    let alert = rig.view.alert
    if classic {
        equal(alert?.title, "Restart Symphony I/O(s)")
        equal(alert?.message, "The Symphony I/O unit(s) need to be restarted in order to proceed. Press Continue when done")
    } else {
        equal(alert?.title, "Restart the Symphony I/O")
        equal(alert?.message, "The updater could not read the unit. Switch the Symphony I/O off and on again, then choose Continue.")
    }
    equal(alert?.buttons, ["Continue", "Quit"])
    check(rig.view.leftButton == nil && rig.view.rightButton == nil)
    // Continue: detection starts again two seconds later.
    let before = rig.clock.now
    rig.model.answerAlert(0)
    equal(rig.view.phase, .detecting)
    equal(rig.view.status, classic ? "Looking for a connected Symphony I/O..." : "Looking for a Symphony I/O\u{2026}")
    rig.clock.run(until: { rig.settled })
    equal(rig.view.phase, .updateAvailable)
    let expected = UpdaterModel.detectionInterval + DemoBackend.Timing.findUnits + DemoBackend.Timing.readUnit
    check(abs(rig.clock.now - before - expected) < 0.001, "took \(rig.clock.now - before) s")
}

each("R -> Quit") { style, _ in
    let rig = Rig(.secondaryOnly, style)
    rig.backend?.readFailuresToInject = 1
    rig.model.start()
    rig.model.answerAlert(0)
    rig.runToAlert()
    rig.model.answerAlert(1)
    check(rig.model.terminated)
}

// MARK: Apogee's software (P, E.1, D1)

each("apogee-software-running: refusal, never stopped by this app") { style, _ in
    let rig = Rig(.apogeeSoftwareRunning, style)
    rig.model.start()
    rig.model.answerAlert(0)
    rig.runToAlert()
    equal(rig.view.phase, .preflight)
    equal(rig.phases, [.launch, .preflight])
    equal(rig.view.status, "Apogee software is running.")
    equal(rig.view.alert?.title, "Apogee software is running")
    equal(rig.view.alert?.message, "Found the background service com.SymphonyIOUSBDaemon and the menu-bar item com.ApogeePopup. It can hold the Symphony I/O during an update.\n\nQuit or remove it yourself, then choose Check Again. This updater never stops or changes Apogee's software.")
    equal(rig.view.alert?.buttons, ["Check Again", "Quit"])
    check(!rig.view.pickerVisible, "no unit is looked for while the refusal stands")
    equal(rig.backend?.identifyLog ?? [], [])
    // Still there on the first re-check.
    rig.model.answerAlert(0)
    equal(rig.view.phase, .preflight)
    check(rig.view.alert == nil)
    rig.runToAlert()
    equal(rig.view.phase, .preflight)
    equal(rig.view.alert?.title, "Apogee software is running")
    // Gone on the second: the app goes on to the unit.
    rig.model.answerAlert(0)
    rig.clock.run(until: { rig.settled })
    equal(rig.view.phase, .updateAvailable)
    equal(rig.backend?.ownSoftwareLog ?? [], [], "the app stopped nothing")
}

each("apogee-software-running -> Quit") { style, _ in
    let rig = Rig(.apogeeSoftwareRunning, style)
    rig.model.start()
    rig.model.answerAlert(0)
    rig.runToAlert()
    rig.model.answerAlert(1)
    check(rig.model.terminated)
    equal(rig.backend?.ownSoftwareLog ?? [], [])
}

// MARK: Our own Maestro

each("maestro-running: the user quits Maestro, the helper is stopped and started again at the end") { style, classic in
    let rig = Rig(.maestroRunning, style)
    rig.model.start()
    rig.model.answerAlert(0)
    rig.runToAlert()
    equal(rig.view.phase, .preflight)
    equal(rig.view.alert?.title, "Maestro is running")
    equal(rig.view.alert?.message, "Quit Maestro, then choose Check Again. Nothing else may talk to the unit during the update. After that the updater stops the Maestro USB helper: macOS asks for an administrator password once, and the helper is started again when the updater quits.\n\nDemo: nothing is stopped and no password is asked.")
    equal(rig.view.alert?.buttons, ["Check Again", "Quit"])
    equal(rig.backend?.ownSoftwareLog ?? [], [], "nothing before the user agrees")
    // The user quits Maestro and checks again: only the helper is left.
    rig.model.answerAlert(0)
    rig.runToAlert()
    equal(rig.backend?.ownSoftwareLog ?? [], ["simulated: the user quit Maestro"], "the updater quit nothing itself")
    equal(rig.view.alert?.title, "The Maestro USB helper is running")
    equal(rig.view.alert?.message, "The updater will stop the Maestro USB helper so that nothing else talks to the unit during the update. macOS asks for an administrator password once. The helper is started again when the updater quits.\n\nDemo: nothing is stopped and no password is asked.")
    equal(rig.view.alert?.buttons, ["Continue", "Quit"])
    rig.model.answerAlert(0)
    equal(rig.view.phase, .preflight)
    equal(rig.view.status, classic ? "Stopping the Maestro USB helper..." : "Stopping the Maestro USB helper\u{2026}")
    equal(rig.backend?.ownSoftwareLog ?? [], ["simulated: the user quit Maestro", "simulated: administrator prompt"], "one prompt")
    rig.clock.run(until: { rig.settled })
    equal(rig.view.phase, .updateAvailable)
    equal(rig.backend?.ownSoftwareLog ?? [], ["simulated: the user quit Maestro", "simulated: administrator prompt", "simulated: stop USB helper"])
    equal(rig.rows(), [["1.6.48", "1.6.48"], ["73", "73"], ["33", "33"], ["6", "F"]])

    rig.model.pressRightButton()
    equal(rig.backend?.lastAcceptOneWay, true, "the one-way note was on screen when Update was pressed")
    rig.runToAlert()
    rig.model.answerAlert(1)
    equal(rig.view.phase, .exit)
    equal(rig.view.status, classic ? "Starting the Maestro USB helper again..." : "Starting the Maestro USB helper again\u{2026}")
    check(rig.view.alert == nil, "the helper is started before the exit alert")
    check(!rig.model.terminated)
    rig.runToAlert()
    equal(rig.backend?.ownSoftwareLog.last, "simulated: start USB helper")
    equal(rig.backend?.ownSoftwareLog.filter { $0 == "simulated: administrator prompt" }.count, 1, "one administrator prompt in the whole run")
    if case .exit? = rig.view.alert?.kind {} else { check(false, "exit alert expected") }
    rig.model.answerAlert(0)
    check(rig.model.terminated)
}

/// Start, accept the launch alert, check again after quitting Maestro, accept stopping the helper.
func throughOwnSoftware(_ rig: Rig) {
    rig.model.start()
    rig.model.answerAlert(0)
    rig.runToAlert()
    rig.model.answerAlert(0)
    rig.runToAlert()
}

each("maestro-running: Cancel still starts the helper again") { style, _ in
    let rig = Rig(.maestroRunning, style)
    throughOwnSoftware(rig)
    rig.model.answerAlert(0)
    rig.clock.run(until: { rig.settled })
    rig.model.pressLeftButton()
    equal(rig.view.phase, .exit)
    check(!rig.model.terminated, "waits for the helper")
    rig.clock.run(until: { rig.model.terminated })
    check(rig.model.terminated)
    equal(rig.backend?.ownSoftwareLog.last, "simulated: start USB helper")
    check(rig.view.alert == nil, "no 'update finished' when nothing was updated")
}

each("maestro-running: declining leaves everything alone") { style, _ in
    // Quit on the first alert.
    var rig = Rig(.maestroRunning, style)
    rig.model.start()
    rig.model.answerAlert(0)
    rig.runToAlert()
    rig.model.answerAlert(1)
    check(rig.model.terminated)
    equal(rig.backend?.ownSoftwareLog ?? [], [])
    // Quit on the helper alert.
    rig = Rig(.maestroRunning, style)
    throughOwnSoftware(rig)
    rig.model.answerAlert(1)
    check(rig.model.terminated)
    equal(rig.backend?.ownSoftwareLog ?? [], ["simulated: the user quit Maestro"], "the helper was not touched")
    // The administrator step fails or is declined.
    rig = Rig(.maestroRunning, style)
    rig.backend?.declineOwnSoftwareStop = true
    throughOwnSoftware(rig)
    rig.model.answerAlert(0)
    rig.clock.run(until: { rig.model.terminated })
    check(rig.model.terminated)
    equal(rig.backend?.ownSoftwareLog ?? [], ["simulated: the user quit Maestro"], "the helper was not touched")
    equal(rig.backend?.identifyLog ?? [], [], "no unit was looked for")
}

// MARK: Safe images

each("safe-images: 74 / 31 / E and the explanation") { style, classic in
    let rig = Rig(.safeImages, style).toUnit()
    equal(rig.view.phase, .updateAvailable)
    equal(rig.rows(), [["1.6.48", "1.6.48"], ["73", "74"], ["31b", "31b"], ["E", "E"]])
    equal(rig.decisions(), [.upToDate, .needsUpdate, .upToDate, .upToDate])
    equal(rig.view.notes, [classic
        ? "Module 1 has 512-byte-page memory (b): Safe images are used for the whole unit."
        : "Module 1 has 512-byte-page memory (marked b), so the Safe firmware set is used for the whole unit."])
    if !classic { equal(rig.view.rows.map(\.detail), ["", "", "8x8 Optical", "AD16"]) }
    rig.model.pressRightButton()
    rig.runToAlert()
    equal(rig.backend?.writtenSections ?? [], [.mainFPGA])
    equal(rig.rows(), [["1.6.48", "1.6.48"], ["74", "74"], ["31b", "31b"], ["E", "E"]])
    if case .success? = rig.view.alert?.kind {} else { check(false, "success expected") }
}

// MARK: Style

test("the style can change at run time without changing the state") {
    let rig = Rig(.secondaryOnly, .modern).toUnit()
    equal(rig.view.status, "Press Update to continue.")
    rig.model.style = .classic
    equal(rig.view.style, .classic)
    equal(rig.view.phase, .updateAvailable)
    equal(rig.view.status, "Press Update to Proceed.")
    equal(rig.view.rows.map(\.label), ["XMOS Symphony:", "Main FPGA:", "PrimaryIO FPGA:", "SecondaryIO FPGA:"])
    equal(rig.view.unitTitles, ["Symphony I/O  1"])
    rig.model.pressRightButton()
    rig.runToAlert()
    equal(rig.view.alert?.message, "Firmware updated successfully")
    rig.model.style = .modern
    equal(rig.view.alert?.message, "Symphony I/O 1 is up to date.")
    equal(rig.view.phase, .finalCheck)
}

test("every scenario reaches a settled state in both styles") {
    for scenario in DemoScenario.allCases {
        for style in styles {
            let rig = Rig(scenario, style)
            rig.model.start()
            rig.model.answerAlert(0)
            let reached = rig.clock.run(until: { rig.settled })
            check(reached, "\(scenario.rawValue) [\(style.rawValue)] did not settle")
            equal(rig.view.titleBarNotice, "DEMO - no unit is being touched")
        }
    }
    equal(DemoScenario.allCases.map(\.rawValue), ["secondary-only", "up-to-date", "everything", "update-mode", "two-units", "no-unit",
                                                   "fail-secondary", "apogee-software-running", "safe-images", "maestro-running"])
}

test("no text mentions Apogee's installer") {
    for style in styles {
        let wording = Wording(style)
        let kinds: [AlertKind] = [.launch, .apogeeSoftware(["x"]), .ownSoftware(maestroApp: true, helper: true, simulated: false), .notFound,
                                  .force, .restart, .success(unitTitle: "u", otherUnits: true), .failed(DemoBackend.secondaryWriteFailure),
                                  .exit, .quitRefused]
        for kind in kinds {
            let alert = wording.alert(kind)
            check(!(alert.title + alert.message).contains("Installer"), "\(kind)")
            check(!alert.buttons.isEmpty && !alert.title.isEmpty && !alert.message.isEmpty, "\(kind) is complete")
        }
    }
    equal(Wording(.modern).alert(.ownSoftware(maestroApp: true, helper: true, simulated: false)).message,
          "Quit Maestro, then choose Check Again. Nothing else may talk to the unit during the update. After that the updater stops the Maestro USB helper: macOS asks for an administrator password once, and the helper is started again when the updater quits.")
    equal(Wording(.modern).alert(.ownSoftware(maestroApp: false, helper: true, simulated: false)).title, "The Maestro USB helper is running")
    equal(Wording(.modern).alert(.ownSoftware(maestroApp: false, helper: true, simulated: false)).message,
          "The updater will stop the Maestro USB helper so that nothing else talks to the unit during the update. macOS asks for an administrator password once. The helper is started again when the updater quits.")
    equal(Wording(.modern).alert(.ownSoftware(maestroApp: true, helper: false, simulated: false)).message,
          "Quit Maestro, then choose Check Again. Nothing else may talk to the unit during the update.")
}

// MARK: Appearance setting

test("appearance: automatic by default, and nothing is stored until a choice is made") {
    let store = MemorySettingsStore()
    let setting = AppearanceSetting(store: store)
    equal(setting.choice, .automatic)
    check(store.values.isEmpty, "store untouched: \(store.values)")
    equal(AppearanceChoice.allCases.map(\.menuTitle), ["Automatic", "Light", "Dark"])
}

test("appearance: the current choice is applied as soon as the window side is attached") {
    for stored in AppearanceChoice.allCases {
        let setting = AppearanceSetting(store: MemorySettingsStore([AppearanceSetting.key: stored.rawValue]))
        var applied: [AppearanceChoice] = []
        setting.apply = { applied.append($0) }
        equal(applied, [stored], "\(stored)")
    }
}

test("appearance: each choice is applied at once, stored, and restored by the next launch") {
    for first in AppearanceChoice.allCases {
        for second in AppearanceChoice.allCases where second != first {
            let store = MemorySettingsStore([AppearanceSetting.key: first.rawValue])
            let setting = AppearanceSetting(store: store)
            var applied: [AppearanceChoice] = []
            setting.apply = { applied.append($0) }
            setting.choice = second
            equal(applied, [first, second], "\(first) -> \(second) applied")
            equal(store.values[AppearanceSetting.key], second.rawValue, "\(first) -> \(second) stored")
            // The next launch: a new setting on the same store.
            let next = AppearanceSetting(store: store)
            equal(next.choice, second, "\(first) -> \(second) restored")
            var appliedNext: [AppearanceChoice] = []
            next.apply = { appliedNext.append($0) }
            equal(appliedNext, [second], "\(first) -> \(second) applied at next launch")
        }
    }
}

test("appearance: choosing the current choice again changes nothing") {
    let store = MemorySettingsStore()
    let setting = AppearanceSetting(store: store)
    var applied: [AppearanceChoice] = []
    setting.apply = { applied.append($0) }
    setting.choice = .automatic
    equal(applied, [.automatic])
    check(store.values.isEmpty, "store untouched")
}

test("appearance: a stored value that is not a choice counts as automatic") {
    for junk in ["", "Dark", "purple", "1"] {
        let setting = AppearanceSetting(store: MemorySettingsStore([AppearanceSetting.key: junk]))
        equal(setting.choice, .automatic, "\"\(junk)\"")
    }
}

test("appearance: kept in UserDefaults across instances") {
    let suite = "com.danielraffel.SymphonyFirmwareUpdater.tests.\(ProcessInfo.processInfo.processIdentifier)"
    guard let defaults = UserDefaults(suiteName: suite) else { check(false, "no defaults suite"); return }
    defer { defaults.removePersistentDomain(forName: suite) }
    equal(AppearanceSetting(store: UserDefaultsStore(defaults)).choice, .automatic)
    for choice in [AppearanceChoice.dark, .light, .automatic] {
        AppearanceSetting(store: UserDefaultsStore(defaults)).choice = choice
        equal(defaults.string(forKey: "appearance"), choice.rawValue, "\(choice) stored under \"appearance\"")
        equal(AppearanceSetting(store: UserDefaultsStore(defaults)).choice, choice, "\(choice) restored")
    }
}

// MARK: Result

print("\(testsRun) tests, \(checks) checks, \(failures) failed")
if failures > 0 {
    print("FAILED: \(failedTests.joined(separator: "; "))")
    exit(1)
}
print("PASSED")
