import AppKit
import PointLoomBridge

/// The single path for plain keys (ADR-017, SPEC 9.3): watches key events in
/// the App, hands the keys of SPEC 8.5 (arrows and their combinations, single
/// letters, digits, +/-, Esc) to the core together with the current focus, and
/// swallows them when the core handled them. Command + letter shortcuts stay
/// with the menus; the search field keeps its own keys (the core never handles
/// anything while a text field has focus).
@MainActor
final class KeyboardRouter {
    private var monitor: Any?
    private weak var model: EngineModel?

    init(model: EngineModel) {
        self.model = model
    }

    func install() {
        guard monitor == nil else { return }
        monitor = NSEvent.addLocalMonitorForEvents(matching: [.keyDown, .keyUp]) { [weak self] event in
            let handled = MainActor.assumeIsolated { self?.route(event) ?? false }
            return handled ? nil : event
        }
    }

    func uninstall() {
        if let monitor { NSEvent.removeMonitor(monitor) }
        monitor = nil
    }

    private func route(_ event: NSEvent) -> Bool {
        guard let model,
              let key = KeyTranslation.key(keyCode: event.keyCode,
                                           charactersIgnoringModifiers: event.charactersIgnoringModifiers),
              KeyTranslation.shouldRoute(key, flags: event.modifierFlags)
        else { return false }
        if event.window?.firstResponder is CapsuleSegmentedView, key == .Left || key == .Right {
            return false
        }
        var keyEvent = pointloom.KeyEvent()
        keyEvent.key = key
        keyEvent.modifiers = KeyTranslation.modifiers(event.modifierFlags)
        keyEvent.down = event.type == .keyDown
        keyEvent.repeat = event.isARepeat
        return model.handleKey(keyEvent, focus: focus(for: event))
    }

    private func focus(for event: NSEvent) -> pointloom.Focus {
        if NSApp.modalWindow != nil { return .Modal }
        guard let window = event.window, window.attachedSheet == nil, !(window is NSPanel) else { return .Modal }
        switch window.firstResponder {
        case is NSText: return .TextField  // the field editor of a text field
        case is PointLoomMetalView: return .Viewport
        default: return .List
        }
    }
}
