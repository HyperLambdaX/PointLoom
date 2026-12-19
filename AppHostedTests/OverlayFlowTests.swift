import AppKit
import PointLoomBridge
import XCTest

@testable import PointLoom

/// The typical overlay flow of SPEC 8.8 through the real App: O, the checkboxes and
/// the rows of the real sidebar, F, the search, ↓ and ⇧F, through the
/// KeyboardRouter and the engine. Switching the active cloud keeps the view.
@MainActor
final class OverlayFlowTests: XCTestCase {
    private var folder: URL?

    override func tearDown() {
        if let folder { try? FileManager.default.removeItem(at: folder) }
        super.tearDown()
    }

    func testTheTypicalOverlayFlow() throws {
        let model = try XCTUnwrap(AppDelegate.model)
        guard model.hasMetal else { throw XCTSkip("no Metal device") }
        let window = try XCTUnwrap(wait { NSApp.windows.first { $0.isVisible && Self.metalView(in: $0) != nil } })
        let view = try XCTUnwrap(Self.metalView(in: window))
        let table = try XCTUnwrap(wait { Self.descendants(of: window.contentView).compactMap { $0 as? NSTableView }.first })

        // "a_wire" (a line) over "b_raw" (the scan around it), "c_tower" and
        // "f_far" elsewhere ("f_far" is what the list's type-select would pick for F).
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("pointloom-overlay-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        self.folder = folder
        let base = (x: 500_000.0, y: 3_500_000.0)
        try Self.gridPCD(x: base.x + 20, y: base.y, columns: 40, rows: 1, z: 30).write(to: folder.appendingPathComponent("a_wire.pcd"))
        try Self.gridPCD(x: base.x, y: base.y, columns: 80, rows: 40, z: 0).write(to: folder.appendingPathComponent("b_raw.pcd"))
        try Self.gridPCD(x: base.x + 5000, y: base.y, columns: 10, rows: 10, z: 0).write(to: folder.appendingPathComponent("c_tower.pcd"))
        try Self.gridPCD(x: base.x + 9000, y: base.y, columns: 10, rows: 10, z: 0).write(to: folder.appendingPathComponent("f_far.pcd"))
        let opened: pointloom.OpenResult = .Opened
        XCTAssertEqual(model.openFolder(path: folder.path), opened)
        XCTAssertTrue(spin {
            !model.snapshot.scanning && model.snapshot.hasData && model.snapshot.hud.status == .Idle
                && String(model.snapshot.hud.displayedName) == "a_wire.pcd" && table.numberOfRows == 4
        })
        defer {
            model.setQuery("")
            model.setOverlayMode(false)
        }
        XCTAssertTrue(window.makeFirstResponder(view))

        // O: overlay mode; the wire stays active and visible.
        press("o", keyCode: 31, in: window)
        XCTAssertEqual(model.snapshot.mode, .Overlay)
        XCTAssertTrue(spin { model.rows.first?.visible == true })

        // The raw scan's checkbox: drawn as well, the wire still active.
        click(try checkbox(row: 1, in: table))
        XCTAssertTrue(spin { model.rows[1].visible && model.rows[1].state == .Unloaded })
        XCTAssertEqual(String(model.snapshot.hud.selectedName), "a_wire.pcd")
        XCTAssertTrue(model.snapshot.hud.alignmentNotVerified)

        // A click on the wire's row, then F with the list focused: F frames the
        // wire (rotating goes round it); the list's type-select does not pick f_far.
        click(try XCTUnwrap(table.rowView(atRow: 0, makeIfNecessary: false)))
        XCTAssertTrue(window.makeFirstResponder(table))
        press("f", keyCode: 3, in: window)
        _ = spin(timeout: 0.5) { false }  // the List reports a selection change a few run-loop turns later
        XCTAssertEqual(String(model.snapshot.hud.selectedName), "a_wire.pcd")
        XCTAssertEqual(model.rows.filter(\.visible).map(\.name), ["a_wire.pcd", "b_raw.pcd"])
        XCTAssertEqual(table.selectedRow, 0)
        XCTAssertEqual(model.snapshot.hud.pivotSource, .ActiveCenter)
        XCTAssertEqual(model.snapshot.hud.pivotWorld.z, 30, accuracy: 1e-6)  // the wire's height
        let framed = model.cameraDigest()

        // The raw scan's checkbox off and on again: the view and the active cloud stay.
        click(try checkbox(row: 1, in: table))
        XCTAssertTrue(spin { !model.rows[1].visible })
        click(try checkbox(row: 1, in: table))
        XCTAssertTrue(spin { model.rows[1].visible && model.rows[1].state == .Unloaded })
        XCTAssertEqual(String(model.snapshot.hud.selectedName), "a_wire.pcd")
        XCTAssertEqual(model.cameraDigest(), framed)

        // Another search: both visible clouds stay, pinned under "Visible".
        model.setQuery("tower")
        XCTAssertTrue(spin { model.rows.map(\.name) == ["a_wire.pcd", "b_raw.pcd", "c_tower.pcd"] })
        XCTAssertEqual(model.rows.map(\.pinned), [true, true, false])
        XCTAssertEqual(String(model.snapshot.hud.selectedName), "a_wire.pcd")

        // ↓: the raw scan becomes active, the image does not move.
        XCTAssertTrue(window.makeFirstResponder(view))
        press("\u{F701}", keyCode: 125, modifiers: [.numericPad, .function], in: window)
        XCTAssertTrue(spin { String(model.snapshot.hud.selectedName) == "b_raw.pcd" })
        XCTAssertEqual(model.cameraDigest(), framed, "switching the active cloud keeps the view")
        XCTAssertEqual(model.snapshot.hud.pivotWorld.z, 0, accuracy: 1e-6)  // the scan's height

        // ⇧F: both in view, the pivot at the centre of their union.
        press("F", keyCode: 3, modifiers: .shift, in: window)
        XCTAssertEqual(model.snapshot.hud.pivotSource, .VisibleCenter)
        XCTAssertNotEqual(model.cameraDigest(), framed)
    }

    func testInspectorFitsInNarrowWindow() throws {
        let model = try XCTUnwrap(AppDelegate.model)
        guard model.hasMetal else { throw XCTSkip("no Metal device") }
        let window = try XCTUnwrap(wait { NSApp.windows.first { $0.isVisible && Self.metalView(in: $0) != nil } })
        let view = try XCTUnwrap(Self.metalView(in: window))
        let original = window.frame
        let originalViewport = view.canvasBounds.size
        let shown = model.contentState.inspectorVisible
        defer {
            if shown != model.contentState.inspectorVisible { model.perform(.ToggleInspector) }
            XCTAssertTrue(spin(timeout: 3) {
                shown || window.frame.width - view.convert(view.canvasBounds, to: nil).maxX < 1
            })
            window.setFrame(original, display: true)
            XCTAssertTrue(spin(timeout: 3) { view.canvasBounds.size == originalViewport })
        }
        window.setContentSize(NSSize(width: 1500, height: 680))
        if !shown { model.perform(.ToggleInspector) }
        // Wait for the opening animation, toolbar layout and window minimum to settle.
        XCTAssertTrue(spin(timeout: 3) {
            view.canvasInsets.trailing == 288 && window.contentMinSize.width >= 956
        })
        XCTAssertTrue(model.contentState.inspectorVisible)
        let root = try XCTUnwrap(window.contentView?.superview)
        let close = try XCTUnwrap(window.standardWindowButton(.closeButton))
        let controls = Self.descendants(of: root).compactMap { $0 as? CapsuleSegmentedView }
        let colors = try XCTUnwrap(controls.first { $0.segmentCount == 5 })
        XCTAssertTrue(spin(timeout: 2) {
            colors.convert(colors.bounds, to: nil).maxX <= view.convert(view.canvasBounds, to: nil).maxX
        })
        let frame = colors.convert(colors.bounds, to: nil)
        if #available(macOS 26, *) {
            XCTAssertEqual(frame.midY, close.convert(close.bounds, to: nil).midY, accuracy: 2)
        }
        XCTAssertLessThanOrEqual(frame.maxX, view.convert(view.canvasBounds, to: nil).maxX)
        XCTAssertTrue(root.hitTest(CGPoint(x: frame.midX, y: frame.midY)) === colors)

        // Resize to the minimum AppKit allows while both side panels are open.
        for width in [max(1024, window.contentMinSize.width), window.contentMinSize.width] {
            window.setContentSize(NSSize(width: width, height: 680))
            XCTAssertTrue(spin(timeout: 2) {
                let frame = view.convert(view.canvasBounds, to: nil)
                return frame.minX == 268 && window.frame.width - frame.maxX == 288
            }, "Both panels must fit inside the window at \(width) pt")
            XCTAssertGreaterThanOrEqual(view.canvasBounds.width, 400, "Canvas width at \(width) pt")
            // Reopen as soon as the canvas expands. At compact widths this
            // also swaps the color menu for the segmented control and back.
            let openSize = view.canvasBounds.size
            let drawable = view.drawableSize
            XCTAssertEqual(drawable.width, window.frame.width * window.backingScaleFactor, accuracy: 1)
            XCTAssertEqual(drawable.height, window.frame.height * window.backingScaleFactor, accuracy: 1)
            XCTAssertGreaterThan(view.canvasPixels.minY, 0)
            XCTAssertNil(view.hitTest(view.convert(CGPoint(x: view.bounds.maxX - 20, y: 100), to: view.superview)))
            for _ in 0..<3 {
                model.perform(.ToggleInspector)
                XCTAssertTrue(spin(timeout: 2) { window.frame.width - view.convert(view.canvasBounds, to: nil).maxX < 1 })
                XCTAssertEqual(window.frame.width, width, accuracy: 1)
                XCTAssertEqual(view.drawableSize, drawable)
                model.perform(.ToggleInspector)
                XCTAssertTrue(spin(timeout: 2) {
                    view.canvasBounds.size == openSize && window.frame.width - view.convert(view.canvasBounds, to: nil).maxX >= 287.5
                })
                XCTAssertEqual(window.frame.width, width, accuracy: 1)
            }
        }
        XCTAssertEqual(view.canvasBounds.width, 400, accuracy: 1, "Count each panel only once at the minimum")
        // Opening the inspector in an already narrow window must also leave room.
        model.perform(.ToggleInspector)
        XCTAssertTrue(spin(timeout: 3) {
            view.canvasInsets.trailing == 0 && window.contentMinSize.width <= 800
        }, "Release the inspector minimum after the closing animation")
        window.setContentSize(NSSize(width: 800, height: 680))
        XCTAssertTrue(spin(timeout: 3) {
            abs(window.frame.width - 800) < 1 && abs(view.convert(view.canvasBounds, to: nil).maxX - 800) < 1
        })
        model.perform(.ToggleInspector)
        XCTAssertTrue(spin(timeout: 3) {
            let frame = view.convert(view.canvasBounds, to: nil)
            return frame.minX >= 240 && frame.width >= 400 && window.frame.width - frame.maxX >= 287.5
        }, "The window should accommodate all three columns when reopening the inspector")
    }

