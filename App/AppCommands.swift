import AppKit
import PointLoomBridge
import SwiftUI

/// Menu bar. Per ADR-017 only Command-letter shortcuts are registered here;
/// plain keys (arrows and their combinations, letters, digits, +/-, Esc) go
/// through the KeyboardRouter and are deliberately NOT menu shortcuts.
struct AppCommands: Commands {
    let model: EngineModel
    let opener: WorkspaceOpener
    let recents: RecentItems
    let searchFocus: SearchFocus
    let bench: DebugBench

    var body: some Commands {
        CommandGroup(replacing: .newItem) {
            Button("Open Folder…") { opener.showOpenFolderPanel() }
                .keyboardShortcut("o", modifiers: .command)
            Button("Open File…") { opener.showOpenFilePanel() }
                .keyboardShortcut("o", modifiers: [.command, .shift])
            Menu("Open Recent") {
                ForEach(recents.items) { item in
                    Button(item.displayName) { opener.openRecent(item) }
                }
                if !recents.items.isEmpty { Divider() }
                Button("Clear Menu") { recents.clear() }
                    .disabled(recents.items.isEmpty)
            }
            Divider()
            Button("Add Files…") { opener.showAddFilesPanel() }
            Button("Add Folder…") { opener.showAddFolderPanel() }
            Button("Remove from Workspace") {
                if model.selectedFile != 0 { model.removeFile(model.selectedFile) }
            }
            .disabled(model.selectedFile == 0)
            Button("Clear Workspace") { model.clearWorkspace() }
                .disabled(!model.menuState.hasWorkspace)
            Divider()
            // ⇧⌘↑ goes through the KeyboardRouter, so no shortcut is registered here.
            Button("Browse Enclosing Folder") { model.perform(.BrowseEnclosingFolder) }
                .disabled(!model.menuState.canBrowseEnclosingFolder)
            Button("Reload Folder") { model.perform(.ReloadFolder) }
                .keyboardShortcut("r", modifiers: .command)
                .disabled(!model.menuState.hasWorkspace)
        }

        CommandGroup(replacing: .textEditing) {
            // Focuses the search field before returning, so keys typed right
            // after ⌘F go into it (see SearchFocus).
            Button("Find…") { searchFocus.focus() }
                .keyboardShortcut("f", modifiers: .command)
        }

        CommandGroup(after: .toolbar) {
            // The menus read only MenuState: the whole snapshot changes on every
            // file switch, and each change would rebuild the main menu.
            let s = model.menuState
            Divider()
            // O goes through the KeyboardRouter, so no shortcut here (ADR-017).
            Toggle("Overlay Mode", isOn: Binding(get: { model.menuState.overlay },
                                                 set: { model.setOverlayMode($0) }))
            Divider()
            Button("Fit Active") { model.perform(.FitActive) }
                .disabled(!s.hasData)
            Button("Fit Active (Full Extent)") { model.perform(.FitActiveFullExtent) }
                .disabled(!s.hasData)
            Button("Fit Visible") { model.perform(.FitVisible) }
                .disabled(!s.hasData)
            Button("Reset View") { model.perform(.ResetView) }
                .disabled(!s.hasData)
            Divider()
            // P / ⇧P / ⌥P go through the KeyboardRouter, so no shortcuts here (ADR-017).
            Button(s.pickingPivot ? "Stop Picking Pivot" : "Pick Pivot") { model.perform(.PickPivot) }
                .disabled(!s.hasData)
            Button("Pivot at Screen Center") { model.perform(.PivotAtScreenCenter) }
                .disabled(!s.hasData)
            Button("Reset Pivot") { model.perform(.ResetPivot) }
                .disabled(!s.canResetPivot)
            Picker("Camera on Switch", selection: switchPolicy) {
                Text("Smart").tag(pointloom.SwitchPolicy.Smart.rawValue)
                Text("Always Frame").tag(pointloom.SwitchPolicy.AlwaysFrame.rawValue)
                Text("Keep View").tag(pointloom.SwitchPolicy.KeepView.rawValue)
            }
            .disabled(s.overlay)  // overlay mode keeps the view (SPEC 8.8)
            Divider()
            Menu("Color") {
                colorToggle("Height", .Height, .ColorHeight, enabled: s.hasData)
                colorToggle("Intensity", .Intensity, .ColorIntensity, enabled: s.hasIntensity)
                colorToggle("RGB", .Rgb, .ColorRgb, enabled: s.hasColors)
                colorToggle("Label", .Label, .ColorLabel, enabled: s.hasLabels)
                colorToggle("By Cloud", .ByCloud, .ColorByCloud, enabled: s.hasData)
                Divider()
                Picker("Label Colors", selection: labelPalette) {
                    Text("Automatic").tag(pointloom.LabelPalette.Automatic.rawValue)
                    Text("Categorical").tag(pointloom.LabelPalette.Categorical.rawValue)
                    Text("ASPRS Classes").tag(pointloom.LabelPalette.Asprs.rawValue)
                }
            }
            Toggle("Eye-Dome Lighting", isOn: eyeDomeLighting)
            Button("Increase Point Size") { model.perform(.PointSizeUp) }
            Button("Decrease Point Size") { model.perform(.PointSizeDown) }
            Divider()
            Button(s.hudVisible ? "Hide HUD" : "Show HUD") { model.perform(.ToggleHud) }
            Button(s.inspectorVisible ? "Hide Inspector" : "Show Inspector") { model.perform(.ToggleInspector) }
                .keyboardShortcut("i", modifiers: [.command, .option])
            Button(s.perfVisible ? "Hide Performance" : "Show Performance") { model.perform(.TogglePerf) }
                .keyboardShortcut("p", modifiers: [.command, .option])
        }

        CommandMenu("Navigate") {
            let hasFiles = model.menuState.hasFiles
            // Overlay mode: ↑ / ↓ move the active cloud among the visible ones (SPEC 8.8).
            let overlay = model.menuState.overlay
            Button(overlay ? "Next Visible Cloud" : "Next File") { model.perform(.Next) }
                .disabled(!hasFiles)
            Button(overlay ? "Previous Visible Cloud" : "Previous File") { model.perform(.Previous) }
                .disabled(!hasFiles)
            Button("Next File, Keep View") { model.perform(.NextKeepView) }
                .disabled(!hasFiles)
            Button("Previous File, Keep View") { model.perform(.PreviousKeepView) }
                .disabled(!hasFiles)
            Divider()
            Button("Cancel Loading") { model.perform(.CancelLoad) }
                .disabled(!model.menuState.loading)
        }

        CommandGroup(replacing: .help) {
            // The licence files the build bundles (SPEC 13), opened in the default text viewer.
            Button("PointLoom License") { Self.openBundled("LICENSE", "txt") }
            Button("Third-Party Notices") { Self.openBundled("ThirdPartyNotices", "txt") }
        }
        #if DEBUG
        CommandMenu("Debug") {
            Button("Load Synthetic Cloud (100K Points)") { model.loadSyntheticCloud(points: 100_000) }
            Button("Load Synthetic Cloud (10M Points)") { model.loadSyntheticCloud(points: 10_000_000) }
            Divider()
            Button("Run Navigation Stress Test") {
                Task { @MainActor in DebugBench.report(await bench.runStressTest().text, quit: false) }
            }
            .disabled(model.menuState.rowCount < 2)
            Button("Measure File Switching") {
                Task { @MainActor in DebugBench.report(await bench.measureSwitching(), quit: false) }
            }
            .disabled(model.menuState.rowCount < 2)
            Button("Measure Overlay (3 Clouds)") {
                Task { @MainActor in DebugBench.report(await bench.measureOverlay(), quit: false) }
            }
            .disabled(model.menuState.rowCount < 2)
            Button("Measure Rotation Frame Rate") {
                Task { @MainActor in DebugBench.report(await bench.measureRotation(), quit: false) }
            }
            .disabled(!model.menuState.hasData)
        }
        #endif
    }

