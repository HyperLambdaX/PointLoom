import AppKit
import PointloomBridge
import SwiftUI

/// Choose a representation using the actual space between the two side panels.
/// Reserve room for the window title and the inspector toggle when collapsed.
struct ViewToolbar: ToolbarContent {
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

    var body: some ToolbarContent {
        if layout == .overflow {
            ToolbarItem(placement: .primaryAction) {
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
            }
        } else {
            ToolbarItem(placement: .primaryAction) {
                modePicker
                    .pickerStyle(.segmented)
                    .fixedSize()
                    .help("Single or Overlay (O)")
            }
            ToolbarItem(placement: .primaryAction) {
                if layout == .regular {
                    ColorModeControl(state: model.toolbarState.colorMode) { action in model.perform(action) }
                        .help("Color Mode")
                } else {
                    Menu(currentColorTitle) { colorChoices }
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

/// The five colour modes as one segmented control. Modes that need an
/// attribute the active cloud lacks are greyed out (SPEC 8.6). An AppKit
/// control, because SwiftUI's segmented picker cannot disable single segments.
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
        Segment(mode: .Rgb, title: "RGB", help: "File Colors (3)", action: .ColorRgb),
        Segment(mode: .Label, title: "Label", help: "Color by Label (4)", action: .ColorLabel),
        Segment(mode: .ByCloud, title: "Cloud", help: "One Color per Cloud (5)", action: .ColorByCloud),
    ]

    func makeCoordinator() -> Coordinator { Coordinator(perform: perform) }

    func makeNSView(context: Context) -> NSSegmentedControl {
        let control = NSSegmentedControl(labels: Self.segments.map(\.title), trackingMode: .selectOne,
                                         target: context.coordinator, action: #selector(Coordinator.changed(_:)))
        control.segmentStyle = .automatic
        control.setAccessibilityLabel("Color Mode")
        for (index, segment) in Self.segments.enumerated() {
            control.setToolTip(segment.help, forSegment: index)
        }
        return control
    }

    func updateNSView(_ control: NSSegmentedControl, context: Context) {
        context.coordinator.perform = perform
        let s = state
        for (index, segment) in Self.segments.enumerated() {
            control.setEnabled(s.isEnabled(segment.mode), forSegment: index)
        }
        if s.hasData, let index = Self.segments.firstIndex(where: { $0.mode == s.mode }) {
            control.selectedSegment = index
        } else {
            control.selectedSegment = -1
        }
    }

    final class Coordinator: NSObject {
        var perform: (pointloom.Action) -> Void

        init(perform: @escaping (pointloom.Action) -> Void) { self.perform = perform }

        @objc func changed(_ sender: NSSegmentedControl) {
            let index = sender.selectedSegment
            guard index >= 0, index < ColorModeControl.segments.count else { return }
            perform(ColorModeControl.segments[index].action)
        }
    }
}
