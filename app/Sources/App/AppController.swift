import AppKit

struct OptionsError: Error {
    let message: String
}

struct Options {
    /// Always modern in a normal launch; the classic style is reachable in the demo build only.
    var style: WindowStyle = .modern
    var speed: Double = 1
#if DEMO
    var demo: DemoScenario?
    var snapshotDirectory: String?
    var selfCheck = false
    /// With --self-check: the appearance choice to leave behind (in the self-check's own settings).
    var selfCheckLeave: AppearanceChoice = .automatic

    static let usage = """
    Symphony I/O MK1 Firmware Updater (demo build)

      --demo [scenario]        scripted simulation, no USB (default scenario secondary-only)
                               scenarios: \(DemoScenario.allCases.map(\.rawValue).joined(separator: ", "))
      --demo-speed N           run the simulation N times faster
      --style classic|modern   with --demo: window style (default modern)
      --snapshot DIR           render every state to PNG files in DIR and exit
      --self-check             with --demo secondary-only: run the app on screen through launch,
                               update, a refused quit and a clean quit, reporting each step;
                               it keeps its appearance choice in settings of its own
                               (\(Options.selfCheckSuite)), not the user's
      --self-check-leave automatic|light|dark
                               the appearance choice the self-check leaves there (default automatic)

    """
#else
    static let usage = """
    Symphony I/O MK1 Firmware Updater

    This build takes no options.

    """
#endif

#if DEMO
    static let selfCheckSuite = "com.danielraffel.SymphonyFirmwareUpdater.selfcheck"
#endif

    static func parse(_ arguments: [String]) -> Result<Options, OptionsError> {
        var options = Options()
        var index = 1
        func value() -> String? {
            guard index + 1 < arguments.count, !arguments[index + 1].hasPrefix("--") else { return nil }
            index += 1
            return arguments[index]
        }
        while index < arguments.count {
            let argument = arguments[index]
            switch argument {
#if DEMO
            case "--style":
                guard let text = value(), let style = WindowStyle(rawValue: text) else { return .failure(OptionsError(message: "--style needs classic or modern")) }
                options.style = style
            case "--demo":
                if let text = value() {
                    guard let scenario = DemoScenario(rawValue: text) else { return .failure(OptionsError(message: "unknown demo scenario \"\(text)\"")) }
                    options.demo = scenario
                } else {
                    options.demo = .secondaryOnly
                }
            case "--demo-speed":
                guard let text = value(), let speed = Double(text), speed > 0 else { return .failure(OptionsError(message: "--demo-speed needs a number above 0")) }
                options.speed = speed
            case "--snapshot":
                guard let text = value() else { return .failure(OptionsError(message: "--snapshot needs a directory")) }
                options.snapshotDirectory = text
            case "--self-check":
                options.selfCheck = true
            case "--self-check-leave":
                guard let text = value(), let choice = AppearanceChoice(rawValue: text) else { return .failure(OptionsError(message: "--self-check-leave needs automatic, light or dark")) }
                options.selfCheckLeave = choice
#endif
            case "--help", "-h":
                return .failure(OptionsError(message: ""))
            default:
                // Arguments that macOS adds (for example -NSDocumentRevisionsDebugMode YES) are ignored.
                if argument.hasPrefix("--") { return .failure(OptionsError(message: "unknown option \(argument)")) }
            }
            index += 1
        }
#if DEMO
        // No style choice outside demo mode.
        if options.demo == nil { options.style = .modern }
        // The self-check drives the window on its own; never against a real unit.
        if options.selfCheck && options.demo == nil { return .failure(OptionsError(message: "--self-check needs --demo")) }
#endif
        return .success(options)
    }
}

extension AppearanceChoice {
    /// nil follows the system, live.
    var appearance: NSAppearance? {
        switch self {
        case .automatic: return nil
        case .light: return NSAppearance(named: .aqua)
        case .dark: return NSAppearance(named: .darkAqua)
        }
    }
}

enum Artwork {
    static let updaterIconName = "UpdaterIcon"
    static let maestroIconName = "MaestroIcon"

