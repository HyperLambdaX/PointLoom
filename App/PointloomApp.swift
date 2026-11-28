import AppKit
import SwiftUI

@main
struct PointloomApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) private var appDelegate
    @State private var model: EngineModel
    @State private var memoryMonitor: MemoryPressureMonitor
    @State private var recents: RecentItems
    @State private var opener: WorkspaceOpener
    @State private var keyboard: KeyboardRouter
    @State private var reselect: ReselectMonitor
    @State private var searchFocus = SearchFocus()

    init() {
        let model = EngineModel()
        model.observeFocusLoss()
        let recents = RecentItems()
        let opener = WorkspaceOpener(model: model, recents: recents)
        let keyboard = KeyboardRouter(model: model)
        keyboard.install()
        let reselect = ReselectMonitor(model: model)
        reselect.install()
        _model = State(initialValue: model)
        _memoryMonitor = State(initialValue: MemoryPressureMonitor(model: model))
        _recents = State(initialValue: recents)
        _opener = State(initialValue: opener)
        _keyboard = State(initialValue: keyboard)
        _reselect = State(initialValue: reselect)
        AppDelegate.model = model
        AppDelegate.opener = opener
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
            ContentView(model: model, opener: opener, reselect: reselect, searchFocus: searchFocus)
        }
        .commands {
            AppCommands(model: model, opener: opener, recents: recents, searchFocus: searchFocus)
        }
    }
}

final class AppDelegate: NSObject, NSApplicationDelegate {
    @MainActor static weak var model: EngineModel?
    @MainActor static weak var opener: WorkspaceOpener?

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }

    /// Files and folders dropped on the Dock icon or opened from Finder.
    func application(_ application: NSApplication, open urls: [URL]) {
        MainActor.assumeIsolated {
            if let url = urls.first { AppDelegate.opener?.open(url) }
        }
    }

    func applicationWillTerminate(_ notification: Notification) {
        MainActor.assumeIsolated { AppDelegate.model?.shutdown() }
    }
}
