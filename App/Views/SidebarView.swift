import AppKit
import PointLoomBridge
import SwiftUI

/// The file list (SPEC 9.4): a search field, the file count and the
/// navigation list. Selection always mirrors the core's active cloud.
struct SidebarView: View {
    let model: EngineModel
    let reselect: ReselectMonitor
    let searchFocus: SearchFocus
    var onDropUrls: (([URL]) -> Bool)? = nil
    @FocusState private var listFocused: Bool
    @State private var collapsedGroups: Set<UInt32> = []
    @State private var sidebarDropTargeted = false
    /// A row the core refused to make active (overlay mode: the cloud does not
    /// fit, SPEC 8.8), read as the selection for one update. The List keeps
    /// showing a clicked row selected until the selection it reads changes, so
    /// it reads that row and then the active one again.
    @State private var refusedRow: UInt64?

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            SearchField(text: Binding(get: { model.searchText }, set: model.setQuery), focus: searchFocus,
                        onMoveToList: { listFocused = true },
                        onCancel: {
                            model.setQuery("")
                            listFocused = true
                        })
                .padding(.horizontal, 10)
            Text(countText)
                .font(.caption)
                .foregroundStyle(.secondary)
                .monospacedDigit()
                .padding(.horizontal, 12)
            if let name = model.listState.filteredSelection {
                VStack(alignment: .leading, spacing: 2) {
                    Text("Selection outside search: \(name)")
                        .lineLimit(2)
                        .truncationMode(.middle)
                        .help(name)
                    Button("Clear Search") { model.setQuery("") }
                        .buttonStyle(.link)
                }
                .font(.caption)
                .padding(.horizontal, 12)
            }
            ScrollViewReader { proxy in
                // One view type per row with the rows' ids as selection
                // values: SwiftUI diffs the list on every update (a selection
                // change included), and modifiers around each row put that
                // diff on a slow path. Overlay mode lists the pinned rows
                // (visible, not matching the search) first, under "Visible".
                let rows = model.rows
                let pinned = rows.prefix(while: \.pinned).count
                let unpinned = Array(rows[pinned...])
                let groups = Self.groupRows(unpinned)
                let showGroups = groups.count > 1 || (groups.first?.name == "Added Files")
                let overlay = model.listState.overlay
                List(selection: selection) {
                    if pinned > 0 {
                        Section("Visible") {
                            ForEach(rows[..<pinned]) { row in
                                FileRowView(row: row, overlay: overlay, model: model, reselect: reselect)
                            }
                        }
                    }
                    if showGroups {
                        ForEach(groups) { group in
                            DisclosureGroup(isExpanded: Binding(
                                get: { !collapsedGroups.contains(group.id) },
                                set: { expanded in
                                    if expanded { collapsedGroups.remove(group.id) }
                                    else { collapsedGroups.insert(group.id) }
                                }
                            )) {
                                ForEach(group.rows) { row in
                                    FileRowView(row: row, overlay: overlay, model: model, reselect: reselect)
                                }
                            } label: {
                                HStack {
                                    Text(group.name.isEmpty ? "Files" : group.name)
                                        .font(.caption.weight(.semibold))
                                        .lineLimit(1)
                                        .truncationMode(.middle)
                                    Spacer(minLength: 4)
                                    Text("\(group.rows.count)")
                                        .font(.caption2)
                                        .foregroundStyle(.secondary)
                                        .monospacedDigit()
                                }
                            }
                        }
                    } else if pinned > 0 {
                        Section {
                            ForEach(unpinned) { row in
                                FileRowView(row: row, overlay: overlay, model: model, reselect: reselect)
                            }
                        }
                    } else {
                        ForEach(rows) { row in
                            FileRowView(row: row, overlay: overlay, model: model, reselect: reselect)
                        }
                    }
                }
                .focused($listFocused)
                .contextMenu(forSelectionType: UInt64.self, menu: { ids in
                    if let id = ids.first {
                        Button("Remove from Workspace") { model.removeFile(id) }
                    }
                }, primaryAction: { ids in
                    // Double-click: make it active and frame it.
                    if let id = ids.first { model.selectFile(id, fitActive: true) }
                })
                .onChange(of: model.selectedFile) { _, id in
                    if id != 0 { proxy.scrollTo(id) }
                }
                .onChange(of: model.listState.filteredSelection) { previous, current in
                    if previous != nil && current == nil && model.selectedFile != 0 {
                        proxy.scrollTo(model.selectedFile)
                    }
                }
                .onChange(of: refusedRow) { _, id in
                    if id != nil { refusedRow = nil }
                }
                .onAppear {
                    // After the first layout, so the row exists to scroll to.
                    let id = model.selectedFile
                    if id != 0 { DispatchQueue.main.async { proxy.scrollTo(id) } }
                }
                .overlay {
                    if model.rows.isEmpty && !model.searchText.isEmpty {
                        Text("No files match “\(model.searchText)”")
                            .font(.callout)
                            .foregroundStyle(.secondary)
                            .multilineTextAlignment(.center)
                            .padding()
                    }
                }
            }
        }
        .padding(.top, 8)
        .overlay(
            RoundedRectangle(cornerRadius: 12, style: .continuous)
                .stroke(Color.accentColor, lineWidth: 2)
                .padding(4)
                .opacity(sidebarDropTargeted ? 0.85 : 0)
                .allowsHitTesting(false)
        )
        .dropDestination(for: URL.self) { urls, _ in
            guard let onDropUrls else { return false }
            return onDropUrls(urls)
        } isTargeted: { sidebarDropTargeted = $0 }
    }

    private struct RowGroup: Identifiable {
        let id: UInt32
        let name: String
        var rows: [FileItem]
    }

    private static func groupRows(_ rows: [FileItem]) -> [RowGroup] {
        var result: [RowGroup] = []
        var indexById: [UInt32: Int] = [:]
        for row in rows {
            if let idx = indexById[row.groupId] {
                result[idx].rows.append(row)
            } else {
                indexById[row.groupId] = result.count
                result.append(RowGroup(id: row.groupId, name: row.groupName, rows: [row]))
            }
        }
        return result
    }

    /// The view reads only the rows, the selection and the list header, not
    /// the whole snapshot, so a file switch updates the selection alone.
    private var selection: Binding<UInt64?> {
        Binding(
            get: {
                if let refusedRow { return refusedRow }
                let id = model.selectedFile
                return id == 0 ? nil : id
            },
            set: { id in
                // Only changes arrive here. A click on the row that is already
                // selected is not reported by the List; ReselectMonitor handles it.
                guard let id, id != model.selectedFile else { return }
                model.selectFile(id, fitActive: false)
                if model.selectedFile != id { refusedRow = id }
            })
    }

    private var countText: String {
        let s = model.listState
        if !s.hasWorkspace { return "" }
        let total = Int(s.totalFiles)
        let files = total == 1 ? "file" : "files"
        if s.scanning { return "Scanning… \(total.formatted()) \(files)" }
        if model.searchText.isEmpty { return "\(total.formatted()) \(files)" }
        return "\(Int(s.matchingFiles).formatted()) of \(total.formatted()) \(files)"
    }
}

