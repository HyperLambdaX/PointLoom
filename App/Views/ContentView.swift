import AppKit
import PointLoomBridge
import SwiftUI

struct ContentView: View {
    let model: EngineModel
    let opener: WorkspaceOpener
    let reselect: ReselectMonitor
    let searchFocus: SearchFocus
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @Environment(\.colorScheme) private var colorScheme
    @State private var dropTargeted = false
    @State private var sidebarWidth: CGFloat = 260
    @State private var sidebar = PanelMotion(open: true)
    @State private var inspectorReserved = false

    var body: some View {
        let shown = model.contentState.inspectorVisible
        let leading = sidebar.reserved ? sidebarWidth + Panel.margin : 0
        let trailing = inspectorReserved || shown ? Panel.inspectorWidth + Panel.margin : 0
        let canvasScheme: ColorScheme = model.resolvedCanvasTheme(systemIsDark: colorScheme == .dark) == .Dark ? .dark : .light
        GeometryReader { geometry in
            let titleHeight: CGFloat = 52
            let width = geometry.size.width - max(leading, 140) - trailing
            Canvas(model: model, opener: opener, reselect: reselect, searchFocus: searchFocus,
                   dropTargeted: dropTargeted, sidebarWidth: $sidebarWidth, titleHeight: titleHeight,
                   interfaceScheme: colorScheme, canvasScheme: canvasScheme,
                   sidebarProgress: sidebar.progress, inspectorProgress: shown ? 1 : 0)
                .animation(reduceMotion ? nil : .easeInOut(duration: 0.25), value: shown)
                .overlay(alignment: .top) {
                    HStack(spacing: 12) {
                        Button {
                            slide($sidebar, open: !sidebar.open)
                        } label: {
                            Label("Sidebar", systemImage: "sidebar.left")
                                .font(.system(size: 16))
                                .foregroundStyle(.primary)
                                .frame(width: 32, height: 32)
                                .contentShape(Rectangle())
                        }
                        .environment(\.colorScheme, sidebar.open ? colorScheme : canvasScheme)
                        .help(sidebar.open ? "Hide Sidebar" : "Show Sidebar")
                        .accessibilityLabel(sidebar.open ? "Hide Sidebar" : "Show Sidebar")
                        .padding(.leading, 98)
                        .padding(.trailing, max(0, leading - 130))
                        Text(model.contentState.title)
                            .font(.headline)
                            .lineLimit(1)
                            .truncationMode(.middle)
                            .help(model.contentState.title)
                            .environment(\.colorScheme, canvasScheme)
                        Spacer(minLength: 0)
                        ViewToolbar(model: model, layout: .init(viewportWidth: width))
                            .fixedSize()
                            .layoutPriority(1)
                            .environment(\.colorScheme, canvasScheme)
                            .padding(.trailing, max(0, trailing - 46))
                        Button { model.perform(.ToggleInspector) } label: {
                            Label("Inspector", systemImage: "sidebar.right")
                                .font(.system(size: 16))
                                .foregroundStyle(.primary)
                                .frame(width: 32, height: 32)
                                .contentShape(Rectangle())
                        }
                        .environment(\.colorScheme, shown ? colorScheme : canvasScheme)
                        .help(shown ? "Hide Inspector" : "Show Inspector")
                        .accessibilityLabel(shown ? "Hide Inspector" : "Show Inspector")
                        .padding(.trailing, 14)
                    }
                    .labelStyle(.iconOnly)
                    .buttonStyle(.borderless)
                    .frame(height: titleHeight)
                    .background(Color.clear.contentShape(Rectangle()).gesture(WindowDragGesture()))
                    .transaction { $0.animation = nil }
                }
                .ignoresSafeArea()
        }
        .frame(minWidth: max(800, leading + 400 + trailing), minHeight: 500)
        .background(WindowChrome())
        .navigationTitle(model.contentState.title)
        .onAppear {
            inspectorReserved = shown
            model.syncCanvasTheme(systemIsDark: colorScheme == .dark)
        }
        .onChange(of: colorScheme) { _, scheme in model.syncCanvasTheme(systemIsDark: scheme == .dark, drawNow: true) }
        .onChange(of: model.canvasBackground) { _, _ in model.syncCanvasTheme(systemIsDark: colorScheme == .dark, drawNow: true) }
        .task(id: shown) {
            if shown {
                inspectorReserved = true
            } else {
                if !reduceMotion {
                    try? await Task.sleep(for: .milliseconds(260))
                }
                if !Task.isCancelled {
                    inspectorReserved = false
                }
            }
        }
        .dropDestination(for: URL.self) { urls, _ in
            guard urls.contains(where: { opener.canOpen($0) }) else { return false }
            let zone: WorkspaceOpener.DropZone = model.contentState.hasWorkspace ? .viewport : .emptyHome
            return opener.handleDrop(urls, zone: zone)
        } isTargeted: { dropTargeted = $0 }
    }

