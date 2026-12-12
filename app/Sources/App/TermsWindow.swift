import AppKit

// The Terms of Use window: the full text of the bundled TERMS.md, scrollable, links clickable.
// As a sheet at launch with "I Agree" and "Quit"; from the menu (Terms of Use…) read-only.

enum TermsText {
    /// The bundled file (build.sh copies the repository's TERMS.md; there is no second copy).
    static func load() -> Terms? {
        guard let url = Bundle.main.url(forResource: "TERMS", withExtension: "md"),
              let text = try? String(contentsOf: url, encoding: .utf8) else { return nil }
        return Terms(text: text)
    }

    /// The Markdown shown as styled text: headings bold, **bold** bold, list items with a bullet,
    /// web and mail addresses as links. Every word of the file is shown.
    static func attributed(_ markdown: String) -> NSAttributedString {
        let body = NSFont.systemFont(ofSize: 13)
        let bold = NSFont.boldSystemFont(ofSize: 13)
        let out = NSMutableAttributedString()
        let paragraph = NSMutableParagraphStyle()
        paragraph.paragraphSpacing = 4
        for raw in markdown.components(separatedBy: "\n") {
            var line = raw
            var font = body
            if line.hasPrefix("# ") {
                line.removeFirst(2)
                font = NSFont.boldSystemFont(ofSize: 18)
            } else if line.hasPrefix("## ") {
                line.removeFirst(3)
                font = NSFont.boldSystemFont(ofSize: 14)
            } else if line.hasPrefix("- ") {
                line = "\u{2022} " + line.dropFirst(2)
            }
            // **bold** spans.
            let parts = line.components(separatedBy: "**")
            for (index, part) in parts.enumerated() {
                let isBold = index % 2 == 1 && font == body
                out.append(NSAttributedString(string: part, attributes: [
                    .font: isBold ? bold : font,
                    .foregroundColor: NSColor.textColor,
                    .paragraphStyle: paragraph,
                ]))
            }
            out.append(NSAttributedString(string: "\n", attributes: [.font: body]))
        }
        if let detector = try? NSDataDetector(types: NSTextCheckingResult.CheckingType.link.rawValue) {
            let text = out.string
            for match in detector.matches(in: text, range: NSRange(text.startIndex..., in: text)) {
                if let url = match.url { out.addAttribute(.link, value: url, range: match.range) }
            }
        }
        return out
    }
}

final class TermsWindowController: NSObject {
    let window: NSWindow
    private let onButton: (Int) -> Void

    /// `buttons`: the first is the default one (Return). `onButton` gets its index.
    init(terms: Terms, buttons: [String], onButton: @escaping (Int) -> Void) {
        self.onButton = onButton
        window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 620, height: 560),
                          styleMask: [.titled, .resizable], backing: .buffered, defer: false)
        window.title = "Terms of Use"
        window.isReleasedWhenClosed = false
        window.minSize = NSSize(width: 460, height: 360)
        super.init()

        let content = NSView()
        window.contentView = content

        let scroll = NSScrollView()
        scroll.hasVerticalScroller = true
        scroll.borderType = .bezelBorder
        scroll.translatesAutoresizingMaskIntoConstraints = false
        let text = NSTextView()
        text.isEditable = false
        text.isSelectable = true
        text.drawsBackground = true
        text.backgroundColor = .textBackgroundColor
        text.textContainerInset = NSSize(width: 12, height: 12)
        text.isVerticallyResizable = true
        text.autoresizingMask = [.width]
        text.textContainer?.widthTracksTextView = true
        text.textStorage?.setAttributedString(TermsText.attributed(terms.text))
        text.setAccessibilityLabel("Terms of Use")
        scroll.documentView = text
        content.addSubview(scroll)

        let row = NSStackView()
        row.orientation = .horizontal
        row.spacing = 12
        row.translatesAutoresizingMaskIntoConstraints = false
        // Laid out right to left: the default button rightmost, as in an alert.
        for (index, title) in buttons.enumerated().reversed() {
            let button = NSButton(title: title, target: self, action: #selector(pressed(_:)))
            button.tag = index
            button.bezelStyle = .rounded
            if index == 0 { button.keyEquivalent = "\r" }
            if title == "Quit" { button.keyEquivalent = "\u{1b}" }
            row.addArrangedSubview(button)
        }
        content.addSubview(row)

        NSLayoutConstraint.activate([
            scroll.topAnchor.constraint(equalTo: content.topAnchor, constant: 16),
            scroll.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 16),
            scroll.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -16),
            row.topAnchor.constraint(equalTo: scroll.bottomAnchor, constant: 12),
            row.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -16),
            row.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -14),
        ])
    }

    @objc private func pressed(_ sender: NSButton) { onButton(sender.tag) }
}
