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

    public init(maestroApp: Bool = false, helperLoaded: Bool = false, helperRunning: Bool = false, otherMaestroApps: [String] = []) {
        self.maestroApp = maestroApp
        self.helperLoaded = helperLoaded
        self.helperRunning = helperRunning
        self.otherMaestroApps = otherMaestroApps
    }

    public var helper: Bool { helperLoaded || helperRunning }
}

public enum OwnSoftwareStopResult: Equatable, Sendable {
    case stopped
    case declined
    case failed(String)
}

/// The privileged part, behind a protocol so that the tests can replace it.
public protocol OwnSoftwareControl: AnyObject {
    /// Unprivileged. Called on the main thread.
    func state() -> OwnSoftwareState
    /// Stops the helper with one administrator prompt and leaves a root watcher behind that
    /// starts it again when `requestHelperRestart()` is called or when this app's process ends
    /// for any reason (quit, crash). Called on the main thread; blocks while the prompt is up.
    func stopHelper() -> OwnSoftwareStopResult
    /// Asks the watcher to start the helper again now. No prompt. Any thread.
    func requestHelperRestart()
    /// Polls until the helper's process is running (`true`) or gone (`false`), at most `timeout`
    /// seconds. Any thread. Returns whether the state was reached.
    func waitForHelper(running: Bool, timeout: Double) -> Bool
}

/// Names of this project's Maestro and the root script that stops its helper. Pure: the code
/// that runs the script is in Sources/App/MaestroSoftware.swift and is not in the tests.
public enum MaestroHelper {
    public static let bundleID = "com.danielraffel.maestro"
    public static let label = "com.danielraffel.Maestro.volumeproxy"
    public static let plist = "/Library/LaunchDaemons/com.danielraffel.Maestro.volumeproxy.plist"
    public static let process = "MaestroVolumeProxy"
    /// Process names of the Maestro app (its executable is MaestroApp, /Applications/Maestro.app).
    public static let appProcesses: Set<String> = ["MaestroApp", "Maestro"]

    /// The root script. Only constant paths, the app's pid and the trigger file (checked to
    /// contain no character that the shell or AppleScript would interpret).
    public static func stopScript(pid: Int32, trigger: String) -> String? {
        let allowed = CharacterSet(charactersIn: "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/._-")
        guard !trigger.isEmpty, trigger.unicodeScalars.allSatisfy({ allowed.contains($0) }) else { return nil }
        let label = MaestroHelper.label, plist = MaestroHelper.plist
        // The watcher waits for the trigger file or for this process to end (at most 24 hours),
        // then bootstraps the helper again; it exists only if the helper was loaded and stopped.
        return """
        if /bin/launchctl print system/\(label) >/dev/null 2>&1; then \
        /bin/launchctl bootout system/\(label) >/dev/null 2>&1; \
        if /bin/launchctl print system/\(label) >/dev/null 2>&1; then exit 3; fi; \
        /usr/bin/nohup /bin/sh -c 'n=0; while /bin/kill -0 \(pid) 2>/dev/null && [ ! -e \(trigger) ] && [ $n -lt 86400 ]; \
        do /bin/sleep 1; n=$((n+1)); done; \
        /bin/launchctl bootstrap system \(plist)' >/dev/null 2>&1 & \
        fi; exit 0
        """
    }

}
