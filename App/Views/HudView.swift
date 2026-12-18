import PointLoomBridge
import SwiftUI

extension View {
    @ViewBuilder
    func floatingGlass(radius: CGFloat = 11) -> some View {
        let shape = RoundedRectangle(cornerRadius: radius, style: .continuous)
        if #available(macOS 26, *) {
            glassEffect(.regular, in: shape)
        } else {
            background(.regularMaterial, in: shape)
                .overlay(shape.strokeBorder(Color.primary.opacity(0.14), lineWidth: 0.5))
        }
    }
}

enum HudStyle {
    // The axis occupies the bottom-right 100 pt including the HUD's 12 pt inset.
    static let axisInset: CGFloat = 88
}

/// Viewport HUD (SPEC 9.4). Formats the core's structured HudInfo into text
/// (SPEC 3.2: the core never produces sentences). The file name and status
/// at the top-left (HudInfoPanel) and the toast (HudToast) are laid out with
/// the performance panel by HudTopRow.
struct HudView: View {
    /// The model, not its snapshot: a view stores only Swift values or
    /// references, never the C++ snapshot itself (SwiftUI compares stored view
    /// properties field by field, and C++ structs holding strings and vectors
    /// crashed that comparison in Xcode previews).
    let model: EngineModel
    let sidebarVisible: Bool
    private var snapshot: pointloom.UiSnapshot { model.snapshot }
    @State private var hintsVisible = true
    @State private var hintGeneration = 0

    var body: some View {
        ZStack {
            if snapshot.hudVisible {
                VStack {
                    Spacer()
                    HStack(alignment: .bottom, spacing: 0) {
                        if snapshot.hasData {
                            LegendView(legend: LegendView.Data(snapshot), sidebarVisible: sidebarVisible)
                                .layoutPriority(1)
                        }
                        Spacer(minLength: 0)
                        if hintsVisible && snapshot.workspaceKind != .None {
                            ViewThatFits(in: .horizontal) {
                                hints("↑↓ Switch · ←→ Rotate · F Fit Active · R Reset View · P Pick Pivot · ⌥P Reset Pivot · 1–5 Color · O Overlay · H Hide HUD")
                                hints("F Fit Active · P Pick Pivot · ⌥P Reset Pivot")
                                Color.clear.frame(width: 0, height: 0)
                            }
                            .transition(.opacity)
                        }
                    }
                    .padding(.trailing, HudStyle.axisInset)
                }
            }
        }
        .padding(12)
        .allowsHitTesting(false)
        .onChange(of: snapshot.hud.selected) { _, _ in showHints() }
        .onAppear { showHints() }
    }

    private func hints(_ text: String) -> some View {
        Text(text)
            .accessibilityLabel(Formatting.keyHintsAccessibilityLabel)
            .font(.caption)
            .foregroundStyle(.secondary)
            .padding(.horizontal, 8)
            .padding(.vertical, 4)
            .floatingGlass()
            .padding(.leading, 8)
    }

    /// Key hints fade out after 3 seconds without switching files.
    private func showHints() {
        hintGeneration += 1
        let generation = hintGeneration
        withAnimation(.easeOut(duration: 0.15)) { hintsVisible = true }
        Task { @MainActor in
            try? await Task.sleep(for: .seconds(3))
            if hintGeneration == generation { withAnimation(.easeIn(duration: 0.4)) { hintsVisible = false } }
        }
    }
}

/// Overlay keeps the active name visible alongside the number of checked clouds.
struct HudInfoPanel: View {
    let model: EngineModel
    var sidebarVisible = false
    @Environment(\.colorScheme) private var colorScheme

