import AppKit
import PointLoomBridge
import XCTest

@testable import PointLoom

/// The KeyboardRouter swallows the keys the core handles (ADR-017): they do not
/// reach the focused view as well, so a list does not also type-select with
/// them and the menus do not also match them (on macOS 26 a plain F reaching
/// the window entered full screen). Keys the core does not handle pass on.
@MainActor
final class KeyRoutingTests: XCTestCase {
    private final class KeyProbe: NSView {
        var received: [String] = []
        override var acceptsFirstResponder: Bool { true }
        override func keyDown(with event: NSEvent) { received.append(event.charactersIgnoringModifiers ?? "") }
    }

    func testHandledKeysDoNotReachTheFocusedView() throws {
        let model = try XCTUnwrap(AppDelegate.model)
        let window = try XCTUnwrap(NSApp.windows.first { $0.isVisible && !($0 is NSPanel) && $0.contentView != nil })
        let content = try XCTUnwrap(window.contentView)
        let probe = KeyProbe(frame: NSRect(x: 0, y: 0, width: 1, height: 1))
        content.addSubview(probe)
        let previous = window.firstResponder
        defer {
            window.makeFirstResponder(previous)
            probe.removeFromSuperview()
        }
        // Not the viewport or a text field: the router reports the list focus.
        XCTAssertTrue(window.makeFirstResponder(probe))

        // H (Toggle HUD) is handled in every focus but a text field.
        // Name the C++ type before the lookup (see FindShortcutTests).
        func hudVisible() -> Bool {
            let snapshot: pointloom.UiSnapshot = model.snapshot
            return snapshot.hudVisible
        }
        let visible = hudVisible()
        press("h", keyCode: 4, in: window)
        XCTAssertNotEqual(hudVisible(), visible)
        XCTAssertEqual(probe.received, [], "a handled key is swallowed")
        press("h", keyCode: 4, in: window)
        XCTAssertEqual(hudVisible(), visible)

        // X is not one of the core's keys: the focused view gets it.
        press("x", keyCode: 7, in: window)
        XCTAssertEqual(probe.received, ["x"])
    }

    func testCommandRReloadsSingleAndAddedFilesWithWatchingOff() async throws {
        let model = try XCTUnwrap(AppDelegate.model)
        let window = try XCTUnwrap(NSApp.windows.first { $0.isVisible && !($0 is NSPanel) && $0.contentView != nil })
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("pointloom-reload-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let watching = model.folderWatching
        defer {
            model.clearWorkspace()
            model.setOverlayMode(false)
            model.folderWatching = watching
            try? FileManager.default.removeItem(at: folder)
        }
        model.folderWatching = false
        model.setOverlayMode(false)
        let single = folder.appendingPathComponent("single.pcd")
        let added = folder.appendingPathComponent("extra.pcd")
        try LoadingFixtures.binaryPCD(count: 10).write(to: single)
        try LoadingFixtures.binaryPCD(count: 20).write(to: added)
        let opened: pointloom.OpenResult = .Opened
        XCTAssertEqual(model.openFile(path: single.path), opened)
        func reload() throws {
            let menu = try XCTUnwrap(NSApp.mainMenu)
            let file = try XCTUnwrap(menu.items.compactMap(\.submenu).first { $0.item(withTitle: "Reload Folder") != nil })
            // In-process key events skip AppKit's lazy menu validation. Ask the
            // SwiftUI delegate to refresh the File menu as on opening it.
            file.delegate?.menuNeedsUpdate?(file)
            file.update()
            XCTAssertTrue(try XCTUnwrap(file.item(withTitle: "Reload Folder")).isEnabled)
            let key = try XCTUnwrap(NSEvent.keyEvent(
                with: .keyDown, location: .zero, modifierFlags: .command, timestamp: ProcessInfo.processInfo.systemUptime,
                windowNumber: window.windowNumber, context: nil, characters: "r", charactersIgnoringModifiers: "r",
                isARepeat: false, keyCode: 15))
            XCTAssertTrue(menu.performKeyEquivalent(with: key))
        }

        func waitForPoints(_ count: UInt64) async throws {
            let deadline = Date().addingTimeInterval(5)
            while model.snapshot.perf.visibleLoadedPoints != count && Date() < deadline {
                try await Task.sleep(for: .milliseconds(10))
            }
            XCTAssertEqual(model.snapshot.perf.visibleLoadedPoints, count)
        }

        try await waitForPoints(10)
        XCTAssertEqual(model.addFile(path: added.path, overlayInViewport: true), opened)
        try await waitForPoints(30)
        try LoadingFixtures.binaryPCD(count: 15).write(to: single, options: .atomic)
        try LoadingFixtures.binaryPCD(count: 25).write(to: added, options: .atomic)
        try reload()
        try await waitForPoints(40)
        try FileManager.default.removeItem(at: added)
        try reload()
        try await waitForPoints(15)
        XCTAssertEqual(model.rows.map(\.name), ["single.pcd"])
    }

    private func press(_ characters: String, keyCode: UInt16, in window: NSWindow) {
        for type in [NSEvent.EventType.keyDown, .keyUp] {
            let event = NSEvent.keyEvent(with: type, location: .zero, modifierFlags: [],
                                         timestamp: ProcessInfo.processInfo.systemUptime,
                                         windowNumber: window.windowNumber, context: nil, characters: characters,
                                         charactersIgnoringModifiers: characters, isARepeat: false, keyCode: keyCode)!
            NSApp.sendEvent(event)
        }
    }
}
