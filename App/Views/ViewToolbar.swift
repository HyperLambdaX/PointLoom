import AppKit
import PointloomBridge
import SwiftUI

/// The window toolbar (SPEC 9.4): Single / Overlay, colour mode, point size,
/// the camera policy for file switches (single mode only) and the Inspector
/// toggle. Choices last for the session; Settings (M7) will keep them across
/// launches.
struct ViewToolbar: ToolbarContent {
    let model: EngineModel

    /// SPEC 8.6: 1-8 pt.
    private static let pointSizes = [1, 2, 3, 4, 5, 6, 7, 8]

    var body: some ToolbarContent {
        ToolbarItem(placement: .primaryAction) {
            Picker("Display Mode", selection: overlayMode) {
                Text("Single").tag(false)
                Text("Overlay").tag(true)
            }
            .pickerStyle(.segmented)
            .fixedSize()
            .help("Single or Overlay (O)")
        }
        ToolbarItem(placement: .primaryAction) {
            ColorModeControl(state: model.toolbarState.colorMode) { action in model.perform(action) }
                .help("Color Mode")
        }
        ToolbarItem(placement: .primaryAction) {
            Picker("Point Size", selection: pointSize) {
                ForEach(Self.pointSizes, id: \.self) { size in
                    Text("\(size) pt").tag(size)
                }
            }
            .pickerStyle(.menu)
            .fixedSize()
            .help("Point Size")
        }
        ToolbarItem(placement: .primaryAction) {
            Picker("Camera on Switch", selection: switchPolicy) {
                Text("Smart").tag(pointloom.SwitchPolicy.Smart.rawValue)
                Text("Always Frame").tag(pointloom.SwitchPolicy.AlwaysFrame.rawValue)
                Text("Keep View").tag(pointloom.SwitchPolicy.KeepView.rawValue)
            }
            .pickerStyle(.menu)
            .fixedSize()
            // Overlay mode keeps the view when the active cloud changes (SPEC 8.8).
            .disabled(model.toolbarState.overlay)
            .help("Camera on Switch")
        }
        ToolbarItem(placement: .primaryAction) {
            Button {
                model.perform(.ToggleInspector)
            } label: {
                Label("Inspector", systemImage: "sidebar.right")
            }
            .help(model.toolbarState.inspectorVisible ? "Hide Inspector" : "Show Inspector")
        }
    }

    private var overlayMode: Binding<Bool> {
        Binding(get: { model.toolbarState.overlay }, set: { model.setOverlayMode($0) })
    }

    private var pointSize: Binding<Int> {
        Binding(get: { model.toolbarState.pointSize },
                set: { model.setPointSize(Float($0)) })
    }

    private var switchPolicy: Binding<UInt8> {
        Binding(get: { model.toolbarState.switchPolicy },
                set: { raw in
                    if let policy = pointloom.SwitchPolicy(rawValue: raw) { model.setSwitchPolicy(policy) }
                })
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
        let available: [Bool] = [s.hasData, s.hasIntensity, s.hasColors, s.hasLabels, s.hasData]
        for (index, enabled) in available.enumerated() {
            control.setEnabled(enabled, forSegment: index)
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
