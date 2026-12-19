import AppKit
import PointLoomBridge
import SwiftUI
import XCTest

/// The file list in a real window (SPEC 8.3): a click on the row that is
/// already selected selects its file again. SwiftUI's List does not report
/// that click; ReselectMonitor does. Mouse events are posted in-process, so no
/// accessibility permission is needed.
@MainActor
final class SidebarTests: XCTestCase {
    private var folders: [URL] = []
    private var windows: [NSWindow] = []

    override func setUp() {
        super.setUp()
        _ = NSApplication.shared  // windows and event dispatch need the shared application
    }

    override func tearDown() {
        windows.forEach { $0.close() }
        windows.removeAll()
        folders.forEach { try? FileManager.default.removeItem(at: $0) }
        folders.removeAll()
        super.tearDown()
    }

    func testCollapsingOneSourceKeepsOtherSourcesAndSelectionOnRefresh() throws {
        let raw = try makeFolder(), results = try makeFolder()
        let added = try makeFolder().appendingPathComponent("extra.pcd")
        try binaryPCD(count: 3).write(to: raw.appendingPathComponent("scan.pcd"))
        try binaryPCD(count: 5).write(to: results.appendingPathComponent("scan.pcd"))
        try binaryPCD(count: 7).write(to: added)
        let model = openFolder(raw)
        defer { model.shutdown() }
        let first = model.selectedFile
        let sidebar = try showSidebar(model)
        defer { sidebar.reselect.uninstall() }
        XCTAssertEqual(model.addFolder(path: results.path, overlayInViewport: false), .Opened)
        XCTAssertEqual(model.addFile(path: added.path, overlayInViewport: false), .Opened)
        // Three expanded groups, one file each, including two with the same name.
        guard spin(timeout: 5, until: { sidebar.reselect.table?.numberOfRows == 6 }) else {
            return XCTFail("Expected three expanded groups, got \(sidebar.reselect.table?.numberOfRows ?? -1) rows")
        }
        let outline = try XCTUnwrap(sidebar.reselect.table as? NSOutlineView)
        let group = try XCTUnwrap(outline.item(atRow: 2))
        XCTAssertTrue(outline.isItemExpanded(group))
        outline.collapseItem(group)
        XCTAssertTrue(spin(timeout: 5) { outline.numberOfRows == 5 })
        try binaryPCD(count: 4).write(to: raw.appendingPathComponent("second.pcd"))
        model.perform(.ReloadFolder)
        XCTAssertTrue(spin(timeout: 5) {
            !model.snapshot.scanning && model.rows.count == 4 && outline.numberOfRows == 6
        })
        let moved = try XCTUnwrap(outline.item(atRow: 3))
        XCTAssertFalse(outline.isItemExpanded(moved))
        outline.expandItem(moved)
        XCTAssertTrue(spin(timeout: 5) { outline.numberOfRows == 7 })
        XCTAssertEqual(model.selectedFile, first)
        XCTAssertEqual(model.snapshot.hud.displayed, first)
        XCTAssertEqual(model.rows.filter { $0.groupName == "Added Files" }.map(\.fullPath), [added.path])
    }

    func testClickOnTheSelectedRowReloadsAFileChangedOnDisk() throws {
        let folder = try makeFolder()
        try binaryPCD(count: 3).write(to: folder.appendingPathComponent("a.pcd"))
        try binaryPCD(count: 5).write(to: folder.appendingPathComponent("b.pcd"))
        let model = openFolder(folder)
        defer { model.shutdown() }
        let sidebar = try showSidebar(model)
        defer { sidebar.reselect.uninstall() }
        let table = sidebar.table
        XCTAssertTrue(spin { table.selectedRow == 0 })
        XCTAssertEqual(model.snapshot.hud.loadedPointCount, 3)

        // Rewritten by another program; then its row, already selected, is clicked.
        try binaryPCD(count: 7).write(to: folder.appendingPathComponent("a.pcd"))
        click(row: 0, in: table)
        XCTAssertTrue(spin { model.snapshot.hud.loadedPointCount == 7 && model.snapshot.hud.status == .Idle })
        XCTAssertEqual(model.snapshot.hud.toast.kind, .FileReloaded)
        XCTAssertEqual(String(model.snapshot.hud.displayedName), "a.pcd")
    }

