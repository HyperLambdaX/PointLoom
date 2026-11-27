import AppKit
import SwiftUI

@main
struct PointloomApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) private var appDelegate
    @State private var model: EngineModel
    @State private var memoryMonitor: MemoryPressureMonitor

    init() {
        let model = EngineModel()
        model.observeFocusLoss()
        _model = State(initialValue: model)
        _memoryMonitor = State(initialValue: MemoryPressureMonitor(model: model))
        AppDelegate.model = model
        #if DEBUG
        // Developer convenience: `-PointloomSyntheticPoints 100000` loads a
        // synthetic cloud at launch (used for screenshots and manual checks).
        let points = UserDefaults.standard.integer(forKey: "PointloomSyntheticPoints")
        if points > 0 { model.loadSyntheticCloud(points: UInt32(clamping: points)) }
        #endif
    }

    var body: some Scene {
        // A single main window; multi-window support is not part of v1.
        Window("Pointloom", id: "main") {
            ContentView(model: model)
        }
        .commands {
            AppCommands(model: model)
        }
    }
}

final class AppDelegate: NSObject, NSApplicationDelegate {
    @MainActor static weak var model: EngineModel?

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }

    func applicationWillTerminate(_ notification: Notification) {
        MainActor.assumeIsolated { AppDelegate.model?.shutdown() }
    }
}
