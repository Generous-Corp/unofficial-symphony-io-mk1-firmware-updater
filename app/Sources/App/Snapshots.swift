#if DEMO
// Demo and verification code: compiled only with -D DEMO (see build.sh).
import AppKit

/// `--snapshot DIR`: drives the real model to each state on a manual clock, builds the real
/// window for it (the same `WindowFactory` the running app uses), and writes what the window's
/// own views draw into PNG files. Nothing is shown on screen and nothing is drawn by hand; an
/// alert is the real NSAlert, rendered the same way and placed over the window it belongs to.
enum Snapshots {
    private struct Shot {
        let name: String
        let scenario: DemoScenario?
        let drive: (UpdaterModel, ManualScheduler, DemoBackend?) -> Void
    }

    private static func settled(_ model: UpdaterModel) -> Bool {
        model.view.alert != nil || model.view.phase == .upToDate || model.view.phase == .updateAvailable
    }

    /// Launch alert answered, then on until a unit is shown or an alert comes up.
    private static func toUnit(_ model: UpdaterModel, _ clock: ManualScheduler) {
        model.start()
        model.answerAlert(0)
        clock.run(until: { settled(model) })
    }

    private static func toSecondaryWrite(_ model: UpdaterModel, _ clock: ManualScheduler) {
        toUnit(model, clock)
        model.pressRightButton()
        let wanted = Wording(model.style).status(.updating(.secondaryIO, moduleType: .ad16))
        clock.run(until: { model.view.status == wanted })
    }

    private static let shots: [Shot] = [
        Shot(name: "01-launch-alert", scenario: .secondaryOnly) { model, _, _ in
            model.start()
        },
        Shot(name: "02-update-available", scenario: .secondaryOnly) { model, clock, _ in
            toUnit(model, clock)
        },
        Shot(name: "03-updating", scenario: .secondaryOnly) { model, clock, _ in
            toSecondaryWrite(model, clock)
            clock.advance(by: DemoBackend.Timing.sectionPrepare + DemoBackend.Timing.sectionWrite * 0.5)
        },
        Shot(name: "04-finished", scenario: .secondaryOnly) { model, clock, _ in
            toUnit(model, clock)
            model.pressRightButton()
            clock.run(until: { model.view.alert != nil })
        },
        Shot(name: "05-up-to-date", scenario: .upToDate) { model, clock, _ in
            toUnit(model, clock)
        },
        Shot(name: "06-failure", scenario: .failSecondary) { model, clock, _ in
            toUnit(model, clock)
            model.pressRightButton()
            clock.run(until: { model.view.alert != nil })
        },
        Shot(name: "07-apogee-software", scenario: .apogeeSoftwareRunning) { model, clock, _ in
            toUnit(model, clock)
        },
        Shot(name: "08-no-unit", scenario: .noUnit) { model, clock, _ in
            toUnit(model, clock)
        },
        Shot(name: "09-two-units", scenario: .twoUnits) { model, clock, _ in
            toUnit(model, clock)
        },
        Shot(name: "10-two-units-second", scenario: .twoUnits) { model, clock, _ in
            toUnit(model, clock)
            model.selectUnit(at: 1)
            clock.run(until: { model.view.phase == .upToDate })
        },
        Shot(name: "11-safe-images", scenario: .safeImages) { model, clock, _ in
            toUnit(model, clock)
        },
        Shot(name: "12-everything", scenario: .everything) { model, clock, _ in
            toUnit(model, clock)
        },
        Shot(name: "13-everything-updating", scenario: .everything) { model, clock, _ in
            toUnit(model, clock)
            model.pressRightButton()
            let wanted = Wording(model.style).status(.updating(.usbAudio, moduleType: nil))
            clock.run(until: { model.view.status == wanted })
            clock.advance(by: DemoBackend.Timing.sectionPrepare + DemoBackend.Timing.sectionWrite * 0.6)
        },
        Shot(name: "14-update-mode", scenario: .updateMode) { model, clock, _ in
            toUnit(model, clock)
        },
        Shot(name: "15-maestro-running", scenario: .maestroRunning) { model, clock, _ in
            toUnit(model, clock)
        },
        Shot(name: "16-force-alert", scenario: .upToDate) { model, clock, _ in
            toUnit(model, clock)
            model.pressLeftButton()
        },
        Shot(name: "17-quit-refused", scenario: .secondaryOnly) { model, clock, _ in
            toSecondaryWrite(model, clock)
            clock.advance(by: DemoBackend.Timing.sectionPrepare + DemoBackend.Timing.sectionWrite * 0.3)
            model.requestQuit()
        },
        Shot(name: "18-after-update", scenario: .secondaryOnly) { model, clock, _ in
            toUnit(model, clock)
            model.pressRightButton()
            clock.run(until: { model.view.alert != nil })
            model.answerAlert(0)
            clock.run(until: { settled(model) })
        },
        Shot(name: "19-exit-alert", scenario: .secondaryOnly) { model, clock, _ in
            toUnit(model, clock)
            model.pressRightButton()
            clock.run(until: { model.view.alert != nil })
            model.answerAlert(1)
            clock.run(until: { model.view.alert != nil })
        },
        Shot(name: "20-not-connected", scenario: nil) { model, _, _ in
            model.start()
        },
    ]