struct FileRowView: View {
    let row: FileItem
    /// Overlay mode: the row has a display toggle (SPEC 9.4).
    var overlay = false
    var model: EngineModel?
    let reselect: ReselectMonitor

    var body: some View {
        HStack(spacing: 6) {
            if overlay, let model {
                // Only shows or hides the cloud; it does not select the row (SPEC 8.8).
                VisibilityToggle(visible: row.visible, name: row.name, color: row.color) { [id = row.id] visible in
                    model.setVisible(id, visible)
                }
                .frame(width: 16, height: 16)
            }
            VStack(alignment: .leading, spacing: 1) {
                Text(Formatting.highlighted(row.name, ranges: row.matches))
                    .lineLimit(1)
                    .truncationMode(.middle)
                Text(Formatting.rowDetail(row))
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
                    .truncationMode(.middle)
            }
            .accessibilityElement(children: .combine)
            Spacer(minLength: 4)
            if row.precisionWarning {
                Image(systemName: "ruler")
                    .foregroundStyle(.orange)
                    .help("The source coordinates are coarse (spacing greater than 1 cm).")
                    .accessibilityLabel("Coarse coordinates, spacing greater than 1 cm")
            }
            switch row.state {
            case .Loading:
                ProgressView().controlSize(.small)
                    .accessibilityLabel("Loading")
            case .Failed:
                Image(systemName: "exclamationmark.triangle.fill")
                    .foregroundStyle(.orange)
                    .help(Formatting.fileError(row.error, detail: row.errorDetail, format: row.format))
                    .accessibilityLabel("Failed: " + Formatting.fileError(row.error, detail: row.errorDetail, format: row.format))
            default:
                EmptyView()
            }
        }
        .background(FileListAnchor(monitor: reselect))
    }
}