    static func image(named name: String) -> NSImage? {
        guard let url = Bundle.main.url(forResource: name, withExtension: "icns") else { return nil }
        return NSImage(contentsOf: url)
    }

    /// The app's icon, as chosen by the build setting; also the artwork at the left of the window.
    static var appIcon: NSImage? {
        let name = Bundle.main.object(forInfoDictionaryKey: "CFBundleIconFile") as? String ?? updaterIconName
        return image(named: name)
    }
}

#if DEMO
/// A window that draws the way it does when it is the key window of the active app (default
/// button, progress bar and title in their active colours) although it is never shown. Only
/// the snapshot mode uses it; without it everything has the greyed look of a background window.
final class AlwaysKeyWindow: NSWindow {
    override var isKeyWindow: Bool { true }
    override var isMainWindow: Bool { true }
    @objc func hasKeyAppearance() -> Bool { true }
    @objc func hasMainAppearance() -> Bool { true }
    @objc func _hasKeyAppearance() -> Bool { true }
    @objc func _hasMainAppearance() -> Bool { true }
}
#endif

enum WindowFactory {
    /// Builds a window with the content of `style`. Used by the running app and by the snapshot mode.
    static func make(style: WindowStyle, state: ViewState, actions: WindowActions, drawAsKey: Bool = false) -> (NSWindow, UpdaterContent) {
        let content = makeContent(style: style, state: state, actions: actions)
        let rect = NSRect(origin: .zero, size: content.frame.size)
        let mask: NSWindow.StyleMask = [.titled, .closable, .miniaturizable]
#if DEMO
        let window = drawAsKey
            ? AlwaysKeyWindow(contentRect: rect, styleMask: mask, backing: .buffered, defer: false)
            : NSWindow(contentRect: rect, styleMask: mask, backing: .buffered, defer: false)
#else
        let window = NSWindow(contentRect: rect, styleMask: mask, backing: .buffered, defer: false)
#endif
        window.isReleasedWhenClosed = false
        window.title = state.windowTitle
        window.contentView = NSView(frame: rect)
        if let notice = state.titleBarNotice {
            window.addTitlebarAccessoryViewController(noticeAccessory(notice))
        }
        install(content, in: window)
        content.apply(state)
        return (window, content)
    }

    static func makeContent(style: WindowStyle, state: ViewState, actions: WindowActions) -> UpdaterContent {
        switch style {
        case .classic: return ClassicView(actions: actions, artworkImage: Artwork.appIcon)
        case .modern: return ModernView(actions: actions, artworkImage: Artwork.appIcon, state: state)
        }
    }

    /// Puts `content`, at its own fixed size, below the title bar and its demo strip, and makes
    /// the window exactly as large as that needs.
    static func install(_ content: UpdaterContent, in window: NSWindow) {
        guard let container = window.contentView else { return }
        let size = content.frame.size
        container.subviews.forEach { $0.removeFromSuperview() }
        content.translatesAutoresizingMaskIntoConstraints = false
        container.addSubview(content)
        NSLayoutConstraint.activate([
            content.leadingAnchor.constraint(equalTo: container.leadingAnchor),
            content.bottomAnchor.constraint(equalTo: container.bottomAnchor),
            content.widthAnchor.constraint(equalToConstant: size.width),
            content.heightAnchor.constraint(equalToConstant: size.height),
        ])
        // The strip is part of the title bar but lies over the top of the content view, so the
        // content view is made taller by the part that is covered.
        for _ in 0..<3 {
            window.layoutIfNeeded()
            let covered = max(0, container.frame.height - window.contentLayoutRect.height)
            let wanted = NSSize(width: size.width, height: size.height + covered)
            if abs(container.frame.height - wanted.height) < 0.5, abs(container.frame.width - wanted.width) < 0.5 { break }
            let topLeft = NSPoint(x: window.frame.minX, y: window.frame.maxY)
            window.setContentSize(wanted)
            window.setFrameTopLeftPoint(topLeft)
        }
    }

