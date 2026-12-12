import Foundation

// The version rules of the specification's section A.3, on plain values. No device access.
// The demo backend decides its rows with these; the engine can use the same code.

public enum FlashPageSize: Equatable, Sendable {
    case bytes528, bytes512, unknown
}

public struct SlotFacts: Equatable, Sendable {
    public var type: ModuleType
    public var hardwareRevision: UInt8
    public var fpgaVersion: UInt8
    public var pageSize: FlashPageSize

    public init(type: ModuleType, hardwareRevision: UInt8 = 0, fpgaVersion: UInt8 = 0, pageSize: FlashPageSize = .bytes528) {
        self.type = type
        self.hardwareRevision = hardwareRevision
        self.fpgaVersion = fpgaVersion
        self.pageSize = pageSize
    }

    public static let empty = SlotFacts(type: .none)
}

public struct FirmwareVersion: Equatable, Sendable {
    public var major: UInt8, minor: UInt8, build: UInt8

    public init(_ major: UInt8, _ minor: UInt8, _ build: UInt8) {
        self.major = major
        self.minor = minor
        self.build = build
    }

    /// Three numbers in hex, as the original prints them.
    public var text: String { String(format: "%X.%X.%X", major, minor, build) }
}

/// What was read from one unit. `firmware == nil` means the unit is in update mode and
/// nothing can be read.
public struct UnitFacts: Equatable, Sendable {
    public var firmware: FirmwareVersion?
    public var mainFPGA: UInt8
    /// Slot 1 (primary) and slot 2 (secondary).
    public var slots: [SlotFacts]

    public init(firmware: FirmwareVersion?, mainFPGA: UInt8 = 0, slots: [SlotFacts] = [.empty, .empty]) {
        self.firmware = firmware
        self.mainFPGA = mainFPGA
        self.slots = slots
    }
}

public enum VersionRules {
    /// The firmware version this updater carries: 1.6.48.
    public static let firmwareTarget = FirmwareVersion(0x01, 0x06, 0x48)

    public static func mainFPGATarget(safe: Bool) -> UInt8 { safe ? 0x74 : 0x73 }

    /// Target FPGA version of a module type, nil when the type has no image.
    public static func moduleTarget(_ type: ModuleType, safe: Bool) -> UInt8? {
        switch type {
        case .analogAES, .optical: return safe ? 0x31 : 0x33
        case .ad16: return safe ? 0x0E : 0x0F
        case .da16: return safe ? 0x09 : 0x0A
        case .adda16: return safe ? 0x08 : 0x0A
        case .twoBySix: return safe ? 0x05 : 0x06
        case .none, .micPre8: return nil
        }
    }

    /// Whether firmware of this version can report the modules' flash page size (A.3 item 3).
    public static func canReportPageSize(_ version: FirmwareVersion) -> Bool {
        if version.major > 1 { return true }
        if version.major == 0 { return false }
        if version.minor == 6 { return version.build >= 0x43 }
        return version.build > 6
    }

    /// The Safe rule (A.3 item 4): Safe images for the whole unit.
    public static func usesSafeImages(_ facts: UnitFacts) -> Bool {
        guard let firmware = facts.firmware, canReportPageSize(firmware) else { return true }
        return facts.slots.contains { slot in
            slot.pageSize == .bytes512 || (slot.pageSize == .unknown && slot.type.hasImage)
        }
    }

    static func hex(_ value: UInt8) -> String { String(format: "%X", value) }

    /// Decides the four rows.
    /// - Parameter forced: after a confirmed "Force Updates": firmware and main FPGA are
    ///   written whatever they read; modules are still written only when they differ.
    public static func report(unit: UnitRef, facts: UnitFacts, forced: Bool = false) -> UnitReport {
        guard let firmware = facts.firmware else {
            // Update mode: nothing readable, all firmware images are written, the rest is decided
            // afterwards; a module may be written then, so the one-way note is shown now.
            return UnitReport(unit: unit, rows: [
                VersionRow(component: .firmware, current: "NA", updater: firmwareTarget.text, decision: .needsUpdate),
                VersionRow(component: .mainFPGA, current: "NA", updater: "TBD", decision: .decidedLater),
                VersionRow(component: .module1, current: "NA", updater: "NA", decision: .decidedLater, moduleType: nil),
                VersionRow(component: .module2, current: "NA", updater: "NA", decision: .decidedLater, moduleType: nil),
            ], notes: [.moduleWriteIsOneWay])
        }

        let firmwareDiffers = firmware != firmwareTarget || forced
        let firmwareRow = VersionRow(component: .firmware, current: firmware.text, updater: firmwareTarget.text,
                                     decision: firmwareDiffers ? .needsUpdate : .upToDate)

        guard canReportPageSize(firmware) else {
            // Too old to say which images apply: firmware first, everything else afterwards.
            var rows = [firmwareRow, VersionRow(component: .mainFPGA, current: "TBD", updater: "TBD", decision: .decidedLater)]
            for (index, slot) in facts.slots.prefix(2).enumerated() {
                let component: Component = index == 0 ? .module1 : .module2
                rows.append(VersionRow(component: component, current: "TBD", updater: "TBD", decision: .decidedLater,
                                       moduleType: slot.type == .none ? nil : slot.type))
            }
            // A module with an image may be written once it is decided: say so before Update.
            let moduleMayBeWritten = facts.slots.prefix(2).contains { $0.type.hasImage }
            return UnitReport(unit: unit, rows: rows, notes: moduleMayBeWritten ? [.moduleWriteIsOneWay] : [])
        }

        let safe = usesSafeImages(facts)
        let mainTarget = mainFPGATarget(safe: safe)
        let mainDiffers = facts.mainFPGA != mainTarget || forced
        var rows = [firmwareRow, VersionRow(component: .mainFPGA, current: hex(facts.mainFPGA), updater: hex(mainTarget),
                                             decision: mainDiffers ? .needsUpdate : .upToDate)]
        var moduleWrite = false
        var safeSlots: [Int] = []
        for (index, slot) in facts.slots.prefix(2).enumerated() {
            let component: Component = index == 0 ? .module1 : .module2
            guard let target = moduleTarget(slot.type, safe: safe) else {
                rows.append(VersionRow(component: component, current: "NA", updater: "NA", decision: .notApplicable,
                                       moduleType: slot.type == .none ? nil : slot.type))
                continue
            }
            let suffix = slot.pageSize == .bytes512 ? "b" : ""
            if slot.pageSize == .bytes512 { safeSlots.append(index + 1) }
            let differs = slot.fpgaVersion != target
            if differs { moduleWrite = true }
            rows.append(VersionRow(component: component, current: hex(slot.fpgaVersion) + suffix, updater: hex(target) + suffix,
                                   decision: differs ? .needsUpdate : .upToDate, moduleType: slot.type))
        }
        var notes: [UnitNote] = []
        if safe { notes.append(.safeImages(slots: safeSlots)) }
        if moduleWrite { notes.append(.moduleWriteIsOneWay) }
        return UnitReport(unit: unit, rows: rows, notes: notes)
    }
}
