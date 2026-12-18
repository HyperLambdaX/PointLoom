import AppKit
import PointLoomBridge
import SwiftUI
import XCTest

/// Overlay mode in the App (SPEC 8.8, 9.4): the rows' display toggles in a
/// real window, the Visible group, and what the HUD and the legend say.
/// Mouse events are posted in-process, so no accessibility permission is needed.
@MainActor
final class OverlayUiTests: XCTestCase {
    private var folders: [URL] = []
    private var windows: [NSWindow] = []

    override func setUp() {
        super.setUp()
        _ = NSApplication.shared
    }

    override func tearDown() {
        windows.forEach { $0.close() }
        windows.removeAll()
        folders.forEach { try? FileManager.default.removeItem(at: $0) }
        folders.removeAll()
        super.tearDown()
    }

    func testTheCheckboxShowsAndHidesACloudWithoutSelectingItsRow() throws {
        let model = try openFolder(["a.pcd": 3, "b.pcd": 5, "c.pcd": 7])
        defer { model.shutdown() }
        model.setOverlayMode(true)
        XCTAssertEqual(model.snapshot.mode, .Overlay)
        let (table, reselect) = try showSidebar(model)
        defer { reselect.uninstall() }
        XCTAssertTrue(spin { table.selectedRow == 0 })
        let a = model.rows[0].id
        let b = model.rows[1].id

        // b's checkbox: b is drawn too; a stays active and its row selected.
        // A click on the selected row's checkbox is not a click on the row (no reselect).
        XCTAssertFalse(reselect.isClickOnSelectedRow(mouseDown(on: try checkbox(row: 0, in: table))))
        click(try checkbox(row: 1, in: table))
        XCTAssertTrue(spin { model.rows[1].visible && model.snapshot.hud.requested == 0 && model.rows[1].state != .Loading })
        XCTAssertEqual(model.selectedFile, a)
        XCTAssertEqual(table.selectedRow, 0)
        XCTAssertTrue(model.snapshot.hud.alignmentNotVerified)
        XCTAssertEqual(model.snapshot.hud.visibleCount, 2)
        XCTAssertTrue(Formatting.hudLines(model.snapshot, compact: true).first?.hasPrefix("Active file 1 of 3 · ") == true)

        // The active row's checkbox hides it: b, the nearest visible one, becomes active.
        click(try checkbox(row: 0, in: table))
        XCTAssertTrue(spin { model.selectedFile == b && table.selectedRow == 1 })
        XCTAssertFalse(model.rows[0].visible)
        XCTAssertFalse(model.snapshot.hud.alignmentNotVerified)

        // The last one off: nothing is visible, nothing selected.
        click(try checkbox(row: 1, in: table))
        XCTAssertTrue(spin { model.selectedFile == 0 })
        XCTAssertEqual(model.snapshot.hud.status, .NoVisibleClouds)
        XCTAssertEqual(Formatting.hudLines(model.snapshot), ["No visible clouds"])
        XCTAssertEqual(model.snapshot.hud.visibleCount, 0)

        // Turned on with nothing visible, a cloud becomes the active one.
        click(try checkbox(row: 2, in: table))
        XCTAssertTrue(spin { model.selectedFile == model.rows[2].id && table.selectedRow == 2 })

        // Single mode has no checkboxes.
        model.setOverlayMode(false)
        XCTAssertTrue(spin { self.checkboxIfAny(row: 0, in: table) == nil })
    }

    func testARefusedCheckboxOrRowClickShowsWhatTheCoreKept() throws {
        // A memory budget (12 % of 48 MiB: a 4 MiB read chunk and a little more)
        // that holds a, but not a and b together: b is refused, not loaded as a
        // subset (SPEC 8.8).
        let model = try openFolder(["a.pcd": 3, "b.pcd": 200_000], physicalMemory: 48 << 20)
        defer { model.shutdown() }
        model.setOverlayMode(true)
        let (table, reselect) = try showSidebar(model)
        defer { reselect.uninstall() }
        XCTAssertTrue(spin { table.selectedRow == 0 })
        let a = model.rows[0].id

        // b's checkbox: refused, and it stays unchecked.
        click(try checkbox(row: 1, in: table))
        XCTAssertEqual(model.snapshot.hud.toast.kind, .NotEnoughMemory)
        XCTAssertFalse(model.rows[1].visible)
        XCTAssertEqual(try checkbox(row: 1, in: table).state, .off)
        XCTAssertEqual(try checkbox(row: 1, in: table).accessibilityValue() as? Int, 0)

        // A click on b's row: refused, and the list selects a again.
        table.selectRowIndexes(IndexSet(integer: 1), byExtendingSelection: false)
        XCTAssertTrue(spin { model.snapshot.hud.toast.kind == .NotEnoughMemory && table.selectedRow == 0 })
        XCTAssertEqual(model.selectedFile, a)
        _ = spin(timeout: 0.3) { false }  // and stays so
        XCTAssertEqual(table.selectedRow, 0)
        XCTAssertEqual(model.selectedFile, a)
        XCTAssertEqual(checkboxStates(table), ["a.pcd on", "b.pcd off"])
    }

