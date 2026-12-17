import AppKit
import PointloomBridge
import SwiftUI

struct ContentView: View {
    let model: EngineModel
    let opener: WorkspaceOpener
    let reselect: ReselectMonitor
    let searchFocus: SearchFocus
    @State private var dropTargeted = false
    @State private var columns: NavigationSplitViewVisibility = .all
    @State private var viewport = CGRect.zero
    @State private var inspectorUpdate: Task<Void, Never>?
    private static let inspectorMinimum: CGFloat = 260

    var body: some View {
        NavigationSplitView(columnVisibility: $columns) {
            SidebarView(model: model, reselect: reselect, searchFocus: searchFocus)
                .navigationSplitViewColumnWidth(min: 240, ideal: 260, max: 320)
        } detail: {
            ZStack {
                // The viewport stays below the toolbar: extending its dark
                // background under the toolbar made the title unreadable in the
                // light appearance and let the toolbar cover the HUD.
                // The layout reads ContentState only; the overlays that show
                // snapshot values (HUD, progress, failure, performance) read
                // the snapshot themselves, so a file switch does not rebuild
                // the window around them.
                let state = model.contentState
                if model.hasMetal {
                    ViewportView(model: model, pickingPivot: state.pickingPivot)
                } else {
                    Color(red: 0.086, green: 0.094, blue: 0.114)
                    Text(model.engineAvailable ? "Metal is not available on this Mac" : "The engine could not be started")
                        .foregroundStyle(.secondary)
                }
                if !state.hasWorkspace && !state.hasData {
                    EmptyStateView()
                } else if !state.hasData && state.scanning {
                    CenteredHint(text: "Scanning…")
                } else if state.failedWithNothingShown {
                    // Nothing on screen to dim: the viewport says why (SPEC 8.4).
                    FailureHint(model: model)
                }
                if state.showProgress {
                    LoadProgressOverlay(model: model)
                }
                HudView(model: model, sidebarVisible: columns != .detailOnly)
                    .environment(\.colorScheme, .dark)
                if dropTargeted {
                    RoundedRectangle(cornerRadius: 10)
                        .strokeBorder(Color.accentColor, lineWidth: 3)
                        .padding(6)
                        .allowsHitTesting(false)
                }
            }
            // Let the canvas shrink independently of the legend and key hints.
            .frame(minWidth: 0, maxWidth: .infinity)
            // An overlay, so the panels' text never sizes the window.
            .overlay(alignment: .topLeading) {
                HudTopRow {
                    HudInfoPanel(model: model, sidebarVisible: columns != .detailOnly)
                    HudToast(model: model).hudTopRowSlot(.toast)
                    if model.contentState.perfVisible { PerfOverlay(model: model).hudTopRowSlot(.performance) }
                }
                .padding(12)
                .environment(\.colorScheme, .dark)
                .allowsHitTesting(false)
            }
            .onGeometryChange(for: CGRect.self) { $0.frame(in: .global) } action: { frame in
                viewport = frame
            }
            .toolbar { ViewToolbar(model: model, layout: .init(viewportWidth: viewport.width)) }
        }
        // Constrain the sidebar and canvas together. On macOS 26 a minimum
        // on the detail column counts the inspector width twice.
        .frame(minWidth: max(0, viewport.minX) + 400)
        .inspector(isPresented: inspectorShown) {
            InspectorColumn(model: model)
                .background(InspectorSizing())
                .inspectorColumnWidth(min: Self.inspectorMinimum, ideal: 300, max: 420)
                .toolbar {
                    if #available(macOS 26, *) {
                        ToolbarSpacer(.flexible, placement: .primaryAction)
                    }
                    // SwiftUI moves this item to the window toolbar when the column closes.
                    ToolbarItem(placement: .primaryAction) {
                        Button {
                            model.perform(.ToggleInspector)
                        } label: {
                            Label("Inspector", systemImage: "sidebar.right")
                        }
                        .help(model.contentState.inspectorVisible ? "Hide Inspector" : "Show Inspector")
                    }
                }
        }
        // Keep the toggle at the trailing edge while the canvas toolbar changes layout.
        .transaction(value: model.contentState.inspectorVisible) { transaction in
            transaction.disablesAnimations = true
            transaction.animation = nil
        }
        .navigationTitle(windowTitle)
        // Let the split view enforce the combined minimum while the inspector is open.
        .frame(minWidth: model.contentState.inspectorVisible ? nil : 800, minHeight: 500)
        // A folder opens as a folder, a .pcd file (any letter case) as a single file.
        .dropDestination(for: URL.self) { urls, _ in
            guard let url = urls.first, opener.canOpen(url) else { return false }
            return opener.open(url)
        } isTargeted: { dropTargeted = $0 }
    }

    /// The core keeps whether the Inspector is shown (⌥⌘I, the toolbar button).
    private var inspectorShown: Binding<Bool> {
        Binding(get: { model.contentState.inspectorVisible }) { shown in
            // AppKit can report both collapse and expansion during one layout.
            // Toggling synchronously from didChangeCollapsed can start another
            // layout before the first one finishes. Only forward the last change.
            inspectorUpdate?.cancel()
            guard shown != model.contentState.inspectorVisible else { return }
            inspectorUpdate = Task { @MainActor in
                guard !Task.isCancelled, shown != model.contentState.inspectorVisible else { return }
                model.perform(.ToggleInspector)
            }
        }
    }

    private var windowTitle: String { model.contentState.title }
}

