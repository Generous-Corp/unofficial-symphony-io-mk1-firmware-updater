import Foundation

// What the engine's C interface (engine/app_facade.h) returns, decoded, and the window's rows
// built from it. The rows come from the engine's own decision (engine/decide.cpp), the one
// update() acts on, so the window never promises something the engine would not do.

struct EngineReads: Decodable, Equatable {
    var have: Bool
    var pid: Int
    var xmos: [Int]
    var mainFpga: Int
    var boardType: [Int]
    var statusRead: [Bool]
    var status: [Int]
    var revRead: [Bool]
    var hwRev: [Int]
    var moduleRead: [Bool]
    var moduleFpga: [Int]
    var imageIdRead: Bool
    var imageId: Int
    var text: String
}

struct EngineImage: Decodable, Equatable {
    var file: String
    var safe: Bool
    var version: [Int]
}

struct EngineModuleDecision: Decodable, Equatable {
    var installed: Bool
    var pageSize: String
    var key: String
    var image: EngineImage?
    var mark: String
    var doNotForce: Bool
    var reason: String
}

struct EngineDecision: Decodable, Equatable {
    var canReport: Bool
    var safe: Bool
    var safeReason: String
    var xmos: String
    var xmosReason: String
    var xmosImage: EngineImage?
    var mainImage: EngineImage?
    var main: String
    var mainReason: String
    var module: [EngineModuleDecision]
}

struct EngineStop: Decodable, Equatable {
    var `where`: String
    var what: String
    var condition: String
    var next: String

    var text: String { [what, condition, next].filter { !$0.isEmpty }.joined(separator: " ") }
}

struct EngineDevice: Decodable, Equatable {
    var vid: UInt32
    var pid: UInt32
    var bcdDevice: UInt32
    var location: UInt32
    var product: String
    var registryError: String
}

struct EngineHolder: Decodable, Equatable {
    var what: String
    var detail: String
}

struct EngineSection: Decodable, Equatable {
    var name: String
    var file: String
    var target: String
    var endId: Int
    var outcome: String
    var note: String
}

struct EngineResult: Decodable {
    var flow: String
    var ok: Bool
    var summary: String
    var log: String
    var stop: EngineStop
    var devices: [EngineDevice]
    var holders: [EngineHolder]
    var findings: [String]
    var before: EngineReads
    var after: EngineReads
    var decision: EngineDecision
    var haveAfterDecision: Bool
    var afterDecision: EngineDecision
    var sections: [EngineSection]
    var fullyVerified: Bool

    static func decode(_ json: String) -> EngineResult? {
        try? JSONDecoder().decode(EngineResult.self, from: Data(json.utf8))
    }
}

/// One event of a running flow (`symfw_callbacks.event`).
enum EngineEvent {
    case status(percent: Int, text: String)
    case tell(String)
    case sectionWrite(label: String, target: String, file: String)
    case sectionDone(section: EngineSection, reads: EngineReads, decision: EngineDecision)
    case writeWindow(inside: Bool)

    private struct Header: Decodable { var event: String }
    private struct Status: Decodable { var percent: Int; var text: String }
    private struct Tell: Decodable { var text: String }
    private struct SectionWrite: Decodable { var label: String; var target: String; var file: String }
    private struct SectionDone: Decodable { var section: EngineSection; var reads: EngineReads; var decision: EngineDecision }
    private struct WriteWindow: Decodable { var inside: Bool }

    static func decode(_ json: String) -> EngineEvent? {
        let data = Data(json.utf8)
        let decoder = JSONDecoder()
        guard let header = try? decoder.decode(Header.self, from: data) else { return nil }
        switch header.event {
        case "status":
            return (try? decoder.decode(Status.self, from: data)).map { .status(percent: $0.percent, text: $0.text) }
        case "tell":
            return (try? decoder.decode(Tell.self, from: data)).map { .tell($0.text) }
        case "section-write":
            return (try? decoder.decode(SectionWrite.self, from: data)).map { .sectionWrite(label: $0.label, target: $0.target, file: $0.file) }
        case "section-done":
            return (try? decoder.decode(SectionDone.self, from: data)).map { .sectionDone(section: $0.section, reads: $0.reads, decision: $0.decision) }
        case "write-window":
            return (try? decoder.decode(WriteWindow.self, from: data)).map { .writeWindow(inside: $0.inside) }
        default:
            return nil
        }
    }
}

enum EngineReport {
    /// App-mode product ids (SPEC B.1) and the update-mode one.
    static func mode(pid: UInt32, vid: UInt32 = 0x0C60) -> UnitMode {
        if vid == 0xFFFF && pid == 0xFFFE { return .update }
        switch pid {
        case 0x0E: return .standalone
        case 0x0F: return .proToolsHD
        case 0x10: return .usbAudio
        default: return .symphony
        }
    }