    static func run(directory: URL) -> Bool {
        if let icon = Artwork.appIcon { NSApp.applicationIconImage = icon }
        var ok = true
        var written = 0
        // The shipping look only; the classic style stays in the code for the demo menu.
        for style in [WindowStyle.modern] {
            for (appearanceName, folder) in [(NSAppearance.Name.aqua, "light"), (NSAppearance.Name.darkAqua, "dark")] {
                let target = directory.appendingPathComponent(style.rawValue).appendingPathComponent(folder)
                do {
                    try FileManager.default.createDirectory(at: target, withIntermediateDirectories: true)
                } catch {
                    FileHandle.standardError.write(Data("cannot create \(target.path): \(error.localizedDescription)\n".utf8))
                    return false
                }
                NSApp.appearance = NSAppearance(named: appearanceName)
                for shot in shots {
                    let clock = ManualScheduler()
                    let backend = shot.scenario.map { DemoBackend(scenario: $0, scheduler: clock) }
                    let model = UpdaterModel(backend: backend, style: style, scheduler: clock)
                    shot.drive(model, clock, backend)
                    let url = target.appendingPathComponent(shot.name + ".png")
                    if let image = render(state: model.view, style: style), write(image, to: url) {
                        written += 1
                    } else {
                        FileHandle.standardError.write(Data("failed: \(url.path)\n".utf8))
                        ok = false
                    }
                }
            }
        }
        // The real View menu, opened for a moment so that its own window can be rendered.
        for (appearanceName, folder) in [(NSAppearance.Name.aqua, "light"), (NSAppearance.Name.darkAqua, "dark")] {
            NSApp.appearance = NSAppearance(named: appearanceName)
            let url = directory.appendingPathComponent("modern").appendingPathComponent(folder).appendingPathComponent("21-appearance-menu.png")
            if let image = renderViewMenu(), write(image, to: url) {
                written += 1
            } else {
                FileHandle.standardError.write(Data("failed: \(url.path)\n".utf8))
                ok = false
            }
        }
        NSApp.appearance = nil
        let icons = directory.appendingPathComponent("icons")
        let iconCount = renderIcons(to: icons)
        if iconCount == 0 { ok = false }
        print("wrote \(written) window images and \(iconCount) icon images under \(directory.path)")
        return ok
    }

    // MARK: Rendering the real views

    private static let scale: CGFloat = 2

    private static func bitmap(width: CGFloat, height: CGFloat) -> NSBitmapImageRep? {
        guard let rep = NSBitmapImageRep(
            bitmapDataPlanes: nil, pixelsWide: Int((width * scale).rounded()), pixelsHigh: Int((height * scale).rounded()),
            bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
            colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0) else { return nil }
        rep.size = NSSize(width: width, height: height)
        return rep
    }

