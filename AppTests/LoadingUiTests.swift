import AppKit
import Foundation
import Observation
import PointloomBridge
import SwiftUI
import XCTest

/// App-side M4 checks: the Inspector, the performance panel and the HUD lines
/// for the new load states, formatted from real engine snapshots.
@MainActor
final class LoadingUiTests: XCTestCase {
    private var folders: [URL] = []
    private var windows: [NSWindow] = []

    override func tearDown() {
        windows.forEach { $0.close() }
        windows.removeAll()
        folders.forEach { try? FileManager.default.removeItem(at: $0) }
        folders.removeAll()
        super.tearDown()
    }

    func testTheInspectorShowsTheSelectedFileAndWaitsForItsOwnLoad() throws {
        let folder = try makeFolder()
        try Self.binaryPCD(count: 300).write(to: folder.appendingPathComponent("a.pcd"))
        try Self.binaryPCD(count: 2000).write(to: folder.appendingPathComponent("b.pcd"))
        let model = EngineModel(physicalMemory: 16 << 30)
        defer { model.shutdown() }
        model.setViewport(widthPx: 1200, heightPx: 800, backingScale: 2)
        model.setCacheEnabled(false)
        XCTAssertEqual(model.openFolder(path: folder.path), .Opened)
        XCTAssertTrue(spin { model.snapshot.hasData && !model.snapshot.scanning && model.snapshot.hud.status == .Idle })
        var info = InspectorView.Info(model.snapshot)
        XCTAssertEqual(info.name, "a.pcd")
        XCTAssertEqual(info.loadedPoints, 300.formatted(.number))
        XCTAssertEqual(info.format, "binary")
        XCTAssertEqual(info.fields.map(\.name), ["x", "y", "z"])
        XCTAssertEqual(info.fields.first?.detail, "F4")
        XCTAssertFalse(info.timings.contains { $0.1 == "—" })

        // While b loads, its header is known but nothing of a's load is shown.
        XCTAssertFalse(model.toggleInspectorForTest())  // shown: the core keeps the state
        model.selectFile(model.rows[1].id, fitActive: false)
        info = InspectorView.Info(model.snapshot)
        if model.snapshot.hud.status == .Loading {
            XCTAssertEqual(info.name, "b.pcd")
            XCTAssertEqual(info.sourcePoints, 2000.formatted(.number))
            XCTAssertEqual(info.loadedPoints, "—")
            XCTAssertEqual(info.origin, "—")
            XCTAssertTrue(info.timings.allSatisfy { $0.1 == "—" })
        }
        XCTAssertTrue(spin { model.snapshot.hud.displayed == model.rows[1].id && model.snapshot.hud.status == .Idle })
        info = InspectorView.Info(model.snapshot)
        XCTAssertEqual(info.loadedPoints, 2000.formatted(.number))
        XCTAssertNotEqual(info.origin, "—")
    }

    func testAFailedFileSaysWhichFileIsShownInstead() throws {
        let folder = try makeFolder()
        try Self.binaryPCD(count: 300).write(to: folder.appendingPathComponent("a.pcd"))
        var broken = Self.binaryPCD(count: 300)
        broken.removeLast(600)  // truncated
        try broken.write(to: folder.appendingPathComponent("b.pcd"))
        let model = EngineModel(physicalMemory: 16 << 30)
        defer { model.shutdown() }
        model.setViewport(widthPx: 1200, heightPx: 800, backingScale: 2)
        model.setCacheEnabled(false)
        XCTAssertEqual(model.openFolder(path: folder.path), .Opened)
        XCTAssertTrue(spin { model.snapshot.hasData && !model.snapshot.scanning && model.snapshot.hud.status == .Idle })
        model.selectFile(model.rows[1].id, fitActive: false)
        XCTAssertTrue(spin { model.snapshot.hud.status == .Failed })
        let lines = Formatting.hudLines(model.snapshot)
        XCTAssertTrue(lines.contains("Failed to load b.pcd · showing a.pcd"), "\(lines)")
        XCTAssertTrue(lines.contains("The file is truncated"), "\(lines)")
        let info = InspectorView.Info(model.snapshot)
        XCTAssertEqual(info.name, "b.pcd")
        XCTAssertEqual(info.loadedPoints, "—")
        XCTAssertEqual(info.failure, "Couldn’t read the file: the file is truncated")
        try FileManager.default.removeItem(at: folder.appendingPathComponent("a.pcd"))
        model.perform(.ReloadFolder)
        XCTAssertTrue(spin { model.snapshot.hud.displayedRemoved })
        XCTAssertTrue(Formatting.hudLines(model.snapshot).contains("Failed to load b.pcd · showing a.pcd (removed)"))
    }