    static func unitID(location: UInt32) -> String { String(format: "%08X", location) }

    static func location(of unit: UnitRef) -> UInt32 { UInt32(unit.id, radix: 16) ?? 0 }

    private static func hex(_ value: Int) -> String { String(format: "%X", value & 0xFF) }

    private static func versionText(_ v: [Int]) -> String {
        v.count == 3 ? String(format: "%X.%X.%X", v[0] & 0xFF, v[1] & 0xFF, v[2] & 0xFF) : ""
    }

    private static func rowDecision(_ mark: String) -> RowDecision {
        switch mark {
        case "yes": return .needsUpdate
        case "no": return .upToDate
        case "notApplicable": return .notApplicable
        default: return .decidedLater
        }
    }

    /// The four rows and the notes, from what the unit reported and the engine decided.
    static func make(unit: UnitRef, reads: EngineReads, decision: EngineDecision) -> UnitReport {
        guard reads.have else {
            // Update mode: nothing is readable; the same rows as VersionRules gives for it.
            return VersionRules.report(unit: unit, facts: UnitFacts(firmware: nil))
        }
        let firmware = VersionRow(component: .firmware, current: versionText(reads.xmos),
                                  updater: versionText(decision.xmosImage?.version ?? [1, 6, 0x48]),
                                  decision: rowDecision(decision.xmos))
        let main: VersionRow
        if decision.main == "unknown" || decision.mainImage == nil {
            main = VersionRow(component: .mainFPGA, current: "TBD", updater: "TBD", decision: .decidedLater)
        } else {
            main = VersionRow(component: .mainFPGA, current: hex(reads.mainFpga), updater: hex(decision.mainImage?.version.first ?? 0),
                              decision: rowDecision(decision.main))
        }
        var rows = [firmware, main]
        var oneWay = false
        var safeSlots: [Int] = []
        for index in 0..<2 {
            let component: Component = index == 0 ? .module1 : .module2
            let board = index < reads.boardType.count ? reads.boardType[index] : 0
            let type = ModuleType(rawValue: board)
            let shownType = type == ModuleType.none ? nil : type
            let module = index < decision.module.count ? decision.module[index] : nil
            guard let module, module.installed else {
                rows.append(VersionRow(component: component, current: "NA", updater: "NA", decision: .notApplicable, moduleType: shownType))
                continue
            }
            let suffix = module.pageSize == "512" ? "b" : ""
            if module.pageSize == "512" { safeSlots.append(index + 1) }
            if module.mark == "unknown" || module.image == nil {
                let read = index < reads.moduleRead.count && reads.moduleRead[index]
                let current = decision.canReport && read ? hex(reads.moduleFpga[index]) + suffix : "TBD"
                rows.append(VersionRow(component: component, current: current, updater: "TBD", decision: .decidedLater, moduleType: shownType))
                oneWay = true
                continue
            }
            if module.mark == "yes" { oneWay = true }
            rows.append(VersionRow(component: component, current: hex(reads.moduleFpga[index]) + suffix,
                                   updater: hex(module.image?.version.first ?? 0) + suffix,
                                   decision: rowDecision(module.mark), moduleType: shownType))
        }
        var notes: [UnitNote] = []
        if decision.safe && decision.canReport { notes.append(.safeImages(slots: safeSlots)) }
        if oneWay { notes.append(.moduleWriteIsOneWay) }
        return UnitReport(unit: unit, rows: rows, notes: notes)
    }

    /// Words for the user for what the engine found that can hold the unit (SPEC E.1).
    static func describe(_ holder: EngineHolder) -> String {
        let what = holder.what
        if let job = what.range(of: "Apogee launchd job ") {
            let name = String(what[job.upperBound...])
            return holder.detail.contains("LaunchAgents") ? "the menu-bar item \(name)" : "the background service \(name)"
        }
        if what == "Apogee audio plug-in" { return "Apogee's audio plug-in (\(holder.detail))" }
        if let p = what.range(of: "running Apogee process ") { return "the running program \(what[p.upperBound...])" }
        if let p = what.range(of: "running process "), let end = what.range(of: " (Maestro") {
            return "the running program \(what[p.upperBound..<end.lowerBound])"
        }
        return what
    }

    /// The program name of a "running process <name> (Maestro: quit it first)" finding.
    static func maestroProcessName(_ holder: EngineHolder) -> String? {
        guard let p = holder.what.range(of: "running process "), let end = holder.what.range(of: " (Maestro") else { return nil }
        return String(holder.what[p.upperBound..<end.lowerBound])
    }
}