/// The default inspector behavior can grow the window by an entire column
/// on quick reopen. Let the existing panel and canvas minima decide instead.
private struct InspectorSizing: NSViewRepresentable {
    func makeNSView(context: Context) -> Anchor { Anchor() }
    func updateNSView(_ view: Anchor, context: Context) {}

    final class Anchor: NSView {
        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            guard window != nil else { return }
            var ancestor = superview
            while let view = ancestor {
                if let split = view as? NSSplitView,
                   let controller = split.delegate as? NSSplitViewController,
                   let inspector = controller.splitViewItems.first(where: { $0.behavior == .inspector }) {
                    inspector.collapseBehavior = .useConstraints
                    return
                }
                ancestor = view.superview
            }
        }
    }
}

struct EmptyStateView: View {
    var body: some View {
        CenteredHint(text: "Open a folder (⌘O) or a point cloud file (⇧⌘O)")
    }
}

/// The Inspector's column. SwiftUI keeps an inspector's content alive while
/// it is hidden, so the Inspector (which reads the whole snapshot) is built
/// only while it is shown: hidden, it must not be updated on every switch.
struct InspectorColumn: View {
    let model: EngineModel

    var body: some View {
        if model.contentState.inspectorVisible {
            InspectorView(model: model)
                .contentMargins(.top, 8, for: .scrollContent)
        } else {
            Color.clear
        }
    }
}

/// Why the selected file could not be read, when no cloud is on screen.
struct FailureHint: View {
    let model: EngineModel

    var body: some View {
        CenteredHint(text: Formatting.hudLines(model.snapshot).first ?? "")
    }
}

struct CenteredHint: View {
    let text: String

    var body: some View {
        Text(text)
            .font(.callout)
            .foregroundStyle(.white.opacity(0.45))
            .allowsHitTesting(false)
    }
}

#if DEBUG
@MainActor
private func previewOpener(_ model: EngineModel) -> WorkspaceOpener {
    WorkspaceOpener(model: model, recents: RecentItems(defaults: UserDefaults(suiteName: "PointloomPreview") ?? .standard))
}

#Preview("Synthetic Cloud") {
    let model = EngineModel()
    model.loadSyntheticCloud(points: 100_000)
    return ContentView(model: model, opener: previewOpener(model), reselect: ReselectMonitor(model: model),
                       searchFocus: SearchFocus())
        .frame(width: 1000, height: 640)
}

/// Lets the engine's background work finish before a preview snapshot. The
/// preview builder runs on the main queue, so the engine's main-queue
/// callbacks cannot run meanwhile: process the event queue directly.
@MainActor
private func previewSpin(_ model: EngineModel, until condition: () -> Bool) {
    let deadline = Date().addingTimeInterval(1.5)  // previews give up after 5 s in total
    while !condition() && Date() < deadline {
        model.processEvents()
        Thread.sleep(forTimeInterval: 0.005)
    }
}

#Preview("Folder") {
    // The PCL fixtures, located from this source file (no machine paths in the repo).
    let fixtures = URL(fileURLWithPath: #filePath)
        .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        .appendingPathComponent("Core/tests/fixtures/pcl")
    let model = EngineModel()
    model.setViewport(widthPx: 1220, heightPx: 1120, backingScale: 2)
    _ = model.openFolder(path: fixtures.path)
    previewSpin(model) { !model.snapshot.scanning && model.snapshot.hasData && model.snapshot.hud.status != .Loading }
    if let row = model.rows.first(where: { $0.name == "xyzrgb_padded_binary.pcd" }) {
        model.selectFile(row.id, fitActive: false)
        previewSpin(model) { model.snapshot.hud.displayed == row.id && model.snapshot.hud.status == .Idle }
    }
    return ContentView(model: model, opener: previewOpener(model), reselect: ReselectMonitor(model: model),
                       searchFocus: SearchFocus())
        .frame(width: 1000, height: 640)
}

#Preview("Height Legend") {
    let model = EngineModel()
    model.setViewport(widthPx: 1220, heightPx: 1120, backingScale: 2)
    model.loadSyntheticCloud(points: 100_000)
    previewSpin(model) { model.snapshot.hasData && model.snapshot.hud.status == .Idle }
    model.perform(.ColorHeight)
    return ContentView(model: model, opener: previewOpener(model), reselect: ReselectMonitor(model: model),
                       searchFocus: SearchFocus())
        .frame(width: 1000, height: 640)
}

#Preview("Label Legend (ASPRS)") {
    let model = EngineModel()
    model.setViewport(widthPx: 1220, heightPx: 1120, backingScale: 2)
    model.loadSyntheticCloud(points: 100_000)
    previewSpin(model) { model.snapshot.hasData && model.snapshot.hud.status == .Idle }
    model.perform(.ColorLabel)
    model.setLabelPalette(.Asprs)
    return ContentView(model: model, opener: previewOpener(model), reselect: ReselectMonitor(model: model),
                       searchFocus: SearchFocus())
        .frame(width: 1000, height: 640)
}

#Preview("Empty State") {
    let model = EngineModel()
    return ContentView(model: model, opener: previewOpener(model), reselect: ReselectMonitor(model: model),
                       searchFocus: SearchFocus())
        .frame(width: 1000, height: 640)
}
#endif
