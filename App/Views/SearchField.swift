import AppKit
import SwiftUI

/// Gives the sidebar's search field the keyboard focus at once (⌘F, SPEC 9.4).
/// The menu action makes the field first responder before it returns, so keys
/// typed right after ⌘F that are already queued go into the field instead of
/// reaching the KeyboardRouter as shortcuts. A SwiftUI FocusState change would
/// only land on SwiftUI's next update, after such keys.
@MainActor
final class SearchFocus {
    fileprivate weak var field: NSSearchField?

    /// Returns false when the field is not on screen (for example while the
    /// sidebar is collapsed).
    @discardableResult
    func focus() -> Bool {
        guard let field, let window = field.window, !field.isHiddenOrHasHiddenAncestor,
              !field.visibleRect.isEmpty
        else { return false }
        return window.makeFirstResponder(field)
    }
}

/// The sidebar's search field (SPEC 9.4): an AppKit NSSearchField, so that ⌘F
/// can focus it synchronously (see SearchFocus). ↓ and Return move the focus to
/// the list; Esc clears the search and moves to the list.
struct SearchField: NSViewRepresentable {
    @Binding var text: String
    let focus: SearchFocus
    var onMoveToList: () -> Void
    var onCancel: () -> Void

    func makeNSView(context: Context) -> NSSearchField {
        let field = NSSearchField()
        field.placeholderString = "Search files"
        field.sendsSearchStringImmediately = true
        field.delegate = context.coordinator
        field.target = context.coordinator
        field.action = #selector(Coordinator.searchFieldChanged(_:))  // also sent by the clear button
        focus.field = field
        return field
    }

    func updateNSView(_ field: NSSearchField, context: Context) {
        context.coordinator.parent = self
        focus.field = field
        if field.stringValue != text { field.stringValue = text }
    }

    /// Fills the offered width; keeps the field's own height.
    func sizeThatFits(_ proposal: ProposedViewSize, nsView: NSSearchField, context: Context) -> CGSize? {
        guard let width = proposal.width, width.isFinite else { return nil }
        return CGSize(width: width, height: nsView.intrinsicContentSize.height)
    }

    func makeCoordinator() -> Coordinator { Coordinator(parent: self) }

    @MainActor
    final class Coordinator: NSObject, NSSearchFieldDelegate {
        var parent: SearchField

        init(parent: SearchField) {
            self.parent = parent
        }

        func controlTextDidChange(_ notification: Notification) {
            guard let field = notification.object as? NSSearchField else { return }
            update(from: field)
        }

        @objc func searchFieldChanged(_ sender: NSSearchField) {
            update(from: sender)
        }

        private func update(from field: NSSearchField) {
            if parent.text != field.stringValue { parent.text = field.stringValue }
        }

        func control(_ control: NSControl, textView: NSTextView, doCommandBy selector: Selector) -> Bool {
            switch selector {
            case #selector(NSResponder.moveDown(_:)), #selector(NSResponder.insertNewline(_:)):
                parent.onMoveToList()
                return true
            case #selector(NSResponder.cancelOperation(_:)):
                parent.onCancel()
                return true
            default:
                return false
            }
        }
    }
}