    var body: some View {
        let snapshot = model.snapshot
        let hud = snapshot.hud
        let name = hud.displayed != 0 ? String(hud.displayedName) : String(hud.selectedName)
        let compact = sidebarVisible && hud.index > 0 && hud.status == .Idle && hud.displayed != 0
            && hud.displayed == hud.selected && !hud.displayedRemoved
        let lines = Formatting.hudLines(snapshot, compact: compact)
        if snapshot.hudVisible && (!name.isEmpty || !lines.isEmpty || hud.alignmentNotVerified) {
            VStack(alignment: .leading, spacing: 2) {
                if snapshot.mode == .Overlay && hud.visibleCount > 0 {
                    HStack {
                        if !name.isEmpty {
                            Text(name).font(.headline).lineLimit(1).truncationMode(.middle)
                        }
                        Text("\(hud.visibleCount) visible")
                            .font(.caption.monospacedDigit())
                            .foregroundStyle(.secondary)
                            .fixedSize()
                    }
                } else if !compact && !name.isEmpty {
                    Text(name).font(.headline).lineLimit(1).truncationMode(.middle)
                }
                ForEach(Array(lines.enumerated()), id: \.offset) { index, line in
                    Text(line)
                        .font(.callout)
                        .monospacedDigit()
                        .foregroundStyle(index == 0 && snapshot.hasData ? .primary : .secondary)
                }
                if hud.alignmentNotVerified {
                    Label("Alignment not verified", systemImage: "exclamationmark.triangle")
                        .font(.callout)
                        .foregroundStyle(colorScheme == .dark ? Color.yellow : Color(.sRGB, red: 0.68, green: 0.31, blue: 0.0, opacity: 1.0))
                }
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 6)
            .floatingGlass()
            .frame(maxWidth: 520, alignment: .leading)
            .accessibilityElement(children: .combine)
        }
    }
}

/// The short notice at the top-centre of the viewport (SPEC 9.4), faded out
/// after 2 seconds; hidden with the HUD. HudTopRow moves it under the panels
/// when it would cover them.
struct HudToast: View {
    let model: EngineModel
    @State private var text: String?
    @State private var serial: UInt64 = 0

    var body: some View {
        let snapshot = model.snapshot
        ZStack {
            if let text, snapshot.hudVisible {
                Text(text)
                    .font(.callout)
                    .padding(.horizontal, 10)
                    .padding(.vertical, 5)
                    .floatingGlass()
                    .transition(.opacity)
            }
        }
        .onChange(of: snapshot.hud.toast.serial) { _, serial in show(serial: serial) }
    }

    private func show(serial: UInt64) {
        let hud = model.snapshot.hud
        guard let text = Formatting.toast(hud.toast.kind, hud: hud) else { return }
        self.serial = serial
        withAnimation(.easeOut(duration: 0.15)) { self.text = text }
        // VoiceOver says it too: the notice fades out on its own.
        AccessibilityNotification.Announcement(text).post()
        Task { @MainActor in
            try? await Task.sleep(for: .seconds(2))
            if self.serial == serial { withAnimation(.easeIn(duration: 0.3)) { self.text = nil } }
        }
    }
}

/// Which part of the viewport's top row a view is (HudTopRow).
enum HudTopRowSlot {
    case info, toast, performance
}

private struct HudTopRowSlotKey: LayoutValueKey {
    static let defaultValue = HudTopRowSlot.info
}

extension View {
    func hudTopRowSlot(_ slot: HudTopRowSlot) -> some View {
        layoutValue(key: HudTopRowSlotKey.self, value: slot)
    }
}

/// The top of the viewport: the HUD's panel at the top-left, the performance
/// panel at the top-right and the toast at the top-centre. When the panels do
/// not fit side by side (a narrow window, the Inspector open), the
/// performance panel goes under the HUD's, still at the right; the toast goes
/// under whichever panel it would cover. Nothing covers anything else.
struct HudTopRow: Layout {
    var spacing: CGFloat = 8

    struct Arrangement: Equatable {
        var info: CGRect
        var toast: CGRect
        var performance: CGRect
        var size: CGSize
    }

