import PointloomBridge
import SwiftUI

/// The progress ring with the decoded fraction from the snapshot.
struct LoadProgressOverlay: View {
    let model: EngineModel

    var body: some View {
        LoadProgressView(fraction: model.snapshot.hud.loadProgress)
    }
}

/// A load that has taken more than 300 ms (SPEC 8.4): a small ring in the
/// middle of the viewport, filled as the file is decoded, with the decoded
/// percentage beside it; a spinner while the fraction is not known.
struct LoadProgressView: View {
    let fraction: Float

    var body: some View {
        HStack(spacing: 8) {
            if fraction >= 0 {
                ProgressView(value: Double(min(fraction, 1)))
                Text(Self.percentText(fraction))
                    .font(.callout.monospacedDigit())
            } else {
                ProgressView()
            }
        }
        .progressViewStyle(.circular)
        .controlSize(.small)
        .padding(10)
        .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 8))
        .allowsHitTesting(false)
    }

    /// "62%": the nearest whole percent, but 100% only once the decode is done.
    static func percentText(_ fraction: Float) -> String {
        let clamped = Double(min(max(fraction, 0), 1))
        let percent = min(Int((clamped * 100).rounded()), clamped < 1 ? 99 : 100)
        return "\(percent)%"
    }
}