    /// What `view` itself draws, at 2x.
    private static func capture(_ view: NSView) -> NSBitmapImageRep? {
        guard let rep = bitmap(width: view.bounds.width, height: view.bounds.height) else { return nil }
        view.effectiveAppearance.performAsCurrentDrawingAppearance {
            view.cacheDisplay(in: view.bounds, to: rep)
        }
        return rep
    }

    private static func settle(_ window: NSWindow) {
        window.layoutIfNeeded()
        window.displayIfNeeded()
        RunLoop.current.run(until: Date().addingTimeInterval(0.03))
        window.layoutIfNeeded()
        window.displayIfNeeded()
    }

    /// The View menu as the running app builds it (choice: Automatic), popped up and rendered
    /// from its own window's views, then dismissed.
    private static func renderViewMenu() -> NSBitmapImageRep? {
        let controller = AppController(options: Options(), settings: MemorySettingsStore())
        guard let menu = controller.buildMenu().items.compactMap(\.submenu).first(where: { $0.title == "View" }) else { return nil }
        var result: NSBitmapImageRep?
        let timer = Timer(timeInterval: 0.35, repeats: false) { _ in
            for window in NSApp.windows where window.isVisible {
                guard String(describing: type(of: window)).contains("Menu"), let view = window.contentView?.superview ?? window.contentView,
                      let items = capture(view) else { continue }
                result = onMenuBackground(items)
            }
            menu.cancelTrackingWithoutAnimation()
        }
        RunLoop.current.add(timer, forMode: .common)
        withExtendedLifetime(controller) {
            _ = menu.popUp(positioning: nil, at: NSPoint(x: 120, y: 400), in: nil)
        }
        timer.invalidate()
        return result
    }

    /// The menu's items are the menu's own drawing. Its translucent material is drawn by the
    /// window server and does not come out of `cacheDisplay`, so a plain rounded background in
    /// the appearance's menu colour stands in for it here.
    private static func onMenuBackground(_ items: NSBitmapImageRep) -> NSBitmapImageRep? {
        let margin: CGFloat = 20
        guard let canvas = bitmap(width: items.size.width + 2 * margin, height: items.size.height + 2 * margin),
              let context = NSGraphicsContext(bitmapImageRep: canvas) else { return nil }
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = context
        let rect = NSRect(x: margin, y: margin, width: items.size.width, height: items.size.height)
        NSApp.effectiveAppearance.performAsCurrentDrawingAppearance {
            NSColor.underPageBackgroundColor.setFill()
            NSRect(origin: .zero, size: canvas.size).fill()
            let shadow = NSShadow()
            shadow.shadowColor = NSColor.black.withAlphaComponent(0.3)
            shadow.shadowBlurRadius = 10
            shadow.shadowOffset = NSSize(width: 0, height: -3)
            NSGraphicsContext.saveGraphicsState()
            shadow.set()
            NSColor.windowBackgroundColor.setFill()
            NSBezierPath(roundedRect: rect, xRadius: 8, yRadius: 8).fill()
            NSGraphicsContext.restoreGraphicsState()
        }
        items.draw(in: rect, from: .zero, operation: .sourceOver, fraction: 1, respectFlipped: false, hints: nil)
        NSGraphicsContext.restoreGraphicsState()
        return canvas
    }

    private static func render(state: ViewState, style: WindowStyle) -> NSBitmapImageRep? {
        let (window, _) = WindowFactory.make(style: style, state: state, actions: WindowActions(), drawAsKey: true)
        settle(window)
        guard let frameView = window.contentView?.superview, let base = capture(frameView) else { return nil }
        guard let alertView = state.alert else { return base }

        let alert = WindowFactory.makeAlert(alertView)
        alert.window.appearance = NSApp.effectiveAppearance
        alert.layout()
        settle(alert.window)
        guard let alertContent = alert.window.contentView, let sheet = capture(alertContent) else { return nil }
        return compose(window: base, sheet: sheet)
    }

