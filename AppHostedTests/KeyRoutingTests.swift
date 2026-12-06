import AppKit
import PointloomBridge
import XCTest

@testable import Pointloom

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
