import AppKit
import SwiftUI

@main
struct PointLoomApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) private var appDelegate
    @State private var model: EngineModel
    @State private var memoryMonitor: MemoryPressureMonitor
    @State private var recents: RecentItems
    @State private var opener: WorkspaceOpener
    @State private var keyboard: KeyboardRouter
    @State private var reselect: ReselectMonitor
    @State private var searchFocus = SearchFocus()
    @State private var bench: DebugBench
    @State private var folderWatcher: FolderWatcher

    init() {
        let model = EngineModel()
        model.observeFocusLoss()
        // Display choices from the last launch, except while hosting the
        // App tests (they must not change the user's settings).
        if ProcessInfo.processInfo.environment["XCTestConfigurationFilePath"] == nil {
            model.restorePreferences(from: .standard)
        }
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
        let bench = DebugBench(model: model)
        _bench = State(initialValue: bench)
        _folderWatcher = State(initialValue: FolderWatcher(model: model))
        AppDelegate.model = model
        AppDelegate.opener = opener
        #if DEBUG
        // Developer convenience: `-PointLoomSyntheticPoints 100000` loads a
        // synthetic cloud at launch (used for screenshots and manual checks).
        let points = UserDefaults.standard.integer(forKey: "PointLoomSyntheticPoints")
        if points > 0 { model.loadSyntheticCloud(points: UInt32(clamping: points)) }
        // `-PointLoomOpen <path>` opens a folder or file at launch, for
        // measurements started without `open` (e.g. `xctrace record --launch`).
        if let path = UserDefaults.standard.string(forKey: "PointLoomOpen") {
            _ = opener.open(URL(fileURLWithPath: path))
        }
        // `-PointLoomBench stress|switching|overlay|rotation` runs a Debug menu
        // measurement once a cloud is on screen and prints the result;
        // `-PointLoomBenchQuit YES` quits afterwards (docs/perf.md).
        // `cadence` switches at a fixed interval (`-PointLoomBenchInterval <ms>`,
        // `-PointLoomBenchSamples <n>`, `-PointLoomBenchWindow <w>x<h>` in
        // points); scripts/measure_cadence.sh runs it per format and interval.
        if let which = UserDefaults.standard.string(forKey: "PointLoomBench") {
            let quit = UserDefaults.standard.bool(forKey: "PointLoomBenchQuit")
            Task { @MainActor in
                let start = Date()
                while !(model.snapshot.hasData && !model.snapshot.scanning && model.snapshot.hud.status != .Loading) {
                    if Date().timeIntervalSince(start) > 120 { break }
                    try? await Task.sleep(for: .milliseconds(100))
                }
                // `-PointLoomBenchDelay <s>` leaves time to attach a profiler first.
                let delay = max(1, UserDefaults.standard.double(forKey: "PointLoomBenchDelay"))
                try? await Task.sleep(for: .seconds(delay))
                let result: String
                switch which {
                case "stress": result = await bench.runStressTest().text
                case "switching": result = await bench.measureSwitching()
                case "cadence":
                    let defaults = UserDefaults.standard
                    let interval = defaults.integer(forKey: "PointLoomBenchInterval")
                    let samples = defaults.integer(forKey: "PointLoomBenchSamples")
                    let size = (defaults.string(forKey: "PointLoomBenchWindow") ?? "")
                        .split(separator: "x").compactMap { Double($0) }
                    result = await bench.measureCadence(
                        intervalMs: interval > 0 ? interval : 165, wanted: samples > 0 ? samples : 100,
                        window: size.count == 2 ? CGSize(width: size[0], height: size[1]) : nil)
                case "overlay":
                    let clouds = UserDefaults.standard.integer(forKey: "PointLoomBenchClouds")
                    result = await bench.measureOverlay(clouds: clouds > 1 ? clouds : 3)
                default: result = await bench.measureRotation()
                }
                DebugBench.report(result, quit: quit)
            }
        }
        #endif
    }

    var body: some Scene {
        // A single main window; multi-window support is not part of v1.
        Window("PointLoom", id: "main") {
            ContentView(model: model, opener: opener, reselect: reselect, searchFocus: searchFocus)
        }
        .windowStyle(.hiddenTitleBar)
        .commands {
            AppCommands(model: model, opener: opener, recents: recents, searchFocus: searchFocus, bench: bench)
        }
        Settings {
            SettingsView(model: model)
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
