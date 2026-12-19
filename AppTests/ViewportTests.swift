import AppKit
import MetalKit
import PointLoomBridge
import SwiftUI
import XCTest

/// The viewport's drawable contract (SPEC 7.4) and the toolbar's colour mode
/// control, in real windows.
@MainActor
final class ViewportTests: XCTestCase {
    private var folders: [URL] = []
    private var windows: [NSWindow] = []

    override func setUp() {
        super.setUp()
        _ = NSApplication.shared
    }

    override func tearDown() {
        windows.forEach { $0.close() }
        windows.removeAll()
        folders.forEach { try? FileManager.default.removeItem(at: $0) }
        folders.removeAll()
        super.tearDown()
    }

    func testTheDrawableIsBgra8UnormWithAnSRGBLayer() throws {
        let model = EngineModel(physicalMemory: 16 << 30)
        defer { model.shutdown() }
        guard model.hasMetal else { throw XCTSkip("no Metal device") }
        let window = show(ViewportView(model: model, pickingPivot: true))
        let view = try XCTUnwrap(wait { Self.descendants(of: window.contentView).compactMap { $0 as? PointLoomMetalView }.first })
        // No _srgb format: the shader writes sRGB values and the layer says so (SPEC 7.4).
        XCTAssertEqual(view.colorPixelFormat, .bgra8Unorm)
        XCTAssertEqual(view.depthStencilPixelFormat, .depth32Float)
        XCTAssertEqual(view.clearDepth, 0.0)  // reverse-Z
        let layer = try XCTUnwrap(view.layer as? CAMetalLayer)
        XCTAssertEqual(layer.colorspace?.name, CGColorSpace.sRGB)
        XCTAssertTrue(view.pickingPivot, "P mode reaches the view (crosshair cursor)")
        // Eye-Dome Lighting reads the depth after the points (SPEC 8.6).
        XCTAssertEqual(view.depthStencilStorageMode, .private)
        XCTAssertTrue(view.depthStencilAttachmentTextureUsage.contains(.shaderRead))
    }

    /// M7: VoiceOver sees the 3D view as one element named after what it shows.
    func testTheViewportIsOneNamedAccessibilityElement() throws {
        let folder = try makeFolder()
        try Self.pcd(count: 20, intensity: true).write(to: folder.appendingPathComponent("a.pcd"))
        let model = EngineModel(physicalMemory: 16 << 30)
        defer { model.shutdown() }
        guard model.hasMetal else { throw XCTSkip("no Metal device") }
        let window = show(ViewportView(model: model))
        let view = try XCTUnwrap(wait { Self.descendants(of: window.contentView).compactMap { $0 as? PointLoomMetalView }.first })
        XCTAssertTrue(view.isAccessibilityElement())
        XCTAssertEqual(view.accessibilityRole(), .image)
        XCTAssertEqual(view.accessibilityRoleDescription(), "3D view")
        XCTAssertEqual(view.accessibilityLabel(), "Point cloud view, empty")
        XCTAssertFalse(view.accessibilityHelp()?.isEmpty ?? true)
        XCTAssertEqual(model.openFolder(path: folder.path), .Opened)
        XCTAssertTrue(spin { model.snapshot.hasData && model.snapshot.hud.status == .Idle })
        XCTAssertEqual(view.accessibilityLabel(), "Point cloud view, a.pcd")
    }

