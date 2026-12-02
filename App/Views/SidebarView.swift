import PointloomBridge
import SwiftUI

/// The file list (SPEC 9.4): a search field, the file count and the
/// navigation list. Selection always mirrors the core's active cloud.
struct SidebarView: View {
    let model: EngineModel
    let reselect: ReselectMonitor
    let searchFocus: SearchFocus
    @State private var query = ""
    @FocusState private var listFocused: Bool

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            SearchField(text: $query, focus: searchFocus,
                        onMoveToList: { listFocused = true },
                        onCancel: {
                            query = ""
                            listFocused = true
                        })
                .onChange(of: query) { _, text in model.setQuery(text) }
                .padding(.horizontal, 10)
            Text(countText)
                .font(.caption)
                .foregroundStyle(.secondary)
                .monospacedDigit()
                .padding(.horizontal, 12)
            ScrollViewReader { proxy in
                // One view type per row with the rows' ids as selection
                // values: SwiftUI diffs the list on every update (a selection
                // change included), and modifiers around each row put that
                // diff on a slow path.
                List(model.rows, selection: selection) { row in
                    FileRowView(row: row, reselect: reselect)
                }
                .focused($listFocused)
                .contextMenu(forSelectionType: UInt64.self, menu: { _ in EmptyView() }, primaryAction: { ids in
                    // Double-click: make it active and frame it.
                    if let id = ids.first { model.selectFile(id, fitActive: true) }
                })
                .onChange(of: model.selectedFile) { _, id in
                    if id != 0 { proxy.scrollTo(id) }
                }
                .onAppear {
                    // After the first layout, so the row exists to scroll to.
                    let id = model.selectedFile
                    if id != 0 { DispatchQueue.main.async { proxy.scrollTo(id) } }
                }
                .overlay {
                    if model.rows.isEmpty && !query.isEmpty {
                        Text("No files match “\(query)”")
                            .font(.callout)
                            .foregroundStyle(.secondary)
                            .multilineTextAlignment(.center)
                            .padding()
                    }
                }
            }
        }
        .padding(.top, 8)
    }

    /// The view reads only the rows, the selection and the list header, not
    /// the whole snapshot, so a file switch updates the selection alone.
    private var selection: Binding<UInt64?> {
        Binding(
            get: {
                let id = model.selectedFile
                return id == 0 ? nil : id
            },
            set: { id in
                // Only changes arrive here. A click on the row that is already
                // selected is not reported by the List; ReselectMonitor handles it.
                if let id, id != model.selectedFile { model.selectFile(id, fitActive: false) }
            })
    }

    private var countText: String {
        let s = model.listState
        if !s.hasWorkspace { return "" }
        let total = Int(s.totalFiles)
        let files = total == 1 ? "file" : "files"
        if s.scanning { return "Scanning… \(total.formatted()) \(files)" }
        if query.isEmpty { return "\(total.formatted()) \(files)" }
        return "\(Int(s.matchingFiles).formatted()) of \(total.formatted()) \(files)"
    }
}

struct FileRowView: View {
    let row: FileItem
    let reselect: ReselectMonitor

    var body: some View {
        HStack(spacing: 6) {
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
            Spacer(minLength: 4)
            if row.precisionWarning {
                Image(systemName: "ruler")
                    .foregroundStyle(.orange)
                    .help("The source coordinates are coarse (spacing of 1 cm or more).")
            }
            switch row.state {
            case .Loading:
                ProgressView().controlSize(.small)
            case .Failed:
                Image(systemName: "exclamationmark.triangle.fill")
                    .foregroundStyle(.yellow)
                    .help(Formatting.fileError(row.error))
            default:
                EmptyView()
            }
        }
        .background(FileListAnchor(monitor: reselect))
    }
}
