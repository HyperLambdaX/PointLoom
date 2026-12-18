import AppKit
import PointLoomBridge
import SwiftUI

/// Choose a representation using the actual space between the two side panels.
/// Reserve room for the window title and the inspector toggle when collapsed.
struct ViewToolbar: View {
    let model: EngineModel
    let layout: Layout

    enum Layout {
        case regular, compact, overflow

        init(viewportWidth: CGFloat) {
            if viewportWidth >= 720 {
                self = .regular
            } else if viewportWidth >= 440 {
                self = .compact
            } else {
                self = .overflow
            }
        }
    }

    var body: some View {
        if layout == .overflow {
            Menu {
                Section("Display Mode") {
                    modePicker.pickerStyle(.inline).labelsHidden()
                }
                Section("Color By") {
                    colorChoices
                }
            } label: {
                Label("View Options", systemImage: "ellipsis")
            }
            .menuIndicator(.hidden)
            .help("View Options")
        } else {
            HStack(spacing: 10) {
                DisplayModeControl(overlay: model.toolbarState.overlay) { model.setOverlayMode($0) }
                    .fixedSize()
                    .help("Single or Overlay (O)")
                if layout == .regular {
                    ColorModeControl(state: model.toolbarState.colorMode) { action in model.perform(action) }
                        .fixedSize()
                        .help("Color Mode")
                } else {
                    Menu(currentColorTitle) { colorChoices }
                        .fixedSize()
                        .help("Color Mode")
                }
            }
        }
    }

    private var modePicker: some View {
        Picker("Display Mode", selection: Binding(get: { model.toolbarState.overlay },
                                                 set: { model.setOverlayMode($0) })) {
            Text("Single").tag(false)
            Text("Overlay").tag(true)
        }
    }

    private var currentColorTitle: String {
        let state = model.toolbarState.colorMode
        guard state.hasData else { return "Color" }
        return ColorModeControl.segments.first { $0.mode == state.mode }?.title ?? "Color"
    }

    private var colorChoices: some View {
        let state = model.toolbarState.colorMode
        return ForEach(ColorModeControl.segments, id: \.title) { segment in
            Toggle(segment.title, isOn: Binding(
                get: { state.hasData && state.mode == segment.mode },
                set: { _ in model.perform(segment.action) }
            ))
            .disabled(!state.isEnabled(segment.mode))
        }
    }
}


/// Capsule segmented control matching the floating glass panels without
/// accent-blue selection fills, supporting per-segment disabling.
final class CapsuleSegmentedView: NSView {
    struct Item {
        let title: String
        let help: String?
        let enabled: Bool
    }

    var onSelect: ((Int) -> Void)?
    private var items: [Item] = []
    private(set) var selectedSegment: Int = -1 {
        didSet { if oldValue != selectedSegment { needsDisplay = true } }
    }
    private var segmentRects: [CGRect] = []
    private var hoveredSegment: Int = -1
    private var tracking: NSTrackingArea?
    private var accessibilitySegments: [SegmentAccessibilityElement] = []

    private static let height: CGFloat = 26
    private static let outerPad: CGFloat = 2
    private static let segmentPadX: CGFloat = 10
    private static let font = NSFont.systemFont(ofSize: 12, weight: .regular)
    private static let selectedFont = NSFont.systemFont(ofSize: 12, weight: .medium)

    var segmentCount: Int { items.count }

    func isEnabled(forSegment index: Int) -> Bool {
        index >= 0 && index < items.count && items[index].enabled
    }

    func update(items: [Item], selected: Int) {
        let labelsChanged = items.map(\.title) != self.items.map(\.title)
        let selectionChanged = selected != self.selectedSegment
        self.items = items
        self.selectedSegment = selected
        if labelsChanged {
            recomputeRects()
            invalidateIntrinsicContentSize()
        }
        rebuildAccessibilitySegments()
        if selectionChanged && window != nil {
            NSAccessibility.post(element: self, notification: .selectedChildrenChanged)
        }
        needsDisplay = true
    }