    /// The alert's own rendering, centred over the window's own rendering, the window dimmed
    /// as it is under a sheet. The canvas grows when the alert is taller than the window.
    private static func compose(window: NSBitmapImageRep, sheet: NSBitmapImageRep) -> NSBitmapImageRep? {
        let margin: CGFloat = 16
        let width = max(window.size.width, sheet.size.width + 2 * margin)
        let height = max(window.size.height, sheet.size.height + 2 * margin)
        guard let canvas = bitmap(width: width, height: height), let context = NSGraphicsContext(bitmapImageRep: canvas) else { return nil }
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = context
        let windowRect = NSRect(x: ((width - window.size.width) / 2).rounded(), y: height - window.size.height,
                                width: window.size.width, height: window.size.height)
        window.draw(in: windowRect, from: .zero, operation: .sourceOver, fraction: 1, respectFlipped: false, hints: nil)
        NSColor.black.withAlphaComponent(0.25).setFill()
        NSBezierPath(roundedRect: windowRect, xRadius: 10, yRadius: 10).fill()

        let sheetRect = NSRect(x: ((width - sheet.size.width) / 2).rounded(),
                               y: (windowRect.midY - sheet.size.height / 2).rounded().clamped(margin, height - margin - sheet.size.height),
                               width: sheet.size.width, height: sheet.size.height)
        let shadow = NSShadow()
        shadow.shadowColor = NSColor.black.withAlphaComponent(0.35)
        shadow.shadowBlurRadius = 18
        shadow.shadowOffset = NSSize(width: 0, height: -6)
        NSGraphicsContext.saveGraphicsState()
        shadow.set()
        NSApp.effectiveAppearance.performAsCurrentDrawingAppearance {
            NSColor.windowBackgroundColor.setFill()
            NSBezierPath(roundedRect: sheetRect, xRadius: 14, yRadius: 14).fill()
        }
        NSGraphicsContext.restoreGraphicsState()
        NSGraphicsContext.saveGraphicsState()
        NSBezierPath(roundedRect: sheetRect, xRadius: 14, yRadius: 14).addClip()
        sheet.draw(in: sheetRect, from: .zero, operation: .sourceOver, fraction: 1, respectFlipped: false, hints: nil)
        NSGraphicsContext.restoreGraphicsState()
        NSGraphicsContext.restoreGraphicsState()
        return canvas
    }

    private static func write(_ rep: NSBitmapImageRep, to url: URL) -> Bool {
        guard let data = rep.representation(using: .png, properties: [:]) else { return false }
        do {
            try data.write(to: url)
            return true
        } catch {
            return false
        }
    }

    // MARK: Icon candidates

    private static let iconSizes = [512, 128, 32, 16]

    /// `image` at exactly `pixels` x `pixels`, using the .icns representation made for that size.
    private static func iconBitmap(_ image: NSImage, pixels: Int, background: NSColor, magnify: Int = 1) -> NSBitmapImageRep? {
        guard let small = NSBitmapImageRep(
            bitmapDataPlanes: nil, pixelsWide: pixels, pixelsHigh: pixels, bitsPerSample: 8, samplesPerPixel: 4,
            hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0),
            let context = NSGraphicsContext(bitmapImageRep: small) else { return nil }
        small.size = NSSize(width: pixels, height: pixels)
        let rect = NSRect(x: 0, y: 0, width: pixels, height: pixels)
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = context
        background.setFill()
        rect.fill()
        let best = image.representations
            .filter { $0.pixelsWide >= pixels }
            .min { $0.pixelsWide < $1.pixelsWide } ?? image.representations.max { $0.pixelsWide < $1.pixelsWide }
        context.imageInterpolation = .high
        best?.draw(in: rect, from: .zero, operation: .sourceOver, fraction: 1, respectFlipped: false, hints: nil)
        NSGraphicsContext.restoreGraphicsState()
        guard magnify > 1 else { return small }

        let big = pixels * magnify
        guard let large = NSBitmapImageRep(
            bitmapDataPlanes: nil, pixelsWide: big, pixelsHigh: big, bitsPerSample: 8, samplesPerPixel: 4,
            hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0),
            let largeContext = NSGraphicsContext(bitmapImageRep: large) else { return nil }
        large.size = NSSize(width: big, height: big)
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = largeContext
        largeContext.imageInterpolation = .none
        small.draw(in: NSRect(x: 0, y: 0, width: big, height: big), from: .zero, operation: .copy, fraction: 1, respectFlipped: false, hints: nil)
        NSGraphicsContext.restoreGraphicsState()
        return large
    }