    /// Where the parts go within `width`, given the sizes they take there.
    /// An empty part (the HUD hidden, no toast) takes no room.
    static func arrange(info: CGSize, toast: CGSize = .zero, performance: CGSize, width: CGFloat,
                        spacing: CGFloat) -> Arrangement {
        let hasInfo = info.width > 0 && info.height > 0
        let sideBySide = !hasInfo || info.width + spacing + performance.width <= width
        let infoRect = CGRect(origin: .zero, size: info)
        let performanceRect = CGRect(origin: CGPoint(x: width - performance.width, y: sideBySide ? 0 : info.height + spacing),
                                     size: performance)
        var toastRect = CGRect(origin: CGPoint(x: max(0, (width - toast.width) / 2), y: 0), size: toast)
        if toast.width > 0 {
            for panel in [infoRect, performanceRect].sorted(by: { $0.minY < $1.minY })
            where panel.width > 0 && panel.height > 0 && toastRect.intersects(panel.insetBy(dx: -spacing, dy: -spacing)) {
                toastRect.origin.y = panel.maxY + spacing
            }
        }
        let height = [infoRect, toastRect, performanceRect].map(\.maxY).max() ?? 0
        return Arrangement(info: infoRect, toast: toastRect, performance: performanceRect,
                           size: CGSize(width: width, height: height))
    }

    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) -> CGSize {
        // Never taller than offered: text wrapped at a minimum-size proposal
        // must not ask for more room than the viewport has.
        let size = measure(proposal.width, subviews).size
        return CGSize(width: size.width, height: min(size.height, proposal.height ?? .infinity))
    }

    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) {
        let a = measure(bounds.width, subviews)
        for subview in subviews {
            let rect = switch subview[HudTopRowSlotKey.self] {
            case .info: a.info
            case .toast: a.toast
            case .performance: a.performance
            }
            subview.place(at: CGPoint(x: bounds.minX + rect.minX, y: bounds.minY + rect.minY),
                          proposal: ProposedViewSize(width: rect.width, height: rect.height))
        }
    }

    private func measure(_ proposedWidth: CGFloat?, _ subviews: Subviews) -> Arrangement {
        func natural(_ slot: HudTopRowSlot) -> CGSize {
            subviews.first { $0[HudTopRowSlotKey.self] == slot }?.sizeThatFits(.unspecified) ?? .zero
        }
        let width = proposedWidth ?? (natural(.info).width + spacing + natural(.performance).width)
        // Each part at its natural width, at most the row's; its height at that width.
        func fitted(_ slot: HudTopRowSlot) -> CGSize {
            guard let subview = subviews.first(where: { $0[HudTopRowSlotKey.self] == slot }) else { return .zero }
            return subview.sizeThatFits(ProposedViewSize(width: min(subview.sizeThatFits(.unspecified).width, width), height: nil))
        }
        return Self.arrange(info: fitted(.info), toast: fitted(.toast), performance: fitted(.performance),
                            width: width, spacing: spacing)
    }
}

enum Formatting {
    /// The key hints, spelled out for VoiceOver.
    static let keyHintsAccessibilityLabel = "Keys: up and down arrows switch files, left and right arrows rotate, "
        + "F fits the active cloud, R resets the view, P picks a pivot, Option P resets the pivot, "
        + "1 to 5 choose the color, O toggles overlay, H hides the HUD"

    /// The colour bar for VoiceOver: "Height legend, 0.0 m to 18.3 m".
    static func legendAccessibilityLabel(_ legend: LegendView.Data) -> String {
        let name = legend.mode == .Height ? "Height" : "Intensity"
        let low = legendValue(legend.low, mode: legend.mode, heightUnit: legend.heightUnit)
        let high = legendValue(legend.high, mode: legend.mode, heightUnit: legend.heightUnit)
        return "\(name) legend, \(low) to \(high)"
    }

    /// The viewport for VoiceOver: what it shows.
    static func viewportAccessibilityLabel(_ snapshot: pointloom.UiSnapshot) -> String {
        let hud = snapshot.hud
        guard snapshot.hasData else { return "Point cloud view, empty" }
        if snapshot.mode == .Overlay { return "Point cloud view, overlay, active cloud \(String(hud.displayedName))" }
        return hud.displayed != 0 ? "Point cloud view, \(String(hud.displayedName))" : "Point cloud view"
    }

