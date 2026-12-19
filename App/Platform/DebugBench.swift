import AppKit
import Foundation
import PointLoomBridge

/// Debug ▸ Run Navigation Stress Test and the measurements behind docs/perf.md
/// (SPEC 10, SPEC 11 performance targets), driven through the real UI path:
/// the same model calls as the menus and the keyboard. Results go to the
/// standard output and an alert. Timing here is test pacing only; every rule
/// stays in the core.
@MainActor
final class DebugBench {
    private let model: EngineModel
    private(set) var running = false

    init(model: EngineModel) {
        self.model = model
    }

    // MARK: - Stress test

    struct StressResult {
        var operations = 0
        var selectionChanges = 0
        var cancelRequests = 0
        var cancellations = 0
        var offScreen = 0
        var baselineBytes: UInt64 = 0  // first file on screen, cache off, before
        var endBytes: UInt64 = 0       // the same, after
        var peakBytes: UInt64 = 0      // highest committed memory seen
        var budgetBytes: UInt64 = 0
        var latencies: [Double] = []   // switch to first frame, ms
        var pickLatencies: [Double] = []  // ⇧P until the pivot was set, ms (while loading)
        var error: String?

        var text: String {
            if let error { return error }
            return """
                Navigation stress test: \(operations) operations, \(selectionChanges) selection changes, \
                \(cancellations) loads cancelled in \(cancelRequests) requests
                First frames sampled: \(latencies.count) on screen, \(offScreen) excluded (not presented)
                Memory with the first file on screen (cache off): start \(Formatting.bytes(baselineBytes)), \
                end \(Formatting.bytes(endBytes))
                Highest committed memory \(Formatting.bytes(peakBytes)) of a \(Formatting.bytes(budgetBytes)) budget\
                \(peakBytes > budgetBytes ? " — OVER BUDGET" : "")
                Switch to first frame: \(DebugBench.percentiles(latencies))
                Pick (⇧P) until applied, during the run: \(DebugBench.percentiles(pickLatencies))
                """
        }
    }

    /// 300 navigation and pick operations with 100 cancellation requests at
    /// random intervals; then back to the first file. Reports the memory at
    /// the start and the end (the cache turned off for both, so only the
    /// screen counts) and the highest committed memory against the budget.
    func runStressTest(operations: Int = 300, cancels: Int = 100) async -> StressResult {
        var result = StressResult()
        guard begin() else {
            result.error = "A measurement is already running."
            return result
        }
        defer { end() }
        guard model.rows.count >= 2 else {
            result.error = "Open a folder with at least two point cloud files first."
            return result
        }
        var rng = SystemRandomNumberGenerator()
        let first = model.rows[0].id
        defer { model.setCacheEnabled(true) }
        guard let baseline = await uncachedMemory(for: first) else {
            result.error = "Could not measure initial memory for file \(first). \(memoryState)"
            return result
        }
        model.setCacheEnabled(true)
        let budget = model.snapshot.perf.memoryBudgetBytes
        var peak = baseline
        var samples = model.snapshot.perf.switchSamples
        var lastPick = model.snapshot.perf.lastPickMs
        let cancelEvery = max(1, operations / max(1, cancels))
        for step in 0..<operations {
            let previous = model.selectedFile
            let roll = Int.random(in: 0..<100, using: &rng)
            if roll < 70 {
                model.perform(Bool.random(using: &rng) ? .Next : .Previous)
            } else if roll < 90 {
                select(row: Int.random(in: 0..<model.rows.count, using: &rng))
            } else {
                model.perform(.PivotAtScreenCenter)
            }
            if model.selectedFile != previous { result.selectionChanges += 1 }
            if step % cancelEvery == cancelEvery - 1 && result.cancelRequests < cancels {
                let wasLoading = model.snapshot.hud.requested != 0
                model.perform(.CancelLoad)
                result.cancelRequests += 1
                if wasLoading && model.snapshot.hud.status == .Cancelled { result.cancellations += 1 }
            }
            try? await Task.sleep(for: .milliseconds(Int.random(in: 0...60, using: &rng)))
            let p = model.snapshot.perf
            peak = max(peak, p.memoryInUseBytes + p.memoryReservedBytes)
            if p.switchSamples != samples {
                samples = p.switchSamples
                if p.lastSwitchOnScreen {
                    result.latencies.append(p.lastSwitchToFrameMs)
                } else {
                    result.offScreen += 1
                }
            }
            if p.lastPickMs >= 0 && p.lastPickMs != lastPick {
                lastPick = p.lastPickMs
                result.pickLatencies.append(p.lastPickMs)
            }
        }
        guard let end = await uncachedMemory(for: first) else {
            result.error = "Could not measure final memory for file \(first). \(memoryState)"
            return result
        }
        result.operations = operations
        result.baselineBytes = baseline
        result.endBytes = end
        result.peakBytes = max(peak, end)
        result.budgetBytes = budget
        return result
    }