/// The display toggle of a row in overlay mode: a checkbox in the cloud's By
/// Cloud colour, like the calendar list in Calendar (SPEC 9.4). Checked, the
/// cloud is drawn. An AppKit button: a click on it stays with it, so the List
/// does not select the row (and ReselectMonitor leaves the click alone).
struct VisibilityToggle: NSViewRepresentable {
    let visible: Bool
    let name: String
    let color: UInt32  // 0xRRGGBB
    /// Asks for the new state; returns the state the cloud has afterwards.
    let onChange: (Bool) -> Bool

    func makeCoordinator() -> Coordinator { Coordinator() }

    func makeNSView(context: Context) -> NSButton {
        let button = CheckboxButton(title: "", target: context.coordinator, action: #selector(Coordinator.clicked(_:)))
        // Drawn entirely by CheckboxButton (the system checkbox would draw its own mark).
        button.setButtonType(.toggle)
        button.isBordered = false
        button.imagePosition = .noImage
        button.setAccessibilityRole(.checkBox)
        return button
    }

    func updateNSView(_ button: NSButton, context: Context) {
        context.coordinator.visible = visible
        context.coordinator.onChange = onChange
        button.state = visible ? .on : .off
        if let checkbox = button as? CheckboxButton { checkbox.color = color }
        button.toolTip = visible ? "Hide" : "Show"
        button.setAccessibilityLabel(name)
        button.setAccessibilityValue(visible ? 1 : 0)
        button.needsDisplay = true
    }

    final class Coordinator: NSObject {
        var visible = false
        var onChange: (Bool) -> Bool = { $0 }

        /// The click has toggled the button already; it shows what the core
        /// decided. Refused (the cloud does not fit, SPEC 8.8), the row does
        /// not change, so SwiftUI would not update the button.
        @objc func clicked(_ sender: NSButton) {
            visible = onChange(!visible)
            sender.state = visible ? .on : .off
            sender.toolTip = visible ? "Hide" : "Show"
            sender.setAccessibilityValue(visible ? 1 : 0)
            sender.needsDisplay = true
        }
    }

    /// A rounded square filled with the cloud's colour and a check mark when
    /// on, outlined in it when off.
    final class CheckboxButton: NSButton {
        var color: UInt32 = 0

        /// Takes the first click in an inactive window too, like the list's rows.
        override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }
        override var intrinsicContentSize: NSSize { NSSize(width: 16, height: 16) }
        /// The cloud's colour exactly as in the viewport: no sidebar vibrancy.
        override var allowsVibrancy: Bool { false }

        override func draw(_ dirtyRect: NSRect) {
            let r = CGFloat((color >> 16) & 0xFF) / 255
            let g = CGFloat((color >> 8) & 0xFF) / 255
            let b = CGFloat(color & 0xFF) / 255
            let alpha: CGFloat = isHighlighted ? 0.7 : 1
            let fill = NSColor(srgbRed: r, green: g, blue: b, alpha: alpha)
            let side: CGFloat = 13
            let box = NSRect(x: bounds.midX - side / 2, y: bounds.midY - side / 2, width: side, height: side)
            if state == .on {
                NSBezierPath(roundedRect: box, xRadius: 3.5, yRadius: 3.5).fill(with: fill)
                // A dark check mark on light colours, white on the others.
                let luminance = 0.2126 * r + 0.7152 * g + 0.0722 * b
                let mark = NSBezierPath()
                let flipped = isFlipped
                func point(_ x: CGFloat, _ y: CGFloat) -> NSPoint {
                    NSPoint(x: box.minX + x * side, y: flipped ? box.minY + y * side : box.maxY - y * side)
                }
                mark.move(to: point(0.24, 0.52))
                mark.line(to: point(0.43, 0.71))
                mark.line(to: point(0.77, 0.31))
                mark.lineWidth = 1.8
                mark.lineCapStyle = .round
                mark.lineJoinStyle = .round
                (luminance > 0.65 ? NSColor.black.withAlphaComponent(0.75) : NSColor.white).withAlphaComponent(alpha).setStroke()
                mark.stroke()
            } else {
                let outline = NSBezierPath(roundedRect: box.insetBy(dx: 0.75, dy: 0.75), xRadius: 3, yRadius: 3)
                outline.lineWidth = 1.5
                fill.setStroke()
                outline.stroke()
            }
        }
    }
}

private extension NSBezierPath {
    func fill(with color: NSColor) {
        color.setFill()
        fill()
    }
}