    func testClickOnTheSelectedRowRetriesAFailedFileOnceItIsFixed() throws {
        let folder = try makeFolder()
        try binaryPCD(count: 3).write(to: folder.appendingPathComponent("a.pcd"))
        let broken = folder.appendingPathComponent("b_broken.pcd")
        try binaryPCD(count: 50).dropLast(7).write(to: broken)  // truncated
        let model = openFolder(folder)
        defer { model.shutdown() }
        let brokenId = try XCTUnwrap(model.rows.first { $0.name == "b_broken.pcd" }?.id)
        model.selectFile(brokenId, fitActive: false)
        XCTAssertTrue(spin { model.snapshot.hud.status == .Failed })
        let sidebar = try showSidebar(model)
        defer { sidebar.reselect.uninstall() }
        let table = sidebar.table
        XCTAssertTrue(spin { table.selectedRow == 1 })

        // Unchanged: the same error again, and the old cloud stays.
        click(row: 1, in: table)
        XCTAssertTrue(spin { model.snapshot.hud.status == .Failed && model.snapshot.hud.requested == 0 })
        XCTAssertEqual(model.snapshot.hud.failure, .Truncated)
        XCTAssertEqual(String(model.snapshot.hud.displayedName), "a.pcd")

        // Fixed on disk: the next click on the same row loads it.
        try binaryPCD(count: 50).write(to: broken)
        click(row: 1, in: table)
        XCTAssertTrue(spin { model.snapshot.hud.displayed == brokenId && model.snapshot.hud.status == .Idle })
        XCTAssertEqual(model.snapshot.hud.loadedPointCount, 50)
    }

    func testOnlyAPlainSingleClickOnTheSelectedRowSelectsAgain() throws {
        let folder = try makeFolder()
        try binaryPCD(count: 3).write(to: folder.appendingPathComponent("a.pcd"))
        try binaryPCD(count: 5).write(to: folder.appendingPathComponent("b.pcd"))
        let model = openFolder(folder)
        defer { model.shutdown() }
        let sidebar = try showSidebar(model)
        defer { sidebar.reselect.uninstall() }
        let table = sidebar.table
        XCTAssertTrue(spin { table.selectedRow == 0 })

        XCTAssertTrue(sidebar.reselect.isClickOnSelectedRow(mouseEvent(.leftMouseDown, row: 0, in: table)))
        // Another row is a selection change, which the List reports itself.
        XCTAssertFalse(sidebar.reselect.isClickOnSelectedRow(mouseEvent(.leftMouseDown, row: 1, in: table)))
        // The second click of a double-click is the list's primary action (Fit Active).
        XCTAssertFalse(sidebar.reselect.isClickOnSelectedRow(mouseEvent(.leftMouseDown, row: 0, in: table, clickCount: 2)))
        XCTAssertFalse(sidebar.reselect.isClickOnSelectedRow(mouseEvent(.leftMouseDown, row: 0, in: table, modifiers: .command)))
        XCTAssertFalse(sidebar.reselect.isClickOnSelectedRow(mouseEvent(.leftMouseDown, row: 0, in: table, modifiers: .shift)))
        XCTAssertFalse(sidebar.reselect.isClickOnSelectedRow(mouseEvent(.rightMouseDown, row: 0, in: table)))
    }

    func testFindFocusesTheSearchFieldAtOnceAndItsKeysMoveToTheList() throws {
        let folder = try makeFolder()
        try binaryPCD(count: 3).write(to: folder.appendingPathComponent("b.pcd"))
        try binaryPCD(count: 5).write(to: folder.appendingPathComponent("fr_a.pcd"))
        let model = openFolder(folder)
        defer { model.shutdown() }
        let sidebar = try showSidebar(model)
        defer { sidebar.reselect.uninstall() }
        let window = sidebar.window
        let field = try XCTUnwrap(sidebar.searchField)

        // ⌘F's menu action: the field is being edited as soon as focus() returns,
        // before any further event (SPEC 9.4).
        XCTAssertTrue(window.makeFirstResponder(sidebar.table))
        XCTAssertTrue(sidebar.searchFocus.focus())
        XCTAssertTrue(window.firstResponder is NSText)
        type("fr", in: window)
        XCTAssertEqual(field.stringValue, "fr")
        XCTAssertTrue(spin { model.rows.map(\.name) == ["fr_a.pcd"] })

        // ↓ moves the focus to the list and keeps the search.
        press(keyCode: 125, characters: "\u{F701}", modifiers: [.numericPad, .function], in: window)
        XCTAssertTrue(spin { window.firstResponder === sidebar.table })
        XCTAssertEqual(field.stringValue, "fr")

        // So does Return.
        XCTAssertTrue(sidebar.searchFocus.focus())
        press(keyCode: 36, characters: "\r", in: window)
        XCTAssertTrue(spin { window.firstResponder === sidebar.table })

        // Esc clears the search and moves the focus to the list.
        XCTAssertTrue(sidebar.searchFocus.focus())
        press(keyCode: 53, characters: "\u{1b}", in: window)
        XCTAssertTrue(spin { window.firstResponder === sidebar.table && model.rows.count == 2 })
        XCTAssertEqual(field.stringValue, "")

        // The clear button empties the search as well.
        XCTAssertTrue(sidebar.searchFocus.focus())
        type("fr", in: window)
        XCTAssertTrue(spin { model.rows.count == 1 })
        (field.cell as? NSSearchFieldCell)?.cancelButtonCell?.performClick(field)
        XCTAssertTrue(spin { model.rows.count == 2 })
        XCTAssertEqual(field.stringValue, "")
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
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("pointloom-sidebar-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        folders.append(folder)
        return folder
    }

    /// A binary PCD with `count` x y z points.
    private func binaryPCD(count: Int) -> Data {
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
            for value in [Float(i), Float(i % 3), 0.5] {
                withUnsafeBytes(of: value.bitPattern.littleEndian) { data.append(contentsOf: $0) }
            }
        }
        return data
    }