    // MARK: - Switching

    /// Steps through up to `count` files: first with the cache and prefetching
    /// off (every switch misses the cache), then with them on, waiting before
    /// each step until the next file was prefetched (every switch hits it).
    /// Measures each switch until its first frame is on screen, and how long
    /// the main thread stays busy with the switch's consequences (the engine
    /// call, SwiftUI's update and the Core Animation commit) before it could
    /// take the next event.
    func measureSwitching(count: Int = 20) async -> String {
        guard begin() else { return "A measurement is already running." }
        defer { end() }
        let n = min(count, model.rows.count - 1)
        guard n >= 1 else { return "Open a folder with at least two point cloud files first." }
        model.setCacheEnabled(false)
        select(row: 0)
        guard await waitUntilIdle() else { return "The first file did not load." }
        var misses: [Double] = []
        var missCPU: [Double] = []
        var hitCPU: [Double] = []
        var offScreen = 0  // frames the system reported as not shown: left out
        for _ in 0..<n {
            if let (ms, ui) = await switchAndMeasure(.Next) {
                missCPU.append(ui.cpu)
                if model.snapshot.perf.lastSwitchOnScreen { misses.append(ms) } else { offScreen += 1 }
            }
        }
        model.setCacheEnabled(true)
        select(row: 0)
        _ = await waitUntilIdle()
        var hits: [Double] = []
        var notCached = 0
        for i in 0..<n {
            _ = await waitUntil(timeout: 10) {
                self.model.rows.count > i + 1 && self.model.coreRowState(self.model.rows[i + 1].id) == .Ready
            }
            if let (ms, ui) = await switchAndMeasure(.Next) {
                hitCPU.append(ui.cpu)
                if !model.snapshot.perf.lastSwitchOnScreen {
                    offScreen += 1
                } else if model.snapshot.perf.lastSwitchFromCache {
                    hits.append(ms)
                } else {
                    notCached += 1
                }
            }
        }
        return """
            File switching over \(n) files (from the switch until the new cloud's first frame is on screen)
            Cache misses: \(Self.percentiles(misses))
            Cache hits:   \(Self.percentiles(hits))\(notCached > 0 ? " (\(notCached) switches were not cached)" : "")\
            \(offScreen > 0 ? "\n\(offScreen) switches left out: their first frame was not shown on screen" : "")
            Main thread busy before the redraw request is handled (engine call, SwiftUI update, commit; thread CPU time):
              cache misses \(Self.percentiles(missCPU))
              cache hits   \(Self.percentiles(hitCPU))
            """
    }

    // MARK: - Fixed-interval switching

    struct CadenceSwitch {
        enum Kind: String {
            case warmUp = "warm-up", valid, miss, offScreen = "not-on-screen", noSample = "no-sample"
            case missedDeadline = "missed-deadline"
        }
        var kind: Kind
        var intervalMs: Double
        var lastFramePoints: UInt64
        var fullFrame: Bool    // the last frame drew every loaded point (the full redraw, SPEC 8.6)
        var framesInFlight: Int
        var decoding: Bool
        var immediate: Bool    // drawn before the call returned (ADR-023)
        var latencyMs: Double  // switch to first frame on screen; -1 without a sample
    }

