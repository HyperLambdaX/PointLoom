import Foundation
import PointLoomBridge
import XCTest

/// Bridge smoke tests (SPEC 10 "App"): Swift <-> C++ import, engine lifetime and
/// destruction thread, callback safety and the App-side deadline timer.
@MainActor
final class BridgeSmokeTests: XCTestCase {
    private func makeHost() throws -> pointloom.mac.EngineHost {
        try XCTUnwrap(pointloom.mac.EngineHost.create(16 << 30))
    }

    /// Spins the main run loop until `condition` holds or the timeout expires.
    private func spin(until condition: () -> Bool, timeout: TimeInterval = 20) -> Bool {
        let deadline = Date().addingTimeInterval(timeout)
        while !condition() && Date() < deadline {
            RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.01))
        }
        return condition()
    }

    func testEngineImportAndInitialSnapshot() throws {
        let engine = try makeHost()
        let snapshot = engine.snapshot()
        XCTAssertFalse(snapshot.hasData)
        XCTAssertGreaterThan(snapshot.revision, 0)
        XCTAssertEqual(engine.fileRows().count, 0)
        XCTAssertEqual(snapshot.workspaceKind, .None)
        XCTAssertEqual(snapshot.pointSizePt, 2.0)
        XCTAssertLessThan(engine.nextDeadline(), 0)
        XCTAssertFalse(engine.wantsContinuousRedraw())
        engine.setViewport(800, 600, 2.0)
        engine.releaseAllInputs()
    }

    func testModelLoadsSyntheticCloudThroughEventCallback() throws {
        let model = EngineModel(physicalMemory: 16 << 30)
        XCTAssertTrue(model.engineAvailable)
        model.setViewport(widthPx: 1200, heightPx: 800, backingScale: 2)
        model.loadSyntheticCloud(points: 20_000)
        XCTAssertTrue(spin { model.snapshot.hasData }, "synthetic cloud never arrived")
        XCTAssertEqual(model.snapshot.hud.loadedPointCount, 20_000)
        XCTAssertGreaterThan(model.snapshot.inspector.origin.y, 3_000_000)  // UTM-scale
        XCTAssertEqual(model.snapshot.hud.pivotSource, .ActiveCenter)
        model.shutdown()
        XCTAssertFalse(model.engineAvailable)
    }

    func testDeadlineTimerDrivesInteractionSettle() throws {
        let model = EngineModel(physicalMemory: 16 << 30)
        model.setViewport(widthPx: 1200, heightPx: 800, backingScale: 2)
        model.loadSyntheticCloud(points: 5_000)
        XCTAssertTrue(spin { model.snapshot.hasData })
        // The first frame shows the pivot marker, which fades out after a second.
        XCTAssertTrue(spin(until: { !model.hasScheduledDeadline }, timeout: 3), "the pivot marker never faded")

        var down = pointloom.PointerEvent()
        down.kind = .LeftDown
        model.handlePointer(down)
        var drag = pointloom.PointerEvent()
        drag.kind = .LeftDrag
        drag.dx = 12
        model.handlePointer(drag)
        // The core asked for a wake-up ~150 ms later (and for the marker's fade
        // a second later); the App armed one timer at a time until none was left.
        XCTAssertTrue(model.hasScheduledDeadline)
        XCTAssertTrue(spin(until: { !model.hasScheduledDeadline }, timeout: 3), "deadline timer never fired")
        model.shutdown()
    }

    func testHostIsDestroyedOnTheMainThreadEvenWhenReleasedElsewhere() throws {
        let baseline = pointloom.mac.EngineHost.liveInstanceCount()
        let deferredBefore = pointloom.mac.EngineHost.deferredDestructionCount()
        var host: pointloom.mac.EngineHost? = try makeHost()
        XCTAssertEqual(pointloom.mac.EngineHost.liveInstanceCount(), baseline + 1)

        // Hand the only reference to a background thread and drop it there.
        let box = HostBox(host!)
        host = nil
        let released = expectation(description: "released on a background thread")
        Thread.detachNewThread {
            box.host = nil
            released.fulfill()
        }
        wait(for: [released], timeout: 5)
        XCTAssertEqual(pointloom.mac.EngineHost.deferredDestructionCount(), deferredBefore + 1)
        XCTAssertTrue(spin { pointloom.mac.EngineHost.liveInstanceCount() == baseline })
        XCTAssertEqual(pointloom.mac.EngineHost.offMainDestructionCount(), 0)
    }

    func testNoCallbackReachesARelayAfterShutdown() throws {
        // Start background work, then shut down immediately: the engine must
        // not call into the (released) relay afterwards.
        for _ in 0..<20 {
            let model = EngineModel(physicalMemory: 16 << 30)
            model.loadSyntheticCloud(points: 200_000)
            model.shutdown()
        }
        // Let any main-queue blocks queued by late callbacks run; they must find
        // no model and must not touch freed memory.
        RunLoop.main.run(until: Date().addingTimeInterval(0.3))
        XCTAssertEqual(pointloom.mac.EngineHost.offMainDestructionCount(), 0)
    }

    func testMetalDeviceMatchesTheEngineBackend() throws {
        let host = try makeHost()
        guard host.hasMetal() else { throw XCTSkip("no Metal device") }
        let device = try XCTUnwrap(pointloom.mac.MetalViewRenderer.device(host))
        XCTAssertFalse(device.name.isEmpty)
        XCTAssertEqual(pointloom.mac.MetalViewRenderer.colorPixelFormat(), .bgra8Unorm)
        XCTAssertEqual(pointloom.mac.MetalViewRenderer.depthPixelFormat(), .depth32Float)
        XCTAssertFalse(pointloom.mac.MetalViewRenderer.draw(host, nil, nil, 0, 0))  // nothing to draw into
    }
}

private final class HostBox: @unchecked Sendable {
    var host: pointloom.mac.EngineHost?
    init(_ host: pointloom.mac.EngineHost) { self.host = host }
}
