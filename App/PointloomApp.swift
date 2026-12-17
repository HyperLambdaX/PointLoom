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
    @State private var bench: DebugBench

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
        let bench = DebugBench(model: model)
        _bench = State(initialValue: bench)
        AppDelegate.model = model
        AppDelegate.opener = opener
        #if DEBUG
        // Developer convenience: `-PointloomSyntheticPoints 100000` loads a
        // synthetic cloud at launch (used for screenshots and manual checks).
        let points = UserDefaults.standard.integer(forKey: "PointloomSyntheticPoints")
        if points > 0 { model.loadSyntheticCloud(points: UInt32(clamping: points)) }
        // `-PointloomOpen <path>` opens a folder or file at launch, for
        // measurements started without `open` (e.g. `xctrace record --launch`).
        if let path = UserDefaults.standard.string(forKey: "PointloomOpen") {
            _ = opener.open(URL(fileURLWithPath: path))
        }
        // `-PointloomBench stress|switching|overlay|rotation` runs a Debug menu
        // measurement once a cloud is on screen and prints the result;
        // `-PointloomBenchQuit YES` quits afterwards (docs/perf.md).
        // `cadence` switches at a fixed interval (`-PointloomBenchInterval <ms>`,
        // `-PointloomBenchSamples <n>`, `-PointloomBenchWindow <w>x<h>` in
        // points); scripts/measure_cadence.sh runs it per format and interval.
        if let which = UserDefaults.standard.string(forKey: "PointloomBench") {
            let quit = UserDefaults.standard.bool(forKey: "PointloomBenchQuit")
            Task { @MainActor in
                let start = Date()
                while !(model.snapshot.hasData && !model.snapshot.scanning && model.snapshot.hud.status != .Loading) {
                    if Date().timeIntervalSince(start) > 120 { break }
                    try? await Task.sleep(for: .milliseconds(100))
                }
                // `-PointloomBenchDelay <s>` leaves time to attach a profiler first.
                let delay = max(1, UserDefaults.standard.double(forKey: "PointloomBenchDelay"))
                try? await Task.sleep(for: .seconds(delay))
                let result: String
                switch which {
                case "stress": result = await bench.runStressTest().text
                case "switching": result = await bench.measureSwitching()
                case "cadence":
                    let defaults = UserDefaults.standard
                    let interval = defaults.integer(forKey: "PointloomBenchInterval")
                    let samples = defaults.integer(forKey: "PointloomBenchSamples")
                    let size = (defaults.string(forKey: "PointloomBenchWindow") ?? "")
                        .split(separator: "x").compactMap { Double($0) }
                    result = await bench.measureCadence(
                        intervalMs: interval > 0 ? interval : 165, wanted: samples > 0 ? samples : 100,
                        window: size.count == 2 ? CGSize(width: size[0], height: size[1]) : nil)
                case "overlay":
                    let clouds = UserDefaults.standard.integer(forKey: "PointloomBenchClouds")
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
        Window("Pointloom", id: "main") {
            ContentView(model: model, opener: opener, reselect: reselect, searchFocus: searchFocus)
        }
        .commands {
            AppCommands(model: model, opener: opener, recents: recents, searchFocus: searchFocus, bench: bench)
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