    /// A strip under the title that says the app is a demo. It is part of the title bar, so it
    /// is never truncated the way a long title would be in this small window.
    private static func noticeAccessory(_ text: String) -> NSTitlebarAccessoryViewController {
        let label = NSTextField(labelWithString: text)
        label.font = .systemFont(ofSize: NSFont.smallSystemFontSize, weight: .semibold)
        label.textColor = .labelColor
        label.alignment = .center
        label.translatesAutoresizingMaskIntoConstraints = false

        let strip = NSView(frame: NSRect(x: 0, y: 0, width: 400, height: 22))
        strip.wantsLayer = true
        strip.layer?.backgroundColor = NSColor.systemOrange.withAlphaComponent(0.28).cgColor
        strip.addSubview(label)
        NSLayoutConstraint.activate([
            label.centerXAnchor.constraint(equalTo: strip.centerXAnchor),
            label.centerYAnchor.constraint(equalTo: strip.centerYAnchor),
        ])
        strip.setAccessibilityLabel(text)

        let controller = NSTitlebarAccessoryViewController()
        controller.view = strip
        controller.layoutAttribute = .bottom
        return controller
    }

    static func makeAlert(_ view: AlertView) -> NSAlert {
        let alert = NSAlert()
        if let icon = Artwork.appIcon { alert.icon = icon }
        // A word joiner keeps "I/O" on one line; the narrow alert otherwise breaks it after the slash.
        let joined: (String) -> String = { $0.replacingOccurrences(of: "I/O", with: "I/\u{2060}O") }
        alert.messageText = joined(view.title)
        alert.informativeText = joined(view.message)
        if case .failed = view.kind { alert.alertStyle = .critical } else { alert.alertStyle = .warning }
        for (index, title) in view.buttons.enumerated() {
            let button = alert.addButton(withTitle: title)
            if index == 0 { button.keyEquivalent = "\r" }
            if index == 1 { button.keyEquivalent = "\u{1b}" }
        }
        return alert
    }
}

final class AppController: NSObject, NSApplicationDelegate, NSWindowDelegate, NSMenuItemValidation {
    private(set) var options: Options
    private let scheduler = MainQueueScheduler()
    private(set) var backend: UpdaterBackend?
    let settings: SettingsStore
    let appearance: AppearanceSetting
    private(set) var model: UpdaterModel!
    private(set) var window: NSWindow!
    private var content: UpdaterContent!
    private(set) var shownAlert: (view: AlertView, alert: NSAlert)?
#if DEMO
    private var selfCheck: SelfCheck?
#endif
    private var allowTerminate = false
    /// The Terms of Use: the sheet at launch, and the read-only window from the menu.
    private var termsSheet: TermsWindowController?
    private var termsViewer: TermsWindowController?
    private var loadedTerms: Terms?
    /// The engine's log, live (View > Show Log).
    private(set) lazy var logWindow = LogWindowController(logPath: { [weak self] in (self?.backend as? EngineBackend)?.logPath })

    init(options: Options, settings: SettingsStore = UserDefaultsStore()) {
        self.options = options
        self.settings = settings
        appearance = AppearanceSetting(store: settings)
    }

    // MARK: Launch

    func applicationDidFinishLaunching(_ notification: Notification) {
        if let icon = Artwork.appIcon { NSApp.applicationIconImage = icon }
        // Window, alerts and the About panel all take the app's appearance; nil follows the system.
        appearance.apply = { choice in NSApp.appearance = choice.appearance }
        NSApp.mainMenu = buildMenu()
        startModel()
        let (window, content) = WindowFactory.make(style: options.style, state: model.view, actions: actions)
        self.window = window
        self.content = content
        window.delegate = self
        window.center()
        window.makeKeyAndOrderFront(nil)
        syncAlert()
#if DEMO
        if options.selfCheck {
            selfCheck = SelfCheck(controller: self)
            selfCheck?.start()
        }
#endif
    }

