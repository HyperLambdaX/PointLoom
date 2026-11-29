import PointloomBridge
import SwiftUI

/// The Inspector (SPEC 9.4, ⌥⌘I): everything known about the selected file.
/// The header part is there from the scan on; what only a load tells appears
/// once that file is on screen and shows "—" before (never the numbers of
/// another file still on screen). A failed load shows why instead.
struct InspectorView: View {
    let model: EngineModel

    var body: some View {
        let info = Info(model.snapshot)
        Form {
            Section("File") {
                row("Name", info.name.isEmpty ? "—" : info.name)
                row("Format", info.format)
                row("Points", info.sourcePoints)
                row("Loaded", info.loadedPoints)
                if !info.grid.isEmpty { row("Width × Height", info.grid) }
            }
            if let failure = info.failure {
                Section("Load") {
                    Text(failure).foregroundStyle(.secondary)
                }
            }
            if !info.fields.isEmpty {
                Section("Fields") {
                    ForEach(info.fields, id: \.self) { field in
                        LabeledContent(field.name) {
                            Text(field.detail).monospacedDigit().foregroundStyle(.secondary)
                        }
                    }
                }
            }
            Section("Bounds (World)") {
                row("Source Min", info.sourceMin)
                row("Source Max", info.sourceMax)
                row("Robust Min", info.robustMin)
                row("Robust Max", info.robustMax)
                row("Origin", info.origin)
            }
            Section("Coordinates") {
                row("Source Spacing", info.sourceSpacing)
                row("Max Local Magnitude", info.maxLocal)
                Text(info.coordinateNote)
                    .font(.caption)
                    .foregroundStyle(.secondary)
                ForEach(info.warnings, id: \.self) { warning in
                    Label(warning, systemImage: "exclamationmark.triangle")
                        .font(.caption)
                        .foregroundStyle(.orange)
                }
            }
            Section("Load Times") {
                ForEach(info.timings, id: \.0) { stage, value in row(stage, value) }
            }
        }
        .formStyle(.grouped)
        .frame(minWidth: 260)
    }

    private func row(_ label: String, _ value: String) -> some View {
        LabeledContent(label) {
            Text(value)
                .monospacedDigit()
                .textSelection(.enabled)
                .multilineTextAlignment(.trailing)
        }
    }

    /// Swift values taken from the snapshot (views keep no C++ structs).
    struct Info {
        struct Field: Hashable {
            let name: String
            let detail: String
        }

        var name = ""
        var format = "—"
        var sourcePoints = "—"
        var loadedPoints = "—"
        var grid = ""
        var failure: String?
        var fields: [Field] = []
        var sourceMin = "—", sourceMax = "—", robustMin = "—", robustMax = "—", origin = "—"
        var sourceSpacing = "—"
        var maxLocal = "—"
        var coordinateNote = "Display-reconstructed coordinates (origin + local float32)."
        var warnings: [String] = []
        var timings: [(String, String)] = []

        init(_ s: pointloom.UiSnapshot) {
            let i = s.inspector
            name = String(i.name)
            if i.hasHeader {
                format = Info.format(i.format)
                sourcePoints = i.sourcePointCount.formatted(.number)
                grid = "\(Int(i.width).formatted(.number)) × \(Int(i.height).formatted(.number))"
                fields = i.fields.map { f in
                    let type = f.kind == .Float ? "F" : (f.kind == .Signed ? "I" : "U")
                    let count = f.count == 1 ? "" : " × \(f.count)"
                    return Field(name: String(f.name), detail: "\(type)\(f.size)\(count)")
                }
            }
            if s.hud.status == .Failed && s.hud.selected == i.file && !i.loaded {
                failure = "Couldn’t read the file: "
                    + Formatting.fileError(s.hud.failure, requiredBytes: s.hud.requiredBytes,
                                           budgetBytes: s.perf.memoryBudgetBytes)
            }
            let stages = ["Read", "Decompress", "Decode", "Shuffle", "Statistics", "Publish", "Total"]
            guard i.loaded else {
                timings = stages.map { ($0, "—") }
                return
            }
            if !i.hasHeader { sourcePoints = i.sourcePointCount.formatted(.number) }
            loadedPoints = i.loadedPointCount.formatted(.number)
            if i.subset {
                loadedPoints += " (\(Formatting.subsetPercent(loaded: i.loadedPointCount, source: i.sourcePointCount)))"
            }
            sourceMin = Formatting.coordinates(i.sourceBoundsMin)
            sourceMax = Formatting.coordinates(i.sourceBoundsMax)
            robustMin = Formatting.coordinates(i.robustBoundsMin)
            robustMax = Formatting.coordinates(i.robustBoundsMax)
            origin = Formatting.coordinates(i.origin)
            sourceSpacing = Info.length(i.sourceQuantization)
            maxLocal = Info.length(i.maxLocalMagnitude)
            coordinateNote = "Display-reconstructed coordinates; spacing ≈ \(Info.length(i.displayQuantization))."
            if i.coarseQuantization {
                warnings.append("The source coordinates are coarse (spacing ≈ \(Info.length(i.sourceQuantization))).")
            }
            if i.largeLocalMagnitude {
                warnings.append("The file spans more than 50 km; local coordinates lose precision.")
            }
            let t = i.timings
            let values = [t.readMs, t.decompressMs, t.decodeMs, t.shuffleMs, t.statsMs, t.publishMs, t.totalMs]
            timings = zip(stages, values).map { ($0, Info.milliseconds($1)) }
        }

        static func format(_ f: pointloom.DataFormat) -> String {
            switch f {
            case .Ascii: return "ascii"
            case .Binary: return "binary"
            case .BinaryCompressed: return "binary_compressed"
            default: return "—"
            }
        }

        /// Metres, with a unit that keeps a few significant digits.
        static func length(_ metres: Double) -> String {
            if metres <= 0 { return "0 m" }
            if metres >= 1 { return "\(metres.formatted(.number.precision(.significantDigits(3)))) m" }
            if metres >= 0.001 { return "\((metres * 1000).formatted(.number.precision(.significantDigits(3)))) mm" }
            return "\((metres * 1e6).formatted(.number.precision(.significantDigits(3)))) µm"
        }

        static func milliseconds(_ ms: Double) -> String {
            "\(ms.formatted(.number.precision(.fractionLength(ms < 10 ? 2 : 1)))) ms"
        }
    }
}
