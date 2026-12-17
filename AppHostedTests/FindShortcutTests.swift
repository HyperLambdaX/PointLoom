import AppKit
import PointLoomBridge
import XCTest

@testable import PointLoom

/// ⌘F followed at once by typing (SPEC 9.4), through the real App: the SwiftUI
/// menu of AppCommands, the KeyboardRouter, the sidebar and the engine. The
/// keys are queued together, so AppKit dispatches f and r right after the menu
/// action, before SwiftUI's next update (what a busy main thread does with fast
/// typing). They must go into the search field, and the view must not move: in
/// the list, F would fit the cloud and R would reset the view.
@MainActor
final class FindShortcutTests: XCTestCase {
    private var folder: URL?

    override func tearDown() {
        if let folder { try? FileManager.default.removeItem(at: folder) }
        super.tearDown()
    }

    func testKeysTypedRightAfterCommandFGoIntoTheSearchFieldAndTheViewStays() throws {
        let model = try XCTUnwrap(AppDelegate.model)
        let window = try XCTUnwrap(wait { NSApp.windows.first { $0.isVisible && Self.searchField(in: $0) != nil } })
        let searchField = try XCTUnwrap(Self.searchField(in: window))
        // The App outlives a single test and keeps the search text when a new
        // folder opens (SPEC 8.3), so start from an empty search, and leave one.
        clearSearch(searchField, model)
        defer { clearSearch(searchField, model) }

        // One file name matches "fr", the other does not; the matching one is shown.
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("pointloom-find-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        self.folder = folder
        try Self.binaryPCD(count: 2000).write(to: folder.appendingPathComponent("fr_scan.pcd"))
        try Self.binaryPCD(count: 1000).write(to: folder.appendingPathComponent("road.pcd"))
        // Name the C++ result type before the call: across modules, the first
        // lookup of an App method returning a C++ enum fails otherwise (seen
        // with Swift 6.3 and 6.4 C++ interop).
        let opened: pointloom.OpenResult = .Opened
        XCTAssertEqual(model.openFolder(path: folder.path), opened)
        XCTAssertTrue(spin {
            !model.snapshot.scanning && model.snapshot.hasData && model.snapshot.hud.status == .Idle
                && model.snapshot.matchingFiles == 2
        })
        XCTAssertEqual(String(model.snapshot.hud.displayedName), "fr_scan.pcd")

        // Turn and zoom the view, so that both F (fit) and R (reset) would move it.
        var turn = pointloom.PointerEvent()
        turn.kind = .Scroll
        turn.precise = true
        turn.dx = 120
        model.handlePointer(turn)
        var zoom = pointloom.PointerEvent()
        zoom.kind = .Scroll
        zoom.dy = 4
        model.handlePointer(zoom)
        let before = model.cameraDigest()
        XCTAssertEqual(before.count, 35, "a cloud is drawn")

        // The list has the focus: there, F and R are shortcuts.
        let table = try XCTUnwrap(Self.descendants(of: window.contentView).compactMap { $0 as? NSTableView }.first)
        XCTAssertTrue(window.makeFirstResponder(table))

        // ⌘F, f and r are all queued before ⌘F is handled.
        let keys = [key("f", .command, window), key("f", .command, window, up: true),
                    key("f", [], window), key("f", [], window, up: true),
                    key("r", [], window), key("r", [], window, up: true)]
        keys.forEach { NSApp.postEvent($0, atStart: false) }
        while let event = NSApp.nextEvent(matching: .any, until: Date(), inMode: .default, dequeue: true) {
            NSApp.sendEvent(event)
        }

        XCTAssertEqual(searchField.stringValue, "fr")
        XCTAssertTrue(window.firstResponder is NSText, "the search field is being edited")
        XCTAssertTrue(spin { model.snapshot.matchingFiles == 1 }, "the search reached the core")
        XCTAssertEqual(model.cameraDigest(), before, "neither F nor R ran")

        // The check is sensitive: fitting moves this view.
        model.perform(.FitActive)
        XCTAssertNotEqual(model.cameraDigest(), before)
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

    /// Empties the search the way the field's clear button does, and waits
    /// until SwiftUI has handed the empty query to the core.
    private func clearSearch(_ field: NSSearchField, _ model: EngineModel) {
        field.stringValue = ""
        _ = field.sendAction(field.action, to: field.target)
        XCTAssertTrue(spin { model.snapshot.matchingFiles == model.snapshot.totalFiles })
    }

    private static func descendants(of view: NSView?) -> [NSView] {
        guard let view else { return [] }
        return [view] + view.subviews.flatMap { descendants(of: $0) }
    }

    private static func searchField(in window: NSWindow) -> NSSearchField? {
        descendants(of: window.contentView).compactMap { $0 as? NSSearchField }.first
    }

    private func key(_ character: String, _ modifiers: NSEvent.ModifierFlags, _ window: NSWindow,
                     up: Bool = false) -> NSEvent {
        let keyCodes: [String: UInt16] = ["f": 3, "r": 15]  // kVK_ANSI_F, kVK_ANSI_R
        return NSEvent.keyEvent(with: up ? .keyUp : .keyDown, location: .zero, modifierFlags: modifiers,
                                timestamp: ProcessInfo.processInfo.systemUptime, windowNumber: window.windowNumber,
                                context: nil, characters: character, charactersIgnoringModifiers: character,
                                isARepeat: false, keyCode: keyCodes[character] ?? 0)!
    }

    /// A binary PCD with `count` x y z points spread over a few metres.
    private static func binaryPCD(count: Int) -> Data {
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