    /// Lines under the file name: counts and size, then the status.
    static func hudLines(_ s: pointloom.UiSnapshot, compact: Bool = false) -> [String] {
        let hud = s.hud
        var lines: [String] = []
        // Overlay mode: the counts describe the active cloud, once it is on screen.
        if s.hasData && (s.mode == .Single || hud.displayed != 0) {
            var parts: [String] = []
            if hud.total > 0 && hud.displayed == hud.selected && hud.index > 0 {
                let position = "\(Int(hud.index).formatted()) of \(Int(hud.total).formatted())"
                parts.append(s.mode == .Overlay ? "Active file \(position)" : position)
            }
            if !compact {
                parts.append("\(hud.loadedPointCount.formatted(.number)) pts")
            }
            parts.append(extent(hud.extent, horizontal: hud.horizontalUnit, vertical: hud.verticalUnit,
                                geographic: hud.geographic))
            lines.append(parts.joined(separator: " · "))
        }
        let selectedName = String(hud.selectedName)
        let displayedName = String(hud.displayedName) + (hud.displayedRemoved ? " (removed)" : "")
        switch hud.status {
        case .Loading:
            if hud.displayed != 0 && hud.displayed != hud.requested && !displayedName.isEmpty {
                lines.append("Loading \(selectedName) · showing \(displayedName)")
            } else if hud.displayed != 0 && hud.displayed == hud.requested {
                lines.append("Reloading…")
            } else {
                lines.append("Loading…")  // the title already names the file
            }
        case .Failed:
            let reason = fileError(hud.failure, detail: String(hud.failureDetail), format: hud.selectedFormat,
                                   requiredBytes: hud.requiredBytes, budgetBytes: s.perf.memoryBudgetBytes)
            if hud.displayed != 0 && hud.displayed != hud.selected && !displayedName.isEmpty {
                // SPEC 9.4: the dimmed cloud on screen is another file.
                lines.append("Failed to load \(selectedName) · showing \(displayedName)")
                lines.append(sentence(reason))
            } else {
                lines.append("Couldn’t read \(selectedName): \(reason)")
            }
        case .Cancelled:
            lines.append("Loading cancelled")
        case .NoPoints:
            lines.append("No points")
        case .Subset:
            lines.append("Subset · \(subsetPercent(loaded: hud.loadedPointCount, source: hud.sourcePointCount)) of points")
        case .NoVisibleClouds:
            lines.append("No visible clouds")
        default:
            break
        }
        if s.hasData && hud.geographic {
            lines.append(geographicNote(hud.horizontalUnit))
        }
        if s.hasData && hud.coarseQuantization {  // decided by the core (SPEC 8.1)
            lines.append("Source spacing ≈ \(spacing(Double(hud.sourceQuantization)))")
        }
        if s.workspaceKind != .None && !s.hasData && hud.status == .Idle && !s.scanning && s.totalFiles == 0 {
            lines.append("No point cloud files")
        }
        if s.pickingPivot {
            lines.append("Click a point to set the pivot · Esc to cancel")
        }
        return lines
    }

    static func spacing(_ metres: Double) -> String {
        metres >= 1 ? "\(metres.formatted(.number.precision(.significantDigits(2)))) m"
                    : "\((metres * 100).formatted(.number.precision(.significantDigits(2)))) cm"
    }

    static func toast(_ kind: pointloom.ToastKind, hud: pointloom.HudInfo) -> String? {
        switch kind {
        case .FileReloaded: return "File changed · reloading"
        case .NoPoints: return "No points"
        case .KeptView: return "Kept view"
        case .Framed: return "Framed"
        case .FramedDifferentArea: return "Framed · different area"
        case .FramedOutOfView: return "Framed · out of view"
        case .NoPointHere: return "No point here"
        case .PivotReset: return "Pivot reset to active cloud center"
        case .PivotSet:
            let digits = coordinateDigits(sourceQuantizationMetres: Double(hud.sourceQuantization))
            return "Pivot · \(coordinates(hud.pivotWorld, horizontal: hud.horizontalUnit, vertical: hud.verticalUnit, fractionDigits: digits))"
        case .NoIntensity: return "This file has no intensity"
        case .NoColors: return "This file has no colors"
        case .NoLabels: return "This file has no labels"
        case .NotEnoughMemory: return "Not enough memory · hide other clouds first"
        case .CloudsHidden: return "Not enough memory · some clouds were left hidden"
        case .AddedOutsideView: return "Added cloud is outside the current view. Press ⇧F to fit all."
        default: return nil
        }
    }

