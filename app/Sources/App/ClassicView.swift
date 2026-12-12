import AppKit

/// What a window's content reports back to the controller.
struct WindowActions {
    var leftButton: () -> Void = {}
    var rightButton: () -> Void = {}
    var selectUnit: (Int) -> Void = { _ in }
}

/// A window style's content view.
protocol UpdaterContent: NSView {
    func apply(_ state: ViewState)
}

/// The original window, laid out from the frames of its MainMenu.xib (484 x 303), with
/// current controls and fonts. One addition: a line for notes under the status line.
final class ClassicView: NSView, UpdaterContent {
    static let contentSize = NSSize(width: 484, height: 303)

    private let actions: WindowActions
    private let popUp = NSPopUpButton(frame: NSRect(x: 183, y: 265, width: 284, height: 26), pullsDown: false)
    private let artwork = NSImageView(frame: NSRect(x: 10, y: 128, width: 100, height: 110))
    private let currentBox = NSBox(frame: NSRect(x: 119, y: 188, width: 348, height: 67))
    private let updaterBox = NSBox(frame: NSRect(x: 119, y: 106, width: 348, height: 64))
    private var currentLabels: [NSTextField] = []
    private var currentValues: [NSTextField] = []
    private var updaterLabels: [NSTextField] = []
    private var updaterValues: [NSTextField] = []
    private let progressBar = NSProgressIndicator(frame: NSRect(x: 17, y: 70, width: 410, height: 20))
    private let percent = NSTextField(labelWithString: "")
    private let button1 = NSButton(frame: NSRect(x: 192, y: 37, width: 141, height: 32))
    private let button2 = NSButton(frame: NSRect(x: 345, y: 37, width: 125, height: 32))
    private let status = NSTextField(labelWithString: "")
    private let note = NSTextField(labelWithString: "")

    init(actions: WindowActions, artworkImage: NSImage?) {
        self.actions = actions
        super.init(frame: NSRect(origin: .zero, size: ClassicView.contentSize))

        popUp.target = self
        popUp.action = #selector(unitChosen)
        popUp.isHidden = true
        popUp.setAccessibilityLabel("Unit")
        addSubview(popUp)

        artwork.image = artworkImage
        artwork.imageScaling = .scaleProportionallyUpOrDown
        artwork.setAccessibilityElement(false)
        addSubview(artwork)

        (currentLabels, currentValues) = fill(currentBox)
        (updaterLabels, updaterValues) = fill(updaterBox)
        addSubview(currentBox)
        addSubview(updaterBox)

        progressBar.style = .bar
        progressBar.isIndeterminate = false
        progressBar.minValue = 0
        progressBar.maxValue = 100
        progressBar.isHidden = true
        progressBar.setAccessibilityLabel("Update progress")
        addSubview(progressBar)

        percent.frame = NSRect(x: 430, y: 73, width: 48, height: 17)
        percent.font = .systemFont(ofSize: NSFont.systemFontSize)
        addSubview(percent)

        for (button, action) in [(button1, #selector(leftPressed)), (button2, #selector(rightPressed))] {
            button.bezelStyle = .rounded
            button.target = self
            button.action = action
            button.isHidden = true
            addSubview(button)
        }
        button2.keyEquivalent = "\r"

        status.frame = NSRect(x: 15, y: 22, width: 452, height: 17)
        status.font = .systemFont(ofSize: NSFont.systemFontSize)
        status.lineBreakMode = .byTruncatingTail
        addSubview(status)

        note.frame = NSRect(x: 15, y: 6, width: 452, height: 14)
        note.font = .systemFont(ofSize: 10)
        note.textColor = .secondaryLabelColor
        note.lineBreakMode = .byTruncatingTail
        addSubview(note)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("not used") }

    /// Two columns of two rows: firmware and main FPGA at the left, the modules at the right.
    private func fill(_ box: NSBox) -> ([NSTextField], [NSTextField]) {
        box.boxType = .primary
        box.titlePosition = .atTop
        box.titleFont = .systemFont(ofSize: NSFont.smallSystemFontSize)
        box.contentViewMargins = .zero
        box.sizeToFit()
        box.frame = NSRect(origin: box.frame.origin, size: NSSize(width: 348, height: box == currentBox ? 67 : 64))
        let content = box.contentView!
        let height = content.bounds.height
        let lowerRow = ((height - 34) / 2).rounded()
        let upperRow = lowerRow + 18
        // Right edge of each label and left edge of each value, from the xib.
        let columns: [(labelRight: CGFloat, valueLeft: CGFloat, row: CGFloat)] = [
            (106, 108, upperRow), (106, 108, lowerRow), (289, 299, upperRow), (289, 299, lowerRow),
        ]
        var labels: [NSTextField] = []
        var values: [NSTextField] = []
        for column in columns {
            let label = NSTextField(labelWithString: "")
            label.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
            label.alignment = .right
            label.frame = NSRect(x: column.labelRight - 110, y: column.row, width: 110, height: 16)
            content.addSubview(label)
            labels.append(label)

            let value = NSTextField(labelWithString: "")
            value.font = .systemFont(ofSize: 12)
            value.frame = NSRect(x: column.valueLeft, y: column.row, width: column.valueLeft < 200 ? 64 : 44, height: 16)
            content.addSubview(value)
            values.append(value)
        }
        return (labels, values)
    }

    func apply(_ state: ViewState) {
        popUp.removeAllItems()
        popUp.addItems(withTitles: state.unitTitles)
        if let index = state.selectedUnitIndex { popUp.selectItem(at: index) }
        popUp.isHidden = !state.pickerVisible
        popUp.isEnabled = state.pickerEnabled

        currentBox.title = state.currentBoxTitle
        updaterBox.title = state.updaterBoxTitle
        for (index, row) in state.rows.enumerated() where index < 4 {
            currentLabels[index].stringValue = row.label
            updaterLabels[index].stringValue = row.label
            currentValues[index].stringValue = row.current
            updaterValues[index].stringValue = row.updater
            let name = row.label.replacingOccurrences(of: ":", with: "")
            currentValues[index].setAccessibilityLabel("\(name), current version")
            updaterValues[index].setAccessibilityLabel("\(name), updater version")
        }

        progressBar.isHidden = !state.progressVisible
        progressBar.doubleValue = state.progress
        percent.stringValue = state.percentText

        configure(button1, state.leftButton)
        configure(button2, state.rightButton)

        status.stringValue = state.status
        note.stringValue = state.notes.joined(separator: " ")
        note.toolTip = note.stringValue.isEmpty ? nil : note.stringValue
    }

    private func configure(_ button: NSButton, _ view: ButtonView?) {
        button.isHidden = view == nil
        button.title = view?.title ?? ""
        button.isEnabled = view?.enabled ?? false
    }

    @objc private func unitChosen() { actions.selectUnit(popUp.indexOfSelectedItem) }
    @objc private func leftPressed() { actions.leftButton() }
    @objc private func rightPressed() { actions.rightButton() }
}