    private var actions: WindowActions {
        WindowActions(
            leftButton: { [weak self] in self?.model.pressLeftButton() },
            rightButton: { [weak self] in self?.model.pressRightButton() },
            selectUnit: { [weak self] index in self?.model.selectUnit(at: index) })
    }

    private func startModel() {
        // The Terms of Use come first: every run on a unit (not the demo) needs this version
        // agreed to before the model asks anything of the backend.
#if DEMO
        let needsTerms = options.demo == nil
#else
        let needsTerms = true
#endif
        loadedTerms = TermsText.load()
        var agreement: TermsAgreement?
        if needsTerms {
            guard let terms = loadedTerms else {
                let alert = NSAlert()
                alert.messageText = "The Terms of Use are missing"
                alert.informativeText = "This copy of the updater is incomplete (Contents/Resources/TERMS.md). Download it again. Nothing was done."
                alert.addButton(withTitle: "Quit")
                alert.runModal()
                Darwin.exit(1)
            }
            agreement = TermsAgreement(terms: terms, store: settings)
        }
#if DEMO
        if let scenario = options.demo {
            backend = DemoBackend(scenario: scenario, speed: options.speed, scheduler: scheduler)
        } else {
            backend = AppController.makeEngineBackend()
        }
#else
        backend = AppController.makeEngineBackend()
#endif
        if let engine = backend as? EngineBackend {
            engine.logHandler = { [weak self] lines in self?.logWindow.append(lines) }
        }
        model = UpdaterModel(backend: backend, style: options.style, scheduler: scheduler, pace: 1 / options.speed, terms: agreement)
        model.onChange = { [weak self] in self?.modelChanged() }
        model.onTerminate = { [weak self] in
            DispatchQueue.main.async {
                self?.allowTerminate = true
                NSApp.terminate(nil)
            }
        }
        model.start()
    }

    /// The engine on the real USB transport, with the images in Resources/Firmware and the log in
    /// ~/Library/Logs/SymphonyFirmwareUpdater. nil when this build cannot reach a unit.
    static func makeEngineBackend() -> EngineBackend? {
        guard symfw_real_transport_linked() != 0, let resources = Bundle.main.resourceURL else { return nil }
        let images = resources.appendingPathComponent("Firmware", isDirectory: true).path
        let logs = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Library/Logs/SymphonyFirmwareUpdater", isDirectory: true)
        let formatter = DateFormatter()
        formatter.locale = Locale(identifier: "en_US_POSIX")
        formatter.dateFormat = "yyyyMMdd-HHmmss"
        let logPath = logs.appendingPathComponent("updater-\(formatter.string(from: Date()))-\(getpid()).log").path
        return EngineBackend(executor: DispatchEngineExecutor(), ownSoftware: MaestroSoftware(), keepAwake: PowerAssertionKeepAwake()) { callbacks in
            do {
                try FileManager.default.createDirectory(at: logs, withIntermediateDirectories: true)
            } catch {
                return .failure(EngineSessionError("The log folder \(logs.path) cannot be created."))
            }
            var error: UnsafeMutablePointer<CChar>?
            guard let session = symfw_session_new_real(images, logPath, callbacks, &error) else {
                let text = error.map { String(cString: $0) } ?? "the engine could not be started"
                symfw_string_free(error)
                return .failure(EngineSessionError("The engine could not be started: \(text)."))
            }
            return .success(session)
        }
    }

    private func modelChanged() {
        guard content != nil else { return }
        content.apply(model.view)
        syncAlert()
    }

    // MARK: Alerts

    /// Shows the model's alert as a sheet, and takes down one the model no longer wants.
    private func syncAlert() {
        syncTerms()
        if case .terms? = model.view.alert?.kind { return }
        let wanted = model.view.alert
        if let shown = shownAlert {
            if shown.view == wanted { return }
            shownAlert = nil
            window.endSheet(shown.alert.window, returnCode: .abort)
        }
        guard let wanted else { return }
        let alert = WindowFactory.makeAlert(wanted)
        shownAlert = (wanted, alert)
        let source = model
        alert.beginSheetModal(for: window) { [weak self] response in
            guard let self, let shown = self.shownAlert, shown.alert === alert, source === self.model else { return }
            let index = response.rawValue - NSApplication.ModalResponse.alertFirstButtonReturn.rawValue
            guard index >= 0, index < wanted.buttons.count else { return }
            self.shownAlert = nil
            self.model.answerAlert(index)
        }
    }