    /// The inspector's column is reserved while it is open or sliding out and
    /// released afterwards, however quickly it is toggled.
    func testInspectorReserveFollowsRapidToggles() throws {
        let model = try XCTUnwrap(AppDelegate.model)
        let window = try XCTUnwrap(wait { NSApp.windows.first { $0.isVisible && Self.metalView(in: $0) != nil } })
        let shown = model.contentState.inspectorVisible
        defer {
            if shown != model.contentState.inspectorVisible { model.perform(.ToggleInspector) }
            XCTAssertTrue(spin(timeout: 3) { model.inspectorReserved == shown })
        }
        if shown { model.perform(.ToggleInspector) }
        XCTAssertTrue(spin(timeout: 3) { !model.inspectorReserved && window.contentMinSize.width <= 800 })

        // Open, close, open and close again without a frame in between.
        model.perform(.ToggleInspector)
        XCTAssertTrue(model.inspectorReserved, "Reserve the column as soon as the inspector opens")
        for _ in 0..<3 { model.perform(.ToggleInspector) }
        XCTAssertFalse(model.contentState.inspectorVisible)
        XCTAssertTrue(spin(timeout: 3) { !model.inspectorReserved && window.contentMinSize.width <= 800 },
                      "Release the column once the inspector has closed")

        // Close and reopen at once: the pending release must not win.
        model.perform(.ToggleInspector)
        model.perform(.ToggleInspector)
        model.perform(.ToggleInspector)
        XCTAssertTrue(model.contentState.inspectorVisible)
        _ = spin(timeout: 0.6) { false }
        XCTAssertTrue(model.inspectorReserved)
        XCTAssertGreaterThanOrEqual(window.contentMinSize.width, 956)
    }

