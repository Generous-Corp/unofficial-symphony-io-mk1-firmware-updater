import AppKit
import Darwin

// This project's Maestro: its app and its root USB helper. The helper is stopped before the
// updater talks to the unit and started again afterwards, with one administrator prompt for
// both. Maestro itself is never changed; the app is quit by the user, never by the updater.
// Apogee's software is only detected (by the engine, SPEC E.1) and never touched.

public struct OwnSoftwareState: Equatable, Sendable {
    /// This project's Maestro app is running (bundle id com.danielraffel.maestro).
    public var maestroApp: Bool
    /// The helper's launchd job is loaded.
    public var helperLoaded: Bool
    /// The helper's process is running.
    public var helperRunning: Bool
    /// Other running apps called Maestro (Apogee's has the same name), by name and bundle id.
    public var otherMaestroApps: [String]
    /// The helper's job file (/Library/LaunchDaemons/...volumeproxy.plist) exists.
    public var helperInstalled: Bool

    public init(maestroApp: Bool = false, helperLoaded: Bool = false, helperRunning: Bool = false,
                otherMaestroApps: [String] = [], helperInstalled: Bool = false) {
        self.maestroApp = maestroApp
        self.helperLoaded = helperLoaded
        self.helperRunning = helperRunning
        self.otherMaestroApps = otherMaestroApps
        self.helperInstalled = helperInstalled
    }

    public var helper: Bool { helperLoaded || helperRunning }
    /// Installed but neither loaded nor running: stopped by something (an earlier run whose
    /// restart failed, or by hand). Maestro cannot reach the unit until it is started.
    public var helperStoppedOutside: Bool { helperInstalled && !helper }
}

public enum OwnSoftwareStopResult: Equatable, Sendable {
    case stopped
    /// The helper's job was not loaded when the prompt ran: nothing was stopped, no watcher.
    case notLoaded
    case declined
    case failed(String)
}

public enum OwnSoftwareStartResult: Equatable, Sendable {
    /// The prompt ran; `output` is what the root script printed (ends with a "result:" line).
    case ran(output: String)
    case declined
    case failed(String)
}

/// The privileged part, behind a protocol so that the tests can replace it.
public protocol OwnSoftwareControl: AnyObject {
    /// Unprivileged. Called on the main thread.
    func state() -> OwnSoftwareState
    /// Stops the helper with one administrator prompt. Before it stops the helper, the root
    /// script installs a watcher as its own transient launchd job, which starts the helper
    /// again when `requestHelperRestart()` is called or when this app's process ends for any
    /// reason (quit, crash). Called on the main thread; blocks while the prompt is up.
    func stopHelper() -> OwnSoftwareStopResult
    /// Asks the watcher to start the helper again now. No prompt. Any thread.
    func requestHelperRestart()
    /// One administrator prompt that bootstraps the helper directly (with retries). Called on
    /// the main thread; blocks while the prompt is up.
    func startHelper() -> OwnSoftwareStartResult
    /// Polls until the helper's job is loaded (`running: true`) or its process is gone
    /// (`running: false`), at most `timeout` seconds. Any thread. Returns whether it was reached.
    func waitForHelper(running: Bool, timeout: Double) -> Bool
    /// The last lines of the root script's log, for the Log window when something failed.
    func helperLogTail() -> [String]
}

/// Names of this project's Maestro and the commands that run the root script
/// (Tools/helper-control.sh, bundled as Contents/Resources/helper-control.sh). Pure: the code
/// that runs them is in Sources/App/MaestroSoftware.swift and is not in the tests.
public enum MaestroHelper {
    public static let bundleID = "com.danielraffel.maestro"
    public static let label = "com.danielraffel.Maestro.volumeproxy"
    public static let plist = "/Library/LaunchDaemons/com.danielraffel.Maestro.volumeproxy.plist"
    public static let process = "MaestroVolumeProxy"
    /// Process names of the Maestro app (its executable is MaestroApp, /Applications/Maestro.app).
    public static let appProcesses: Set<String> = ["MaestroApp", "Maestro"]
    /// Written by the root script (root-owned, world-readable).
    public static let rootLog = "/Library/Logs/SymphonyFirmwareUpdater/helper.log"
    /// The root script's own watcher retries for at most about 6 s (3 tries, 2 s apart, after
    /// up to 1 s of polling); the app waits longer than that before it says the helper did
    /// not start.
    public static let restartWait = 10.0

    private static let safe = CharacterSet(charactersIn: "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/._-")

    /// `/bin/sh '<script>' stop <pid> <trigger>`. The script path may contain spaces (it is
    /// quoted) but no quote or backslash; the trigger only plain path characters.
    public static func stopCommand(script: String, pid: Int32, trigger: String) -> String? {
        guard let quoted = quote(script), !trigger.isEmpty, trigger.hasPrefix("/"),
              trigger.unicodeScalars.allSatisfy({ safe.contains($0) }) else { return nil }
        return "/bin/sh \(quoted) stop \(pid) \(trigger)"
    }

    /// `/bin/sh '<script>' start`.
    public static func startCommand(script: String) -> String? {
        guard let quoted = quote(script) else { return nil }
        return "/bin/sh \(quoted) start"
    }

    private static func quote(_ path: String) -> String? {
        guard path.hasPrefix("/"), !path.contains("'"), !path.contains("\""), !path.contains("\\"),
              !path.unicodeScalars.contains(where: { CharacterSet.controlCharacters.contains($0) }) else { return nil }
        return "'\(path)'"
    }

    /// The word after the last "result: " line of the script's output.
    public static func result(of output: String) -> String? {
        output.split(whereSeparator: \.isNewline).last(where: { $0.hasPrefix("result: ") })
            .map { String($0.dropFirst("result: ".count)) }
    }

    /// Lines of the output other than the "result:" line.
    public static func detail(of output: String) -> String {
        output.split(whereSeparator: \.isNewline).filter { !$0.hasPrefix("result: ") }.joined(separator: "\n")
    }
}