    /// A colour mode with a checkmark when it is the active cloud's mode.
    private func colorToggle(_ title: String, _ mode: pointloom.ColorMode, _ action: pointloom.Action,
                             enabled: Bool) -> some View {
        Toggle(title, isOn: Binding(get: { model.menuState.hasData && model.menuState.colorMode == mode.rawValue },
                                    set: { _ in model.perform(action) }))
            .disabled(!enabled)
    }

    private var switchPolicy: Binding<UInt8> {
        Binding(get: { model.menuState.switchPolicy },
                set: { raw in
                    if let policy = pointloom.SwitchPolicy(rawValue: raw) { model.setSwitchPolicy(policy) }
                })
    }

    private static func openBundled(_ name: String, _ ext: String) {
        if let url = Bundle.main.url(forResource: name, withExtension: ext) { NSWorkspace.shared.open(url) }
    }

    private var eyeDomeLighting: Binding<Bool> {
        Binding(get: { model.menuState.eyeDomeLighting }, set: { model.setEyeDomeLighting($0) })
    }

    private var labelPalette: Binding<UInt8> {
        Binding(get: { model.menuState.labelPalette },
                set: { raw in
                    if let palette = pointloom.LabelPalette(rawValue: raw) { model.setLabelPalette(palette) }
                })
    }
}