    func testThePerformancePanelFormatsTheEnginesNumbers() throws {
        let model = EngineModel(physicalMemory: 16 << 30)
        defer { model.shutdown() }
        model.setViewport(widthPx: 1200, heightPx: 800, backingScale: 2)
        model.loadSyntheticCloud(points: 20_000)
        XCTAssertTrue(spin { model.snapshot.hasData && model.snapshot.hud.status == .Idle })
        XCTAssertFalse(model.snapshot.perfVisible)
        model.perform(.TogglePerf)
        XCTAssertTrue(model.snapshot.perfVisible)
        let lines = PerfOverlay.lines(model.snapshot, frames: pointloom.mac.FrameStats())
        XCTAssertEqual(lines.first, "Idle · GPU —")  // no frames drawn in this test
        XCTAssertTrue(lines.contains { $0.hasPrefix("Memory ") && $0.hasSuffix(" budget") }, "\(lines)")
        XCTAssertTrue(lines.contains("0 cached clouds"), "\(lines)")
        var frames = pointloom.mac.FrameStats()
        frames.frames = 30
        frames.framesPerSecond = 59.94
        frames.gpuMs = 6.27
        XCTAssertEqual(PerfOverlay.lines(model.snapshot, frames: frames).first, "59.9 fps · GPU 6.3 ms")
        // A short burst has no rate (FrameTimes): no fps figure.
        var burst = pointloom.mac.FrameStats()
        burst.frames = 2
        burst.gpuMs = 140
        XCTAssertEqual(PerfOverlay.lines(model.snapshot, frames: burst).first, "Idle · GPU 140 ms")
    }

    func testTheProgressRingShowsTheDecodedPercentage() {
        XCTAssertEqual(LoadProgressView.percentText(0), "0%")
        XCTAssertEqual(LoadProgressView.percentText(0.891), "89%")
        XCTAssertEqual(LoadProgressView.percentText(0.996), "99%", "100% only once the decode is done")
        XCTAssertEqual(LoadProgressView.percentText(1), "100%")
        XCTAssertEqual(LoadProgressView.percentText(1.5), "100%")
    }

    func testThePerformancePanelGoesUnderTheHudOnlyWhenTheyDoNotFit() {
        let hud = CGSize(width: 300, height: 60), perf = CGSize(width: 250, height: 90)
        var a = HudTopRow.arrange(info: hud, performance: perf, width: 800, spacing: 8)
        XCTAssertEqual(a.performance, CGRect(x: 550, y: 0, width: 250, height: 90), "side by side, at the top-right")
        XCTAssertEqual(a.size.height, 90)
        a = HudTopRow.arrange(info: hud, performance: perf, width: 500, spacing: 8)
        XCTAssertEqual(a.performance, CGRect(x: 250, y: 68, width: 250, height: 90), "under the HUD, still at the right")
        XCTAssertEqual(a.size.height, 158)
        a = HudTopRow.arrange(info: .zero, performance: perf, width: 500, spacing: 8)
        XCTAssertEqual(a.performance.minY, 0, "the HUD hidden (H): the panel keeps the top")
    }