    /// Switches back and forth between the first two files, both ready (every
    /// switch should hit the cache), each switch `intervalMs` after the
    /// previous one with a strict timer, until `wanted` switches were valid
    /// (cache hit, frame on screen). Right before each switch it reads what
    /// is still on the GPU: the points of the last frame drawn (the full
    /// redraw 150 ms after a switch, SPEC 8.6, or a budget frame) and the
    /// frames not completed yet. Warm-up switches, misses, frames not on
    /// screen and switches without a sample are counted apart, not dropped:
    /// every switch is a CSV row (docs/perf.md, scripts/measure_cadence.sh).
    /// `window` resizes the window's content first (points).
    func measureCadence(intervalMs: Int, wanted: Int = 100, warmUp: Int = 4, maxSwitches: Int = 300,
                        window: CGSize? = nil) async -> String {
        guard begin() else { return "A measurement is already running." }
        defer { end() }
        guard model.rows.count >= 2 else { return "Open a folder with at least two point cloud files first." }
        if let window, let w = NSApp.windows.first(where: { $0.isVisible && $0.contentView != nil }) {
            w.setContentSize(window)
            try? await Task.sleep(for: .milliseconds(500))  // layout, then the viewport's new size
        }
        if model.snapshot.inspectorVisible { model.perform(.ToggleInspector) }
        if model.snapshot.perfVisible { model.perform(.TogglePerf) }
        model.setCacheEnabled(true)
        model.setPointSize(2)
        model.perform(.ColorRgb)
        select(row: 0)
        guard await waitUntil(timeout: 30, {
            self.model.rows.count >= 2
                && self.model.rows.prefix(2).allSatisfy { self.model.coreRowState($0.id) == .Ready }
        }) else { return "The first two files did not get ready." }
        let view = model.viewport as? PointLoomMetalView
        var switches: [CadenceSwitch] = []
        var previous = 0.0
        var valid = 0
        let warmUp = max(1, warmUp)
        for i in 0..<(warmUp + maxSwitches) {
            if valid >= wanted { break }
            if i == warmUp - 1 {
                // Prefetching settles before the measured switches (no decode
                // competing with them); the warm-up also filled the cache.
                // The last warm-up switch starts the measured cadence.
                _ = await waitUntil(timeout: 20) { !self.model.gpuProbe().decoding }
                try? await Task.sleep(for: .milliseconds(400))
                previous = 0
            }
            // If the previous presentation took longer than the interval,
            // this switch starts a new cadence and cannot represent the target gap.
            var missedDeadline = false
            if previous > 0 {
                let remaining = previous + Double(intervalMs) / 1000 - ProcessInfo.processInfo.systemUptime
                missedDeadline = remaining <= 0
                if remaining > 0 {
                    await withCheckedContinuation { (resume: CheckedContinuation<Void, Never>) in
                        let timer = DispatchSource.makeTimerSource(flags: .strict, queue: .main)
                        timer.setEventHandler {
                            timer.cancel()
                            resume.resume()
                        }
                        timer.schedule(deadline: .now() + remaining, leeway: .nanoseconds(0))
                        timer.resume()
                    }
                }
            }
            let samples = model.snapshot.perf.switchSamples
            let probe = model.gpuProbe()
            let immediateBefore = view?.immediateFrames ?? 0
            let now = ProcessInfo.processInfo.systemUptime
            let gap = previous > 0 ? (now - previous) * 1000 : 0
            previous = now
            model.perform(i % 2 == 0 ? .Next : .Previous)
            let immediate = (view?.immediateFrames ?? 0) > immediateBefore
            let arrived = await waitUntil(timeout: 2) { self.model.snapshot.perf.switchSamples != samples }
            let perf = model.snapshot.perf
            let kind: CadenceSwitch.Kind = i < warmUp ? .warmUp
                : !arrived ? .noSample
                : !perf.lastSwitchFromCache ? .miss
                : !perf.lastSwitchOnScreen ? .offScreen
                : missedDeadline ? .missedDeadline : .valid
            if kind == .valid { valid += 1 }
            switches.append(CadenceSwitch(
                kind: kind, intervalMs: gap, lastFramePoints: probe.lastFramePoints,
                fullFrame: probe.loadedPoints > 0 && probe.lastFramePoints >= probe.loadedPoints,
                framesInFlight: probe.framesInFlight, decoding: probe.decoding, immediate: immediate,
                latencyMs: arrived ? perf.lastSwitchToFrameMs : -1))
        }
        return cadenceReport(intervalMs: intervalMs, wanted: wanted, switches: switches)
    }