    /// The Terms of Use sheet, while the model waits for "I Agree".
    private func syncTerms() {
        let wanted = model.view.alert.flatMap { view -> AlertView? in
            if case .terms = view.kind { return view }
            return nil
        }
        if let sheet = termsSheet, wanted == nil {
            termsSheet = nil
            window.endSheet(sheet.window)
        }
        guard let wanted, termsSheet == nil, let terms = loadedTerms else { return }
        let source = model
        let sheet = TermsWindowController(terms: terms, buttons: wanted.buttons) { [weak self] index in
            guard let self, source === self.model, let shown = self.termsSheet else { return }
            self.termsSheet = nil
            self.window.endSheet(shown.window)
            self.model.answerAlert(index)
        }
        termsSheet = sheet
        window.beginSheet(sheet.window)
    }

    @objc func showTerms() {
        if let viewer = termsViewer {
            viewer.window.makeKeyAndOrderFront(nil)
            return
        }
        guard let terms = loadedTerms else { NSSound.beep(); return }
        let viewer = TermsWindowController(terms: terms, buttons: ["Close"]) { [weak self] _ in
            self?.termsViewer?.window.orderOut(nil)
            self?.termsViewer = nil
        }
        viewer.window.isReleasedWhenClosed = false
        viewer.window.center()
        termsViewer = viewer
        viewer.window.makeKeyAndOrderFront(nil)
    }

    // MARK: Quit

