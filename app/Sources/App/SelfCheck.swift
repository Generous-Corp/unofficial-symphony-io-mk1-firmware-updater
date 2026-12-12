#if DEMO
// Demo and verification code: compiled only with -D DEMO (see build.sh).
import AppKit

/// `--self-check`: runs the real app, on screen and on the real clock, through one whole demo
/// update, pressing the alerts' real buttons, and reports each step on standard output.
/// It ends by quitting the app the normal way; a step that does not happen in time ends the
/// process with status 1. It exists to prove the window, the sheets and Quit work together.
final class SelfCheck {
    private unowned let controller: AppController
    private var steps: [(name: String, ready: () -> Bool, act: () -> Void)] = []
    private var index = 0
    private var waited = 0.0
    private let tick = 0.05
    private let timeout = 60.0

    init(controller: AppController) {
        self.controller = controller
    }

    private func say(_ text: String) {
        print("self-check: \(text)")
        fflush(stdout)
    }

    private var model: UpdaterModel { controller.model }

    /// True when the model's alert is on screen as a sheet of the window.
    private func sheetUp(_ title: String) -> Bool {
        guard let shown = controller.shownAlert, shown.view.title == title, model.view.alert == shown.view else { return false }
        return controller.window.attachedSheet === shown.alert.window && shown.alert.window.isVisible
    }

    private func click(_ button: Int) {
        guard let shown = controller.shownAlert else { return }
        say("alert \"\(shown.view.title)\" -> \"\(shown.view.buttons[button])\"")
        shown.alert.buttons[button].performClick(nil)
    }

    private func menu(_ name: String) -> NSMenu? {
        NSApp.mainMenu?.items.compactMap(\.submenu).first(where: { $0.title == name })
    }

    /// Chooses a menu item the way a click does (validation, then the action).
    private func chooseItem(_ title: String, in name: String) {
        guard let menu = menu(name), let position = menu.items.firstIndex(where: { $0.title == title }) else {
            say("FAILED: no \(name) menu item \"\(title)\"")
            exit(1)
        }
        say("\(name) menu -> \"\(title)\"")
        menu.performActionForItem(at: position)
    }

    private func chooseDemoItem(_ title: String) { chooseItem(title, in: "Demo") }

    // MARK: Appearance

    private func isDark(_ appearance: NSAppearance) -> Bool {
        appearance.bestMatch(from: [.aqua, .darkAqua]) == .darkAqua
    }

    private var systemIsDark: Bool {
        UserDefaults.standard.string(forKey: "AppleInterfaceStyle") == "Dark"
    }

    private var aboutPanel: NSWindow? {
        NSApp.windows.first { $0 !== controller.window && $0 !== controller.shownAlert?.alert.window && $0.isVisible
            && texts(in: $0.contentView ?? NSView()).contains { $0.contains("Version") } }
    }

    /// The View menu's checked items, after the menu has validated them as it does when opened.
    private var checkedAppearanceItems: [String] {
        guard let view = menu("View") else { return [] }
        view.update()
        return view.items.filter { $0.state == .on }.map(\.title)
    }

    private func describe(_ appearance: NSAppearance) -> String { isDark(appearance) ? "dark" : "light" }

    /// True when `choice` is the stored and checked choice and the window, the alert sheet and
    /// the About panel all draw with it.
    private func appearanceIs(_ choice: AppearanceChoice) -> Bool {
        guard let sheet = controller.shownAlert?.alert.window, let about = aboutPanel else { return false }
        let wantDark = choice == .dark || (choice == .automatic && systemIsDark)
        let appName: NSAppearance.Name? = choice == .automatic ? nil : (choice == .dark ? .darkAqua : .aqua)
        return controller.appearance.choice == choice
            && controller.settings.string(forKey: AppearanceSetting.key) == choice.rawValue
            && NSApp.appearance?.name == appName
            && checkedAppearanceItems == [choice.menuTitle]
            && isDark(controller.window.effectiveAppearance) == wantDark
            && isDark(sheet.effectiveAppearance) == wantDark
            && isDark(about.effectiveAppearance) == wantDark
    }

    private func sayAppearance() {
        let sheet = controller.shownAlert?.alert.window
        say("appearance: choice \(controller.appearance.choice.rawValue), stored \"\(controller.settings.string(forKey: AppearanceSetting.key) ?? "nothing")\", "
            + "app appearance \(NSApp.appearance?.name.rawValue ?? "nil (follows the system)"), checked: \(checkedAppearanceItems.joined(separator: ", ")); "
            + "window \(describe(controller.window.effectiveAppearance)), alert \(sheet.map { describe($0.effectiveAppearance) } ?? "-"), "
            + "About panel \(aboutPanel.map { describe($0.effectiveAppearance) } ?? "-"); system is \(systemIsDark ? "dark" : "light")")
    }