    private func cadenceReport(intervalMs: Int, wanted: Int, switches: [CadenceSwitch]) -> String {
        let measured = switches.filter { $0.kind == .valid }
        let latencies = measured.map(\.latencyMs)
        func count(_ kind: CadenceSwitch.Kind) -> Int { switches.filter { $0.kind == kind }.count }
        let slow = measured.filter { $0.latencyMs >= 50 }
        let slowBusy = slow.filter { $0.framesInFlight > 0 }.count
        // A decimal comma would split values across CSV columns.
        let csvNumber = FloatingPointFormatStyle<Double>.number.locale(Locale(identifier: "en_US_POSIX"))
            .precision(.fractionLength(1)).grouping(.never)
        let f1 = { (v: Double) in v.formatted(csvNumber) }
        var lines: [String] = []
        let gap = measured.count < wanted ? " (\(wanted - measured.count) short of \(wanted))" : ""
        lines.append("Fixed-interval switching, \(intervalMs) ms: \(measured.count) valid switches\(gap)")
        if let window = NSApp.windows.first(where: { $0.isVisible && $0.contentView != nil }),
           let content = window.contentView {
            let scale = window.backingScaleFactor
            let px = (model.viewport as? PointLoomMetalView)?.canvasPixels.size ?? .zero
            let hz = window.screen?.maximumFramesPerSecond ?? 0
            lines.append("""
                Conditions: window content \(Int(content.bounds.width)) × \(Int(content.bounds.height)) pt at \
                \(scale.formatted())×, viewport \(Int(px.width)) × \(Int(px.height)) px, screen up to \(hz) Hz, \
                point size \(model.snapshot.pointSizePt.formatted()) pt, colour \(Self.colorName(model.snapshot.colorMode)), \
                \(model.snapshot.perf.visibleLoadedPoints.formatted(.number)) points per cloud
                """)
        }
        lines.append("""
            Left out: \(count(.warmUp)) warm-up, \(count(.miss)) cache misses, \(count(.offScreen)) not on screen, \
            \(count(.noSample)) without a sample, \(count(.missedDeadline)) missed deadlines
            """)
        lines.append("Actual interval: \(Self.percentiles(measured.map(\.intervalMs)))")
        lines.append("First frame (cache hits on screen): \(Self.percentiles(latencies)); ≥ 50 ms: \(slow.count), "
                     + "\(slowBusy) of them with GPU frames in flight")
        lines.append("By the frame before the switch:")
        for full in [true, false] {
            for busy in [true, false] {
                let group = measured.filter { $0.fullFrame == full && ($0.framesInFlight > 0) == busy }
                guard !group.isEmpty else { continue }
                let points = group[0].lastFramePoints.formatted(.number)
                lines.append("  \(full ? "full" : "budget") frame (\(points) points), GPU \(busy ? "busy" : "idle"): "
                             + "\(Self.percentiles(group.map(\.latencyMs))); ≥ 50 ms: "
                             + "\(group.filter { $0.latencyMs >= 50 }.count)")
            }
        }
        let sorted = latencies.sorted(), intervals = measured.map(\.intervalMs).sorted()
        func at(_ values: [Double], _ p: Double) -> String {
            values.isEmpty ? "" : f1(values[Int((p * Double(values.count - 1)).rounded())])
        }
        // One machine-readable line for scripts/measure_cadence.sh.
        lines.append("summary,interval_ms=\(intervalMs),valid=\(measured.count),wanted=\(wanted),"
                     + "warm_up=\(count(.warmUp)),miss=\(count(.miss)),not_on_screen=\(count(.offScreen)),"
                     + "no_sample=\(count(.noSample)),missed_deadline=\(count(.missedDeadline)),"
                     + "p50=\(at(sorted, 0.5)),p95=\(at(sorted, 0.95)),"
                     + "max=\(sorted.last.map(f1) ?? ""),over_50=\(slow.count),over_50_in_flight=\(slowBusy),"
                     + "interval_p50=\(at(intervals, 0.5)),interval_p95=\(at(intervals, 0.95))")
        lines.append("n,kind,target_ms,interval_ms,last_frame_points,full_frame,frames_in_flight,decoding,immediate,latency_ms")
        for (n, s) in switches.enumerated() {
            lines.append("\(n),\(s.kind.rawValue),\(intervalMs),\(s.intervalMs > 0 ? f1(s.intervalMs) : ""),"
                         + "\(s.lastFramePoints),\(s.fullFrame),\(s.framesInFlight),\(s.decoding),\(s.immediate),"
                         + "\(s.latencyMs >= 0 ? f1(s.latencyMs) : "")")
        }
        return lines.joined(separator: "\n")
    }

