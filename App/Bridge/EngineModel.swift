import CxxStdlib
import Dispatch
import Foundation
import Metal
import Observation
import PointloomBridge
import QuartzCore

/// Implemented by the viewport so the model can ask for redraws.
@MainActor
protocol ViewportRedrawing: AnyObject {
    func setNeedsRedraw()
    func setContinuousRedraw(_ continuous: Bool)
}

/// One row of the file list, converted from the core's FileRow once per
/// rowsRevision so SwiftUI works with plain Swift values.
struct FileItem: Identifiable, Equatable {
    let id: UInt64
    let name: String
    let subfolder: String
    let pointCount: UInt64
    let fileBytes: UInt64
    let matches: [Range<Int>]  // UTF-8 byte ranges of the search matches in `name`
    let state: pointloom.RowState
    let error: pointloom.FileError
    let active: Bool
    let precisionWarning: Bool
}

/// Receives engine events on any thread and forwards them to the model on the
/// main thread. It is the callback context handed to the C++ engine; the model
/// clears the callback before releasing it, so the engine never sees a dangling
/// context (SPEC 7.1 lifecycle).
final class EngineEventRelay: @unchecked Sendable {
    weak var model: EngineModel?
}

/// Owns the C++ engine for the App: forwards calls, publishes UI snapshots
/// (only when their revision changes) and schedules the engine's deadlines
/// with a one-shot timer (ADR-018). Holds no business logic.
@MainActor
@Observable
final class EngineModel {
    /// Latest structured state from the core. Views format it into text.
    private(set) var snapshot = pointloom.UiSnapshot()
    /// The navigation list; refreshed only when the snapshot's rowsRevision changes.
    private(set) var rows: [FileItem] = []
    private(set) var hasMetal = false
    private(set) var engineAvailable = false

    /// The engine, as seen from Swift (a reference-counted bridge object that
    /// forwards the Facade; ADR-019).
    @ObservationIgnored private var engine: pointloom.mac.EngineHost?
    @ObservationIgnored private var relay: Unmanaged<EngineEventRelay>?
    @ObservationIgnored private var deadlineTimer: DispatchSourceTimer?
    @ObservationIgnored private var observers: [NSObjectProtocol] = []
    @ObservationIgnored weak var viewport: ViewportRedrawing?

    /// True while a deadline timer is armed (for tests).
    var hasScheduledDeadline: Bool { deadlineTimer != nil }

    /// The camera of the next frame as plain numbers (for tests: a view that
    /// must not move compares equal before and after). Empty without an engine.
    func cameraDigest() -> [Float] {
        guard let engine else { return [] }
        return Array(engine.debugCameraDigest())
    }

    init(physicalMemory: UInt64 = ProcessInfo.processInfo.physicalMemory) {
        guard let engine = pointloom.mac.EngineHost.create(physicalMemory) else { return }
        self.engine = engine
        engineAvailable = true
        hasMetal = engine.hasMetal()

        let relay = EngineEventRelay()
        relay.model = self
        let retained = Unmanaged.passRetained(relay)
        self.relay = retained
        engine.setEventCallback(EngineModel.eventCallback, retained.toOpaque())
        refreshSnapshot()
    }

    /// Stops callbacks, cancels timers and destroys the engine. Idempotent.
    func shutdown() {
        deadlineTimer?.cancel()
        deadlineTimer = nil
        observers.forEach { NotificationCenter.default.removeObserver($0) }
        observers.removeAll()
        // Order matters: once setEventCallback(nil) returns the engine will not
        // touch the relay again, so it can be released.
        engine?.setEventCallback(nil, nil)
        relay?.release()
        relay = nil
        engine = nil  // last reference: EngineHost tears everything down (SPEC 7.1)
        engineAvailable = false
    }

    // MARK: - Workspace

    func openFolder(path: String) -> pointloom.OpenResult {
        guard let engine else { return .Failed }
        let result = path.withCString { engine.openFolder($0) }
        afterEngineCall()
        return result
    }

    func openFile(path: String) -> pointloom.OpenResult {
        guard let engine else { return .Failed }
        let result = path.withCString { engine.openFile($0) }
        afterEngineCall()
        return result
    }

    func setQuery(_ text: String) {
        guard let engine else { return }
        text.withCString { engine.setQuery($0) }
        afterEngineCall()
    }

    func selectFile(_ id: UInt64, fitActive: Bool) {
        engine?.selectFile(id, fitActive)
        afterEngineCall()
    }

    // MARK: - Commands

    func perform(_ action: pointloom.Action) {
        engine?.perform(action)
        afterEngineCall()
    }

    func setPointSize(_ pointSizePt: Float) {
        engine?.setPointSize(pointSizePt)
        afterEngineCall()
    }

    func setSwitchPolicy(_ policy: pointloom.SwitchPolicy) {
        engine?.setSwitchPolicy(policy)
        afterEngineCall()
    }

    func setLabelPalette(_ palette: pointloom.LabelPalette) {
        engine?.setLabelPalette(palette)
        afterEngineCall()
    }

    func loadSyntheticCloud(points: UInt32) {
        engine?.debugLoadSyntheticCloud(points)
        afterEngineCall()
    }