    func testVisibleCloudsThatDoNotMatchTheSearchArePinnedUnderVisible() throws {
        let model = try openFolder(["a.pcd": 3, "b.pcd": 5, "c.pcd": 7])
        defer { model.shutdown() }
        model.setOverlayMode(true)
        let c = model.rows[2].id
        model.setVisible(c, true)
        XCTAssertTrue(spin { model.rows[2].visible })
        let (table, reselect) = try showSidebar(model)
        defer { reselect.uninstall() }
        // No group without pinned rows.
        XCTAssertTrue(spin { checkboxStates(table) == ["a.pcd on", "b.pcd off", "c.pcd on"] })
        XCTAssertEqual(table.numberOfRows, 3)

        model.setQuery("a")
        XCTAssertTrue(spin { model.rows.map(\.name) == ["c.pcd", "a.pcd"] })
        XCTAssertTrue(model.rows[0].pinned)
        XCTAssertFalse(model.rows[1].pinned)
        XCTAssertEqual(String(model.snapshot.hud.selectedName), "a.pcd")  // the active cloud stays
        // The "Visible" group's header is a row of its own, above c.
        XCTAssertTrue(spin { checkboxStates(table) == ["c.pcd on", "a.pcd on"] })
        XCTAssertGreaterThan(table.numberOfRows, model.rows.count)
        XCTAssertNil(checkboxIfAny(row: 0, in: table))
        // Its checkbox still turns it off; then it leaves the list.
        let pinnedRow = try XCTUnwrap((0..<table.numberOfRows).first {
            self.checkboxIfAny(row: $0, in: table)?.accessibilityLabel() == "c.pcd"
        })
        click(try checkbox(row: pinnedRow, in: table))
        XCTAssertTrue(spin { model.rows.map(\.name) == ["a.pcd"] })
        XCTAssertTrue(spin { checkboxStates(table) == ["a.pcd on"] && table.numberOfRows == 1 })
        XCTAssertEqual(model.selectedFile, model.rows[0].id)
    }

    func testNavigationAndFilteredSelectionFollowTheDisplayMode() throws {
        let model = try openFolder(["a.pcd": 3, "b.pcd": 5])
        defer { model.shutdown() }
        model.setOverlayMode(true)
        model.setVisible(model.rows[1].id, true)
        model.setQuery("zzz")
        XCTAssertTrue(model.menuState.hasFiles)
        model.setQuery("b.pcd")
        model.setOverlayMode(false)
        XCTAssertEqual(model.listState.filteredSelection, "a.pcd")
        XCTAssertEqual(model.rows.map(\.name), ["b.pcd"])
        model.setQuery("")
        XCTAssertNil(model.listState.filteredSelection)
        XCTAssertEqual(model.selectedFile, model.rows.first?.id)
    }

    func testTheByCloudLegendListsTheVisibleCloudsInOverlayModeOnly() throws {
        let model = try openFolder(["a.pcd": 3, "b.pcd": 5])
        defer { model.shutdown() }
        model.perform(.ColorByCloud)
        XCTAssertEqual(LegendView.Data(model.snapshot).mode, .ByCloud)
        XCTAssertTrue(LegendView.Data(model.snapshot).clouds.isEmpty)  // single mode: no legend
        model.setOverlayMode(true)
        model.setVisible(model.rows[1].id, true)
        XCTAssertTrue(spin { LegendView.Data(model.snapshot).clouds.count == 2 })
        let data = LegendView.Data(model.snapshot)
        XCTAssertEqual(data.clouds.map(\.name), ["a.pcd", "b.pcd"])
        XCTAssertEqual(data.clouds.map(\.active), [true, false])
        XCTAssertNotEqual(data.clouds[0].color, data.clouds[1].color)
        XCTAssertEqual(data.moreClouds, 0)

        // Drawn, it has room for the names.
        let host = NSHostingView(rootView: LegendView(legend: data))
        XCTAssertGreaterThan(host.fittingSize.height, 30)
        XCTAssertGreaterThan(host.fittingSize.width, 100)
        host.rootView = LegendView(legend: data, sidebarVisible: true)
        XCTAssertEqual(host.fittingSize, .zero)
    }