    /// The label of a coordinate unit (SPEC 8.1): metres when unspecified.
    static func unitSymbol(_ unit: pointloom.AxisUnitInfo) -> String {
        switch unit.kind {
        case .Foot: return "ft"
        case .UsSurveyFoot: return "US ft"
        case .Degree: return "°"
        case .Other:
            let name = String(unit.name)
            return name.isEmpty ? "units" : name
        default: return "m"
        }
    }

    /// The unit's name for the Inspector ("US survey foot").
    static func unitName(_ unit: pointloom.AxisUnitInfo) -> String {
        switch unit.kind {
        case .Metre: return "metre"
        case .Foot: return "foot"
        case .UsSurveyFoot: return "US survey foot"
        case .Degree: return "degree"
        case .Other: return String(unit.name).isEmpty ? "other" : String(unit.name)
        default: return "not specified"
        }
    }

    static func geographicNote(_ horizontal: pointloom.AxisUnitInfo) -> String {
        let unit = horizontal.kind == .Degree ? "degrees" : unitName(horizontal)
        return "Geographic coordinates (\(unit)) · not reprojected"
    }

    /// Preserve small angular ranges in every geographic unit, including grads.
    static func measure(_ value: Double, _ unit: pointloom.AxisUnitInfo, angular: Bool = false) -> String {
        let number = angular || unit.kind == .Degree
            ? value.formatted(.number.precision(.significantDigits(1...4)))
            : value.formatted(.number.precision(.fractionLength(0)))
        return unit.kind == .Degree ? "\(number)°" : "\(number) \(unitSymbol(unit))"
    }

    /// The HUD's size line, in the active cloud's units: "412 × 86 × 52 m",
    /// or per axis when x / y and z differ ("412 ft × 86 ft × 52 m").
    static func extent(_ e: pointloom.Vec3d, horizontal: pointloom.AxisUnitInfo, vertical: pointloom.AxisUnitInfo,
                       geographic: Bool = false) -> String {
        let h = unitSymbol(horizontal)
        if h == unitSymbol(vertical) && !geographic && horizontal.kind != .Degree {
            let size = [e.x, e.y, e.z].map { $0.rounded().formatted(.number.precision(.fractionLength(0))) }
                .joined(separator: " × ")
            return "\(size) \(h)"
        }
        return [measure(e.x, horizontal, angular: geographic), measure(e.y, horizontal, angular: geographic),
                measure(e.z, vertical)].joined(separator: " × ")
    }

    /// Display-reconstructed coordinates, millimetre resolution (degrees to
    /// 1e-7, about 1 cm), without grouping (UTM values are read digit by
    /// digit). Metres are not labelled; other units are.
    /// Decimal places for linear coordinates: 4 (0.1 mm) when the source
    /// quantization is at most 0.5 mm (e.g. DJI Terra 0.1 mm LAS), else 3 (1 mm).
    static func coordinateDigits(sourceQuantizationMetres: Double) -> Int {
        (sourceQuantizationMetres > 0 && sourceQuantizationMetres <= 0.0005) ? 4 : 3
    }

    static func coordinates(_ p: pointloom.Vec3d, horizontal: pointloom.AxisUnitInfo = .init(),
                            vertical: pointloom.AxisUnitInfo = .init(), fractionDigits: Int = 3) -> String {
        let d = max(0, min(fractionDigits, 7))
        let fmt = "%.\(d)f"
        let z = String(format: fmt, unsignedZero(p.z, digits: d))
        if horizontal.kind == .Degree {
            let zUnit = unitSymbol(vertical)
            return String(format: "%.7f°, %.7f°, ", unsignedZero(p.x, digits: 7), unsignedZero(p.y, digits: 7))
                + "\(z) \(zUnit)"
        }
        let xy = String(format: "\(fmt), \(fmt)", unsignedZero(p.x, digits: d), unsignedZero(p.y, digits: d))
        let h = unitSymbol(horizontal), v = unitSymbol(vertical)
        if h == "m" && v == "m" { return "\(xy), \(z)" }
        if h == v { return "\(xy), \(z) \(h)" }
        return "\(xy) \(h), \(z) \(v)"
    }