    /// SPEC 9.3: MetalKit never draws on its own; every frame comes from the
    /// view's display link, on request or continuously while the core animates.
    /// (MetalKit's scheduling stopped for good when the App was launched by
    /// opening a folder from Finder, leaving the viewport blank.)
    func testTheViewDrawsFromItsOwnDisplayLink() throws {
        let model = EngineModel(physicalMemory: 16 << 30)
        defer { model.shutdown() }
        guard model.hasMetal else { throw XCTSkip("no Metal device") }
        let window = show(ViewportView(model: model))
        let view = try XCTUnwrap(wait { Self.descendants(of: window.contentView).compactMap { $0 as? PointLoomMetalView }.first })
        XCTAssertTrue(view.isPaused)
        XCTAssertFalse(view.enableSetNeedsDisplay)
        XCTAssertTrue(spin { view.framesDrawn >= 1 }, "the first frame in the window")
        XCTAssertTrue(settle(view), "nothing draws while nothing changes")

        // The view's own scheduling, with the engine out of the way (it would
        // otherwise turn continuous drawing off after every frame).
        model.viewport = nil
        let idle = view.framesDrawn
        view.setNeedsRedraw()
        view.setNeedsRedraw()
        XCTAssertTrue(spin { view.framesDrawn > idle })
        run(for: 0.3)
        XCTAssertEqual(view.framesDrawn, idle + 1, "requests within one screen refresh make one frame")
        view.setContinuousRedraw(true)
        let start = view.framesDrawn
        XCTAssertTrue(spin(timeout: 5) { view.framesDrawn >= start + 6 })
        view.setContinuousRedraw(false)
        let stopped = view.framesDrawn
        run(for: 0.3)
        XCTAssertLessThanOrEqual(view.framesDrawn, stopped + 1, "one last frame at most")

        // Through the engine: a held → animates the view until it is released.
        model.viewport = view
        model.loadSyntheticCloud(points: 2_000)
        XCTAssertTrue(spin { model.snapshot.hasData && model.snapshot.hud.status == .Idle })
        XCTAssertTrue(settle(view), "the first frame's pivot marker has faded")
        var right = pointloom.KeyEvent()
        right.key = .Right
        right.down = true
        XCTAssertTrue(model.handleKey(right, focus: .Viewport))
        let held = view.framesDrawn
        XCTAssertTrue(spin(timeout: 5) { view.framesDrawn >= held + 6 })
        right.down = false
        _ = model.handleKey(right, focus: .Viewport)
        XCTAssertTrue(settle(view), "drawing stops once the rotation and the pivot marker are done")
    }

    /// ADR-023: a switch to a file the GPU already holds draws its first frame
    /// before the call returns, ahead of SwiftUI's update of the window. Other
    /// redraws wait for the display link.
    func testAFileSwitchDrawsItsFirstFrameBeforeTheCallReturns() throws {
        let folder = try makeFolder()
        for (index, name) in ["a", "b", "c"].enumerated() {
            try Self.pcd(count: 200 + index, intensity: false).write(to: folder.appendingPathComponent("\(name).pcd"))
        }
        let model = EngineModel(physicalMemory: 16 << 30)
        defer { model.shutdown() }
        guard model.hasMetal else { throw XCTSkip("no Metal device") }
        let window = show(ViewportView(model: model))
        let view = try XCTUnwrap(wait { Self.descendants(of: window.contentView).compactMap { $0 as? PointLoomMetalView }.first })
        XCTAssertEqual(model.openFolder(path: folder.path), .Opened)
        guard spin(until: { model.rows.count == 3 && !model.snapshot.scanning && model.snapshot.hasData }) else {
            return XCTFail("The three-file workspace did not finish loading.")
        }
        let a = model.rows[0].id, b = model.rows[1].id
        // ADR-023 allows the display link to take over with two frames in flight.
        // Check the cache and the GPU together immediately before switching.
        guard spin(until: {
            let gpu = model.gpuProbe()
            return model.snapshot.hud.displayed == a && model.snapshot.hud.status == .Idle
                && model.coreRowState(b) == .Ready && gpu.lastFramePoints == 200 && gpu.framesInFlight <= 1
        }) else {
            return XCTFail("Expected a.pcd drawn and b.pcd prefetched. GPU \(model.gpuProbe()), b \(model.coreRowState(b))")
        }

        let before = view.framesDrawn
        let immediate = view.immediateFrames
        model.selectFile(b, fitActive: false)
        XCTAssertEqual(model.snapshot.hud.displayed, b, "a cache hit is shown within the call")
        XCTAssertEqual(view.framesDrawn, before + 1, "its first frame is drawn before the call returns")
        XCTAssertEqual(view.immediateFrames, immediate + 1)
        XCTAssertEqual(model.gpuProbe().lastFramePoints, 201, "the immediate frame used b.pcd")

        model.selectFile(a, fitActive: false)  // right after a switch: may wait for the debounce
        XCTAssertTrue(spin { model.snapshot.hud.displayed == a && view.framesDrawn >= before + 2 })
        XCTAssertTrue(settle(view))

        let idle = view.framesDrawn
        model.perform(.PointSizeUp)
        XCTAssertEqual(view.framesDrawn, idle, "a redraw that is not a switch waits for the display link")
        XCTAssertTrue(spin { view.framesDrawn > idle })
    }