    // MARK: - Rotation

    /// Holds → for `seconds` and reads the frame rate of the last second
    /// (bridge-side frame timing) and the points per frame.
    func measureRotation(seconds: Double = 6) async -> String {
        guard begin() else { return "A measurement is already running." }
        defer { end() }
        return await rotation(seconds: seconds)
    }

    private func rotation(seconds: Double) async -> String {
        guard model.snapshot.hasData else { return "Load a cloud first." }
        // Bringing the window to the front activates the App, which may take
        // a moment; the focus change releases held keys (SPEC 7.2), so press
        // → once the App is active with a key window.
        _ = await waitUntil(timeout: 5) { NSApp.isActive && NSApp.keyWindow != nil }
        try? await Task.sleep(for: .milliseconds(300))
        let perfWasVisible = model.snapshot.perfVisible
        if !perfWasVisible { model.perform(.TogglePerf) }  // keeps the frame's numbers current
        defer { if !perfWasVisible { model.perform(.TogglePerf) } }
        var key = pointloom.KeyEvent()
        key.key = .Right
        key.down = true
        _ = model.handleKey(key, focus: .Viewport)
        try? await Task.sleep(for: .seconds(seconds))
        let frames = model.frameStats()
        let points = model.snapshot.perf.lastFramePoints
        key.down = false
        _ = model.handleKey(key, focus: .Viewport)
        let loaded = model.snapshot.perf.visibleLoadedPoints
        var viewport = ""
        if let window = NSApp.windows.first(where: { $0.isVisible }), let content = window.contentView {
            let scale = window.backingScaleFactor
            viewport = " · window content \(Int(content.bounds.width)) × \(Int(content.bounds.height)) pt at \(scale.formatted())×"
        }
        return """
            Rotation (→ held for \(seconds.formatted()) s): \(frames.framesPerSecond.formatted(.number.precision(.fractionLength(1)))) fps, \
            frame interval \(PerfOverlay.ms(frames.frameIntervalMs)), GPU \(PerfOverlay.ms(frames.gpuMs)) per frame \
            over the last \(frames.frames) frames
            Points: \(points.formatted(.number)) drawn per frame of \(loaded.formatted(.number)) loaded\(viewport)
            """
    }

    // MARK: - Overlay

