import AppKit
import Darwin

// The real OwnSoftwareControl: one administrator prompt (AppleScript "with administrator
// privileges") that stops Maestro's USB helper and leaves a root watcher that starts it again.
// Not compiled into the tests, which use a mock.

public final class MaestroSoftware: OwnSoftwareControl {
    static let maestroBundleID = MaestroHelper.bundleID
    static let helperLabel = MaestroHelper.label
    static let helperProcess = MaestroHelper.process

    /// The file whose appearance tells the root watcher to start the helper again.
    let triggerPath: String

    public init() {
        let dir = NSTemporaryDirectory()
        triggerPath = (dir as NSString).appendingPathComponent("SymphonyFirmwareUpdater-\(getpid()).restart-helper")
    }

    public func state() -> OwnSoftwareState {
        var state = OwnSoftwareState()
        for app in NSWorkspace.shared.runningApplications {
            let id = app.bundleIdentifier?.lowercased() ?? ""
            if id == MaestroSoftware.maestroBundleID {
                state.maestroApp = true
            } else if (app.localizedName ?? "").range(of: "maestro", options: .caseInsensitive) != nil {
                state.otherMaestroApps.append("\(app.localizedName ?? "Maestro") (\(app.bundleIdentifier ?? "no bundle id"))")
            }
        }
        state.helperLoaded = MaestroSoftware.jobLoaded()
        state.helperRunning = MaestroSoftware.processRunning(MaestroSoftware.helperProcess)
        return state
    }

    /// `launchctl print system/<label>`: readable without privileges.
    static func jobLoaded() -> Bool {
        let task = Process()
        task.executableURL = URL(fileURLWithPath: "/bin/launchctl")
        task.arguments = ["print", "system/\(helperLabel)"]
        task.standardOutput = FileHandle.nullDevice
        task.standardError = FileHandle.nullDevice
        do { try task.run() } catch { return false }
        task.waitUntilExit()
        return task.terminationStatus == 0
    }

    /// By executable path: proc_name() is refused for root processes (the helper runs as root),
    /// proc_pidpath() is not.
    static func processRunning(_ name: String) -> Bool {
        let bytes = proc_listallpids(nil, 0)
        guard bytes > 0 else { return false }
        var pids = [pid_t](repeating: 0, count: Int(bytes) / MemoryLayout<pid_t>.size + 64)
        let count = pids.withUnsafeMutableBytes { proc_listallpids($0.baseAddress, Int32($0.count)) }
        guard count > 0 else { return false }
        var buffer = [CChar](repeating: 0, count: 4 * Int(MAXPATHLEN))
        for pid in pids.prefix(Int(count)) where pid > 0 {
            if proc_pidpath(pid, &buffer, UInt32(buffer.count)) > 0,
               (String(cString: buffer) as NSString).lastPathComponent == name { return true }
        }
        return false
    }

    public func stopHelper() -> OwnSoftwareStopResult {
        try? FileManager.default.removeItem(atPath: triggerPath)
        guard let script = MaestroHelper.stopScript(pid: getpid(), trigger: triggerPath) else {
            return .failed("the temporary folder's path cannot be used safely")
        }
        let escaped = script.replacingOccurrences(of: "\\", with: "\\\\").replacingOccurrences(of: "\"", with: "\\\"")
        let source = "do shell script \"\(escaped)\" with administrator privileges"
        var error: NSDictionary?
        guard let apple = NSAppleScript(source: source) else { return .failed("the administrator step could not be prepared") }
        _ = apple.executeAndReturnError(&error)
        if let error {
            let number = (error[NSAppleScript.errorNumber] as? Int) ?? 0
            if number == -128 { return .declined }
            return .failed((error[NSAppleScript.errorMessage] as? String) ?? "error \(number)")
        }
        return .stopped
    }

    public func requestHelperRestart() {
        FileManager.default.createFile(atPath: triggerPath, contents: Data())
    }

    public func waitForHelper(running: Bool, timeout: Double) -> Bool {
        let deadline = Date().addingTimeInterval(timeout)
        while true {
            let now = MaestroSoftware.processRunning(MaestroSoftware.helperProcess) || (running && MaestroSoftware.jobLoaded())
            if now == running { return true }
            if Date() >= deadline { return false }
            Thread.sleep(forTimeInterval: 0.25)
        }
    }
}