    // MARK: - Helpers

    private func spin(timeout: TimeInterval = 20, until condition: () -> Bool) -> Bool {
        let deadline = Date().addingTimeInterval(timeout)
        while !condition() && Date() < deadline {
            RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.01))
        }
        return condition()
    }

    private func wait<T>(timeout: TimeInterval = 20, for value: () -> T?) -> T? {
        var result: T?
        _ = spin(timeout: timeout) {
            result = value()
            return result != nil
        }
        return result
    }

    private static func descendants(of view: NSView?) -> [NSView] {
        guard let view else { return [] }
        return [view] + view.subviews.flatMap { descendants(of: $0) }
    }

    private static func metalView(in window: NSWindow) -> PointLoomMetalView? {
        descendants(of: window.contentView).compactMap { $0 as? PointLoomMetalView }.first
    }

    /// Waits for it: the List adds the checkboxes a few run-loop turns after
    /// the mode changes.
    private func checkbox(row: Int, in table: NSTableView) throws -> NSButton {
        try XCTUnwrap(wait {
            table.rowView(atRow: row, makeIfNecessary: false).flatMap { rowView in
                Self.descendants(of: rowView).compactMap { $0 as? VisibilityToggle.CheckboxButton }.first
            }
        })
    }

    /// A key press through NSApp, so the KeyboardRouter's monitor sees it.
    private func press(_ characters: String, keyCode: UInt16, modifiers: NSEvent.ModifierFlags = [],
                       in window: NSWindow) {
        let unmodified = characters.lowercased()
        for type in [NSEvent.EventType.keyDown, .keyUp] {
            let event = NSEvent.keyEvent(with: type, location: .zero, modifierFlags: modifiers,
                                         timestamp: ProcessInfo.processInfo.systemUptime,
                                         windowNumber: window.windowNumber, context: nil, characters: characters,
                                         charactersIgnoringModifiers: unmodified, isARepeat: false, keyCode: keyCode)!
            NSApp.postEvent(event, atStart: false)
        }
        while let event = NSApp.nextEvent(matching: .any, until: Date(), inMode: .default, dequeue: true) {
            NSApp.sendEvent(event)
        }
    }

    private func click(_ view: NSView) {
        let window = view.window
        let point = view.convert(NSPoint(x: view.bounds.midX, y: view.bounds.midY), to: nil)
        func event(_ type: NSEvent.EventType) -> NSEvent {
            NSEvent.mouseEvent(with: type, location: point, modifierFlags: [],
                               timestamp: ProcessInfo.processInfo.systemUptime, windowNumber: window?.windowNumber ?? 0,
                               context: nil, eventNumber: 0, clickCount: 1, pressure: type == .leftMouseDown ? 1 : 0)!
        }
        NSApp.postEvent(event(.leftMouseUp), atStart: false)
        NSApp.sendEvent(event(.leftMouseDown))
        while let next = NSApp.nextEvent(matching: .any, until: Date(), inMode: .default, dequeue: true) {
            NSApp.sendEvent(next)
        }
    }

    /// A flat grid one metre apart starting at (x, y), x y z as F8.
    private static func gridPCD(x: Double, y: Double, columns: Int, rows: Int, z: Double) -> Data {
        let count = columns * rows
        var data = Data("""
            VERSION 0.7
            FIELDS x y z
            SIZE 8 8 8
            TYPE F F F
            COUNT 1 1 1
            WIDTH \(count)
            HEIGHT 1
            VIEWPOINT 0 0 0 1 0 0 0
            POINTS \(count)
            DATA binary

            """.utf8)
        for row in 0..<rows {
            for column in 0..<columns {
                for value in [x + Double(column), y + Double(row), z] {
                    withUnsafeBytes(of: value.bitPattern.littleEndian) { data.append(contentsOf: $0) }
                }
            }
        }
        return data
    }
}
