import AppKit
import PointLoomBridge
import XCTest

@testable import PointLoom

/// P, then a click on a point, through the real App (SPEC 8.7, SPEC 11 M3):
/// the KeyboardRouter, the Metal view's mouse handling, the pick pass rendered
/// by the GPU with the next frame, the readback handed back from Metal's
/// completion handler, and the engine. The pivot must land on the clicked
/// point and the view must not move.
@MainActor
final class PickPivotTests: XCTestCase {
    private var folder: URL?

    override func tearDown() {
        if let folder { try? FileManager.default.removeItem(at: folder) }
        super.tearDown()
    }

    func testPThenAClickSetsThePivotOnThePointWithoutMovingTheView() throws {
        let model = try XCTUnwrap(AppDelegate.model)
        guard model.hasMetal else { throw XCTSkip("no Metal device") }
        let window = try XCTUnwrap(wait { NSApp.windows.first { $0.isVisible && Self.metalView(in: $0) != nil } })
        let view = try XCTUnwrap(Self.metalView(in: window))

        // 21 x 11 points one metre apart at UTM scale; Reset View puts the
        // middle one (the robust centre) at the centre of the view.
        let center = (x: 500_123.0, y: 3_500_456.0, z: 40.0)
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("pointloom-pick-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        self.folder = folder
        try Self.gridPCD(center: center).write(to: folder.appendingPathComponent("grid.pcd"))
        // Name the C++ result type before the call (see FindShortcutTests).
        let opened: pointloom.OpenResult = .Opened
        XCTAssertEqual(model.openFolder(path: folder.path), opened)
        XCTAssertTrue(spin {
            !model.snapshot.scanning && model.snapshot.hasData && model.snapshot.hud.status == .Idle
                && String(model.snapshot.hud.displayedName) == "grid.pcd"
        })
        let before = model.cameraDigest()
        XCTAssertFalse(before.isEmpty)

        // P (through the KeyboardRouter, with the viewport focused: in the
        // search field P would be typed), then a click at the centre of the view.
        XCTAssertTrue(window.makeFirstResponder(view))
        pressP(in: window)
        XCTAssertTrue(model.snapshot.pickingPivot)
        XCTAssertTrue(spin { view.pickingPivot }, "the crosshair cursor")
        let point = view.convert(NSPoint(x: view.canvasBounds.midX, y: view.canvasBounds.midY), to: nil)
        NSApp.sendEvent(mouse(.leftMouseDown, at: point, window))
        NSApp.sendEvent(mouse(.leftMouseUp, at: point, window))

        // The GPU answers with the next frame.
        XCTAssertTrue(spin(timeout: 5) { model.snapshot.hud.pivotSource == .Picked },
                      "the pick pass ran and its result reached the engine")
        let pivot = model.snapshot.hud.pivotWorld
        XCTAssertEqual(pivot.x, center.x, accuracy: 1e-3)
        XCTAssertEqual(pivot.y, center.y, accuracy: 1e-3)
        XCTAssertEqual(pivot.z, center.z, accuracy: 1e-3)
        XCTAssertFalse(model.snapshot.pickingPivot)
        XCTAssertEqual(model.snapshot.hud.toast.kind, .PivotSet)
        XCTAssertEqual(model.cameraDigest(), before, "the view did not jump")

        pressP(in: window, modifiers: .option)
        XCTAssertEqual(model.snapshot.hud.toast.kind, .PivotReset)
        XCTAssertEqual(model.snapshot.hud.pivotSource, .ActiveCenter)
        XCTAssertTrue(spin { model.snapshot.pickedPoint.sourceLoaded })
        XCTAssertEqual(model.cameraDigest(), before)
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

    private func pressP(in window: NSWindow, modifiers: NSEvent.ModifierFlags = []) {
        for type in [NSEvent.EventType.keyDown, .keyUp] {
            let event = NSEvent.keyEvent(with: type, location: .zero, modifierFlags: modifiers,
                                         timestamp: ProcessInfo.processInfo.systemUptime, windowNumber: window.windowNumber,
                                         context: nil, characters: modifiers.contains(.option) ? "π" : "p",
                                         charactersIgnoringModifiers: "p", isARepeat: false, keyCode: 35)!
            NSApp.postEvent(event, atStart: false)
        }
        while let event = NSApp.nextEvent(matching: .any, until: Date(), inMode: .default, dequeue: true) {
            NSApp.sendEvent(event)
        }
    }

    private func mouse(_ type: NSEvent.EventType, at point: NSPoint, _ window: NSWindow) -> NSEvent {
        NSEvent.mouseEvent(with: type, location: point, modifierFlags: [],
                           timestamp: ProcessInfo.processInfo.systemUptime, windowNumber: window.windowNumber,
                           context: nil, eventNumber: 0, clickCount: 1, pressure: type == .leftMouseDown ? 1 : 0)!
    }

    /// A flat 21 x 11 grid, one metre apart, x y z as F8 (exact at UTM scale).
    private static func gridPCD(center: (x: Double, y: Double, z: Double)) -> Data {
        let count = 21 * 11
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
        for row in 0..<11 {
            for column in 0..<21 {
                let point = [center.x + Double(column - 10), center.y + Double(row - 5), center.z]
                for value in point {
                    withUnsafeBytes(of: value.bitPattern.littleEndian) { data.append(contentsOf: $0) }
                }
            }
        }
        return data
    }
}