    func testTheColorModeControlFollowsTheActiveCloudAndSwitchesModes() throws {
        let folder = try makeFolder()
        try Self.pcd(count: 20, intensity: true).write(to: folder.appendingPathComponent("a.pcd"))
        let model = EngineModel(physicalMemory: 16 << 30)
        defer { model.shutdown() }
        model.setViewport(widthPx: 1200, heightPx: 800, backingScale: 2)
        XCTAssertEqual(model.openFolder(path: folder.path), .Opened)
        XCTAssertTrue(spin { model.snapshot.hasData && model.snapshot.hud.status == .Idle })
        let window = show(ColorModeHost(model: model))
        let control = try XCTUnwrap(wait { Self.descendants(of: window.contentView).compactMap { $0 as? CapsuleSegmentedView }.first })

        // x y z intensity: Height, Intensity and By Cloud work; RGB and Label are greyed out.
        XCTAssertEqual(control.segmentCount, 5)
        XCTAssertTrue(control.isEnabled(forSegment: 0))
        XCTAssertTrue(control.isEnabled(forSegment: 1))
        XCTAssertFalse(control.isEnabled(forSegment: 2))
        XCTAssertFalse(control.isEnabled(forSegment: 3))
        XCTAssertTrue(control.isEnabled(forSegment: 4))
        XCTAssertEqual(control.selectedSegment, 0, "no colours: Height (SPEC 8.6)")
        // A click must not keep the focus: ← / → rotate the view (SPEC 8.5).
        XCTAssertEqual(control.acceptsFirstResponder, NSApp.isFullKeyboardAccessEnabled)
        XCTAssertEqual(control.canBecomeKeyView, NSApp.isFullKeyboardAccessEnabled)
        // Exposed to VoiceOver as a radio group with its segments as children.
        XCTAssertTrue(control.isAccessibilityElement())
        XCTAssertEqual(control.accessibilityRole(), .radioGroup)
        XCTAssertEqual(control.accessibilityChildren()?.count, 5)

        control.triggerSegment(1)
        XCTAssertEqual(model.snapshot.colorMode, .Intensity)
        XCTAssertTrue(spin { control.selectedSegment == 1 })
        model.perform(.ColorByCloud)  // the key 5
        XCTAssertTrue(spin { control.selectedSegment == 4 }, "the control follows the core")
    }

    // MARK: - Helpers

    private struct ColorModeHost: View {
        let model: EngineModel
        var body: some View {
            ColorModeControl(state: ColorModeControl.State(model.snapshot)) { model.perform($0) }
                .padding()
        }
    }

