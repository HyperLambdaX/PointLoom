import AppKit
import Foundation
import Observation
import PointloomBridge
import XCTest

/// App-side M4 checks: the Inspector, the performance panel and the HUD lines
/// for the new load states, formatted from real engine snapshots.
@MainActor
final class LoadingUiTests: XCTestCase {
    private var folders: [URL] = []

    override func tearDown() {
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
        withObservationTracking { _ = model.rows } onChange: { rowsAssigned = true }
        withObservationTracking { _ = model.menuState } onChange: { menusAssigned = true }
        withObservationTracking { _ = model.toolbarState } onChange: { toolbarAssigned = true }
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