    /// Debug: turns the cache and prefetching off (to measure loads that miss
    /// the cache) or back on.
    func setCacheEnabled(_ enabled: Bool) {
        engine?.debugSetCacheEnabled(enabled)
        afterEngineCall()
    }

    /// Frame rate of the last second of continuous drawing, measured by the
    /// bridge when frames complete (the performance panel polls it).
    func frameStats() -> pointloom.mac.FrameStats {
        engine?.frameStats() ?? pointloom.mac.FrameStats()
    }

    // MARK: - Viewport and input

    func setViewport(widthPx: UInt32, heightPx: UInt32, backingScale: Float) {
        engine?.setViewport(widthPx, heightPx, backingScale)
        afterEngineCall()
    }

    /// Returns true when the core handled the key (the App swallows it).
    func handleKey(_ event: pointloom.KeyEvent, focus: pointloom.Focus) -> Bool {
        guard let engine else { return false }
        let handled = engine.handleKey(event, focus)
        afterEngineCall()
        return handled
    }

    func handlePointer(_ event: pointloom.PointerEvent) {
        engine?.handlePointer(event)
        afterEngineCall()
    }

    func releaseAllInputs() {
        engine?.releaseAllInputs()
        afterEngineCall()
    }

    func onMemoryPressure(level: Int32) {
        engine?.onMemoryPressure(level)
        afterEngineCall()
    }

    // MARK: - Rendering

    var metalDevice: MTLDevice? {
        guard let engine else { return nil }
        return pointloom.mac.MetalViewRenderer.device(engine)
    }

    @discardableResult
    func draw(drawable: CAMetalDrawable?, pass: MTLRenderPassDescriptor?) -> Bool {
        guard let engine else { return false }
        let drawn = pointloom.mac.MetalViewRenderer.draw(engine, drawable, pass)
        // Building the snapshot advances clock-driven animations, which may
        // have just finished (centring) or need the next deadline.
        scheduleDeadline()
        // The performance panel shows what the frame drew (points within the budget).
        if snapshot.perfVisible { refreshSnapshot() }
        viewport?.setContinuousRedraw(engine.wantsContinuousRedraw())
        return drawn
    }

    // MARK: - Events

    /// Invoked by the core on any thread; must not call back into the engine.
    private static let eventCallback: pointloom.EventCallback = { context, kind in
        guard let context else { return }
        let relay = Unmanaged<EngineEventRelay>.fromOpaque(context).takeUnretainedValue()
        let rawKind = kind.rawValue
        DispatchQueue.main.async {
            MainActor.assumeIsolated {
                guard let kind = pointloom.EventKind(rawValue: rawKind) else { return }
                relay.model?.handleEngineEvent(kind)
            }
        }
    }

    private func handleEngineEvent(_ kind: pointloom.EventKind) {
        switch kind {
        case .PendingWork:
            processEvents()
        case .NeedsRedraw:
            viewport?.setNeedsRedraw()
        default:
            break
        }
    }

    func processEvents() {
        engine?.processPendingEvents()
        afterEngineCall()
    }

    private func afterEngineCall() {
        refreshSnapshot()
        scheduleDeadline()
        if let engine {
            viewport?.setContinuousRedraw(engine.wantsContinuousRedraw())
        }
    }

    private func refreshSnapshot() {
        guard let engine else { return }
        let latest = engine.snapshot()
        let rowsChanged = latest.rowsRevision != snapshot.rowsRevision
        if latest.revision != snapshot.revision || rowsChanged {
            snapshot = latest
        }
        if rowsChanged {
            rows = engine.fileRows().map { row in
                FileItem(
                    id: row.id,
                    name: String(row.name),
                    subfolder: String(row.subfolder),
                    pointCount: row.pointCount,
                    fileBytes: row.fileBytes,
                    matches: row.matches.map { Int($0.begin)..<Int($0.end) },
                    state: row.state,
                    error: row.error,
                    active: row.active,
                    precisionWarning: row.precisionWarning)
            }
        }
    }

    /// Re-arms the single one-shot timer for the engine's next deadline.
    private func scheduleDeadline() {
        deadlineTimer?.cancel()
        deadlineTimer = nil
        guard let engine else { return }
        let seconds = engine.nextDeadline()
        guard seconds >= 0 else { return }
        let timer = DispatchSource.makeTimerSource(queue: .main)
        timer.schedule(deadline: .now() + seconds, leeway: .milliseconds(1))
        timer.setEventHandler { [weak self] in
            MainActor.assumeIsolated {
                self?.deadlineTimer = nil
                self?.processEvents()
            }
        }
        timer.resume()
        deadlineTimer = timer
    }

    // MARK: - System notifications

    /// Releases held inputs when the window loses focus or the App deactivates,
    /// so a held key or drag never keeps going (SPEC 7.2).
    func observeFocusLoss(center: NotificationCenter = .default) {
        let names: [Notification.Name] = [
            Notification.Name("NSWindowDidResignKeyNotification"),
            Notification.Name("NSApplicationDidResignActiveNotification"),
        ]
        for name in names {
            let token = center.addObserver(forName: name, object: nil, queue: .main) { [weak self] _ in
                MainActor.assumeIsolated { self?.releaseAllInputs() }
            }
            observers.append(token)
        }
    }
}