    func applicationWillTerminate(_ notification: Notification) {
#if DEMO
        if options.selfCheck {
            print("self-check: ok: the app is terminating normally")
            fflush(stdout)
        }
#endif
    }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        // Not agreed yet: nothing was started, so Quit just quits.
        if model?.termsPending == true { return .terminateNow }
        // Checked again here: nothing may end the process while an image is being written.
        if backend?.quitPermission == .refusedWriteInProgress {
            model.requestQuit()
            return .terminateCancel
        }
        if allowTerminate || model.terminated { return .terminateNow }
        model.requestQuit()
        return .terminateCancel
    }

    func windowShouldClose(_ sender: NSWindow) -> Bool {
        model.requestQuit()
        return false
    }

    // MARK: Menu

    func buildMenu() -> NSMenu {
        let name = Wording.windowTitle
        let main = NSMenu()

        let appItem = NSMenuItem()
        let appMenu = NSMenu()
        let version = Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String
        appMenu.addItem(withTitle: "About \(name)" + (version.map { " \($0)" } ?? ""), action: #selector(showAbout), keyEquivalent: "").target = self
        appMenu.addItem(withTitle: "Terms of Use\u{2026}", action: #selector(showTerms), keyEquivalent: "").target = self
        appMenu.addItem(.separator())
        appMenu.addItem(withTitle: "Hide \(name)", action: #selector(NSApplication.hide(_:)), keyEquivalent: "h")
        let hideOthers = appMenu.addItem(withTitle: "Hide Others", action: #selector(NSApplication.hideOtherApplications(_:)), keyEquivalent: "h")
        hideOthers.keyEquivalentModifierMask = [.command, .option]
        appMenu.addItem(withTitle: "Show All", action: #selector(NSApplication.unhideAllApplications(_:)), keyEquivalent: "")
        appMenu.addItem(.separator())
        appMenu.addItem(withTitle: "Quit \(name)", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        appItem.submenu = appMenu
        main.addItem(appItem)

        let viewItem = NSMenuItem()
        let viewMenu = NSMenu(title: "View")
        viewMenu.addItem(.sectionHeader(title: "Appearance"))
        for choice in AppearanceChoice.allCases {
            let item = viewMenu.addItem(withTitle: choice.menuTitle, action: #selector(chooseAppearance(_:)), keyEquivalent: "")
            item.target = self
            item.representedObject = choice.rawValue
        }
        viewMenu.addItem(.separator())
        viewMenu.addItem(withTitle: "Show Log", action: #selector(showLog), keyEquivalent: "l").target = self
        viewItem.submenu = viewMenu
        main.addItem(viewItem)

#if DEMO
        if options.demo != nil {
            let demoItem = NSMenuItem()
            let demoMenu = NSMenu(title: "Demo")
            for scenario in DemoScenario.allCases {
                let item = demoMenu.addItem(withTitle: scenario.menuTitle, action: #selector(chooseScenario(_:)), keyEquivalent: "")
                item.target = self
                item.representedObject = scenario.rawValue
            }
            demoMenu.addItem(.separator())
            for style in WindowStyle.allCases {
                let item = demoMenu.addItem(withTitle: style == .classic ? "Classic Window" : "Modern Window",
                                            action: #selector(chooseStyle(_:)), keyEquivalent: "")
                item.target = self
                item.representedObject = style.rawValue
            }
            demoItem.submenu = demoMenu
            main.addItem(demoItem)
        }
#endif
        return main
    }

    func validateMenuItem(_ menuItem: NSMenuItem) -> Bool {
        if menuItem.action == #selector(chooseAppearance(_:)) {
            menuItem.state = (menuItem.representedObject as? String) == appearance.choice.rawValue ? .on : .off
        }
#if DEMO
        if menuItem.action == #selector(chooseScenario(_:)) {
            menuItem.state = (menuItem.representedObject as? String) == options.demo?.rawValue ? .on : .off
            // As with Quit: not while a write is being simulated.
            return backend?.quitPermission != .refusedWriteInProgress && model.view.phase != .exit
        }
        if menuItem.action == #selector(chooseStyle(_:)) {
            menuItem.state = (menuItem.representedObject as? String) == options.style.rawValue ? .on : .off
        }
#endif
        return true
    }

    @objc func showLog() {
        logWindow.showWindow(nil)
    }

    @objc private func chooseAppearance(_ sender: NSMenuItem) {
        guard let raw = sender.representedObject as? String, let choice = AppearanceChoice(rawValue: raw) else { return }
        appearance.choice = choice
    }

    @objc func showAbout() {
        NSApp.activate(ignoringOtherApps: true)
        let info = Bundle.main.infoDictionary ?? [:]
        let version = info["CFBundleShortVersionString"] as? String ?? "?"
        let build = info["CFBundleVersion"] as? String ?? "?"
        NSApp.orderFrontStandardAboutPanel(options: [
            .applicationName: Wording.windowTitle,
            .applicationVersion: version,
            .version: "build \(build), engine \(EngineBackend.engineVersion)",
            .credits: NSAttributedString(
                string: "An unofficial updater for the Symphony I/O (first generation).",
                attributes: [.font: NSFont.systemFont(ofSize: NSFont.smallSystemFontSize), .foregroundColor: NSColor.secondaryLabelColor]),
        ])
    }

#if DEMO
    @objc private func chooseScenario(_ sender: NSMenuItem) {
        guard let raw = sender.representedObject as? String, let scenario = DemoScenario(rawValue: raw) else { return }
        guard backend?.quitPermission != .refusedWriteInProgress else { return }
        model.onChange = nil
        model.onTerminate = nil
        backend?.cancelUpdate()
        if let shown = shownAlert {
            shownAlert = nil
            window.endSheet(shown.alert.window, returnCode: .abort)
        }
        options.demo = scenario
        startModel()
        modelChanged()
    }

    @objc private func chooseStyle(_ sender: NSMenuItem) {
        guard let raw = sender.representedObject as? String, let style = WindowStyle(rawValue: raw), style != options.style else { return }
        options.style = style
        model.style = style
        let newContent = WindowFactory.makeContent(style: style, state: model.view, actions: actions)
        WindowFactory.install(newContent, in: window)
        content = newContent
        modelChanged()
    }
#endif
}
