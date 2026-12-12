import Foundation
import IOKit.pwr_mgt

// The real KeepAwake: an IOKit power assertion. In Sources/App so that the tests, which must
// not link IOKit, do not contain it.

public final class PowerAssertionKeepAwake: KeepAwake {
    private let lock = NSLock()
    private var assertion: IOPMAssertionID = IOPMAssertionID(kIOPMNullAssertionID)

    public init() {}

    public func hold(_ on: Bool) -> String? {
        lock.lock()
        defer { lock.unlock() }
        if on {
            if assertion != IOPMAssertionID(kIOPMNullAssertionID) { return nil }
            var id = IOPMAssertionID(kIOPMNullAssertionID)
            let result = IOPMAssertionCreateWithName(kIOPMAssertionTypePreventUserIdleSystemSleep as CFString,
                                                     IOPMAssertionLevel(kIOPMAssertionLevelOn),
                                                     "Symphony I/O firmware update in progress" as CFString, &id)
            if result != kIOReturnSuccess { return String(format: "IOPMAssertionCreateWithName returned 0x%08X", result) }
            assertion = id
            return nil
        }
        guard assertion != IOPMAssertionID(kIOPMNullAssertionID) else { return nil }
        let result = IOPMAssertionRelease(assertion)
        assertion = IOPMAssertionID(kIOPMNullAssertionID)
        return result == kIOReturnSuccess ? nil : String(format: "IOPMAssertionRelease returned 0x%08X", result)
    }
}
