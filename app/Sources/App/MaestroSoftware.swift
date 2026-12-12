import AppKit
import Darwin

// The real OwnSoftwareControl: one administrator prompt (AppleScript "with administrator
// privileges") runs the bundled root script Contents/Resources/helper-control.sh, which stops
// Maestro's USB helper and leaves a watcher (a transient launchd job) that starts it again.
// Not compiled into the tests, which use a mock; the script has its own tests
// (Tests/helper-control-tests.sh).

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
        state.helperInstalled = FileManager.default.fileExists(atPath: MaestroHelper.plist)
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

    static var scriptPath: String {
        (Bundle.main.resourcePath.map { ($0 as NSString).appendingPathComponent("helper-control.sh") }) ?? ""
    }

    /// Runs `command` as root through the administrator prompt. Returns its output, or the
    /// AppleScript error (number -128: the user cancelled the prompt).
    static func runAsAdministrator(_ command: String) -> (output: String?, errorNumber: Int, errorMessage: String) {
        let escaped = command.replacingOccurrences(of: "\\", with: "\\\\").replacingOccurrences(of: "\"", with: "\\\"")
        let source = "do shell script \"\(escaped) 2>&1\" with administrator privileges"
        guard let apple = NSAppleScript(source: source) else { return (nil, 0, "the administrator step could not be prepared") }
        var error: NSDictionary?
        let result = apple.executeAndReturnError(&error)
        if let error {
            return (nil, (error[NSAppleScript.errorNumber] as? Int) ?? 0, (error[NSAppleScript.errorMessage] as? String) ?? "")
        }
        // do shell script turns line feeds into carriage returns.
        return ((result.stringValue ?? "").replacingOccurrences(of: "\r", with: "\n"), 0, "")
    }

    public func stopHelper() -> OwnSoftwareStopResult {
        try? FileManager.default.removeItem(atPath: triggerPath)
        guard FileManager.default.isReadableFile(atPath: MaestroSoftware.scriptPath),
              let command = MaestroHelper.stopCommand(script: MaestroSoftware.scriptPath, pid: getpid(), trigger: triggerPath) else {
            return .failed("the updater's helper script is missing, or its path or the temporary folder's path cannot be used safely")
        }
        let run = MaestroSoftware.runAsAdministrator(command)
        guard let output = run.output else {
            if run.errorNumber == -128 { return .declined }
            // A non-zero exit of the script also lands here, with its output as the message.
            return .failed(run.errorMessage.isEmpty ? "error \(run.errorNumber)" : run.errorMessage)
        }
        switch MaestroHelper.result(of: output) {
        case "stopped": return .stopped
        case "not-loaded": return .notLoaded
        default: return .failed(output.isEmpty ? "the helper script printed nothing" : output)
        }
    }

    public func startHelper() -> OwnSoftwareStartResult {
        guard FileManager.default.isReadableFile(atPath: MaestroSoftware.scriptPath),
              let command = MaestroHelper.startCommand(script: MaestroSoftware.scriptPath) else {
            return .failed("the updater's helper script is missing or its path cannot be used safely")
        }
        let run = MaestroSoftware.runAsAdministrator(command)
        if let output = run.output { return .ran(output: output) }
        if run.errorNumber == -128 { return .declined }
        // The script exits non-zero when the helper is not loaded; its output is the message.
        return .ran(output: run.errorMessage)
    }

    public func requestHelperRestart() {
        FileManager.default.createFile(atPath: triggerPath, contents: Data())
    }

    public func waitForHelper(running: Bool, timeout: Double) -> Bool {
        let deadline = Date().addingTimeInterval(timeout)
        while true {
            let now = running ? MaestroSoftware.jobLoaded() : MaestroSoftware.processRunning(MaestroSoftware.helperProcess)
            if now == running { return true }
            if Date() >= deadline { return false }
            Thread.sleep(forTimeInterval: 0.25)
        }
    }

    public func helperLogTail() -> [String] {
        guard let text = try? String(contentsOfFile: MaestroHelper.rootLog, encoding: .utf8) else {
            return ["(\(MaestroHelper.rootLog) could not be read)"]
        }
        return Array(text.split(whereSeparator: \.isNewline).suffix(12).map(String.init))
    }
}
