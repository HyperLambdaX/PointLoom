import PointloomBridge
import SwiftUI

/// Viewport HUD (SPEC 9.4). Formats the core's structured HudInfo into text
/// (SPEC 3.2: the core never produces sentences). The file name and status
/// at the top-left are HudInfoPanel, laid out with the performance panel
/// (HudTopRow).
struct HudView: View {
    /// The model, not its snapshot: a view stores only Swift values or
    /// references, never the C++ snapshot itself (SwiftUI compares stored view
    /// properties field by field, and C++ structs holding strings and vectors
    /// crashed that comparison in Xcode previews).
    let model: EngineModel
    private var snapshot: pointloom.UiSnapshot { model.snapshot }
    @State private var toastText: String?
    @State private var toastSerial: UInt64 = 0
    @State private var hintsVisible = true
    @State private var hintGeneration = 0

    var body: some View {
        ZStack {
            if snapshot.hudVisible {
                VStack {
                    Spacer()
                    HStack(alignment: .bottom) {
                        if snapshot.hasData {
                            LegendView(legend: LegendView.Data(snapshot))
                                .layoutPriority(1)  // the key hints give way first
                        }
                        Spacer()
                        if hintsVisible && snapshot.workspaceKind != .None {
                            Text("↑↓ Switch · ←→ Rotate · F Fit · R Reset · P Pivot · 1–5 Color · H Hide HUD")
                                .font(.caption)
                                .foregroundStyle(.secondary)
                                .padding(.horizontal, 8)
                                .padding(.vertical, 4)
                                .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 6))
                                .transition(.opacity)
                                // Leave the bottom-right corner to the axis gizmo drawn by the GPU.
                                .padding(.trailing, 84)
                        }
                    }
                }
                if let toastText {
                    VStack {
                        Text(toastText)
                            .font(.callout)
                            .padding(.horizontal, 10)
                            .padding(.vertical, 5)
                            .background(.ultraThinMaterial, in: Capsule())
                            .transition(.opacity)
                        Spacer()
                    }
                }
            }
        }
        .padding(12)
        .allowsHitTesting(false)
        .onChange(of: snapshot.hud.toast.serial) { _, serial in showToast(serial: serial) }
        .onChange(of: snapshot.hud.selected) { _, _ in showHints() }
        .onAppear { showHints() }
    }

    private func showToast(serial: UInt64) {
        guard let text = Formatting.toast(snapshot.hud.toast.kind, hud: snapshot.hud) else { return }
        toastSerial = serial
        withAnimation(.easeOut(duration: 0.15)) { toastText = text }
        Task { @MainActor in
            try? await Task.sleep(for: .seconds(2))
            if toastSerial == serial { withAnimation(.easeIn(duration: 0.3)) { toastText = nil } }
        }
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

/// The HUD's top-left panel: the file name, then counts and size, then the
/// status (loading, failure, subset, ...). Hidden with the HUD (H).
struct HudInfoPanel: View {
    let model: EngineModel

    var body: some View {
        let snapshot = model.snapshot
        let hud = snapshot.hud
        let name = hud.displayed != 0 ? String(hud.displayedName) : String(hud.selectedName)
        let lines = Formatting.hudLines(snapshot)
        if snapshot.hudVisible && (!name.isEmpty || !lines.isEmpty) {
            VStack(alignment: .leading, spacing: 2) {
                if !name.isEmpty {
                    Text(name).font(.headline).lineLimit(1).truncationMode(.middle)
                }
                ForEach(Array(lines.enumerated()), id: \.offset) { index, line in
                    Text(line)
                        .font(.callout)
                        .monospacedDigit()
                        .foregroundStyle(index == 0 && snapshot.hasData ? .primary : .secondary)
                }
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 6)
            .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 8))
            .frame(maxWidth: 520, alignment: .leading)
        }
    }
}

