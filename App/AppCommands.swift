import PointloomBridge
import SwiftUI

/// Menu bar. Per ADR-017 only Command-letter shortcuts are registered here;
/// plain keys (arrows, letters, digits, +/-, Esc) go through the
/// KeyboardRouter (M2) and are deliberately NOT menu shortcuts.
struct AppCommands: Commands {
    let model: EngineModel

    var body: some Commands {
        CommandGroup(replacing: .newItem) {
            Button("Open Folder…") {}
                .keyboardShortcut("o", modifiers: .command)
                .disabled(true)  // M2
            Button("Open File…") {}
                .keyboardShortcut("o", modifiers: [.command, .shift])
                .disabled(true)  // M2
            Divider()
            Button("Reload Folder") {}
                .keyboardShortcut("r", modifiers: .command)
                .disabled(true)  // M2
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
        }

        CommandMenu("Navigate") {
            Button("Next File") {}
                .disabled(true)  // M2
            Button("Previous File") {}
                .disabled(true)  // M2
        }

        CommandMenu("Debug") {
            Button("Load Synthetic Cloud (100K Points)") { model.loadSyntheticCloud(points: 100_000) }
            Button("Load Synthetic Cloud (10M Points)") { model.loadSyntheticCloud(points: 10_000_000) }
        }
    }
}