    private func rebuildAccessibilitySegments() {
        accessibilitySegments = items.enumerated().map { index, item in
            SegmentAccessibilityElement(owner: self, index: index, item: item)
        }
    }

    func triggerSegment(_ index: Int) {
        guard isEnabled(forSegment: index) else { return }
        selectedSegment = index
        onSelect?(index)
        NSAccessibility.post(element: self, notification: .selectedChildrenChanged)
    }

    override var intrinsicContentSize: NSSize {
        if segmentRects.isEmpty { recomputeRects() }
        let width = (segmentRects.last?.maxX ?? 0) + Self.outerPad
        return NSSize(width: width, height: Self.height)
    }

    override func layout() {
        super.layout()
        recomputeRects()
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        if let tracking { removeTrackingArea(tracking) }
        let area = NSTrackingArea(rect: bounds, options: [.mouseMoved, .mouseEnteredAndExited, .activeInKeyWindow],
                                  owner: self, userInfo: nil)
        addTrackingArea(area)
        tracking = area
    }

    override func mouseMoved(with event: NSEvent) {
        let idx = segment(at: convert(event.locationInWindow, from: nil))
        if idx != hoveredSegment {
            hoveredSegment = idx
            toolTip = idx >= 0 ? items[idx].help : nil
            needsDisplay = true
        }
    }

    override func mouseExited(with event: NSEvent) {
        if hoveredSegment != -1 {
            hoveredSegment = -1
            needsDisplay = true
        }
    }

    // Like NSSegmentedControl: take focus (from a click or Tab) only with Full
    // Keyboard Access. Otherwise a click would keep the focus here and the
    // arrow keys would change the selection instead of rotating the view.
    override var acceptsFirstResponder: Bool { NSApp.isFullKeyboardAccessEnabled }
    override var canBecomeKeyView: Bool { NSApp.isFullKeyboardAccessEnabled }

    override func becomeFirstResponder() -> Bool {
        needsDisplay = true
        return super.becomeFirstResponder()
    }

    override func resignFirstResponder() -> Bool {
        needsDisplay = true
        return super.resignFirstResponder()
    }

    override func keyDown(with event: NSEvent) {
        switch event.keyCode {
        case 123: stepSelection(-1)  // Left arrow
        case 124: stepSelection(1)   // Right arrow
        case 49, 36, 76:             // Space / Return / Enter
            if isEnabled(forSegment: selectedSegment) { triggerSegment(selectedSegment) }
        default:
            super.keyDown(with: event)
        }
    }

    private func stepSelection(_ delta: Int) {
        guard !items.isEmpty else { return }
        var idx = selectedSegment
        for _ in 0..<items.count {
            idx = (idx + delta + items.count) % items.count
            if isEnabled(forSegment: idx) {
                triggerSegment(idx)
                return
            }
        }
    }

    override func isAccessibilityElement() -> Bool { true }
    override func accessibilityRole() -> NSAccessibility.Role? { .radioGroup }

    override func accessibilityChildren() -> [Any]? {
        if segmentRects.isEmpty { recomputeRects() }
        if accessibilitySegments.count != items.count { rebuildAccessibilitySegments() }
        return accessibilitySegments
    }

    override func accessibilitySelectedChildren() -> [Any]? {
        guard selectedSegment >= 0 && selectedSegment < accessibilitySegments.count else { return [] }
        return [accessibilitySegments[selectedSegment]]
    }

    override func accessibilityHitTest(_ point: NSPoint) -> Any? {
        guard let window else { return super.accessibilityHitTest(point) }
        let local = convert(window.convertPoint(fromScreen: point), from: nil)
        let idx = segment(at: local)
        if idx >= 0 && idx < accessibilitySegments.count {
            return accessibilitySegments[idx]
        }
        return self
    }

    fileprivate func screenFrame(forSegment index: Int) -> NSRect {
        guard index >= 0 && index < segmentRects.count else { return .zero }
        let inWindow = convert(segmentRects[index], to: nil)
        return window?.convertToScreen(inWindow) ?? inWindow
    }

    override func mouseDown(with event: NSEvent) {
        let idx = segment(at: convert(event.locationInWindow, from: nil))
        if isEnabled(forSegment: idx) { triggerSegment(idx) }
    }

