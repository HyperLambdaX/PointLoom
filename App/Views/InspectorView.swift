import AppKit
import PointLoomBridge
import SwiftUI

private struct DisplaySettings: View {
    let model: EngineModel

    var body: some View {
        DisclosureGroup("Display") {
            VStack(alignment: .leading, spacing: 8) {
                HStack(spacing: 6) {
                    Text("Point Size")
                    Spacer(minLength: 6)
                    Text("\(model.toolbarState.pointSize) pt")
                        .monospacedDigit()
                    Stepper("Point Size", value: pointSize, in: 1...8)
                        .labelsHidden()
                }
                Toggle("Eye-Dome Lighting", isOn: eyeDomeLighting)
                    .toggleStyle(.switch)
                    .controlSize(.small)
                    .help("Shade points by depth so shapes read without color")
                HStack(spacing: 6) {
                    Text("Canvas Background")
                    Spacer(minLength: 6)
                    Picker("Canvas Background", selection: canvasBackground) {
                        ForEach(CanvasBackground.allCases, id: \.self) { option in
                            Text(option.rawValue).tag(option)
                        }
                    }
                    .labelsHidden()
                    .fixedSize()
                }
                HStack(spacing: 6) {
                    Text("Camera on Switch")
                    Spacer(minLength: 6)
                    Picker("Camera on Switch", selection: switchPolicy) {
                        Text("Smart").tag(pointloom.SwitchPolicy.Smart.rawValue)
                        Text("Always Frame").tag(pointloom.SwitchPolicy.AlwaysFrame.rawValue)
                        Text("Keep View").tag(pointloom.SwitchPolicy.KeepView.rawValue)
                    }
                    .labelsHidden()
                    .fixedSize()
                    .disabled(model.toolbarState.overlay)
                }
                if model.toolbarState.overlay {
                    Text("Overlay keeps the current view when you switch clouds.")
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
            }
            .padding(.top, 4)
        }
    }

    private var eyeDomeLighting: Binding<Bool> {
        Binding(get: { model.toolbarState.eyeDomeLighting }, set: { model.setEyeDomeLighting($0) })
    }

    private var canvasBackground: Binding<CanvasBackground> {
        Binding(get: { model.canvasBackground },
                set: { model.canvasBackground = $0 })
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

/// The Inspector (SPEC 9.4, ⌥⌘I): everything known about the selected file.
/// The header part is there from the scan on; what only a load tells appears
/// once that file is on screen and shows "—" before (never the numbers of
/// another file still on screen). A failed load shows why instead.
struct InspectorView: View {
    let model: EngineModel

    var body: some View {
        let info = Info(model.snapshot)
        ScrollView {
            VStack(alignment: .leading, spacing: 16) {
                DisplaySettings(model: model)
                    .frame(minHeight: 28)
                if let picked = info.pickedPoint {
                    group("Picked Point") {
                        row("File", picked.fileName.isEmpty ? "—" : picked.fileName)
                        row(picked.indexLabel, picked.indexValue)
                        row("X", picked.x)
                        row("Y", picked.y)
                        row("Z", picked.z)
                        HStack {
                            Text(picked.precisionNote)
                                .font(.caption)
                                .foregroundStyle(.secondary)
                            Spacer(minLength: 6)
                            Button {
                                guard let text = picked.copyText else { return }
                                NSPasteboard.general.clearContents()
                                NSPasteboard.general.setString(text, forType: .string)
                            } label: {
                                Label("Copy XYZ", systemImage: "doc.on.doc")
                            }
                            .disabled(picked.copyText == nil)
                            .buttonStyle(.bordered)
                            .controlSize(.mini)
                        }
                        .padding(.vertical, 4)
                        if let intensity = picked.intensity { row("Intensity", intensity) }
                        if let rgb = picked.rgb {
                            HStack(alignment: .center, spacing: 6) {
                                Text("RGB")
                                Spacer(minLength: 0)
                                RoundedRectangle(cornerRadius: 3)
                                    .fill(Color(red: Double(rgb.r) / 255.0,
                                                green: Double(rgb.g) / 255.0,
                                                blue: Double(rgb.b) / 255.0))
                                    .frame(width: 12, height: 12)
                                    .overlay(RoundedRectangle(cornerRadius: 3).stroke(.primary.opacity(0.25), lineWidth: 0.5))
                                Text("\(rgb.r), \(rgb.g), \(rgb.b)")
                                    .font(.callout.monospacedDigit())
                                    .foregroundStyle(.secondary)
                                    .textSelection(.enabled)
                            }
                            .frame(minHeight: 28)
                            .overlay(alignment: .bottom) { Divider().opacity(0.55) }
                            .accessibilityElement(children: .combine)
                        }
                        if let label = picked.label { row("Label", label) }
                        ForEach(picked.extraFields, id: \.self) { field in
                            row(field.name, field.detail)
                        }
                    }
                }
                group("File") {
                    row("Name", info.name.isEmpty ? "—" : info.name)
                    row("Format", info.format)
                    row("Points", info.sourcePoints)
                    row("Loaded", info.loadedPoints)
                    if !info.grid.isEmpty { row("Width × Height", info.grid) }
                    ForEach(info.headerWarnings, id: \.self) { warning in
                        Label(warning, systemImage: "exclamationmark.triangle")
                            .font(.caption)
                            .foregroundStyle(.orange)
                    }
                }
                if let failure = info.failure {
                    group("Load") {
                        Text(failure).foregroundStyle(.secondary)
                    }
                }
                if !info.las.isEmpty {
                    group("LAS Header") {
                        ForEach(info.las, id: \.0) { label, value in row(label, value) }
                    }
                }
                if info.hasCoordinateSystem {
                    group("Coordinate System") {
                        ForEach(info.crs, id: \.0) { label, value in row(label, value) }
                        if let note = info.unitsNote {
                            Text(note).font(.caption).foregroundStyle(.secondary)
                        }
                        if !info.wkt.isEmpty {
                            DisclosureGroup("WKT") {
                                ScrollView {
                                    Text(info.wkt)
                                        .font(.caption.monospaced())
                                        .textSelection(.enabled)
                                        .frame(maxWidth: .infinity, alignment: .leading)
                                }
                                .frame(maxHeight: 160)
                            }
                        }
                    }
                }
                if !info.fields.isEmpty {
                    group("Fields") {
                        ForEach(info.fields, id: \.self) { field in
                            row(field.name, field.detail)
                        }
                    }
                }
                group("Bounds (World)") {
                    row("Source Min", info.sourceMin)
                    row("Source Max", info.sourceMax)
                    row("Robust Min", info.robustMin)
                    row("Robust Max", info.robustMax)
                    row("Origin", info.origin)
                }
                group("Coordinates") {
                    row("Source Spacing", info.sourceSpacing)
                    ForEach(info.localMagnitudes, id: \.0) { label, value in row(label, value) }
                    Text(info.coordinateNote)
                        .font(.caption)
                        .foregroundStyle(.secondary)
                    ForEach(info.warnings, id: \.self) { warning in
                        Label(warning, systemImage: "exclamationmark.triangle")
                            .font(.caption)
                            .foregroundStyle(.orange)
                    }
                }
                DisclosureGroup("Load Times") {
                    ForEach(info.timings, id: \.0) { stage, value in row(stage, value) }
                }
            }
            .padding(.horizontal, 16)
            .padding(.bottom, 16)
        }
        .controlSize(.small)
    }

    private func group<Rows: View>(_ title: String, @ViewBuilder rows: () -> Rows) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(title)
                .font(.caption.weight(.semibold))
                .foregroundStyle(.secondary)
                .padding(.bottom, 4)
            rows()
        }
    }

    private func row(_ label: String, _ value: String) -> some View {
        HStack(alignment: .firstTextBaseline, spacing: 6) {
            Text(label)
            Spacer(minLength: 0)
            Text(value)
                .font(.callout.monospacedDigit())
                .foregroundStyle(.secondary)
                .textSelection(.enabled)
                .multilineTextAlignment(.trailing)
                .fixedSize(horizontal: false, vertical: true)
        }
        .frame(minHeight: 28)
        .overlay(alignment: .bottom) { Divider().opacity(0.55) }
        .accessibilityElement(children: .combine)
    }

    /// Swift values taken from the snapshot (views keep no C++ structs).
    struct Info {
        struct Field: Hashable {
            let name: String
            let detail: String
        }

        struct PickedRgb: Equatable {
            let r: UInt8
            let g: UInt8
            let b: UInt8
        }

        struct PickedPoint {
            let fileName: String
            let indexLabel: String
            let indexValue: String
            let x: String
            let y: String
            let z: String
            let copyText: String?
            let precisionNote: String
            let intensity: String?
            let rgb: PickedRgb?
            let label: String?
            let extraFields: [Field]
        }

        var pickedPoint: PickedPoint?
        var name = ""
        var format = "—"
        var headerWarnings: [String] = []
        var las: [(String, String)] = []
        /// LAS files have a coordinate system section ("None" without one).
        var hasCoordinateSystem = false
        var crs: [(String, String)] = []
        var unitsNote: String?
        var wkt = ""
        var sourcePoints = "—"
        var loadedPoints = "—"
        var grid = ""
        var failure: String?
        var fields: [Field] = []
        var sourceMin = "—", sourceMax = "—", robustMin = "—", robustMax = "—", origin = "—"
        var sourceSpacing = "—"
        /// One row, or x / y and z apart when their units differ.
        var localMagnitudes = [("Max Local Magnitude", "—")]
        var coordinateNote = "Display-reconstructed coordinates (origin + local float32)."
        var warnings: [String] = []
        var timings: [(String, String)] = []

        init(_ s: pointloom.UiSnapshot) {
            if s.pickedPoint.valid {
                let p = s.pickedPoint
                let coord = p.sourceLoaded ? p.sourceWorld : p.displayWorld
                let isDegrees = p.horizontalUnit.kind == .Degree
                let isAngular = isDegrees || p.geographic
                let digits = isAngular ? 7 : Formatting.coordinateDigits(sourceQuantizationMetres: p.sourceQuantization)
                let fmt = "%.\(digits)f"
                let xs = String(format: fmt, Formatting.unsignedZero(coord.x, digits: digits))
                let ys = String(format: fmt, Formatting.unsignedZero(coord.y, digits: digits))
                let zDigits = isAngular ? 4 : digits
                let zs = String(format: "%.\(zDigits)f", Formatting.unsignedZero(coord.z, digits: zDigits))
                let hUnit = Formatting.unitSymbol(p.horizontalUnit)
                let vUnit = Formatting.unitSymbol(p.verticalUnit)
                let xDisp = isDegrees ? "\(xs)°" : (hUnit == "m" ? xs : "\(xs) \(hUnit)")
                let yDisp = isDegrees ? "\(ys)°" : (hUnit == "m" ? ys : "\(ys) \(hUnit)")
                let zDisp = vUnit == "m" ? zs : "\(zs) \(vUnit)"
                let note = p.sourceLoading
                    ? "Reading source record…"
                    : (p.sourceLoaded ? "Source precision" : "Display precision only (float32)")
                let idxLabel = p.hasSourceIndex ? "Source Index" : "Display Index"
                let idxVal = "#\((p.hasSourceIndex ? p.sourceIndex : p.displayIndex).formatted(.number))"
                let intensityStr: String? = p.hasIntensity
                    ? p.intensity.formatted(.number.precision(.fractionLength(0...4)))
                    : nil
                let rgbVal: PickedRgb? = p.hasColor ? PickedRgb(r: p.r, g: p.g, b: p.b) : nil
                let labelStr: String? = p.hasLabel ? Info.formatPickedLabel(p.label, isLas: p.isLas) : nil
                let extras: [Field] = p.fields.map { f in
                    var val: String
                    let shown: Int
                    switch f.kind {
                    case .Float:
                        shown = f.floats.count
                        val = f.floats.map { $0.formatted(.number.precision(.fractionLength(0...6))) }.joined(separator: ", ")
                    case .Signed:
                        shown = f.signedInts.count
                        val = f.signedInts.map { String($0) }.joined(separator: ", ")
                    case .Unsigned:
                        shown = f.unsignedInts.count
                        val = f.unsignedInts.map { String($0) }.joined(separator: ", ")
                    @unknown default:
                        shown = 0
                        val = "—"
                    }
                    if Int(f.count) > shown && !val.isEmpty {
                        val += " … (\(f.count) total)"
                    }
                    return Field(name: String(f.name), detail: val.isEmpty ? "—" : val)
                }
                pickedPoint = PickedPoint(
                    fileName: String(p.fileName),
                    indexLabel: idxLabel,
                    indexValue: idxVal,
                    x: xDisp, y: yDisp, z: zDisp,
                    copyText: p.sourceLoading ? nil : "\(xs), \(ys), \(zs)",
                    precisionNote: note,
                    intensity: intensityStr,
                    rgb: rgbVal,
                    label: labelStr,
                    extraFields: extras
                )
            }
            let i = s.inspector
            let h = i.horizontalUnit, v = i.verticalUnit
            name = String(i.name)
            if i.hasHeader {
                format = i.hasLas ? Info.lasFormat(i.las) : Info.format(i.format)
                sourcePoints = i.sourcePointCount.formatted(.number)
                if !i.hasLas {
                    grid = "\(Int(i.width).formatted(.number)) × \(Int(i.height).formatted(.number))"
                }
                fields = i.fields.map { f in
                    if f.bits > 0 { return Field(name: String(f.name), detail: f.bits == 1 ? "1 bit" : "\(f.bits) bits") }
                    let type = f.kind == .Float ? "F" : (f.kind == .Signed ? "I" : "U")
                    let count = f.count == 1 ? "" : " × \(f.count)"
                    return Field(name: String(f.name), detail: "\(type)\(f.size)\(count)")
                }
                headerWarnings = i.warnings.map(Info.warning)
            }
            if i.hasLas {
                let l = i.las
                let extra = l.extraBytes > 0 ? " (\(l.extraBytes) extra)" : ""
                las.append(("Record Length", "\(l.recordLength) bytes\(extra)"))
                if !String(l.systemIdentifier).isEmpty { las.append(("System", String(l.systemIdentifier))) }
                if !String(l.generatingSoftware).isEmpty { las.append(("Software", String(l.generatingSoftware))) }
                if l.creationYear > 0 { las.append(("Created", "Day \(l.creationDay) of \(l.creationYear)")) }
                las.append(("File Source ID", "\(l.fileSourceId)"))
                las.append(("Scale", Info.triple(l.scale)))
                las.append(("Offset", Info.triple(l.offset)))
                las.append(("Header Min", Formatting.coordinates(l.headerMin, horizontal: h, vertical: v)))
                las.append(("Header Max", Formatting.coordinates(l.headerMax, horizontal: h, vertical: v)))
                las.append(("Withheld", i.loaded ? i.withheldPointCount.formatted(.number) : "—"))

                hasCoordinateSystem = true
                let c = i.crs
                if c.source == .None {
                    crs.append(("Name", "None"))
                } else {
                    crs.append(("Name", String(c.name).isEmpty ? "—" : String(c.name)))
                    crs.append(("EPSG", c.epsg > 0 ? "\(c.epsg)" : "—"))
                    if c.verticalEpsg > 0 || !String(c.verticalName).isEmpty {
                        let code = c.verticalEpsg > 0 ? "EPSG \(c.verticalEpsg)" : ""
                        crs.append(("Vertical", [String(c.verticalName), code].filter { !$0.isEmpty }.joined(separator: " · ")))
                    }
                    crs.append(("Source", c.source == .Wkt ? "WKT" : "GeoTIFF"))
                    wkt = String(c.wkt)
                }
                crs.append(("Horizontal Units", Formatting.unitName(h)))
                crs.append(("Vertical Units", Formatting.unitName(v)))
                if h.kind == .Unspecified { unitsNote = "Units not specified · assumed metres" }
                if c.geographic { unitsNote = Formatting.geographicNote(h) }
            }
            if s.hud.status == .Failed && s.hud.selected == i.file && !i.loaded {
                failure = "Couldn’t read the file: "
                    + Formatting.fileError(s.hud.failure, detail: String(s.hud.failureDetail), format: i.fileFormat,
                                           requiredBytes: s.hud.requiredBytes, budgetBytes: s.perf.memoryBudgetBytes)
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
            sourceMin = Formatting.coordinates(i.sourceBoundsMin, horizontal: h, vertical: v)
            sourceMax = Formatting.coordinates(i.sourceBoundsMax, horizontal: h, vertical: v)
            robustMin = Formatting.coordinates(i.robustBoundsMin, horizontal: h, vertical: v)
            robustMax = Formatting.coordinates(i.robustBoundsMax, horizontal: h, vertical: v)
            origin = Formatting.coordinates(i.origin, horizontal: h, vertical: v)
            sourceSpacing = Info.length(i.sourceQuantization)  // metres (SPEC 8.1)
            // Local magnitudes and their float32 spacing in the file's units: x / y
            // and z apart when the units differ (geographic: degrees and metres).
            if Formatting.unitSymbol(h) == Formatting.unitSymbol(v) {
                let magnitude = max(i.maxLocalHorizontal, i.maxLocalVertical)
                let spacing = max(i.displayQuantizationHorizontal, i.displayQuantizationVertical)
                localMagnitudes = [("Max Local Magnitude", Info.length(magnitude, unit: h))]
                coordinateNote = "Display-reconstructed coordinates; spacing ≈ \(Info.length(spacing, unit: h))."
            } else {
                localMagnitudes = [("Max Local Magnitude XY", Info.length(i.maxLocalHorizontal, unit: h)),
                                   ("Max Local Magnitude Z", Info.length(i.maxLocalVertical, unit: v))]
                var horizontalSpacing = Info.length(i.displayQuantizationHorizontal, unit: h)
                // Angular spacings this small are unreadable: add the core's metres (≈, SPEC 8.1).
                if i.crs.geographic && i.displayQuantizationHorizontalMetres > 0 {
                    horizontalSpacing += " (≈ \(Info.length(i.displayQuantizationHorizontalMetres)))"
                }
                coordinateNote = "Display-reconstructed coordinates; spacing ≈ \(horizontalSpacing) in XY, "
                    + "\(Info.length(i.displayQuantizationVertical, unit: v)) in Z."
            }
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

        /// "LAS 1.4 · Point Format 7", "LAZ 1.4 · Point Format 6".
        static func lasFormat(_ l: pointloom.LasHeaderInfo) -> String {
            "\(l.compressed ? "LAZ" : "LAS") \(l.versionMajor).\(l.versionMinor) · Point Format \(l.pointFormat)"
        }

        private static func formatPickedLabel(_ value: UInt32, isLas: Bool) -> String {
            guard isLas, let name = Formatting.asprsClassName(value) else { return "\(value)" }
            return "\(value) (\(name))"
        }

        static func triple(_ v: pointloom.Vec3d) -> String {
            [v.x, v.y, v.z].map { $0.formatted(.number.grouping(.never).precision(.significantDigits(1...12))) }
                .joined(separator: ", ")
        }

        /// Header warnings in words (SPEC 8.1; the core gives codes).
        static func warning(_ w: pointloom.HeaderWarningInfo) -> String {
            let token = String(w.token)
            switch w.kind {
            case .UnknownKeyword: return "Unknown header keyword “\(token)” (line \(w.line)) was skipped."
            case .DuplicateFieldName: return "Field “\(token)” appears more than once; the first one is used."
            case .FieldRoleIgnored: return "Field “\(token)” can’t be displayed; it is only listed."
            case .FieldDropped: return "Field “\(token)” has COUNT 0 and was removed."
            case .PointFormatVersion:
                let parts = token.split(separator: "/")
                if parts.count == 2 { return "Point format \(parts[1]) isn’t defined in LAS \(parts[0]); it was read anyway." }
                return "The point format isn’t defined for this LAS version; it was read anyway."
            case .VlrOverflow: return "A VLR runs past the point data; the remaining VLRs weren’t read."
            case .VlrSkipped: return "A VLR (\(token)) is too large and wasn’t read."
            case .EvlrSkipped: return "An EVLR (\(token)) couldn’t be read."
            case .CrsInvalid: return "The \(token) coordinate system record couldn’t be read."
            case .ExtraBytesMismatch: return "The extra bytes description doesn’t match the records; they are listed as raw bytes."
            default: return "Header warning (\(token))."
            }
        }

        /// A length in the file's units: metres as below, other units labelled.
        static func length(_ value: Double, unit: pointloom.AxisUnitInfo) -> String {
            if unit.kind == .Unspecified || unit.kind == .Metre { return length(value) }
            if unit.kind == .Degree { return "\(value.formatted(.number.precision(.significantDigits(3))))°" }
            return "\(value.formatted(.number.precision(.significantDigits(3)))) \(Formatting.unitSymbol(unit))"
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
