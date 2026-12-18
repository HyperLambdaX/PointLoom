import PointLoomBridge
import SwiftUI

/// The Settings window (⌘,, SPEC 9.4, M7). Every change goes to the core at
/// once and is kept between launches; the core clamps the values.
struct SettingsView: View {
    let model: EngineModel

    private static let gib = Double(1 << 30)
    private var maxMemoryBudget: Double {
        max(0.25, Double(ProcessInfo.processInfo.physicalMemory) / Self.gib * 0.75)
    }

    var body: some View {
        Form {
            Section("Folder") {
                Toggle("Refresh automatically when files change", isOn: folderWatching)
            }
            Section("Camera") {
                Picker("Rotation mode", selection: setting(\.rotationMode)) {
                    Text("Trackball").tag(pointloom.RotationMode.Trackball.rawValue)
                    Text("Turntable").tag(pointloom.RotationMode.Turntable.rawValue)
                }
                Stepper(value: setting(\.rotationSensitivity), in: 0.25...3.0, step: 0.25) {
                    LabeledContent("Rotation sensitivity",
                                   value: "\(model.settings.rotationSensitivity.formatted(.number.precision(.fractionLength(2))))×")
                }
                Picker("Camera on switch", selection: switchPolicy) {
                    Text("Smart").tag(pointloom.SwitchPolicy.Smart.rawValue)
                    Text("Always Frame").tag(pointloom.SwitchPolicy.AlwaysFrame.rawValue)
                    Text("Keep View").tag(pointloom.SwitchPolicy.KeepView.rawValue)
                }
                Stepper(value: setting(\.smartThreshold), in: 0.5...20, step: 0.5) {
                    LabeledContent("Smart framing threshold",
                                   value: model.settings.smartThreshold.formatted(.number.precision(.fractionLength(1))))
                }
                .disabled(model.toolbarState.switchPolicy != pointloom.SwitchPolicy.Smart.rawValue)
                .help("Smart frames a cloud outside the view or farther than this multiple of the sum of both radii.")
                Stepper(value: setting(\.rotationStepDegrees), in: 1...45, step: 1) {
                    LabeledContent("Rotation step (← / →)",
                                   value: "\(model.settings.rotationStepDegrees.formatted(.number.precision(.fractionLength(0))))°")
                }
                Picker("Pivot marker", selection: setting(\.pivotMarkerAlways)) {
                    Text("Show Briefly").tag(false)
                    Text("Always Show").tag(true)
                }
                Toggle("Pick the screen center when the pivot is off screen", isOn: setting(\.autoPickOffscreen))
            }
            Section("Performance") {
                Stepper(value: memoryBudget, in: 0.25...maxMemoryBudget, step: 0.25) {
                    LabeledContent("Memory budget", value: Self.bytes(model.settings.memoryBudgetBytes))
                }
                .help("Default on this Mac: \(Self.bytes(model.defaultSettings.memoryBudgetBytes))")
                Text("Higher budgets can cache more files and show more clouds together.")
                    .font(.caption)
                    .foregroundStyle(.secondary)
                Stepper(value: pointBudget, in: 0.5...20, step: 0.5) {
                    LabeledContent("Points per frame while moving",
                                   value: "\((Double(model.settings.pointBudget) / 1e6).formatted(.number.precision(.fractionLength(1)))) million")
                }
                Text("Fewer points make movement smoother. All loaded points return when you stop.")
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
            Section {
                HStack {
                    Spacer()
                    Button("Restore Defaults") { model.restoreDefaultSettings() }
                }
            }
        }
        .formStyle(.grouped)
        .frame(width: 480)
        .fixedSize(horizontal: false, vertical: true)
    }

    static func bytes(_ value: UInt64) -> String {
        ByteCountFormatter.string(fromByteCount: Int64(clamping: value), countStyle: .memory)
    }

    private func setting<T>(_ keyPath: WritableKeyPath<SettingsState, T>) -> Binding<T> {
        Binding(get: { model.settings[keyPath: keyPath] },
                set: { value in model.updateSettings { $0[keyPath: keyPath] = value } })
    }

    private var memoryBudget: Binding<Double> {
        Binding(get: { Double(model.settings.memoryBudgetBytes) / Self.gib },
                set: { value in model.updateSettings { $0.memoryBudgetBytes = UInt64(value * Self.gib) } })
    }

    private var pointBudget: Binding<Double> {
        Binding(get: { Double(model.settings.pointBudget) / 1e6 },
                set: { value in model.updateSettings { $0.pointBudget = UInt64((value * 1e6).rounded()) } })
    }

    private var folderWatching: Binding<Bool> {
        Binding(get: { model.folderWatching }, set: { model.folderWatching = $0 })
    }

    private var switchPolicy: Binding<UInt8> {
        Binding(get: { model.toolbarState.switchPolicy },
                set: { raw in
                    if let policy = pointloom.SwitchPolicy(rawValue: raw) { model.setSwitchPolicy(policy) }
                })
    }
}

#Preview {
    SettingsView(model: EngineModel())
}
