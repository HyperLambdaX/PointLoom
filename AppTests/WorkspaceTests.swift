import AppKit
import Foundation
import PointLoomBridge
import XCTest

/// App-side M2 checks: opening a folder through the bridge, keys and focus,
/// the extension-based open rules and the bookmark-based Open Recent store.
@MainActor
final class WorkspaceTests: XCTestCase {
    private var folders: [URL] = []

    override func tearDown() {
        folders.forEach { try? FileManager.default.removeItem(at: $0) }
        folders.removeAll()
        super.tearDown()
    }

    private func spin(until condition: () -> Bool, timeout: TimeInterval = 20) -> Bool {
        let deadline = Date().addingTimeInterval(timeout)
        while !condition() && Date() < deadline {
            RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.01))
        }
        return condition()
    }

    private func asciiPCD(points: [(Double, Double, Double)]) -> String {
        var text = "VERSION 0.7\nFIELDS x y z\nSIZE 4 4 4\nTYPE F F F\nCOUNT 1 1 1\n"
        text += "WIDTH \(points.count)\nHEIGHT 1\nPOINTS \(points.count)\nDATA ascii\n"
        for p in points { text += "\(p.0) \(p.1) \(p.2)\n" }
        return text
    }

    private func makeFolder(files: [String: Int]) throws -> URL {
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("pointloom-app-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        folders.append(folder)
        for (name, count) in files {
            let points = (0..<count).map { (Double($0), Double($0 % 3), 0.5) }
            try asciiPCD(points: points).write(to: folder.appendingPathComponent(name), atomically: true, encoding: .utf8)
        }
        return folder
    }

    func testOpeningAFolderListsItsFilesAndShowsTheFirst() throws {
        let folder = try makeFolder(files: ["a.pcd": 3, "b.PCD": 5, "notes.txt": 0])
        let model = EngineModel(physicalMemory: 16 << 30)
        model.setViewport(widthPx: 1200, heightPx: 800, backingScale: 2)
        XCTAssertEqual(model.openFolder(path: folder.path), .Opened)
        XCTAssertTrue(spin { model.snapshot.hasData && model.rows.count == 2 && !model.snapshot.scanning })
        XCTAssertEqual(model.rows.map(\.name), ["a.pcd", "b.PCD"])
        XCTAssertEqual(String(model.snapshot.hud.displayedName), "a.pcd")
        XCTAssertEqual(model.snapshot.hud.loadedPointCount, 3)
        XCTAssertEqual(String(model.snapshot.workspaceName), folder.lastPathComponent)

        // Keys go to the core unless a text field has focus.
        var down = pointloom.KeyEvent()
        down.key = .Down
        XCTAssertFalse(model.handleKey(down, focus: .TextField))
        XCTAssertTrue(model.handleKey(down, focus: .List))
        XCTAssertTrue(spin { String(model.snapshot.hud.displayedName) == "b.PCD" })
        XCTAssertEqual(model.snapshot.hud.loadedPointCount, 5)

        model.setQuery("a.p")
        XCTAssertEqual(model.rows.map(\.name), ["a.pcd"])
        XCTAssertEqual(model.rows.first?.matches, [0..<3])
        XCTAssertEqual(model.openFolder(path: folder.appendingPathComponent("missing").path), .NotFound)
        XCTAssertEqual(model.searchText, "a.p")
        XCTAssertEqual(model.openFolder(path: folder.path), .Opened)
        XCTAssertEqual(model.searchText, "")
        XCTAssertTrue(spin { model.rows.count == 2 })
        model.shutdown()
    }

    func testOpenResultsReachSwift() throws {
        let folder = try makeFolder(files: ["a.pcd": 2])
        let model = EngineModel(physicalMemory: 16 << 30)
        XCTAssertEqual(model.openFolder(path: folder.appendingPathComponent("missing").path), .NotFound)
        XCTAssertEqual(model.openFolder(path: folder.appendingPathComponent("a.pcd").path), .NotAFolder)
        XCTAssertEqual(model.openFile(path: folder.path), .NotAFile)
        XCTAssertEqual(model.openFile(path: folder.appendingPathComponent("a.pcd").path), .Opened)
        XCTAssertTrue(spin { model.snapshot.hasData })
        XCTAssertTrue(model.snapshot.canBrowseEnclosingFolder)
        model.shutdown()
    }

    func testKeyTranslation() {
        typealias K = KeyTranslation.KeyCode
        XCTAssertEqual(KeyTranslation.key(keyCode: K.downArrow, charactersIgnoringModifiers: nil), .Down)
        XCTAssertEqual(KeyTranslation.key(keyCode: K.upArrow, charactersIgnoringModifiers: nil), .Up)
        XCTAssertEqual(KeyTranslation.key(keyCode: K.escape, charactersIgnoringModifiers: "\u{1b}"), .Escape)
        XCTAssertEqual(KeyTranslation.key(keyCode: K.keypadPlus, charactersIgnoringModifiers: "+"), .Plus)
        XCTAssertEqual(KeyTranslation.key(keyCode: 0, charactersIgnoringModifiers: "F"), .F)
        XCTAssertEqual(KeyTranslation.key(keyCode: 0, charactersIgnoringModifiers: "="), .Plus)
        XCTAssertEqual(KeyTranslation.key(keyCode: 0, charactersIgnoringModifiers: "+"), .Plus)
        XCTAssertEqual(KeyTranslation.key(keyCode: 0, charactersIgnoringModifiers: "-"), .Minus)
        XCTAssertEqual(KeyTranslation.key(keyCode: 0, charactersIgnoringModifiers: "3"), .Digit3)
        XCTAssertNil(KeyTranslation.key(keyCode: 0, charactersIgnoringModifiers: "q"))
        XCTAssertNil(KeyTranslation.key(keyCode: 0, charactersIgnoringModifiers: "!"))
        // ADR-017: Command + letter belongs to the menus, Control to the system.
        XCTAssertFalse(KeyTranslation.shouldRoute(.R, flags: .command))
        XCTAssertFalse(KeyTranslation.shouldRoute(.F, flags: .command))
        XCTAssertTrue(KeyTranslation.shouldRoute(.Down, flags: .command))
        XCTAssertTrue(KeyTranslation.shouldRoute(.Up, flags: [.command, .shift]))
        XCTAssertFalse(KeyTranslation.shouldRoute(.Down, flags: .control))
        XCTAssertTrue(KeyTranslation.shouldRoute(.F, flags: .option))
        XCTAssertEqual(KeyTranslation.modifiers([.command, .shift]),
                       pointloom.Modifier.Primary.rawValue | pointloom.Modifier.Shift.rawValue)
    }

    func testOpenTargetsUseTheFileExtension() throws {
        let folder = try makeFolder(files: ["UPPER.PCD": 1, "x.pcd": 1, "scan.Las": 1, "tile.laz": 1])
        let text = folder.appendingPathComponent("x.txt")
        try "x".write(to: text, atomically: true, encoding: .utf8)
        XCTAssertEqual(OpenTargets.target(for: folder), .folder(folder))
        XCTAssertEqual(OpenTargets.target(for: folder.appendingPathComponent("UPPER.PCD")),
                       .file(folder.appendingPathComponent("UPPER.PCD")))
        XCTAssertNil(OpenTargets.target(for: text))
        XCTAssertNil(OpenTargets.target(for: folder.appendingPathComponent("missing.pcd")))
        XCTAssertTrue(OpenTargets.isDisplayable(URL(fileURLWithPath: "/a/b.Pcd")))
        XCTAssertFalse(OpenTargets.isDisplayable(URL(fileURLWithPath: "/a/b.pcd.gz")))
        XCTAssertTrue(OpenTargets.isDisplayable(URL(fileURLWithPath: "/a/b.LAS")))
        XCTAssertFalse(OpenTargets.isDisplayable(URL(fileURLWithPath: "/a/b.laz")))
        XCTAssertTrue(OpenTargets.isPointCloud(URL(fileURLWithPath: "/a/b.laz")))
        XCTAssertTrue(OpenTargets.enabledInOpenFilePanel(folder.appendingPathComponent("UPPER.PCD")))
        XCTAssertTrue(OpenTargets.enabledInOpenFilePanel(folder))
        XCTAssertFalse(OpenTargets.enabledInOpenFilePanel(text))
        // .las opens everywhere; .laz only when dropped or recent (it then says it isn't supported).
        XCTAssertTrue(OpenTargets.enabledInOpenFilePanel(folder.appendingPathComponent("scan.Las")))
        XCTAssertFalse(OpenTargets.enabledInOpenFilePanel(folder.appendingPathComponent("tile.laz")))
        XCTAssertEqual(OpenTargets.target(for: folder.appendingPathComponent("tile.laz")),
                       .file(folder.appendingPathComponent("tile.laz")))
    }

    func testRecentItemsKeepBookmarksNotPaths() throws {
        let suite = "PointLoomTests.\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }
        let folder = try makeFolder(files: ["a.pcd": 1])
        let file = folder.appendingPathComponent("a.pcd")

        let recents = RecentItems(defaults: defaults)
        recents.add(folder, isFolder: true)
        recents.add(file, isFolder: false)
        recents.add(folder, isFolder: true)  // moves to the top instead of repeating
        XCTAssertEqual(recents.items.map(\.displayName), [folder.lastPathComponent, "a.pcd"])
        XCTAssertEqual(recents.resolve(recents.items[1])?.standardizedFileURL.path, file.standardizedFileURL.path)

        // Stored as bookmarks; reloaded from the defaults.
        let reloaded = RecentItems(defaults: defaults)
        XCTAssertEqual(reloaded.items.count, 2)
        let stored = try XCTUnwrap(defaults.array(forKey: "PointLoomRecentItems") as? [[String: Any]])
        XCTAssertNotNil(stored.first?["bookmark"] as? Data)
        XCTAssertNil(stored.first?["path"])

        for i in 0..<12 {
            let extra = folder.appendingPathComponent("f\(i).pcd")
            try "x".write(to: extra, atomically: true, encoding: .utf8)
            reloaded.add(extra, isFolder: false)
        }
        XCTAssertEqual(reloaded.items.count, RecentItems.limit)
        reloaded.clear()
        XCTAssertTrue(reloaded.items.isEmpty)
    }

    @MainActor
    func testDropZonesAppendAndOverlayWithoutClearingWorkspace() throws {
        let fm = FileManager.default
        let base = fm.temporaryDirectory.appendingPathComponent("pl-drop-zones-\(UUID().uuidString)")
        let rawDir = base.appendingPathComponent("Raw")
        let resDir = base.appendingPathComponent("Results")
        try fm.createDirectory(at: rawDir, withIntermediateDirectories: true)
        try fm.createDirectory(at: resDir, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: base) }

        let pcd = """
        # .PCD v0.7
        VERSION 0.7
        FIELDS x y z
        SIZE 4 4 4
        TYPE F F F
        COUNT 1 1 1
        WIDTH 3
        HEIGHT 1
        VIEWPOINT 0 0 0 1 0 0 0
        POINTS 3
        DATA ascii
        0 0 0
        1 0 0
        0 1 0
        """
        let raw1 = rawDir.appendingPathComponent("001.pcd")
        let wire = resDir.appendingPathComponent("001_wire.pcd")
        let pylon = resDir.appendingPathComponent("001_pylon.pcd")
        try pcd.write(to: raw1, atomically: true, encoding: .utf8)
        try pcd.write(to: wire, atomically: true, encoding: .utf8)
        try pcd.write(to: pylon, atomically: true, encoding: .utf8)

        let model = EngineModel()
        defer { model.shutdown() }
        let suite = "PointLoomTests.\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }
        let opener = WorkspaceOpener(model: model, recents: RecentItems(defaults: defaults))

        XCTAssertTrue(opener.handleDrop([rawDir], zone: .emptyHome))
        XCTAssertTrue(spin { !model.snapshot.scanning && model.snapshot.hasData })
        XCTAssertEqual(model.listState.totalFiles, 1)
        XCTAssertFalse(model.listState.overlay)

        // Sidebar addFile appends without entering Overlay.
        XCTAssertTrue(opener.handleDrop([wire], zone: .sidebar))
        XCTAssertEqual(model.listState.totalFiles, 2)
        XCTAssertFalse(model.listState.overlay)

        // Viewport addFile appends and enters Overlay without clearing existing files.
        XCTAssertTrue(opener.handleDrop([pylon], zone: .viewport))
        XCTAssertEqual(model.listState.totalFiles, 3)
        XCTAssertTrue(model.listState.overlay)
        XCTAssertEqual(Set(model.rows.map(\.fullPath)), Set([raw1.path, wire.path, pylon.path]))

        // Individual references watch their parent once, even before adding it as a folder.
        XCTAssertEqual(Set(model.watchedFolders), Set([rawDir.path, resDir.path]))
        XCTAssertEqual(model.watchedFolders.count, 2)
        XCTAssertTrue(opener.handleDrop([resDir], zone: .sidebar))
        XCTAssertEqual(model.watchedFolders.count, 2)
        XCTAssertTrue(spin { !model.snapshot.scanning && model.snapshot.perf.visibleLoadedPoints == 6 })
        let added = model.rows.filter { $0.groupName == "Added Files" }
        XCTAssertEqual(added.count, 2)
        let extra = rawDir.appendingPathComponent("002.pcd")
        try pcd.write(to: extra, atomically: true, encoding: .utf8)
        model.perform(.ReloadFolder)
        XCTAssertTrue(spin { !model.snapshot.scanning && model.rows.count == 4 })
        let refreshed = model.rows.filter { $0.groupName == "Added Files" }
        XCTAssertEqual(refreshed.map(\.id), added.map(\.id))
        XCTAssertEqual(refreshed.map(\.visible), added.map(\.visible))
        XCTAssertEqual(model.snapshot.perf.visibleLoadedPoints, 6)
    }
}