    override func draw(_ dirtyRect: NSRect) {
        let isDark = effectiveAppearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
        let radius = bounds.height / 2

        // Outer capsule track
        let track = NSBezierPath(roundedRect: bounds.insetBy(dx: 0.5, dy: 0.5), xRadius: radius, yRadius: radius)
        (isDark ? NSColor(white: 1, alpha: 0.08) : NSColor(white: 0, alpha: 0.07)).setFill()
        track.fill()
        (isDark ? NSColor(white: 1, alpha: 0.12) : NSColor(white: 0, alpha: 0.09)).setStroke()
        track.lineWidth = 0.5
        track.stroke()

        // Selected elevated capsule pill
        if selectedSegment >= 0 && selectedSegment < segmentRects.count {
            let rect = segmentRects[selectedSegment]
            let pillRadius = rect.height / 2
            let pill = NSBezierPath(roundedRect: rect, xRadius: pillRadius, yRadius: pillRadius)
            NSGraphicsContext.saveGraphicsState()
            if !isDark {
                let shadow = NSShadow()
                shadow.shadowColor = NSColor(white: 0, alpha: 0.14)
                shadow.shadowOffset = NSSize(width: 0, height: -0.5)
                shadow.shadowBlurRadius = 2.0
                shadow.set()
            }
            (isDark ? NSColor(white: 1, alpha: 0.20) : NSColor(white: 1, alpha: 0.94)).setFill()
            pill.fill()
            NSGraphicsContext.restoreGraphicsState()
            (isDark ? NSColor(white: 1, alpha: 0.14) : NSColor(white: 0, alpha: 0.06)).setStroke()
            pill.lineWidth = 0.5
            pill.stroke()
        }

        // Subtle hover pill
        if hoveredSegment >= 0 && hoveredSegment < segmentRects.count &&
            hoveredSegment != selectedSegment && items[hoveredSegment].enabled {
            let rect = segmentRects[hoveredSegment]
            let pill = NSBezierPath(roundedRect: rect, xRadius: rect.height / 2, yRadius: rect.height / 2)
            (isDark ? NSColor(white: 1, alpha: 0.06) : NSColor(white: 0, alpha: 0.045)).setFill()
            pill.fill()
        }

        // Labels
        for (i, item) in items.enumerated() where i < segmentRects.count {
            let rect = segmentRects[i]
            let selected = i == selectedSegment
            let font = selected ? Self.selectedFont : Self.font
            let color: NSColor
            if !item.enabled {
                color = isDark ? NSColor(white: 1, alpha: 0.30) : NSColor(white: 0, alpha: 0.28)
            } else if selected {
                color = isDark ? NSColor(white: 1, alpha: 0.96) : NSColor(white: 0.10, alpha: 1.0)
            } else {
                color = isDark ? NSColor(white: 1, alpha: 0.78) : NSColor(white: 0.22, alpha: 0.90)
            }
            let attrs: [NSAttributedString.Key: Any] = [.font: font, .foregroundColor: color]
            let textSize = (item.title as NSString).size(withAttributes: attrs)
            let origin = NSPoint(x: rect.midX - textSize.width / 2,
                                 y: rect.midY - textSize.height / 2)
            (item.title as NSString).draw(at: origin, withAttributes: attrs)
        }
    }

    private func recomputeRects() {
        var rects: [CGRect] = []
        var x = Self.outerPad
        let h = Self.height - Self.outerPad * 2
        for item in items {
            let w = ceil((item.title as NSString).size(withAttributes: [.font: Self.selectedFont]).width) + Self.segmentPadX * 2
            rects.append(CGRect(x: x, y: Self.outerPad, width: w, height: h))
            x += w
        }
        segmentRects = rects
    }

    private func segment(at point: NSPoint) -> Int {
        segmentRects.firstIndex { $0.contains(point) } ?? -1
    }
}

private final class SegmentAccessibilityElement: NSAccessibilityElement {
    weak var owner: CapsuleSegmentedView?
    let index: Int
    let item: CapsuleSegmentedView.Item