    /// Ends of the colour bar: heights in the active cloud's vertical unit,
    /// raw values for Intensity.
    static func legendValue(_ value: Double, mode: pointloom.ColorMode, heightUnit: String = "m") -> String {
        if mode == .Height {
            return "\(unsignedZero(value, digits: 1).formatted(.number.precision(.fractionLength(1)))) \(heightUnit)"
        }
        return unsignedZero(value, digits: 2).formatted(.number.precision(.fractionLength(0...2)))
    }

    /// Zero for a value that shows as zero with `digits` decimals, so a range
    /// that starts a float rounding below 0 reads "0.0 m", not "-0.0 m";
    /// negatives that remain visible keep their sign. Rounds like the
    /// formatters (to nearest, ties to even).
    static func unsignedZero(_ value: Double, digits: Int) -> Double {
        let scale = pow(10, Double(digits))
        return (value * scale).rounded(.toNearestOrEven) == 0 ? 0 : value
    }

    /// ASPRS standard class names (LAS 1.4 R15).
    static func asprsClassName(_ value: UInt32) -> String? {
        switch value {
        case 0: return "Created, Never Classified"
        case 1: return "Unclassified"
        case 2: return "Ground"
        case 3: return "Low Vegetation"
        case 4: return "Medium Vegetation"
        case 5: return "High Vegetation"
        case 6: return "Building"
        case 7: return "Low Point (Noise)"
        case 8, 12, 23...63: return "Reserved"
        case 9: return "Water"
        case 10: return "Rail"
        case 11: return "Road Surface"
        case 13: return "Wire – Guard (Shield)"
        case 14: return "Wire – Conductor (Phase)"
        case 15: return "Transmission Tower"
        case 16: return "Wire-Structure Connector (Insulator)"
        case 17: return "Bridge Deck"
        case 18: return "High Noise"
        case 19: return "Overhead Structure"
        case 20: return "Ignored Ground"
        case 21: return "Snow"
        case 22: return "Temporal Exclusion"
        case 64...255: return "User Definable"
        default: return nil
        }
    }

    /// "Subset · 33% of points" (SPEC 8.1).
    static func subsetPercent(loaded: UInt64, source: UInt64) -> String {
        guard source > 0 else { return "—" }
        let fraction = Double(loaded) / Double(source)
        return fraction.formatted(.percent.precision(.fractionLength(fraction < 0.1 ? 1 : 0)))
    }

    static func bytes(_ count: UInt64) -> String {
        ByteCountFormatter.string(fromByteCount: Int64(clamping: count), countStyle: .memory)
    }

    /// Capitalizes the first letter of a reason ("the file is truncated").
    static func sentence(_ text: String) -> String {
        text.prefix(1).uppercased() + text.dropFirst()
    }

    /// Why a file could not be read; the memory-budget case says how much it needs.
    static func fileError(_ error: pointloom.FileError, detail: String = "", format: pointloom.FileFormat = .Unknown,
                          requiredBytes: UInt64, budgetBytes: UInt64) -> String {
        if error == .ExceedsMemoryBudget {
            return "it needs \(bytes(requiredBytes)) of memory; the budget is \(bytes(budgetBytes))"
        }
        return fileError(error, detail: detail, format: format)
    }

    /// The reason, naming the format where it is format-specific (SPEC 9.4).
    static func fileError(_ error: pointloom.FileError, detail: String = "", format: pointloom.FileFormat = .Unknown) -> String {
        let las = format == .Las || format == .Laz
        switch error {
        case .NotFound: return "the file can’t be found"
        case .IoError: return "the file can’t be read"
        case .InvalidHeader: return las ? "the LAS header isn’t valid" : "the PCD header isn’t valid"
        case .UnsupportedDataFormat: return "this DATA format isn’t supported"
        case .UnsupportedFieldType: return "a field type isn’t supported"
        case .MissingCoordinates: return "the file has no usable x, y and z fields"
        case .PointCountMismatch:
            return las ? "the point counts in the LAS header don’t match" : "WIDTH × HEIGHT doesn’t match POINTS"
        case .NotLas: return "it isn’t a LAS file"
        case .UnsupportedVersion: return "LAS \(detail.isEmpty ? "version" : detail) isn’t supported"
        case .UnsupportedPointFormat: return "LAS point format \(detail) isn’t supported"
        case .LazUnsupported: return "LAZ isn’t supported yet"
        case .TooLarge: return "the file is too large"
        case .Truncated: return "the file is truncated"
        case .CorruptData: return "the point data is damaged"
        case .Changed: return "the file kept changing while it was read"
        case .OutOfMemory: return "there isn’t enough memory"
        case .ExceedsMemoryBudget: return "it doesn’t fit in the memory budget"
        default: return "an internal error occurred"
        }
    }

