import PointloomBridge
import SwiftUI

/// Viewport HUD (SPEC 9.4). Formats the core's structured HudInfo into text
/// (SPEC 3.2: the core never produces sentences).
struct HudView: View {
    let snapshot: pointloom.UiSnapshot
    @State private var toastText: String?
    @State private var toastSerial: UInt64 = 0
    @State private var hintsVisible = true
    @State private var hintGeneration = 0

    var body: some View {
        ZStack {
            if snapshot.hudVisible {
                VStack {
                    HStack(alignment: .top) {
                        infoPanel
                        Spacer()
                    }
                    Spacer()
                    HStack {
                        Spacer()
                        if hintsVisible && snapshot.workspaceKind != .None {
                            Text("↑↓ Switch · F Fit · R Reset · H Hide HUD")
                                .font(.caption)
                                .foregroundStyle(.secondary)
                                .padding(.horizontal, 8)
                                .padding(.vertical, 4)
                                .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 6))
                                .transition(.opacity)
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

    @ViewBuilder
    private var infoPanel: some View {
        let hud = snapshot.hud
        let name = hud.displayed != 0 ? String(hud.displayedName) : String(hud.selectedName)
        let lines = Formatting.hudLines(snapshot)
        if !name.isEmpty || !lines.isEmpty {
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

    private func showToast(serial: UInt64) {
        guard let text = Formatting.toast(snapshot.hud.toast.kind) else { return }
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
            lines.append("Couldn’t read \(selectedName): \(fileError(hud.failure))")
            if hud.displayed != 0 && !displayedName.isEmpty { lines.append("Showing \(displayedName)") }
        case .Cancelled:
            lines.append("Loading cancelled")
        case .NoPoints:
            lines.append("No points")
        default:
            break
        }
        if s.hasData && hud.sourceQuantization >= 0.01 {
            lines.append("Source spacing ≈ \(spacing(Double(hud.sourceQuantization)))")
        }
        if s.workspaceKind != .None && !s.hasData && hud.status == .Idle && !s.scanning && s.totalFiles == 0 {
            lines.append("No PCD files")
        }
        return lines
    }

    static func spacing(_ metres: Double) -> String {
        metres >= 1 ? "\(metres.formatted(.number.precision(.significantDigits(2)))) m"
                    : "\((metres * 100).formatted(.number.precision(.significantDigits(2)))) cm"
    }

    static func toast(_ kind: pointloom.ToastKind) -> String? {
        switch kind {
        case .FileReloaded: return "File changed · reloading"
        case .NoPoints: return "No points"
        case .KeptView: return "Kept view"
        case .Framed: return "Framed · different area"
        default: return nil
        }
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