    func testOverlayModeHudLines() {
        var s = pointloom.UiSnapshot()
        s.mode = .Overlay
        s.workspaceKind = .Folder
        s.totalFiles = 3
        // The active cloud loads while others are drawn: no counts, no "showing".
        s.hasData = true
        s.hud.selected = 2
        s.hud.requested = 2
        s.hud.status = .Loading
        s.hud.alignmentNotVerified = true
        // The alignment warning has its own icon and label outside the status text.
        XCTAssertEqual(Formatting.hudLines(s), ["Loading…"])
        // Refused toggles and partial restores say why.
        XCTAssertEqual(Formatting.toast(.NotEnoughMemory, hud: s.hud), "Not enough memory · hide other clouds first")
        XCTAssertEqual(Formatting.toast(.CloudsHidden, hud: s.hud), "Not enough memory · some clouds were left hidden")
    }

    // MARK: - Helpers

    private func spin(timeout: TimeInterval = 20, until condition: () -> Bool) -> Bool {
        let deadline = Date().addingTimeInterval(timeout)
        while !condition() && Date() < deadline {
            RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.01))
        }
        return condition()
    }

    /// Opens a new folder with binary PCD files of the given point counts.
    private func openFolder(_ files: [String: Int], physicalMemory: UInt64 = 16 << 30) throws -> EngineModel {
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("pointloom-overlay-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        folders.append(folder)
        for (name, count) in files { try binaryPCD(count: count).write(to: folder.appendingPathComponent(name)) }
        let model = EngineModel(physicalMemory: physicalMemory)
        model.setViewport(widthPx: 1200, heightPx: 800, backingScale: 2)
        XCTAssertEqual(model.openFolder(path: folder.path), .Opened)
        XCTAssertTrue(spin {
            !model.snapshot.scanning && model.snapshot.hasData && model.snapshot.hud.status == .Idle
                && model.snapshot.hud.requested == 0 && model.rows.count == files.count
        })
        return model
    }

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

    private func showSidebar(_ model: EngineModel) throws -> (NSTableView, ReselectMonitor) {
        let reselect = ReselectMonitor(model: model)
        reselect.install()
        let window = NSWindow(contentRect: NSRect(x: 120, y: 120, width: 300, height: 420),
                              styleMask: [.titled], backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        window.contentView = NSHostingView(
            rootView: SidebarView(model: model, reselect: reselect, searchFocus: SearchFocus()))
        window.orderFrontRegardless()
        windows.append(window)
        XCTAssertTrue(spin { reselect.table != nil && (reselect.table?.numberOfRows ?? 0) >= model.rows.count })
        return (try XCTUnwrap(reselect.table), reselect)
    }

    private static func descendants(of view: NSView?) -> [NSView] {
        guard let view else { return [] }
        return [view] + view.subviews.flatMap { descendants(of: $0) }
    }

    /// The display toggle of a table row (overlay mode).
    private func checkbox(row: Int, in table: NSTableView) throws -> NSButton {
        try XCTUnwrap(checkboxIfAny(row: row, in: table))
    }

    /// "name on" / "name off" for each row's checkbox, top to bottom: what the table shows.
    private func checkboxStates(_ table: NSTableView) -> [String] {
        (0..<table.numberOfRows).compactMap { row in
            checkboxIfAny(row: row, in: table).map { "\($0.accessibilityLabel() ?? "") \($0.state == .on ? "on" : "off")" }
        }
    }

    private func checkboxIfAny(row: Int, in table: NSTableView) -> NSButton? {
        guard let rowView = table.rowView(atRow: row, makeIfNecessary: false) else { return nil }
        return Self.descendants(of: rowView).compactMap { $0 as? VisibilityToggle.CheckboxButton }.first
    }

    /// Presses a row's checkbox. (The test window never becomes key, and a button
    /// in it does not track a posted click; the hosted OverlayFlowTests
    /// clicks the checkboxes with the mouse in the App's window.)
    private func click(_ button: NSButton) {
        button.performClick(nil)
    }

    private func mouseDown(on view: NSView) -> NSEvent {
        let point = view.convert(NSPoint(x: view.bounds.midX, y: view.bounds.midY), to: nil)
        return NSEvent.mouseEvent(with: .leftMouseDown, location: point, modifierFlags: [],
                                  timestamp: ProcessInfo.processInfo.systemUptime,
                                  windowNumber: view.window?.windowNumber ?? 0, context: nil, eventNumber: 0,
                                  clickCount: 1, pressure: 1)!
    }
}