    /// Overlay mode (SPEC 8.8): turns on the first `clouds` files, times until
    /// all are drawn, holds → (the visible clouds share the point budget) and
    /// moves the active cloud among them with ↓ / ↑ (every one is ready, the
    /// view stays). Back to single mode afterwards.
    func measureOverlay(clouds: Int = 3, seconds: Double = 6) async -> String {
        let n = min(clouds, model.rows.count)
        guard n >= 2 else { return "Open a folder with at least two point cloud files first." }
        guard begin() else { return "A measurement is already running." }
        defer { end() }
        let wasOverlay = model.snapshot.mode == .Overlay
        // Without the cache the clouds turned on are really loaded, not
        // taken from what single mode prefetched.
        model.setCacheEnabled(false)
        defer { model.setCacheEnabled(true) }
        select(row: 0)
        guard await waitUntilIdle() else { return "The first file did not load." }
        if !wasOverlay { model.setOverlayMode(true) }
        let ids = model.rows.prefix(n).map(\.id)
        let start = Date()
        for id in ids.dropFirst() { model.setVisible(id, true) }
        let loaded = await waitUntil(timeout: 120) {
            ids.allSatisfy { self.model.coreRowState($0) == .Ready }
        }
        let loadMs = Date().timeIntervalSince(start) * 1000
        guard loaded else {
            if !wasOverlay { model.setOverlayMode(false) }
            return "Not every cloud loaded (memory budget?)."
        }
        guard await waitUntil(timeout: 5, { self.memoryDrained }) else {
            if !wasOverlay { model.setOverlayMode(false) }
            return "Could not measure overlay memory. \(memoryState)"
        }
        let perf = model.snapshot.perf
        let memory = "\(Formatting.bytes(perf.memoryInUseBytes)) of \(Formatting.bytes(perf.memoryBudgetBytes))"
        let rotation = await rotation(seconds: seconds)
        var switches: [Double] = []
        for step in 0..<(2 * (n - 1)) {
            let action: pointloom.Action = step < n - 1 ? .Next : .Previous
            if let (ms, _) = await switchAndMeasure(action), model.snapshot.perf.lastSwitchOnScreen { switches.append(ms) }
        }
        if !wasOverlay { model.setOverlayMode(false) }
        return """
            Overlay with \(n) clouds: all drawn \(loadMs.formatted(.number.precision(.fractionLength(0)))) ms after \
            turning them on; memory in use \(memory)
            \(rotation)
            Active cloud switch to first frame (all ready, the view stays): \(Self.percentiles(switches))
            """
    }

    // MARK: - Helpers

    private func begin() -> Bool {
        if running { return false }
        running = true
        keepWindowInFront(true)
        return true
    }

    private func end() {
        keepWindowInFront(false)
        running = false
    }

    /// A covered window's frames are not composited (their presented time is
    /// 0), which would leave the display out of the measurements: keep the
    /// window above other windows while measuring.
    private func keepWindowInFront(_ front: Bool) {
        NSApp.activate()
        for window in NSApp.windows where window.isVisible && window.contentView != nil {
            window.level = front ? .floating : .normal
            if front { window.orderFrontRegardless() }
        }
    }

    private func select(row: Int) {
        guard row >= 0 && row < model.rows.count else { return }
        model.selectFile(model.rows[row].id, fitActive: false)
    }

    /// The switch's time to its first frame, and the main thread's busy time
    /// after the call, both in ms.
    private func switchAndMeasure(_ action: pointloom.Action) async -> (Double, (wall: Double, cpu: Double))? {
        let before = model.snapshot.perf.switchSamples
        let busy = await mainThreadBusy { self.model.perform(action) }
        let arrived = await waitUntil(timeout: 20) { self.model.snapshot.perf.switchSamples != before }
        _ = await waitUntilIdle()
        try? await Task.sleep(for: .milliseconds(120))  // past the switch debounce
        return arrived ? (model.snapshot.perf.lastSwitchToFrameMs, busy) : nil
    }

