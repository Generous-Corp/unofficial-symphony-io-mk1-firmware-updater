import AppKit
import SwiftUI

final class ViewStore: ObservableObject {
    @Published var state: ViewState
    init(_ state: ViewState) { self.state = state }
}

/// The cleaned-up window: artwork at the left, one table with a Current and an Updater column,
/// a marker on every row, progress with the step named under it, the same two buttons.
final class ModernView: NSHostingView<ModernContent>, UpdaterContent {
    static let contentSize = NSSize(width: 640, height: 392)
    private let store: ViewStore

    init(actions: WindowActions, artworkImage: NSImage?, state: ViewState) {
        store = ViewStore(state)
        super.init(rootView: ModernContent(store: store, actions: actions, artwork: artworkImage))
        frame = NSRect(origin: .zero, size: ModernView.contentSize)
    }

    @available(*, unavailable)
    required init(rootView: ModernContent) { fatalError("not used") }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("not used") }

    func apply(_ state: ViewState) {
        if store.state != state { store.state = state }
    }
}

struct ModernContent: View {
    @ObservedObject var store: ViewStore
    let actions: WindowActions
    let artwork: NSImage?

    private var state: ViewState { store.state }

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(alignment: .top, spacing: 20) {
                artworkView
                VStack(alignment: .leading, spacing: 10) {
                    unitPicker
                    versionTable
                    notes
                }
            }
            Spacer(minLength: 12)
            progress
            HStack(alignment: .center, spacing: 12) {
                Text(state.status)
                    .lineLimit(2)
                    .fixedSize(horizontal: false, vertical: true)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .accessibilityLabel(state.status.isEmpty ? "" : "Status: \(state.status)")
                buttons
            }
            .frame(height: 36)
            .padding(.top, 10)
        }
        .padding(EdgeInsets(top: 18, leading: 20, bottom: 18, trailing: 20))
        .frame(width: ModernView.contentSize.width, height: ModernView.contentSize.height)
    }

    private var artworkView: some View {
        Group {
            if let artwork {
                Image(nsImage: artwork).resizable().interpolation(.high)
            } else {
                Color.clear
            }
        }
        .frame(width: 104, height: 104)
        .accessibilityHidden(true)
    }

    private var unitPicker: some View {
        HStack(spacing: 8) {
            Text("Unit")
                .foregroundStyle(.secondary)
            if state.pickerVisible {
                Picker("Unit", selection: Binding(
                    get: { state.selectedUnitIndex ?? 0 },
                    set: { actions.selectUnit($0) })) {
                    ForEach(Array(state.unitTitles.enumerated()), id: \.offset) { index, title in
                        Text(title).tag(index)
                    }
                }
                .labelsHidden()
                .pickerStyle(.menu)
                .fixedSize()
                .disabled(!state.pickerEnabled)
            } else {
                Text(state.phase == .notConnected ? "Not available" : "None found yet")
                    .foregroundStyle(.tertiary)
            }
            Spacer(minLength: 0)
        }
        .frame(height: 24)
    }

    private var versionTable: some View {
        VStack(spacing: 0) {
            HStack(spacing: 0) {
                Text("").frame(width: Column.name, alignment: .leading)
                Text(state.currentBoxTitle).frame(width: Column.version, alignment: .leading)
                Text(state.updaterBoxTitle).frame(width: Column.version, alignment: .leading)
                Spacer(minLength: 0)
            }
            .font(.subheadline.weight(.medium))
            .foregroundStyle(.secondary)
            .padding(.horizontal, 14)
            .frame(height: 28)
            .accessibilityHidden(true)

            ForEach(state.rows, id: \.component) { row in
                Divider().padding(.leading, 14)
                rowView(row)
            }
        }
        .background(RoundedRectangle(cornerRadius: 10, style: .continuous).fill(Color(nsColor: .quaternarySystemFill)))
        .overlay(RoundedRectangle(cornerRadius: 10, style: .continuous).strokeBorder(Color(nsColor: .separatorColor), lineWidth: 0.5))
    }

    private enum Column {
        static let name: CGFloat = 136
        static let version: CGFloat = 78
    }

    private func rowView(_ row: RowView) -> some View {
        let outOfDate = row.decision == .needsUpdate
        return HStack(spacing: 0) {
            VStack(alignment: .leading, spacing: 1) {
                Text(row.label)
                if !row.detail.isEmpty {
                    Text(row.detail)
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
            }
            .frame(width: Column.name, alignment: .leading)
            Text(row.current)
                .monospacedDigit()
                .frame(width: Column.version, alignment: .leading)
            Text(row.updater)
                .monospacedDigit()
                .fontWeight(outOfDate ? .semibold : .regular)
                .frame(width: Column.version, alignment: .leading)
            marker(row)
            Spacer(minLength: 0)
        }
        .padding(.horizontal, 14)
        .frame(height: 40)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(accessibilityText(row))
    }

    @ViewBuilder
    private func marker(_ row: RowView) -> some View {
        switch row.decision {
        case .needsUpdate:
            Label(row.marker, systemImage: "arrow.down.circle.fill")
                .font(.callout.weight(.semibold))
                .foregroundStyle(Color(nsColor: .systemOrange))
        case .upToDate:
            Label {
                Text(row.marker).foregroundStyle(.secondary)
            } icon: {
                Image(systemName: "checkmark.circle.fill").foregroundStyle(Color(nsColor: .systemGreen))
            }
            .font(.callout)
        case .decidedLater:
            Label(row.marker, systemImage: "clock")
                .font(.callout)
                .foregroundStyle(.secondary)
        case .notApplicable:
            Label(row.marker, systemImage: "minus.circle")
                .font(.callout)
                .foregroundStyle(.tertiary)
        case nil:
            EmptyView()
        }
    }

    private func accessibilityText(_ row: RowView) -> String {
        var parts = [row.label]
        if !row.detail.isEmpty { parts.append(row.detail) }
        guard row.decision != nil else { return parts.joined(separator: ", ") + ", not read yet" }
        let spoken: (String) -> String = { $0 == "\u{2014}" ? "not available" : $0 }
        parts.append("current version \(spoken(row.current))")
        parts.append("updater version \(spoken(row.updater))")
        parts.append(row.marker)
        return parts.joined(separator: ", ")
    }

    private var notes: some View {
        VStack(alignment: .leading, spacing: 2) {
            ForEach(state.notes, id: \.self) { note in
                Label(note, systemImage: "info.circle")
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .lineLimit(2)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
    }

    private var progress: some View {
        HStack(spacing: 10) {
            ProgressView(value: min(max(state.progress, 0), 100), total: 100)
                .progressViewStyle(.linear)
                .accessibilityLabel("Update progress")
            Text(state.percentText)
                .monospacedDigit()
                .foregroundStyle(.secondary)
                .frame(width: 44, alignment: .trailing)
                .accessibilityHidden(true)
        }
        .opacity(state.progressVisible ? 1 : 0)
        .accessibilityHidden(!state.progressVisible)
    }

    private var buttons: some View {
        HStack(spacing: 10) {
            if let left = state.leftButton {
                Button(left.title, action: actions.leftButton)
                    .keyboardShortcut(left.title == "Cancel" ? .cancelAction : nil)
                    .disabled(!left.enabled)
            }
            if let right = state.rightButton {
                Button(action: actions.rightButton) {
                    Text(right.title).frame(minWidth: 64)
                }
                .keyboardShortcut(.defaultAction)
                .disabled(!right.enabled)
            }
        }
        .controlSize(.large)
    }
}