    static func rowDetail(_ row: FileItem) -> String {
        var parts: [String] = []
        if !row.subfolder.isEmpty { parts.append(row.subfolder) }
        if let tag = formatTag(row.format, major: row.versionMajor, minor: row.versionMinor) { parts.append(tag) }
        if row.pointCount > 0 {
            parts.append("\(row.pointCount.formatted(.number.notation(.compactName).precision(.significantDigits(2)))) pts")
        }
        parts.append(ByteCountFormatter.string(fromByteCount: Int64(clamping: row.fileBytes), countStyle: .file))
        return parts.joined(separator: " · ")
    }

    /// "LAS 1.4" / "LAZ 1.4" for LAS rows (the version once the header is read);
    /// PCD rows have no tag (SPEC 9.4).
    static func formatTag(_ format: pointloom.FileFormat, major: UInt8, minor: UInt8) -> String? {
        let name: String
        switch format {
        case .Las: name = "LAS"
        case .Laz: name = "LAZ"
        default: return nil
        }
        return major > 0 ? "\(name) \(major).\(minor)" : name
    }

    /// The file name with the search matches (UTF-8 byte ranges) emphasized.
    static func highlighted(_ name: String, ranges: [Range<Int>]) -> AttributedString {
        var text = AttributedString(name)
        let utf8 = name.utf8
        for range in ranges {
            guard range.lowerBound >= 0, range.upperBound <= utf8.count,
                  let lower = utf8.index(utf8.startIndex, offsetBy: range.lowerBound, limitedBy: utf8.endIndex),
                  let upper = utf8.index(utf8.startIndex, offsetBy: range.upperBound, limitedBy: utf8.endIndex),
                  let attributed = Range(lower..<upper, in: text)
            else { continue }
            text[attributed].font = .body.bold()
            text[attributed].backgroundColor = Color.yellow.opacity(0.35)
        }
        return text
    }
}

/// The colour legend (SPEC 9.4, bottom left): a colour bar with the real
/// values at both ends for Height and Intensity, the classes present and their
/// point counts for Label, the visible clouds for By Cloud (overlay mode). The
/// colours come from the core.
struct LegendView: View {
    /// Plain Swift values taken from the snapshot's LegendInfo.
    struct Class: Equatable {
        var value: UInt32
        var points: UInt64
        var color: Color
    }

    struct Cloud: Equatable {
        var file: UInt64
        var name: String
        var color: Color
        var active: Bool
    }

    struct Data: Equatable {
        var mode: pointloom.ColorMode = .Height
        var available = false
        var low = 0.0
        var high = 0.0
        var ramp: [Color] = []
        var classes: [Class] = []
        var untrackedLabelPoints: UInt64 = 0
        var asprs = false
        var heightUnit = "m"  // the active cloud's vertical unit
        /// By Cloud: at most 12 lines with "+ N more" (the core picks them).
        var clouds: [Cloud] = []
        var moreClouds = 0

        init() {}

        init(_ s: pointloom.UiSnapshot) {
            let legend = s.legend
            mode = legend.mode
            available = legend.available
            low = legend.low
            high = legend.high
            ramp = legend.ramp.map(LegendView.color)
            classes = legend.classes.map { Class(value: $0.value, points: $0.points, color: LegendView.color($0.color)) }
            untrackedLabelPoints = legend.untrackedLabelPoints
            asprs = legend.labelPalette == .Asprs
            heightUnit = Formatting.unitSymbol(legend.heightUnit)
            clouds = legend.clouds.map { cloud in
                var name = String(cloud.name)
                if cloud.error != .None {
                    name += cloud.error == .NotFound ? " (missing)" : " (failed)"
                }
                return Cloud(file: cloud.file, name: name, color: LegendView.color(cloud.color), active: cloud.active)
            }
            moreClouds = Int(legend.moreClouds)
        }
    }

