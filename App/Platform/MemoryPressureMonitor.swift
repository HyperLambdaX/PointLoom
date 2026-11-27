import Dispatch

/// Forwards system memory-pressure notifications to the engine (SPEC 8.4).
@MainActor
final class MemoryPressureMonitor {
    private let source: DispatchSourceMemoryPressure

    init(model: EngineModel) {
        source = DispatchSource.makeMemoryPressureSource(eventMask: [.normal, .warning, .critical], queue: .main)
        source.setEventHandler { [weak model, source] in
            let event = source.data
            let level: Int32 = event.contains(.critical) ? 2 : (event.contains(.warning) ? 1 : 0)
            MainActor.assumeIsolated { model?.onMemoryPressure(level: level) }
        }
        source.resume()
    }

    deinit {
        source.cancel()
    }
}