    /// Each candidate at each size on a light and a dark background, plus one contact sheet per
    /// background that also shows the 32 and 16 pixel icons magnified 8 times, pixel for pixel.
    private static func renderIcons(to directory: URL) -> Int {
        try? FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let candidates = [("updater", Artwork.updaterIconName), ("maestro", Artwork.maestroIconName)]
        let backgrounds = [("light", NSColor(srgbRed: 0.93, green: 0.93, blue: 0.94, alpha: 1)),
                           ("dark", NSColor(srgbRed: 0.12, green: 0.12, blue: 0.13, alpha: 1))]
        var count = 0
        for (backgroundName, background) in backgrounds {
            let gap = 24
            let rowHeight = 512 + gap
            let widths = [512, 128, 32, 16, 256, 128]
            let sheetWidth = widths.reduce(gap, { $0 + $1 + gap })
            let sheetHeight = candidates.count * rowHeight + gap
            guard let sheet = NSBitmapImageRep(
                bitmapDataPlanes: nil, pixelsWide: sheetWidth, pixelsHigh: sheetHeight, bitsPerSample: 8, samplesPerPixel: 4,
                hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0),
                let sheetContext = NSGraphicsContext(bitmapImageRep: sheet) else { continue }
            sheet.size = NSSize(width: sheetWidth, height: sheetHeight)
            NSGraphicsContext.saveGraphicsState()
            NSGraphicsContext.current = sheetContext
            background.setFill()
            NSRect(x: 0, y: 0, width: sheetWidth, height: sheetHeight).fill()
            NSGraphicsContext.restoreGraphicsState()

            for (row, (candidateName, resource)) in candidates.enumerated() {
                guard let image = Artwork.image(named: resource) else { continue }
                var x = gap
                let top = sheetHeight - gap - row * rowHeight
                var tiles: [(NSBitmapImageRep, Int)] = []
                for size in iconSizes {
                    guard let tile = iconBitmap(image, pixels: size, background: background) else { continue }
                    if write(tile, to: directory.appendingPathComponent("\(candidateName)-\(size)-\(backgroundName).png")) { count += 1 }
                    tiles.append((tile, size))
                }
                if let big32 = iconBitmap(image, pixels: 32, background: background, magnify: 8) { tiles.append((big32, 256)) }
                if let big16 = iconBitmap(image, pixels: 16, background: background, magnify: 8) { tiles.append((big16, 128)) }
                NSGraphicsContext.saveGraphicsState()
                NSGraphicsContext.current = sheetContext
                sheetContext.imageInterpolation = .none
                for (tile, size) in tiles {
                    tile.draw(in: NSRect(x: x, y: top - size, width: size, height: size), from: .zero, operation: .copy,
                              fraction: 1, respectFlipped: false, hints: nil)
                    x += size + gap
                }
                NSGraphicsContext.restoreGraphicsState()
            }
            if write(sheet, to: directory.appendingPathComponent("contact-sheet-\(backgroundName).png")) { count += 1 }
        }
        return count
    }
}

private extension CGFloat {
    func clamped(_ low: CGFloat, _ high: CGFloat) -> CGFloat {
        high < low ? low : Swift.min(Swift.max(self, low), high)
    }
}
#endif
