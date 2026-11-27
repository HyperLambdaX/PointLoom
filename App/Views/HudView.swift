import PointloomBridge
import SwiftUI

/// Viewport HUD. Formats the core's structured HudInfo into text (SPEC 3.2:
/// the core never produces sentences).
struct HudView: View {
    let snapshot: pointloom.UiSnapshot

    var body: some View {
        VStack {
            HStack {
                if snapshot.hasData || snapshot.hud.status == .Loading {
                    VStack(alignment: .leading, spacing: 2) {
                        Text("Synthetic Cloud")
                            .font(.headline)
                        if snapshot.hasData {
                            Text(Formatting.summary(snapshot.hud))
                                .font(.callout)
                                .monospacedDigit()
                        }
                        if snapshot.hud.status == .Loading {
                            Text(snapshot.hasData ? "Generating · showing previous cloud" : "Generating…")
                                .font(.callout)
                                .foregroundStyle(.secondary)
                        }
                    }
                    .padding(.horizontal, 10)
                    .padding(.vertical, 6)
                    .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 8))
                }
                Spacer()
            }
            Spacer()
        }
        .padding(12)
        .allowsHitTesting(false)
    }
}

enum Formatting {
    static func summary(_ hud: pointloom.HudInfo) -> String {
        let points = hud.loadedPointCount.formatted(.number)
        let e = hud.extent
        let size = [e.x, e.y, e.z].map { Int($0.rounded()).formatted(.number) }.joined(separator: " × ")
        return "\(points) pts · \(size) m"
    }
}
