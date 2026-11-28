import AppKit
import MetalKit
import PointloomBridge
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
        let view = try XCTUnwrap(wait { Self.descendants(of: window.contentView).compactMap { $0 as? PointloomMetalView }.first })
        // No _srgb format: the shader writes sRGB values and the layer says so (SPEC 7.4).
        XCTAssertEqual(view.colorPixelFormat, .bgra8Unorm)
        XCTAssertEqual(view.depthStencilPixelFormat, .depth32Float)
        XCTAssertEqual(view.clearDepth, 0.0)  // reverse-Z
        let layer = try XCTUnwrap(view.layer as? CAMetalLayer)
        XCTAssertEqual(layer.colorspace?.name, CGColorSpace.sRGB)
        XCTAssertTrue(view.pickingPivot, "P mode reaches the view (crosshair cursor)")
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
        let control = try XCTUnwrap(wait { Self.descendants(of: window.contentView).compactMap { $0 as? NSSegmentedControl }.first })

        // x y z intensity: Height, Intensity and By Cloud work; RGB and Label are greyed out.
        XCTAssertEqual(control.segmentCount, 5)
        XCTAssertTrue(control.isEnabled(forSegment: 0))
        XCTAssertTrue(control.isEnabled(forSegment: 1))
        XCTAssertFalse(control.isEnabled(forSegment: 2))
        XCTAssertFalse(control.isEnabled(forSegment: 3))
        XCTAssertTrue(control.isEnabled(forSegment: 4))
        XCTAssertEqual(control.selectedSegment, 0, "no colours: Height (SPEC 8.6)")

        control.selectedSegment = 1
        _ = control.sendAction(control.action, to: control.target)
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
}
