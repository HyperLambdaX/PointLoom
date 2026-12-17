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
        // Resolve /var -> /private/var: FSEvents reports real paths.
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
}
