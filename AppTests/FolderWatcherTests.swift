import CoreServices
import PointLoomBridge
import XCTest

/// The folder watcher (SPEC 8.3, M7): FSEvents for the open folder reach the
/// core, which refreshes by the ⌘R rules; only point clouds and folders count.
@MainActor
final class FolderWatcherTests: XCTestCase {
    private var folders: [URL] = []

    override func tearDown() {
        folders.forEach { try? FileManager.default.removeItem(at: $0) }
        folders.removeAll()
        super.tearDown()
    }

    private func spin(timeout: TimeInterval = 20, until condition: () -> Bool) -> Bool {
        let deadline = Date().addingTimeInterval(timeout)
        while !condition() && Date() < deadline {
            RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.01))
        }
        return condition()
    }

    private func makeFolder() throws -> URL {
        // Foundation and the core can use different spellings of /private/var.
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("pointloom-watch-\(UUID().uuidString)")
            .resolvingSymlinksInPath()
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        folders.append(folder)
        return folder
    }

    func testOnlyCloudsFoldersAndRescanNoticesCount() {
        let none = FSEventStreamEventFlags(kFSEventStreamEventFlagItemCreated | kFSEventStreamEventFlagItemIsFile)
        XCTAssertTrue(FolderWatcher.isRelevant(path: "/a/scan.pcd", flags: none))
        XCTAssertTrue(FolderWatcher.isRelevant(path: "/a/Tile.LAS", flags: none))
        XCTAssertTrue(FolderWatcher.isRelevant(path: "/a/tile.laz", flags: none))
        XCTAssertFalse(FolderWatcher.isRelevant(path: "/a/run.log", flags: none))
        XCTAssertFalse(FolderWatcher.isRelevant(path: "/a/.DS_Store", flags: none))
        XCTAssertTrue(FolderWatcher.isRelevant(path: "/a/results",
                                               flags: FSEventStreamEventFlags(kFSEventStreamEventFlagItemIsDir)))
        XCTAssertTrue(FolderWatcher.isRelevant(path: "/a",
                                               flags: FSEventStreamEventFlags(kFSEventStreamEventFlagMustScanSubDirs)))
    }

    func testANewCloudAppearsWithoutReloading() throws {
        let folder = try makeFolder()
        try LoadingUiTests.binaryPCD(count: 100).write(to: folder.appendingPathComponent("a.pcd"))
        let model = EngineModel(physicalMemory: 16 << 30)
        defer { model.shutdown() }
        let watcher = FolderWatcher(model: model)
        defer { watcher.stop() }
        XCTAssertEqual(model.openFolder(path: folder.path), .Opened)
        XCTAssertTrue(spin { model.rows.count == 1 && model.snapshot.hasData })
        XCTAssertEqual(watcher.watchedPath, folder.path)

        try Data("not a cloud".utf8).write(to: folder.appendingPathComponent("run.log"))
        try LoadingUiTests.binaryPCD(count: 50).write(to: folder.appendingPathComponent("b.pcd"))
        XCTAssertTrue(spin(timeout: 10) { model.rows.count == 2 }, "FSEvents + 0.3 s of quiet + the ⌘R rules")
        XCTAssertEqual(String(model.snapshot.hud.displayedName), "a.pcd", "the selection stays")

        // Watching off: nothing refreshes by itself any more.
        model.folderWatching = false
        XCTAssertNil(watcher.watchedPath)
        try LoadingUiTests.binaryPCD(count: 50).write(to: folder.appendingPathComponent("c.pcd"))
        XCTAssertFalse(spin(timeout: 1.5) { model.rows.count == 3 })
        model.folderWatching = true
        XCTAssertEqual(watcher.watchedPath, folder.path)
    }

    func testManualReloadTracksSingleAndAddedFiles() throws {
        try checkFileRefresh(automatic: false)
    }

    func testFSEventsTrackSingleAndAddedFiles() throws {
        try checkFileRefresh(automatic: true)
    }

    private func checkFileRefresh(automatic: Bool) throws {
        let folder = try makeFolder()
        let single = folder.appendingPathComponent("single.pcd")
        let sibling = folder.appendingPathComponent("sibling.pcd")
        let added = try makeFolder().appendingPathComponent("added.pcd")
        try LoadingUiTests.binaryPCD(count: 10).write(to: single)
        try LoadingUiTests.binaryPCD(count: 20).write(to: sibling)
        try LoadingUiTests.binaryPCD(count: 30).write(to: added)
        let model = EngineModel(physicalMemory: 16 << 30)
        defer { model.shutdown() }
        model.folderWatching = automatic
        let watcher = FolderWatcher(model: model)
        defer { watcher.stop() }

        XCTAssertEqual(model.openFile(path: single.path), .Opened)
        XCTAssertTrue(spin { model.snapshot.hud.loadedPointCount == 10 })
        let active = model.snapshot.hud.displayed
        try LoadingUiTests.binaryPCD(count: 15).write(to: single, options: .atomic)
        if !automatic { model.perform(.ReloadFolder) }
        XCTAssertTrue(spin { model.snapshot.hud.loadedPointCount == 15 })
        XCTAssertEqual(model.rows.map(\.id), [active], "a single-file refresh must not import siblings")
        try FileManager.default.removeItem(at: single)
        if !automatic { model.perform(.ReloadFolder) }
        XCTAssertTrue(spin { model.rows.isEmpty && !model.snapshot.hasData })

        XCTAssertEqual(model.openFile(path: sibling.path), .Opened)
        XCTAssertTrue(spin { model.snapshot.hud.loadedPointCount == 20 })
        XCTAssertEqual(model.addFile(path: added.path, overlayInViewport: true), .Opened)
        XCTAssertTrue(spin { model.snapshot.perf.visibleLoadedPoints == 50 })
        let layer = try XCTUnwrap(model.rows.first { $0.groupName == "Added Files" })
        XCTAssertEqual(watcher.watchedPaths.count, automatic ? 2 : 0)
        try LoadingUiTests.binaryPCD(count: 40).write(to: added, options: .atomic)
        if !automatic { model.perform(.ReloadFolder) }
        XCTAssertTrue(spin {
            model.snapshot.perf.visibleLoadedPoints == 60 && model.rows.contains { $0.id == layer.id && $0.pointCount == 40 }
        })
        try FileManager.default.removeItem(at: added)
        if !automatic { model.perform(.ReloadFolder) }
        XCTAssertTrue(spin { model.rows.map(\.name) == ["sibling.pcd"] && model.snapshot.perf.visibleLoadedPoints == 20 })
    }

    func testFSEventsFollowARetargetedAddedSymlink() throws {
        let base = try makeFolder().appendingPathComponent("base.pcd")
        let link = try makeFolder().appendingPathComponent("result.pcd")
        let old = try makeFolder().appendingPathComponent("old.pcd")
        let next = try makeFolder().appendingPathComponent("next.pcd")
        try LoadingUiTests.binaryPCD(count: 10).write(to: base)
        try LoadingUiTests.binaryPCD(count: 20).write(to: old)
        try LoadingUiTests.binaryPCD(count: 30).write(to: next)
        try FileManager.default.createSymbolicLink(at: link, withDestinationURL: old)
        let model = EngineModel(physicalMemory: 16 << 30)
        defer { model.shutdown() }
        let watcher = FolderWatcher(model: model)
        defer { watcher.stop() }
        XCTAssertEqual(model.openFile(path: base.path), .Opened)
        XCTAssertTrue(spin { model.snapshot.hud.loadedPointCount == 10 })
        XCTAssertEqual(model.addFile(path: link.path, overlayInViewport: true), .Opened)
        XCTAssertTrue(spin { model.snapshot.perf.visibleLoadedPoints == 30 })
        let ids = model.rows.map(\.id)
        func watchedDirectories() -> Set<String> {
            Set(watcher.watchedPaths.map { URL(fileURLWithPath: $0).resolvingSymlinksInPath().path })
        }
        let fixed = [base, link].map { $0.deletingLastPathComponent().path }
        XCTAssertEqual(watchedDirectories(), Set(fixed + [old.deletingLastPathComponent().path]))
        try FileManager.default.removeItem(at: link)
        try FileManager.default.createSymbolicLink(at: link, withDestinationURL: next)
        XCTAssertTrue(spin { model.snapshot.perf.visibleLoadedPoints == 40 })
        XCTAssertEqual(watchedDirectories(), Set(fixed + [next.deletingLastPathComponent().path]))
        try LoadingUiTests.binaryPCD(count: 40).write(to: next, options: .atomic)
        XCTAssertTrue(spin { model.snapshot.perf.visibleLoadedPoints == 50 })
        XCTAssertEqual(model.rows.map(\.id), ids)
    }

    func testNewCloudsAppearWhileTheWriterIsStillRunning() throws {
        let folder = try makeFolder()
        let data = LoadingUiTests.binaryPCD(count: 20)
        try data.write(to: folder.appendingPathComponent("base.pcd"))
        let model = EngineModel(physicalMemory: 16 << 30)
        defer { model.shutdown() }
        let watcher = FolderWatcher(model: model)
        defer { watcher.stop() }
        XCTAssertEqual(model.openFolder(path: folder.path), .Opened)
        XCTAssertTrue(spin { model.snapshot.hasData && !model.snapshot.scanning })

        // The core's fake clock checks the precise 2 s ceiling. FSEvents batches
        // notifications, so here we check progress without a 0.3 s quiet period.
        let start = Date()
        var writes = 0
        while Date().timeIntervalSince(start) < 10 {
            writes += 1
            try data.write(to: folder.appendingPathComponent("output-\(writes).pcd"), options: .atomic)
            if spin(timeout: 0.1, until: { model.rows.count > 1 }) {
                print("FSEvents refreshed during continuous writes after \(Date().timeIntervalSince(start)) s, \(writes) files")
                XCTAssertTrue(spin(timeout: 10) { !model.snapshot.scanning && model.rows.count == writes + 1 },
                              "the list catches up with every file after the writer stops")
                return
            }
        }
        XCTFail("Continuous writes starved the folder refresh")
    }
}