    // Compact before sliding in. Release the space only after sliding out.
    private func slide(_ panel: Binding<PanelMotion>, open: Bool) {
        panel.wrappedValue.reserved = true
        withAnimation(reduceMotion ? nil : .easeInOut(duration: 0.25), completionCriteria: .removed) {
            panel.wrappedValue.progress = open ? 1 : 0
        } completion: {
            if !panel.wrappedValue.open { panel.wrappedValue.reserved = false }
        }
    }
}

/// Use AppKit's unified margins for the standard window buttons. An empty,
/// transparent toolbar lets the canvas header receive clicks and lay out its
/// controls in the same pass as the panels, including during live resize.
private struct WindowChrome: NSViewRepresentable {
    func makeNSView(context: Context) -> Anchor { Anchor() }
    func updateNSView(_ view: Anchor, context: Context) {}

    final class Anchor: NSView {
        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            guard let window, window.toolbar == nil else { return }
            let toolbar = NSToolbar(identifier: "PointLoomHeader")
            toolbar.displayMode = .iconOnly
            window.toolbarStyle = .unified
            window.toolbar = toolbar
            window.titlebarAppearsTransparent = true
            window.titlebarSeparatorStyle = .none
        }
    }
}

private struct PanelMotion {
    var progress: CGFloat
    var reserved: Bool
    var open: Bool { progress > 0 }

    init(open: Bool) {
        progress = open ? 1 : 0
        reserved = open
    }
}

private enum Panel {
    static let margin: CGFloat = 8
    static let inspectorWidth: CGFloat = 280
}

private extension View {
    func floatingPanel(width: CGFloat, top: CGFloat, scheme: ColorScheme) -> some View {
        let backing = scheme == .dark
            ? Color(red: 0.114, green: 0.125, blue: 0.15).opacity(0.87)
            : Color(red: 0.96, green: 0.965, blue: 0.975).opacity(0.86)
        return padding(.top, top)
            .frame(width: width)
            .frame(maxHeight: .infinity)
            // Limit the desktop tint that Liquid Glass samples near window edges.
            .background(backing)
            .clipShape(RoundedRectangle(cornerRadius: 19, style: .continuous))
            .floatingGlass(radius: 19)
    }
}

/// Interpolate panel positions, HUD insets and Metal scissor together.
private struct Canvas: View, Animatable {
    let model: EngineModel
    let opener: WorkspaceOpener
    let reselect: ReselectMonitor
    let searchFocus: SearchFocus
    let dropTargeted: Bool
    @Binding var sidebarWidth: CGFloat
    let titleHeight: CGFloat
    let interfaceScheme: ColorScheme
    let canvasScheme: ColorScheme
    @State private var dragStart: CGFloat?
    @State private var sidebarDropTargeted = false
    var sidebarProgress: CGFloat
    var inspectorProgress: CGFloat

    nonisolated var animatableData: AnimatablePair<CGFloat, CGFloat> {
        get { AnimatablePair(sidebarProgress, inspectorProgress) }
        set {
            sidebarProgress = newValue.first
            inspectorProgress = newValue.second
        }
    }

    private var sidebarVisible: Bool { sidebarProgress > 0 }

    private var resizeHandle: some View {
        Color.clear
            .frame(width: 8)
            .contentShape(Rectangle())
            .onHover { inside in
                if inside { NSCursor.resizeLeftRight.push() } else { NSCursor.pop() }
            }
            .gesture(DragGesture(minimumDistance: 0, coordinateSpace: .global)
                .onChanged { drag in
                    let start = dragStart ?? sidebarWidth
                    dragStart = start
                    sidebarWidth = min(320, max(240, start + drag.translation.width))
                }
                .onEnded { _ in dragStart = nil })
    }