    func testTheToastGoesUnderThePanelsItWouldCover() {
        let hud = CGSize(width: 300, height: 60), perf = CGSize(width: 250, height: 90), toast = CGSize(width: 120, height: 24)
        var a = HudTopRow.arrange(info: hud, toast: toast, performance: perf, width: 800, spacing: 8)
        XCTAssertEqual(a.toast, CGRect(x: 340, y: 0, width: 120, height: 24), "room between the panels: top-centre")
        a = HudTopRow.arrange(info: hud, toast: toast, performance: .zero, width: 400, spacing: 8)
        XCTAssertEqual(a.toast, CGRect(x: 140, y: 68, width: 120, height: 24), "under the HUD")
        a = HudTopRow.arrange(info: hud, toast: toast, performance: perf, width: 500, spacing: 8)
        XCTAssertEqual(a.toast, CGRect(x: 190, y: 166, width: 120, height: 24), "under the HUD and the panel below it")
        XCTAssertEqual(a.size.height, 190)
        a = HudTopRow.arrange(info: .zero, toast: toast, performance: .zero, width: 400, spacing: 8)
        XCTAssertEqual(a.toast.minY, 0)
    }

    /// The real panels, with a failure (the longest HUD), the performance
    /// panel and a toast: in a viewport as narrow as with the sidebar and the
    /// Inspector open, nothing covers the file name, the failure or the toast.
    func testThePerformancePanelAndTheToastDoNotCoverTheHud() throws {
        let folder = try makeFolder()
        try Self.binaryPCD(count: 300).write(to: folder.appendingPathComponent("a.pcd"))
        var broken = Self.binaryPCD(count: 300)
        broken.removeLast(600)
        try broken.write(to: folder.appendingPathComponent("b_scan_with_a_rather_long_file_name.pcd"))
        let model = EngineModel(physicalMemory: 16 << 30)
        defer { model.shutdown() }
        model.setViewport(widthPx: 1200, heightPx: 800, backingScale: 2)
        XCTAssertEqual(model.openFolder(path: folder.path), .Opened)
        XCTAssertTrue(spin { model.snapshot.hasData && !model.snapshot.scanning && model.snapshot.hud.status == .Idle })
        model.selectFile(model.rows[1].id, fitActive: false)
        XCTAssertTrue(spin { model.snapshot.hud.status == .Failed })
        model.perform(.TogglePerf)

        for width in [560.0, 1400.0] {
            let frames = PanelFrames()
            show(TopRowProbe(model: model, frames: frames).frame(width: width, height: 400))
            XCTAssertTrue(spin { frames.hud.width > 0 && frames.perf.width > 0 }, "width \(width)")
            XCTAssertFalse(frames.hud.intersects(frames.perf), "width \(width): \(frames.hud) vs \(frames.perf)")
            XCTAssertEqual(frames.perf.maxX, width, accuracy: 0.5, "at the right edge")
            if width > 1000 {
                XCTAssertEqual(frames.perf.minY, 0, accuracy: 0.5, "room for both: side by side")
            } else {
                XCTAssertGreaterThan(frames.perf.minY, frames.hud.maxY, "no room: under the HUD")
            }
            model.perform(.ColorIntensity)  // "This file has no intensity"
            XCTAssertTrue(spin { frames.toast.width > 0 }, "width \(width): the toast")
            XCTAssertFalse(frames.toast.intersects(frames.hud), "width \(width): \(frames.toast) vs \(frames.hud)")
            XCTAssertFalse(frames.toast.intersects(frames.perf), "width \(width): \(frames.toast) vs \(frames.perf)")
            XCTAssertEqual(frames.toast.midX, width / 2, accuracy: 0.5, "centred")
        }
    }

