import AppKit
import PointloomBridge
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

    func testClickOnTheSelectedRowReloadsAFileChangedOnDisk() throws {
        let folder = try makeFolder()
        try binaryPCD(count: 3).write(to: folder.appendingPathComponent("a.pcd"))
        try binaryPCD(count: 5).write(to: folder.appendingPathComponent("b.pcd"))
        let model = openFolder(folder)
        defer { model.shutdown() }
        let (reselect, table) = try showSidebar(model)
        defer { reselect.uninstall() }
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
        let (reselect, table) = try showSidebar(model)
        defer { reselect.uninstall() }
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
        let (reselect, table) = try showSidebar(model)
        defer { reselect.uninstall() }
        XCTAssertTrue(spin { table.selectedRow == 0 })

        XCTAssertTrue(reselect.isClickOnSelectedRow(mouseEvent(.leftMouseDown, row: 0, in: table)))
        // Another row is a selection change, which the List reports itself.
        XCTAssertFalse(reselect.isClickOnSelectedRow(mouseEvent(.leftMouseDown, row: 1, in: table)))
        // The second click of a double-click is the list's primary action (Fit Active).
        XCTAssertFalse(reselect.isClickOnSelectedRow(mouseEvent(.leftMouseDown, row: 0, in: table, clickCount: 2)))
        XCTAssertFalse(reselect.isClickOnSelectedRow(mouseEvent(.leftMouseDown, row: 0, in: table, modifiers: .command)))
        XCTAssertFalse(reselect.isClickOnSelectedRow(mouseEvent(.leftMouseDown, row: 0, in: table, modifiers: .shift)))
        XCTAssertFalse(reselect.isClickOnSelectedRow(mouseEvent(.rightMouseDown, row: 0, in: table)))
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

    /// Shows the sidebar in a window and waits until its list is populated.
    private func showSidebar(_ model: EngineModel) throws -> (ReselectMonitor, NSTableView) {
        let reselect = ReselectMonitor(model: model)
        reselect.install()
        let window = NSWindow(contentRect: NSRect(x: 120, y: 120, width: 300, height: 420),
                              styleMask: [.titled], backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        window.contentView = NSHostingView(rootView: SidebarView(model: model, reselect: reselect))
        window.orderFrontRegardless()
        windows.append(window)
        XCTAssertTrue(spin { reselect.table != nil && reselect.table?.numberOfRows == model.rows.count })
        return (reselect, try XCTUnwrap(reselect.table))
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