/// The top of the viewport: the HUD's panel at the top-left and the
/// performance panel at the top-right; when the two do not fit side by side
/// (a narrow window, the Inspector open), the performance panel goes under
/// the HUD's, still at the right, so neither covers the other.
struct HudTopRow: Layout {
    var spacing: CGFloat = 8

    struct Arrangement: Equatable {
        var leading: CGRect
        var trailing: CGRect
        var size: CGSize
    }

    /// Where the panels go within `width`, given the sizes they take there.
    /// An empty leading panel (the HUD hidden) leaves the top to the trailing one.
    static func arrange(leading: CGSize, trailing: CGSize, width: CGFloat, spacing: CGFloat) -> Arrangement {
        let hasLeading = leading.width > 0 && leading.height > 0
        let sideBySide = !hasLeading || leading.width + spacing + trailing.width <= width
        let trailingY = sideBySide ? 0 : leading.height + spacing
        return Arrangement(
            leading: CGRect(origin: .zero, size: leading),
            trailing: CGRect(x: width - trailing.width, y: trailingY, width: trailing.width, height: trailing.height),
            size: CGSize(width: width, height: max(leading.height, trailingY + trailing.height)))
    }

    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) -> CGSize {
        // Never taller than offered: text wrapped at a minimum-size proposal
        // must not ask for more room than the viewport has.
        let size = measure(proposal.width, subviews).size
        return CGSize(width: size.width, height: min(size.height, proposal.height ?? .infinity))
    }

    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) {
        let a = measure(bounds.width, subviews)
        for (index, rect) in [a.leading, a.trailing].enumerated() where index < subviews.count {
            subviews[index].place(at: CGPoint(x: bounds.minX + rect.minX, y: bounds.minY + rect.minY),
                                  proposal: ProposedViewSize(width: rect.width, height: rect.height))
        }
    }

    private func measure(_ proposedWidth: CGFloat?, _ subviews: Subviews) -> Arrangement {
        let natural = (0..<2).map { $0 < subviews.count ? subviews[$0].sizeThatFits(.unspecified) : .zero }
        let width = proposedWidth ?? (natural[0].width + spacing + natural[1].width)
        // Each panel at its natural width, at most the row's; its height at that width.
        let fitted = (0..<2).map { index -> CGSize in
            guard index < subviews.count else { return .zero }
            return subviews[index].sizeThatFits(ProposedViewSize(width: min(natural[index].width, width), height: nil))
        }
        return Self.arrange(leading: fitted[0], trailing: fitted[1], width: width, spacing: spacing)
    }
}