    /// Runs `action`, then measures until a block queued on the main queue
    /// right after it runs. The engine's redraw request travels the same way
    /// (its event callback queues it on the main queue), so this is how long
    /// the request waits behind the switch's consequences on the main thread:
    /// the rest of the engine call, SwiftUI's update and the Core Animation
    /// commit.
    private func mainThreadBusy(_ action: @escaping @MainActor () -> Void) async -> (wall: Double, cpu: Double) {
        await withCheckedContinuation { (done: CheckedContinuation<(wall: Double, cpu: Double), Never>) in
            let start = Date()
            let cpuStart = Self.threadCPUSeconds()
            action()
            DispatchQueue.main.async {
                done.resume(returning: (Date().timeIntervalSince(start) * 1000, (Self.threadCPUSeconds() - cpuStart) * 1000))
            }
        }
    }

    /// CPU time of the calling thread: what the main thread actually spent,
    /// unaffected by waiting.
    nonisolated static func threadCPUSeconds() -> Double {
        var t = timespec()
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t)
        return Double(t.tv_sec) + Double(t.tv_nsec) / 1e9
    }

    /// Compare the same displayed file after all cancelled jobs and deferred GPU
    /// releases have drained. A flat byte count alone cannot establish this.
    private func uncachedMemory(for file: UInt64) async -> UInt64? {
        model.setCacheEnabled(false)
        model.selectFile(file, fitActive: false)
        let ready = await waitUntil(timeout: 30) {
            let s = self.model.snapshot
            return s.hud.selected == file && s.hud.displayed == file && s.hud.requested == 0
                && (s.hud.status == .Idle || s.hud.status == .Subset)
                && self.memoryDrained
        }
        return ready ? model.snapshot.perf.memoryInUseBytes : nil
    }

    private var memoryDrained: Bool {
        let p = model.snapshot.perf
        return p.cachedClouds == 0 && p.memoryReservedBytes == 0 && p.memoryTransientBytes == 0
    }

    private var memoryState: String {
        let s = model.snapshot
        return "Selected \(s.hud.selected), displayed \(s.hud.displayed), requested \(s.hud.requested), "
            + "status \(s.hud.status.rawValue), cached \(s.perf.cachedClouds), used \(s.perf.memoryInUseBytes), "
            + "reserved \(s.perf.memoryReservedBytes), transient \(s.perf.memoryTransientBytes) bytes."
    }

    private func waitUntilIdle(timeout: Double = 30) async -> Bool {
        await waitUntil(timeout: timeout) {
            let hud = self.model.snapshot.hud
            return hud.status != .Loading && hud.requested == 0
        }
    }

    private func waitUntil(timeout: Double, _ condition: @escaping @MainActor () -> Bool) async -> Bool {
        let deadline = Date().addingTimeInterval(timeout)
        while !condition() {
            if Date() > deadline { return false }
            try? await Task.sleep(for: .milliseconds(10))
        }
        return true
    }

    nonisolated static func colorName(_ mode: pointloom.ColorMode) -> String {
        switch mode {
        case .Height: return "Height"
        case .Intensity: return "Intensity"
        case .Rgb: return "RGB"
        case .Label: return "Label"
        case .ByCloud: return "By Cloud"
        default: return "other"
        }
    }

    nonisolated static func percentiles(_ values: [Double]) -> String {
        guard !values.isEmpty else { return "no samples" }
        let sorted = values.sorted()
        func at(_ p: Double) -> Double { sorted[Int((p * Double(sorted.count - 1)).rounded())] }
        let f = { (v: Double) in v.formatted(.number.precision(.fractionLength(1))) }
        return "p50 \(f(at(0.5))) ms, p95 \(f(at(0.95))) ms, max \(f(sorted.last ?? 0)) ms (\(values.count) samples)"
    }

    /// Prints the result and shows it in an alert (unless quitting).
    static func report(_ text: String, quit: Bool) {
        print(text)
        fflush(stdout)
        if quit {
            NSApp.terminate(nil)
            return
        }
        let alert = NSAlert()
        alert.messageText = "Measurement"
        alert.informativeText = text
        alert.runModal()
    }
}