    private func show<V: View>(_ view: V) -> NSWindow {
        let window = NSWindow(contentRect: NSRect(x: 160, y: 160, width: 480, height: 320),
                              styleMask: [.titled], backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        window.contentView = NSHostingView(rootView: view)
        window.orderFrontRegardless()
        windows.append(window)
        return window
    }

    private func spin(timeout: TimeInterval = 20, until condition: () -> Bool) -> Bool {
        let deadline = Date().addingTimeInterval(timeout)
        while !condition() && Date() < deadline {
            RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.01))
        }
        return condition()
    }

    private func run(for seconds: TimeInterval) {
        let end = Date().addingTimeInterval(seconds)
        while Date() < end {
            RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.01))
        }
    }

    /// Waits until the view has drawn nothing for a while.
    private func settle(_ view: PointLoomMetalView, timeout: TimeInterval = 10) -> Bool {
        let deadline = Date().addingTimeInterval(timeout)
        var last = view.framesDrawn
        var quietSince = Date()
        while Date() < deadline {
            RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.01))
            if view.framesDrawn != last {
                last = view.framesDrawn
                quietSince = Date()
            } else if Date().timeIntervalSince(quietSince) > 0.3 {
                return true
            }
        }
        return false
    }

    private func wait<T>(timeout: TimeInterval = 20, for value: () -> T?) -> T? {
        var result: T?
        _ = spin(timeout: timeout) {
            result = value()
            return result != nil
        }
        return result
    }

    private func makeFolder() throws -> URL {
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("pointloom-viewport-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        folders.append(folder)
        return folder
    }

    private static func descendants(of view: NSView?) -> [NSView] {
        guard let view else { return [] }
        return [view] + view.subviews.flatMap { descendants(of: $0) }
    }

    /// A binary PCD: x y z (and intensity) as F4.
    private static func pcd(count: Int, intensity: Bool) -> Data {
        let fields = intensity ? "x y z intensity" : "x y z"
        let n = intensity ? 4 : 3
        var data = Data("""
            VERSION 0.7
            FIELDS \(fields)
            SIZE \(Array(repeating: "4", count: n).joined(separator: " "))
            TYPE \(Array(repeating: "F", count: n).joined(separator: " "))
            COUNT \(Array(repeating: "1", count: n).joined(separator: " "))
            WIDTH \(count)
            HEIGHT 1
            VIEWPOINT 0 0 0 1 0 0 0
            POINTS \(count)
            DATA binary

            """.utf8)
        for i in 0..<count {
            var values = [Float(i) * 0.1, Float(i % 5) * 0.2, Float(i % 3) * 0.3]
            if intensity { values.append(Float(i)) }
            for value in values {
                withUnsafeBytes(of: value.bitPattern.littleEndian) { data.append(contentsOf: $0) }
            }
        }
        return data
    }

    /// rightMouseDragged uses consecutive canvas pixel positions so pan
    /// follows the cursor even when NSEvent.deltaX / deltaY disagree or are zero.
    func testRightMouseDragPansFromCanvasPositionDelta() throws {
        let model = EngineModel(physicalMemory: 16 << 30)
        defer { model.shutdown() }
        guard model.hasMetal else { throw XCTSkip("no Metal device") }
        let window = show(ViewportView(model: model))
        let view = try XCTUnwrap(wait { Self.descendants(of: window.contentView).compactMap { $0 as? PointLoomMetalView }.first })
        model.loadSyntheticCloud(points: 2_000)
        XCTAssertTrue(spin { model.snapshot.hasData && model.snapshot.hud.status == .Idle })
        let beforePivot = model.snapshot.hud.pivotWorld

        let p0 = view.convert(NSPoint(x: view.bounds.midX, y: view.bounds.midY), to: nil)
        let p1 = view.convert(NSPoint(x: view.bounds.midX + 40, y: view.bounds.midY + 20), to: nil)
        let down = try XCTUnwrap(NSEvent.mouseEvent(
            with: .rightMouseDown, location: p0, modifierFlags: [], timestamp: 0,
            windowNumber: window.windowNumber, context: nil, eventNumber: 1, clickCount: 1, pressure: 1))
        let drag = try XCTUnwrap(NSEvent.mouseEvent(
            with: .rightMouseDragged, location: p1, modifierFlags: [], timestamp: 0.02,
            windowNumber: window.windowNumber, context: nil, eventNumber: 2, clickCount: 1, pressure: 1))
        let up = try XCTUnwrap(NSEvent.mouseEvent(
            with: .rightMouseUp, location: p1, modifierFlags: [], timestamp: 0.04,
            windowNumber: window.windowNumber, context: nil, eventNumber: 3, clickCount: 1, pressure: 0))

        let framesBefore = view.framesDrawn
        let beforeCamera = model.cameraDigest()
        view.rightMouseDown(with: down)
        view.rightMouseDragged(with: drag)
        view.rightMouseUp(with: up)
        XCTAssertNotEqual(model.cameraDigest(), beforeCamera)
        XCTAssertTrue(spin { view.framesDrawn > framesBefore }, "position-delta right drag triggers a pan redraw even with zero NSEvent.deltaX/deltaY")
        let afterPivot = model.snapshot.hud.pivotWorld
        XCTAssertEqual(afterPivot.x, beforePivot.x, accuracy: 1e-9, "pan must keep pivot world coordinates fixed")
        XCTAssertEqual(afterPivot.y, beforePivot.y, accuracy: 1e-9)
        XCTAssertEqual(afterPivot.z, beforePivot.z, accuracy: 1e-9)
    }
}