    let legend: Data
    var sidebarVisible = false

    private static let maxClassRows = 12

    private func panel<Content: View>(@ViewBuilder content: () -> Content) -> some View {
        return content()
            .font(.caption)
            .padding(8)
            .floatingGlass()
            .accessibilityElement(children: .combine)
    }

    var body: some View {
        if legend.available && (legend.mode == .Height || legend.mode == .Intensity) {
            panel { colorBar }
                .accessibilityLabel(Formatting.legendAccessibilityLabel(legend))
        } else if legend.mode == .Label && (!legend.classes.isEmpty || legend.untrackedLabelPoints > 0) {
            panel {
                ViewThatFits(in: .horizontal) {
                    classList.fixedSize(horizontal: true, vertical: false)
                    classList
                }
            }
        } else if legend.mode == .ByCloud && !sidebarVisible && !legend.clouds.isEmpty {
            panel { cloudList }
        }
    }

    private var cloudList: some View {
        VStack(alignment: .leading, spacing: 2) {
            Text("Cloud")
                .foregroundStyle(.secondary)
            ForEach(legend.clouds, id: \.file) { cloud in
                HStack(spacing: 6) {
                    RoundedRectangle(cornerRadius: 2)
                        .fill(cloud.color)
                        .frame(width: 10, height: 10)
                    Text(cloud.name)
                        .fontWeight(cloud.active ? .bold : .regular)
                        .lineLimit(1)
                        .truncationMode(.middle)
                }
            }
            if legend.moreClouds > 0 {
                Text("+ \(legend.moreClouds.formatted()) more")
                    .foregroundStyle(.secondary)
            }
        }
        .font(.callout)
        .frame(minWidth: 168, maxWidth: 280, alignment: .leading)
    }

    private var colorBar: some View {
        VStack(alignment: .leading, spacing: 3) {
            Text(legend.mode == .Height ? "Height" : "Intensity")
                .font(.caption)
                .foregroundStyle(.secondary)
            LinearGradient(colors: legend.ramp, startPoint: .leading, endPoint: .trailing)
                .frame(width: 168, height: 8)
                .clipShape(RoundedRectangle(cornerRadius: 2))
            HStack {
                Text(Formatting.legendValue(legend.low, mode: legend.mode, heightUnit: legend.heightUnit))
                Spacer()
                Text(Formatting.legendValue(legend.high, mode: legend.mode, heightUnit: legend.heightUnit))
            }
            .monospacedDigit()
        }
        .frame(width: 168)
    }

    private var classList: some View {
        let shown = Array(legend.classes.prefix(Self.maxClassRows))
        let hidden = legend.classes.count - shown.count
        return VStack(alignment: .leading, spacing: 2) {
            Text(legend.asprs ? "Label · ASPRS" : "Label")
                .font(.caption)
                .foregroundStyle(.secondary)
            ForEach(shown, id: \.value) { entry in
                HStack(spacing: 6) {
                    RoundedRectangle(cornerRadius: 2)
                        .fill(entry.color)
                        .frame(width: 10, height: 10)
                    Text(name(entry.value))
                        .fixedSize(horizontal: false, vertical: true)
                    Spacer(minLength: 10)
                    Text(entry.points.formatted(.number))
                        .fixedSize()
                        .foregroundStyle(.secondary)
                }
            }
            if hidden > 0 {
                Text("\(hidden.formatted()) more labels")
                    .foregroundStyle(.secondary)
            }
            if legend.untrackedLabelPoints > 0 {
                Text("Other labels · \(legend.untrackedLabelPoints.formatted(.number)) pts")
                    .foregroundStyle(.secondary)
            }
        }
        .monospacedDigit()
        .frame(minWidth: 168, alignment: .leading)
    }

    private func name(_ value: UInt32) -> String {
        if legend.asprs, let standard = Formatting.asprsClassName(value) { return "\(value) \(standard)" }
        return "\(value)"
    }

    static func color(_ c: pointloom.Color8) -> Color {
        Color(.sRGB, red: Double(c.r) / 255.0, green: Double(c.g) / 255.0, blue: Double(c.b) / 255.0, opacity: 1.0)
    }
}
