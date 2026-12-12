import AppKit

/// The engine's log, live: every line as the engine writes it to the log file in
/// ~/Library/Logs/SymphonyFirmwareUpdater. A window of its own (View > Show Log), so that the
/// updater's window keeps its size and layout.
final class LogWindowController: NSWindowController, NSWindowDelegate {
    private let textView: NSTextView
    private let pathLabel = NSTextField(labelWithString: "")
    private var logPath: () -> String?
    /// Lines kept on screen; older ones stay in the file.
    static let lineLimit = 5000
    private var lineCount = 0

    init(logPath: @escaping () -> String?) {
        self.logPath = logPath
        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 760, height: 420),
                              styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
        window.title = "Log"
        window.isReleasedWhenClosed = false
        window.minSize = NSSize(width: 420, height: 200)
        window.setFrameAutosaveName("SymphonyFirmwareUpdaterLog")

        let scroll = NSTextView.scrollableTextView()
        scroll.hasHorizontalScroller = true
        textView = scroll.documentView as! NSTextView
        textView.isEditable = false
        textView.isRichText = false
        textView.font = .monospacedSystemFont(ofSize: NSFont.smallSystemFontSize, weight: .regular)
        textView.textContainer?.widthTracksTextView = false
        textView.textContainer?.containerSize = NSSize(width: CGFloat.greatestFiniteMagnitude, height: CGFloat.greatestFiniteMagnitude)
        textView.isHorizontallyResizable = true
        textView.setAccessibilityLabel("Engine log")

        pathLabel.lineBreakMode = .byTruncatingMiddle
        pathLabel.textColor = .secondaryLabelColor
        pathLabel.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        let reveal = NSButton(title: "Show in Finder", target: nil, action: #selector(revealLogFile))
        reveal.controlSize = .small

        let bar = NSStackView(views: [pathLabel, reveal])
        bar.orientation = .horizontal
        bar.edgeInsets = NSEdgeInsets(top: 6, left: 10, bottom: 6, right: 10)
        pathLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)

        let stack = NSStackView(views: [scroll, bar])
        stack.orientation = .vertical
        stack.spacing = 0
        stack.alignment = .leading
        scroll.translatesAutoresizingMaskIntoConstraints = false
        bar.translatesAutoresizingMaskIntoConstraints = false
        window.contentView = stack
        NSLayoutConstraint.activate([
            scroll.widthAnchor.constraint(equalTo: stack.widthAnchor),
            bar.widthAnchor.constraint(equalTo: stack.widthAnchor),
        ])
        super.init(window: window)
        reveal.target = self
        window.delegate = self
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("not used") }

    /// Adds lines at the end; keeps the view at the end when it was there.
    func append(_ lines: [String]) {
        guard !lines.isEmpty, let storage = textView.textStorage else { return }
        let atEnd = isScrolledToEnd
        let attributes: [NSAttributedString.Key: Any] = [.font: textView.font as Any, .foregroundColor: NSColor.textColor]
        storage.beginEditing()
        storage.append(NSAttributedString(string: lines.joined(separator: "\n") + "\n", attributes: attributes))
        lineCount += lines.count
        if lineCount > LogWindowController.lineLimit {
            // Drop whole lines from the top.
            let text = storage.string as NSString
            var cut = 0
            var drop = lineCount - LogWindowController.lineLimit
            while drop > 0, cut < text.length {
                let range = text.lineRange(for: NSRange(location: cut, length: 0))
                cut = NSMaxRange(range)
                drop -= 1
            }
            storage.deleteCharacters(in: NSRange(location: 0, length: cut))
            lineCount = LogWindowController.lineLimit
        }
        storage.endEditing()
        if atEnd { textView.scrollToEndOfDocument(nil) }
        updatePath()
    }

    private var isScrolledToEnd: Bool {
        guard let scroll = textView.enclosingScrollView else { return true }
        let visible = scroll.contentView.bounds
        return visible.maxY >= textView.bounds.height - 4
    }

    func updatePath() {
        pathLabel.stringValue = logPath() ?? "The log file is created when the updater first looks for a unit."
    }

    @objc private func revealLogFile() {
        guard let path = logPath() else { return }
        NSWorkspace.shared.activateFileViewerSelecting([URL(fileURLWithPath: path)])
    }

    override func showWindow(_ sender: Any?) {
        updatePath()
        super.showWindow(sender)
        textView.scrollToEndOfDocument(nil)
    }
}