    /// A file switch changes the selection, not the rows or the menus: the
    /// List is not diffed and the main menu is not rebuilt for it.
    func testASwitchChangesTheSelectionButNotTheRowsOrTheMenus() throws {
        let folder = try makeFolder()
        for name in ["a.pcd", "b.pcd", "c.pcd"] {
            try Self.binaryPCD(count: 300).write(to: folder.appendingPathComponent(name))
        }
        let model = EngineModel(physicalMemory: 16 << 30)
        defer { model.shutdown() }
        model.setViewport(widthPx: 1200, heightPx: 800, backingScale: 2)
        XCTAssertEqual(model.openFolder(path: folder.path), .Opened)
        // a on screen, b and c prefetched (rows do not show "ready").
        XCTAssertTrue(spin {
            model.snapshot.hasData && !model.snapshot.scanning && model.snapshot.perf.cachedClouds == 2
        })
        let rows = model.rows
        XCTAssertEqual(model.selectedFile, rows[0].id)
        var rowsAssigned = false
        var menusAssigned = false
        var toolbarAssigned = false
        withObservationTracking { _ = model.rows } onChange: { MainActor.assumeIsolated { rowsAssigned = true } }
        withObservationTracking { _ = model.menuState } onChange: { MainActor.assumeIsolated { menusAssigned = true } }
        withObservationTracking { _ = model.toolbarState } onChange: { MainActor.assumeIsolated { toolbarAssigned = true } }
        var down = pointloom.KeyEvent()
        down.key = .Down
        XCTAssertTrue(model.handleKey(down, focus: .List))  // b, from the cache
        XCTAssertTrue(spin { model.snapshot.hud.displayed == rows[1].id })
        XCTAssertEqual(model.selectedFile, rows[1].id)
        XCTAssertFalse(rowsAssigned, "the rows did not change")
        XCTAssertFalse(menusAssigned, "the menus did not change")
        XCTAssertFalse(toolbarAssigned, "the toolbar did not change")
        XCTAssertEqual(model.rows, rows)
    }

    // MARK: - Helpers

    private final class PanelFrames {
        var hud = CGRect.zero
        var perf = CGRect.zero
        var toast = CGRect.zero
    }

    /// The viewport's top row as ContentView builds it, reporting where the panels went.
    private struct TopRowProbe: View {
        let model: EngineModel
        let frames: PanelFrames

        var body: some View {
            VStack {
                HudTopRow {
                    HudInfoPanel(model: model)
                        .onGeometryChange(for: CGRect.self) { $0.frame(in: .named("row")) } action: { frames.hud = $0 }
                    HudToast(model: model)
                        .onGeometryChange(for: CGRect.self) { $0.frame(in: .named("row")) } action: { frames.toast = $0 }
                        .hudTopRowSlot(.toast)
                    PerfOverlay(model: model)
                        .onGeometryChange(for: CGRect.self) { $0.frame(in: .named("row")) } action: { frames.perf = $0 }
                        .hudTopRowSlot(.performance)
                }
                .coordinateSpace(.named("row"))
                Spacer()
            }
        }
    }

    private func show<V: View>(_ view: V) {
        let window = NSWindow(contentRect: NSRect(x: 120, y: 120, width: 400, height: 400),
                              styleMask: [.titled], backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        window.contentView = NSHostingView(rootView: view)
        window.setContentSize(window.contentView?.fittingSize ?? .zero)
        window.orderFrontRegardless()
        windows.append(window)
    }

    private func spin(timeout: TimeInterval = 20, until condition: () -> Bool) -> Bool {
        let deadline = Date().addingTimeInterval(timeout)
        while !condition() && Date() < deadline {
            RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.01))
        }
        return condition()
    }

    private func makeFolder() throws -> URL {
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("pointloom-m4-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        folders.append(folder)
        return folder
    }

    static func binaryPCD(count: Int) -> Data {
        var data = Data("""
            VERSION 0.7
            FIELDS x y z
            SIZE 4 4 4
            TYPE F F F
            COUNT 1 1 1
            WIDTH \(count)
            HEIGHT 1
            VIEWPOINT 0 0 0 1 0 0 0
            POINTS \(count)
            DATA binary

            """.utf8)
        for i in 0..<count {
            let point = [Float(i) * 0.01, Float(i % 37) * 0.05, Float(i % 11) * 0.02]
            for value in point {
                withUnsafeBytes(of: value.bitPattern.littleEndian) { data.append(contentsOf: $0) }
            }
        }
        return data
    }
}

private extension EngineModel {
    /// ⌥⌘I twice; returns whether the Inspector ends up shown (it should not).
    func toggleInspectorForTest() -> Bool {
        perform(.ToggleInspector)
        let shown = snapshot.inspectorVisible
        perform(.ToggleInspector)
        return shown && snapshot.inspectorVisible
    }
}