    var body: some View {
        GeometryReader { geometry in
            let state = model.contentState
            let left = (sidebarWidth + Panel.margin) * sidebarProgress
            let right = (Panel.inspectorWidth + Panel.margin) * inspectorProgress
            ZStack {
                if model.hasMetal {
                    ViewportView(model: model, pickingPivot: state.pickingPivot,
                                 canvasInsets: EdgeInsets(top: titleHeight, leading: left,
                                                          bottom: 0, trailing: right))
                        .ignoresSafeArea()
                } else {
                    (canvasScheme == .dark
                        ? Color(red: 0.086, green: 0.094, blue: 0.114)
                        : Color(red: 0.92, green: 0.93, blue: 0.94))
                        .ignoresSafeArea()
                }
                hud.padding(.top, titleHeight).padding(.leading, left).padding(.trailing, right)
            }
            .overlay(alignment: .leading) {
                if sidebarVisible {
                    SidebarView(model: model, reselect: reselect, searchFocus: searchFocus)
                        .listStyle(.sidebar)
                        .scrollContentBackground(.hidden)
                        .overlay {
                            if sidebarDropTargeted {
                                DropHighlight(title: state.hasWorkspace ? "Add to Workspace" : "Open")
                            }
                        }
                        .dropDestination(for: URL.self) { urls, _ in
                            guard urls.contains(where: { opener.canOpen($0) }) else { return false }
                            return opener.handleDrop(urls, zone: .sidebar)
                        } isTargeted: { sidebarDropTargeted = $0 }
                        .floatingPanel(width: sidebarWidth, top: titleHeight - Panel.margin, scheme: interfaceScheme)
                        .overlay(alignment: .trailing) { resizeHandle }
                        .padding([.vertical, .leading], Panel.margin)
                        .offset(x: left - sidebarWidth - Panel.margin)
                        .ignoresSafeArea()
                }
            }
            .overlay(alignment: .trailing) {
                if inspectorProgress > 0 {
                    InspectorView(model: model)
                        .floatingPanel(width: Panel.inspectorWidth, top: titleHeight, scheme: interfaceScheme)
                        .padding([.vertical, .trailing], Panel.margin)
                        .offset(x: Panel.inspectorWidth + Panel.margin - right)
                        .ignoresSafeArea()
                }
            }
            .frame(width: geometry.size.width, height: geometry.size.height)
            .transaction { $0.animation = nil }
        }
    }

    private var hud: some View {
        let state = model.contentState
        return ZStack {
            if !model.hasMetal {
                Text(model.engineAvailable ? "Metal is not available on this Mac" : "The engine could not be started")
                    .foregroundStyle(.secondary)
            } else if !state.hasWorkspace && !state.hasData {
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
            HudView(model: model, sidebarVisible: sidebarVisible)
            if dropTargeted && !sidebarDropTargeted {
                DropHighlight(title: state.hasWorkspace ? "Add & Overlay" : "Open")
            }
        }
        // Let the canvas shrink independently of the legend and key hints.
        .frame(minWidth: 0, maxWidth: .infinity)
        // An overlay, so the panels' text never sizes the window.
        .overlay(alignment: .topLeading) {
            HudTopRow {
                HudInfoPanel(model: model, sidebarVisible: sidebarVisible)
                HudToast(model: model).hudTopRowSlot(.toast)
                if model.contentState.perfVisible { PerfOverlay(model: model).hudTopRowSlot(.performance) }
            }
            .padding(12)
            .allowsHitTesting(false)
        }
        .environment(\.colorScheme, canvasScheme)
    }
}

private struct DropHighlight: View {
    let title: String

    var body: some View {
        RoundedRectangle(cornerRadius: 10, style: .continuous)
            .strokeBorder(Color.accentColor, lineWidth: 2)
            .padding(5)
            .overlay {
                Text(title)
                    .font(.headline)
                    .padding(.horizontal, 14)
                    .padding(.vertical, 8)
                    .background(.regularMaterial, in: Capsule())
            }
            .allowsHitTesting(false)
    }
}

struct EmptyStateView: View {
    var body: some View {
        CenteredHint(text: "Open a folder (⌘O) or a point cloud file (⇧⌘O)")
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
            .foregroundStyle(.secondary)
            .allowsHitTesting(false)
    }
}

#if DEBUG
@MainActor
private func previewOpener(_ model: EngineModel) -> WorkspaceOpener {
    WorkspaceOpener(model: model, recents: RecentItems(defaults: UserDefaults(suiteName: "PointLoomPreview") ?? .standard))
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