    private func onScreenWindows() -> [CGRect] {
        let list = CGWindowListCopyWindowInfo([.optionOnScreenOnly, .excludeDesktopElements], kCGNullWindowID) as? [[String: Any]] ?? []
        return list.compactMap { entry in
            guard (entry[kCGWindowOwnerPID as String] as? Int32) == getpid(),
                  let bounds = entry[kCGWindowBounds as String] as? NSDictionary else { return nil }
            return CGRect(dictionaryRepresentation: bounds)
        }
    }

    private func texts(in view: NSView) -> [String] {
        var found: [String] = []
        if let field = view as? NSTextField { found.append(field.stringValue) }
        if let textView = view as? NSTextView { found.append(textView.string) }
        for child in view.subviews { found += texts(in: child) }
        return found
    }

    func start() {
        let original = model.view.style
        let other: WindowStyle = original == .classic ? .modern : .classic
        let wording = Wording(original)
        if controller.options.demo == nil {
            // Without --demo there is nothing to run: the window says so, and Quit quits.
            steps = [
                ("the window is on screen in the 'not connected' state", { [unowned self] in
                    self.controller.window.isVisible && self.model.view.phase == .notConnected && self.controller.window.attachedSheet == nil
                }, { [unowned self] in
                    self.say("status \"\(self.model.view.status)\"; buttons: \(self.model.view.leftButton?.title ?? "-") / \(self.model.view.rightButton?.title ?? "-"); demo strip: \(self.model.view.titleBarNotice ?? "none")")
                    self.say("menu: \(NSApp.mainMenu?.items.compactMap { $0.submenu?.items.map(\.title).filter { !$0.isEmpty }.joined(separator: " | ") }.joined(separator: " || ") ?? "none")")
                self.say("pressing Quit")
                    self.model.pressRightButton()
                }),
            ]
            poll()
            return
        }
        // Every choice once, each one a change from the one before, ending on the one to leave.
        var appearanceOrder: [AppearanceChoice] = []
        for choice in [AppearanceChoice.dark, .light, .automatic, .dark, controller.options.selfCheckLeave] {
            if choice != (appearanceOrder.last ?? controller.appearance.choice) { appearanceOrder.append(choice) }
        }
        steps = [
            ("the window is on screen with the launch alert", { [unowned self] in
                self.controller.window.isVisible && self.sheetUp(wording.alert(.launch).title)
            }, { [unowned self] in
                let frame = self.controller.window.frame
                self.say("window \"\(self.controller.window.title)\" visible, frame \(Int(frame.width)) x \(Int(frame.height)), style \(self.model.view.style.rawValue)")
                self.say("at launch: appearance choice \(self.controller.appearance.choice.rawValue), app appearance \(NSApp.appearance?.name.rawValue ?? "nil (follows the system)"), window \(self.describe(self.controller.window.effectiveAppearance)), checked: \(self.checkedAppearanceItems.joined(separator: ", "))")
                self.say("window server lists \(self.onScreenWindows().count) on-screen window(s) for this process")
                self.say("menu: \(NSApp.mainMenu?.items.compactMap { $0.submenu?.items.map(\.title).filter { !$0.isEmpty }.joined(separator: " | ") }.joined(separator: " || ") ?? "none")")
                self.controller.showAbout()
            }),
            ("the About panel shows the version", { [unowned self] in
                NSApp.windows.contains { $0 !== self.controller.window && $0.isVisible && self.texts(in: $0.contentView ?? NSView()).contains { $0.contains("Version") } }
            }, { [unowned self] in
                for panel in NSApp.windows where panel !== self.controller.window && panel.isVisible {
                    let found = self.texts(in: panel.contentView ?? NSView()).filter { $0.contains("Version") }
                    guard let version = found.first else { continue }
                    self.say("About panel: \"\(version)\"")
                }
                self.sayAppearance()
                self.chooseItem(appearanceOrder[0].menuTitle, in: "View")
            }),
        ]
        for (position, choice) in appearanceOrder.enumerated() {
            steps.append(("View menu: \(choice.menuTitle) is stored, checked and applied to the window, the alert and the About panel", { [unowned self] in
                self.appearanceIs(choice)
            }, { [unowned self] in
                self.sayAppearance()
                if position + 1 < appearanceOrder.count {
                    self.chooseItem(appearanceOrder[position + 1].menuTitle, in: "View")
                } else {
                    self.aboutPanel?.close()
                    self.click(0)
                }
            }))
        }
        steps += [
            ("the unit is shown", { [unowned self] in
                self.model.view.phase == .updateAvailable && self.controller.window.attachedSheet == nil
            }, { [unowned self] in
                self.chooseDemoItem(other == .classic ? "Classic Window" : "Modern Window")
            }),
            ("Demo menu: the other window style is shown, same state", { [unowned self] in
                self.model.view.style == other && self.model.view.phase == .updateAvailable
            }, { [unowned self] in
                let frame = self.controller.window.frame
                self.say("style \(self.model.view.style.rawValue), frame \(Int(frame.width)) x \(Int(frame.height)), status \"\(self.model.view.status)\"")
                self.chooseDemoItem(original == .classic ? "Classic Window" : "Modern Window")
            }),
            ("Demo menu: back to the first style", { [unowned self] in
                self.model.view.style == original
            }, { [unowned self] in
                let frame = self.controller.window.frame
                self.say("style \(self.model.view.style.rawValue), frame \(Int(frame.width)) x \(Int(frame.height))")
                self.chooseDemoItem(DemoScenario.upToDate.menuTitle)
            }),
            ("Demo menu: another scenario starts from the launch alert", { [unowned self] in
                self.controller.options.demo == .upToDate && self.model.view.phase == .launch && self.sheetUp(wording.alert(.launch).title)
            }, { [unowned self] in
                self.click(0)
            }),
            ("the up-to-date unit is shown", { [unowned self] in
                self.model.view.phase == .upToDate && self.controller.window.attachedSheet == nil
            }, { [unowned self] in
                self.say("buttons: \(self.model.view.leftButton?.title ?? "-") / \(self.model.view.rightButton?.title ?? "-"); status \"\(self.model.view.status)\"")
                self.chooseDemoItem(DemoScenario.secondaryOnly.menuTitle)
            }),
            ("Demo menu: back to the first scenario", { [unowned self] in
                self.controller.options.demo == .secondaryOnly && self.model.view.phase == .launch && self.sheetUp(wording.alert(.launch).title)
            }, { [unowned self] in
                self.click(0)
            }),
            ("the unit is shown with an update available", { [unowned self] in
                self.model.view.phase == .updateAvailable && self.controller.window.attachedSheet == nil
            }, { [unowned self] in
                let rows = self.model.view.rows.map { "\($0.label) \($0.current) -> \($0.updater)" }.joined(separator: ", ")
                self.say("rows: \(rows)")
                self.say("buttons: \(self.model.view.leftButton?.title ?? "-") / \(self.model.view.rightButton?.title ?? "-"); status \"\(self.model.view.status)\"")
                self.model.pressRightButton()
            }),
            ("an image is being written", { [unowned self] in
                self.controller.backend?.quitPermission == .refusedWriteInProgress
            }, { [unowned self] in
                self.say("status \"\(self.model.view.status)\", \(self.model.view.percentText); asking the app to quit now")
                NSApp.terminate(nil)
            }),
            ("quit was refused with an alert", { [unowned self] in
                self.sheetUp(wording.alert(.quitRefused).title)
            }, { [unowned self] in
                self.say("still running, phase \(self.model.view.phase.rawValue)")
                self.click(0)
            }),
            ("the update finished", { [unowned self] in
                if case .success? = self.model.view.alert?.kind { return self.sheetUp(self.model.view.alert?.title ?? "") }
                return false
            }, { [unowned self] in
                let rows = self.model.view.rows.map { "\($0.label) \($0.current) -> \($0.updater)" }.joined(separator: ", ")
                self.say("rows: \(rows)")
                self.say("status \"\(self.model.view.status)\", \(self.model.view.percentText)")
                self.click(1)
            }),
            ("the exit alert is up", { [unowned self] in
                self.sheetUp(wording.alert(.exit).title)
            }, { [unowned self] in
                self.say("quitting")
                self.click(0)
            }),
        ]
        poll()
    }

    private func poll() {
        guard index < steps.count else { return }
        let step = steps[index]
        if step.ready() {
            say("ok: \(step.name)")
            index += 1
            waited = 0
            step.act()
        } else {
            waited += tick
            if waited > timeout {
                say("FAILED waiting for: \(step.name) (phase \(model.view.phase.rawValue), alert \(model.view.alert?.title ?? "none"))")
                exit(1)
            }
        }
        DispatchQueue.main.asyncAfter(deadline: .now() + tick) { [weak self] in self?.poll() }
    }
}
#endif