enum Formatting {
    /// Lines under the file name: counts and size, then the status.
    static func hudLines(_ s: pointloom.UiSnapshot) -> [String] {
        let hud = s.hud
        var lines: [String] = []
        if s.hasData {
            var parts: [String] = []
            if hud.total > 0 && hud.displayed == hud.selected && hud.index > 0 {
                parts.append("\(Int(hud.index).formatted()) of \(Int(hud.total).formatted())")
            }
            parts.append("\(hud.loadedPointCount.formatted(.number)) pts")
            let e = hud.extent
            let size = [e.x, e.y, e.z].map { Int($0.rounded()).formatted(.number) }.joined(separator: " × ")
            parts.append("\(size) m")
            lines.append(parts.joined(separator: " · "))
        }
        let selectedName = String(hud.selectedName)
        let displayedName = String(hud.displayedName)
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
            let reason = fileError(hud.failure, requiredBytes: hud.requiredBytes, budgetBytes: s.perf.memoryBudgetBytes)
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
        default:
            break
        }
        if s.hasData && hud.sourceQuantization >= 0.01 {
            lines.append("Source spacing ≈ \(spacing(Double(hud.sourceQuantization)))")
        }
        if s.workspaceKind != .None && !s.hasData && hud.status == .Idle && !s.scanning && s.totalFiles == 0 {
            lines.append("No PCD files")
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
        case .PivotSet: return "Pivot · \(coordinates(hud.pivotWorld))"
        case .NoIntensity: return "This file has no intensity"
        case .NoColors: return "This file has no colors"
        case .NoLabels: return "This file has no labels"
        default: return nil
        }
    }

    /// Display-reconstructed coordinates in metres, millimetre resolution,
    /// without grouping (UTM values are read digit by digit).
    static func coordinates(_ p: pointloom.Vec3d) -> String {
        [p.x, p.y, p.z].map { String(format: "%.3f", $0) }.joined(separator: ", ")
    }

    /// Ends of the colour bar: metres for Height, raw values for Intensity.
    static func legendValue(_ value: Double, mode: pointloom.ColorMode) -> String {
        if mode == .Height { return "\(value.formatted(.number.precision(.fractionLength(1)))) m" }
        return value.formatted(.number.precision(.fractionLength(0...2)))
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
    static func fileError(_ error: pointloom.FileError, requiredBytes: UInt64, budgetBytes: UInt64) -> String {
        if error == .ExceedsMemoryBudget {
            return "it needs \(bytes(requiredBytes)) of memory; the budget is \(bytes(budgetBytes))"
        }
        return fileError(error)
    }

    static func fileError(_ error: pointloom.FileError) -> String {
        switch error {
        case .NotFound: return "the file can’t be found"
        case .IoError: return "the file can’t be read"
        case .InvalidHeader: return "the PCD header isn’t valid"
        case .UnsupportedDataFormat: return "this DATA format isn’t supported"
        case .UnsupportedFieldType: return "a field type isn’t supported"
        case .MissingCoordinates: return "the file has no usable x, y and z fields"
        case .PointCountMismatch: return "WIDTH × HEIGHT doesn’t match POINTS"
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
        if row.pointCount > 0 {
            parts.append("\(row.pointCount.formatted(.number.notation(.compactName).precision(.significantDigits(2)))) pts")
        }
        parts.append(ByteCountFormatter.string(fromByteCount: Int64(clamping: row.fileBytes), countStyle: .file))
        return parts.joined(separator: " · ")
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
/// point counts for Label. The colours come from the core.
struct LegendView: View {
    /// Plain Swift values taken from the snapshot's LegendInfo.
    struct Class: Equatable {
        var value: UInt32
        var points: UInt64
        var color: Color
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
            asprs = s.labelPalette == .Asprs
        }
    }

    let legend: Data

    private static let maxClassRows = 12

    var body: some View {
        if legend.available && (legend.mode == .Height || legend.mode == .Intensity) {
            colorBar
        } else if legend.mode == .Label && (!legend.classes.isEmpty || legend.untrackedLabelPoints > 0) {
            classList
        }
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
                Text(Formatting.legendValue(legend.low, mode: legend.mode))
                Spacer()
                Text(Formatting.legendValue(legend.high, mode: legend.mode))
            }
            .font(.caption2)
            .monospacedDigit()
        }
        .frame(width: 168)
        .padding(8)
        .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 8))
        .accessibilityElement(children: .combine)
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
                        .lineLimit(1)
                    Spacer(minLength: 10)
                    Text(entry.points.formatted(.number))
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
        .font(.caption2)
        .monospacedDigit()
        // As wide as the longest name: ASPRS names such as
        // "16 Wire-Structure Connector (Insulator)" must not be cut off.
        .frame(minWidth: 168, alignment: .leading)
        .fixedSize(horizontal: true, vertical: false)
        .padding(8)
        .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 8))
        .accessibilityElement(children: .combine)
    }

    private func name(_ value: UInt32) -> String {
        if legend.asprs, let standard = Formatting.asprsClassName(value) { return "\(value) \(standard)" }
        return "\(value)"
    }

    static func color(_ c: pointloom.Color8) -> Color {
        Color(.sRGB, red: Double(c.r) / 255.0, green: Double(c.g) / 255.0, blue: Double(c.b) / 255.0, opacity: 1.0)
    }
}