    init(owner: CapsuleSegmentedView, index: Int, item: CapsuleSegmentedView.Item) {
        self.owner = owner
        self.index = index
        self.item = item
        super.init()
        setAccessibilityParent(owner)
        setAccessibilityRole(.radioButton)
        setAccessibilityLabel(item.title)
        setAccessibilityHelp(item.help)
        setAccessibilityEnabled(item.enabled)
    }

    override func accessibilityFrame() -> NSRect {
        owner?.screenFrame(forSegment: index) ?? .zero
    }

    override func accessibilityValue() -> Any? {
        NSNumber(value: owner?.selectedSegment == index)
    }

    override func accessibilityPerformPress() -> Bool {
        guard let owner, owner.isEnabled(forSegment: index) else { return false }
        owner.triggerSegment(index)
        return true
    }
}

/// Single / Overlay segmented control in the neutral capsule style.
private struct DisplayModeControl: NSViewRepresentable {
    let overlay: Bool
    let setOverlay: (Bool) -> Void

    func makeNSView(context: Context) -> CapsuleSegmentedView {
        let view = CapsuleSegmentedView()
        view.setAccessibilityLabel("Display Mode")
        return view
    }

    func updateNSView(_ view: CapsuleSegmentedView, context: Context) {
        view.onSelect = { setOverlay($0 == 1) }
        view.update(items: [
            .init(title: "Single", help: "Single Cloud (O)", enabled: true),
            .init(title: "Overlay", help: "Overlay Visible Clouds (O)", enabled: true),
        ], selected: overlay ? 1 : 0)
    }
}

/// The five colour modes as one capsule segmented control. Modes that need an
/// attribute the active cloud lacks are greyed out (SPEC 8.6).
struct ColorModeControl: NSViewRepresentable {
    /// Plain Swift values taken from the snapshot (SwiftUI compares them on
    /// every update; the C++ snapshot itself carries vectors and strings).
    struct State: Equatable {
        var mode: pointloom.ColorMode = .Height
        var hasData = false
        var hasIntensity = false
        var hasColors = false
        var hasLabels = false

        init() {}

        func isEnabled(_ mode: pointloom.ColorMode) -> Bool {
            switch mode {
            case .Intensity: return hasIntensity
            case .Rgb: return hasColors
            case .Label: return hasLabels
            default: return hasData
            }
        }

        init(_ s: pointloom.UiSnapshot) {
            mode = s.colorMode
            hasData = s.hasData
            hasIntensity = s.hasIntensity
            hasColors = s.hasColors
            hasLabels = s.hasLabels
        }
    }

    let state: State
    let perform: (pointloom.Action) -> Void

    struct Segment {
        let mode: pointloom.ColorMode
        let title: String
        let help: String
        let action: pointloom.Action
    }

    static let segments: [Segment] = [
        Segment(mode: .Height, title: "Height", help: "Color by Height (1)", action: .ColorHeight),
        Segment(mode: .Intensity, title: "Intensity", help: "Color by Intensity (2)", action: .ColorIntensity),
        Segment(mode: .Rgb, title: "RGB", help: "Color by RGB (3)", action: .ColorRgb),
        Segment(mode: .Label, title: "Label", help: "Color by Label (4)", action: .ColorLabel),
        Segment(mode: .ByCloud, title: "Cloud", help: "Color by Cloud (5)", action: .ColorByCloud),
    ]

    func makeNSView(context: Context) -> CapsuleSegmentedView {
        let view = CapsuleSegmentedView()
        view.setAccessibilityLabel("Color Mode")
        return view
    }

    func updateNSView(_ view: CapsuleSegmentedView, context: Context) {
        view.onSelect = { index in
            guard index >= 0 && index < Self.segments.count else { return }
            perform(Self.segments[index].action)
        }
        let items = Self.segments.map { seg in
            CapsuleSegmentedView.Item(title: seg.title, help: seg.help, enabled: state.isEnabled(seg.mode))
        }
        let selected = state.hasData ? (Self.segments.firstIndex { $0.mode == state.mode } ?? -1) : -1
        view.update(items: items, selected: selected)
    }
}
