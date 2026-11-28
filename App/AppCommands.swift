import PointloomBridge
import SwiftUI

/// Menu bar. Per ADR-017 only Command-letter shortcuts are registered here;
/// plain keys (arrows and their combinations, letters, digits, +/-, Esc) go
/// through the KeyboardRouter and are deliberately NOT menu shortcuts.
struct AppCommands: Commands {
    let model: EngineModel
    let opener: WorkspaceOpener
    let recents: RecentItems
    let searchFocus: SearchFocus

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
            // ⇧⌘↑ goes through the KeyboardRouter, so no shortcut is registered here.
            Button("Browse Enclosing Folder") { model.perform(.BrowseEnclosingFolder) }
                .disabled(!model.snapshot.canBrowseEnclosingFolder)
            Button("Reload Folder") { model.perform(.ReloadFolder) }
                .keyboardShortcut("r", modifiers: .command)
                .disabled(model.snapshot.workspaceKind == .None)
        }

        CommandGroup(replacing: .textEditing) {
            // Focuses the search field before returning, so keys typed right
            // after ⌘F go into it (see SearchFocus).
            Button("Find…") { searchFocus.focus() }
                .keyboardShortcut("f", modifiers: .command)
        }

        CommandGroup(after: .toolbar) {
            Divider()
            Button("Fit Active") { model.perform(.FitActive) }
                .disabled(!model.snapshot.hasData)
            Button("Fit Active (Full Extent)") { model.perform(.FitActiveFullExtent) }
                .disabled(!model.snapshot.hasData)
            Button("Reset View") { model.perform(.ResetView) }
                .disabled(!model.snapshot.hasData)
            Divider()
            Button("Increase Point Size") { model.perform(.PointSizeUp) }
            Button("Decrease Point Size") { model.perform(.PointSizeDown) }
            Divider()
            Button(model.snapshot.hudVisible ? "Hide HUD" : "Show HUD") { model.perform(.ToggleHud) }
        }

        CommandMenu("Navigate") {
            let hasFiles = model.snapshot.matchingFiles > 0
            Button("Next File") { model.perform(.Next) }
                .disabled(!hasFiles)
            Button("Previous File") { model.perform(.Previous) }
                .disabled(!hasFiles)
            Button("Next File, Keep View") { model.perform(.NextKeepView) }
                .disabled(!hasFiles)
            Button("Previous File, Keep View") { model.perform(.PreviousKeepView) }
                .disabled(!hasFiles)
            Divider()
            Button("Cancel Loading") { model.perform(.CancelLoad) }
                .disabled(model.snapshot.hud.status != .Loading)
        }

        CommandMenu("Debug") {
            Button("Load Synthetic Cloud (100K Points)") { model.loadSyntheticCloud(points: 100_000) }
            Button("Load Synthetic Cloud (10M Points)") { model.loadSyntheticCloud(points: 10_000_000) }
        }
    }
}