    /// Opens `folder` and waits until its first file is on screen.
    private func openFolder(_ folder: URL) -> EngineModel {
        let model = EngineModel(physicalMemory: 16 << 30)
        model.setViewport(widthPx: 1200, heightPx: 800, backingScale: 2)
        XCTAssertEqual(model.openFolder(path: folder.path), .Opened)
        XCTAssertTrue(spin {
            !model.snapshot.scanning && model.snapshot.hasData && model.snapshot.hud.status == .Idle
                && model.snapshot.hud.requested == 0
        })
        return model
    }

    @MainActor
    private struct Sidebar {
        let reselect: ReselectMonitor
        let searchFocus: SearchFocus
        let window: NSWindow
        let table: NSTableView

        var searchField: NSSearchField? {
            func find(_ view: NSView) -> NSSearchField? {
                if let field = view as? NSSearchField { return field }
                return view.subviews.lazy.compactMap(find).first
            }
            return window.contentView.flatMap(find)
        }
    }

    /// Shows the sidebar in a window and waits until its list is populated.
    private func showSidebar(_ model: EngineModel) throws -> Sidebar {
        let reselect = ReselectMonitor(model: model)
        reselect.install()
        let searchFocus = SearchFocus()
        let window = NSWindow(contentRect: NSRect(x: 120, y: 120, width: 300, height: 420),
                              styleMask: [.titled], backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        window.contentView = NSHostingView(
            rootView: SidebarView(model: model, reselect: reselect, searchFocus: searchFocus))
        window.orderFrontRegardless()
        windows.append(window)
        XCTAssertTrue(spin { reselect.table != nil && reselect.table?.numberOfRows == model.rows.count })
        return Sidebar(reselect: reselect, searchFocus: searchFocus, window: window,
                       table: try XCTUnwrap(reselect.table))
    }

    private func press(keyCode: UInt16, characters: String, modifiers: NSEvent.ModifierFlags = [],
                       in window: NSWindow) {
        for type in [NSEvent.EventType.keyDown, .keyUp] {
            let event = NSEvent.keyEvent(with: type, location: .zero, modifierFlags: modifiers,
                                         timestamp: ProcessInfo.processInfo.systemUptime,
                                         windowNumber: window.windowNumber, context: nil, characters: characters,
                                         charactersIgnoringModifiers: characters, isARepeat: false, keyCode: keyCode)!
            window.sendEvent(event)
        }
    }

    /// Types letters into whatever has the focus in `window`.
    private func type(_ text: String, in window: NSWindow) {
        for character in text {
            press(keyCode: 0, characters: String(character), in: window)
        }
    }

    private func mouseEvent(_ type: NSEvent.EventType, row: Int, in table: NSTableView, clickCount: Int = 1,
                            modifiers: NSEvent.ModifierFlags = []) -> NSEvent {
        let rect = table.rect(ofRow: row)
        let point = table.convert(NSPoint(x: rect.midX, y: rect.midY), to: nil)
        let down = type == .leftMouseDown || type == .rightMouseDown
        return NSEvent.mouseEvent(with: type, location: point, modifierFlags: modifiers,
                                  timestamp: ProcessInfo.processInfo.systemUptime,
                                  windowNumber: table.window?.windowNumber ?? 0, context: nil, eventNumber: 0,
                                  clickCount: clickCount, pressure: down ? 1 : 0)!
    }

    /// Clicks a row the way AppKit delivers it: through NSApp (where the local
    /// monitors run), with the mouse-up already queued for the list's tracking.
    private func click(row: Int, in table: NSTableView) {
        NSApp.postEvent(mouseEvent(.leftMouseUp, row: row, in: table), atStart: false)
        NSApp.sendEvent(mouseEvent(.leftMouseDown, row: row, in: table))
        while let event = NSApp.nextEvent(matching: .any, until: Date(), inMode: .default, dequeue: true) {
            NSApp.sendEvent(event)
        }
    }
}
