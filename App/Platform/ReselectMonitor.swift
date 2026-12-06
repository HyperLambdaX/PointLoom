import AppKit
import SwiftUI

/// Clicking the row that is already selected selects its file again (SPEC 8.3):
/// the core checks the file on disk and reloads it if it changed, retries a
/// failed file once it changed, and starts a cancelled load again. SwiftUI's
/// List reports only selection changes, so the click is noticed here: a plain
/// single click on the selected row of the file list. A double-click still
/// reaches the list's primary action (Fit Active).
@MainActor
final class ReselectMonitor {
    private var monitor: Any?
    private weak var model: EngineModel?
    /// The table SwiftUI shows the file list in, reported by its rows (FileListAnchor).
    fileprivate(set) weak var table: NSTableView?

    init(model: EngineModel) {
        self.model = model
    }

    func install() {
        guard monitor == nil else { return }
        monitor = NSEvent.addLocalMonitorForEvents(matching: .leftMouseDown) { [weak self] event in
            MainActor.assumeIsolated { self?.handle(event) }
            return event  // the list still gets the click
        }
    }

    func uninstall() {
        if let monitor { NSEvent.removeMonitor(monitor) }
        monitor = nil
    }

    /// A single click without modifier keys on the selected row of the file list.
    func isClickOnSelectedRow(_ event: NSEvent) -> Bool {
        guard event.type == .leftMouseDown, event.clickCount == 1,
              event.modifierFlags.isDisjoint(with: [.command, .shift, .option, .control]),
              let table, let window = table.window, event.window === window,
              let content = window.contentView,
              let hit = content.hitTest(content.superview?.convert(event.locationInWindow, from: nil)
                                            ?? event.locationInWindow),
              hit.isDescendant(of: table),
              !(hit is NSButton)  // a row's display toggle (overlay mode) is not a click on the row
        else { return false }
        let row = table.row(at: table.convert(event.locationInWindow, from: nil))
        return row >= 0 && row == table.selectedRow
    }

    private func handle(_ event: NSEvent) {
        guard isClickOnSelectedRow(event), let model else { return }
        let selected = model.selectedFile
        if selected != 0 { model.selectFile(selected, fitActive: false) }
    }
}

/// Placed in each row of the file list so ReselectMonitor knows which
/// NSTableView SwiftUI uses for the list (SwiftUI does not expose it), and so
/// the table's type-select can be turned off. It takes no clicks and is not an
/// accessibility element.
struct FileListAnchor: NSViewRepresentable {
    let monitor: ReselectMonitor

    func makeNSView(context: Context) -> AnchorView {
        let view = AnchorView()
        view.monitor = monitor
        return view
    }

    func updateNSView(_ view: AnchorView, context: Context) {
        view.monitor = monitor
    }

    final class AnchorView: NSView {
        weak var monitor: ReselectMonitor?

        override func hitTest(_ point: NSPoint) -> NSView? { nil }
        override func isAccessibilityElement() -> Bool { false }

        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            guard window != nil else { return }
            var view = superview
            while let current = view, !(current is NSTableView) { view = current.superview }
            guard let table = view as? NSTableView else { return }
            monitor?.table = table
            // Letters in the focused list are shortcuts (SPEC 8.5, 9.4): the
            // table's type-select would also act on them (F selecting a file
            // starting with "f"), even though the KeyboardRouter swallows the key.
            table.allowsTypeSelect = false
        }
    }
}
