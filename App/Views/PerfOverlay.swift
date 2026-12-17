import PointloomBridge
import SwiftUI

/// The performance panel (SPEC 9.4, ⌥⌘P), over the top-right of the viewport:
/// frame rate, points drawn by the last frame, the memory budget, the cache,
/// the stages of the last load, the switch-to-frame time and the last pick.
/// The frame rate comes from the bridge (frames completed on the GPU) and is
/// polled while the panel is visible; the rest is in the core's snapshot.
struct PerfOverlay: View {
    let model: EngineModel

    var body: some View {
        TimelineView(.periodic(from: .now, by: 0.5)) { _ in
            let lines = PerfOverlay.lines(model.snapshot, frames: model.frameStats())
            VStack(alignment: .trailing, spacing: 2) {
                ForEach(Array(lines.enumerated()), id: \.offset) { _, line in
                    Text(line)
                }
            }
            .font(.caption.monospacedDigit())
            .padding(.horizontal, 10)
            .padding(.vertical, 6)
            .background(HudStyle.background, in: RoundedRectangle(cornerRadius: 8))
        }
        .allowsHitTesting(false)
    }

    static func lines(_ s: pointloom.UiSnapshot, frames: pointloom.mac.FrameStats) -> [String] {
        let p = s.perf
        var lines: [String] = []
        if frames.framesPerSecond > 0 {
            lines.append("\(frames.framesPerSecond.formatted(.number.precision(.fractionLength(1)))) fps · "
                         + "GPU \(ms(frames.gpuMs))")
        } else {
            lines.append("Idle · GPU \(frames.frames > 0 ? ms(frames.gpuMs) : "—")")
        }
        lines.append("\(p.lastFramePoints.formatted(.number)) points in the last frame")
        lines.append("Memory \(Formatting.bytes(p.memoryInUseBytes)) used · \(Formatting.bytes(p.memoryReservedBytes)) reserved · "
                     + "\(Formatting.bytes(p.memoryBudgetBytes)) budget")
        lines.append("\(Int(p.cachedClouds)) cached \(p.cachedClouds == 1 ? "cloud" : "clouds")")
        let t = p.lastLoad
        if t.totalMs > 0 {
            var stages = ["read \(ms(t.readMs))"]
            if t.decompressMs > 0 { stages.append("lzf \(ms(t.decompressMs))") }
            stages += ["decode \(ms(t.decodeMs))", "shuffle \(ms(t.shuffleMs))", "stats \(ms(t.statsMs))",
                       "publish \(ms(t.publishMs))"]
            lines.append("Last load \(ms(p.lastLoadMs)) · " + stages.joined(separator: " · "))
        }
        if p.switchSamples > 0 {
            lines.append("Switch to frame \(ms(p.lastSwitchToFrameMs))\(p.lastSwitchFromCache ? " (cached)" : "")")
        }
        if p.lastPickMs >= 0 { lines.append("Pick \(ms(p.lastPickMs))") }
        return lines
    }

    static func ms(_ value: Double) -> String {
        "\(value.formatted(.number.precision(.fractionLength(value < 10 ? 1 : 0)))) ms"
    }
}
