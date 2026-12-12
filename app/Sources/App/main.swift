import AppKit

let options: Options
switch Options.parse(CommandLine.arguments) {
case .success(let parsed):
    options = parsed
case .failure(let error):
    let message = error.message
    if !message.isEmpty { FileHandle.standardError.write(Data("error: \(message)\n\n".utf8)) }
    FileHandle.standardError.write(Data(Options.usage.utf8))
    exit(message.isEmpty ? 0 : 2)
}

let application = NSApplication.shared

#if DEMO
if let directory = options.snapshotDirectory {
    // No Dock icon, no menu bar, never frontmost: the windows are rendered without being shown
    // (the View menu alone is opened for a moment, to render its own window).
    application.setActivationPolicy(.prohibited)
    exit(Snapshots.run(directory: URL(fileURLWithPath: directory, isDirectory: true)) ? 0 : 1)
}
#endif

#if DEMO
// The self-check changes the appearance choice; it does so in settings of its own.
let controller = options.selfCheck
    ? AppController(options: options, settings: UserDefaultsStore(UserDefaults(suiteName: Options.selfCheckSuite) ?? .standard))
    : AppController(options: options)
#else
let controller = AppController(options: options)
#endif
application.delegate = controller
application.setActivationPolicy(.regular)
application.run()
