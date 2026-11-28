import AppKit
import MetalKit
import PointloomBridge
import SwiftUI

/// The Metal viewport. Handles mouse and trackpad events directly (no SwiftUI
/// gestures), converts them to pixels with the origin at the top-left and hands
/// them to the core, which decides what they mean (SPEC 9.3).
final class PointloomMetalView: MTKView {
    weak var model: EngineModel?

    /// P mode (SPEC 9.3): the cursor becomes a crosshair.
    var pickingPivot = false {
        didSet {
            if pickingPivot != oldValue { window?.invalidateCursorRects(for: self) }
        }
    }

    override var acceptsFirstResponder: Bool { true }

    override func resetCursorRects() {
        if pickingPivot { addCursorRect(bounds, cursor: .crosshair) }
    }
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    private var scale: CGFloat { window?.backingScaleFactor ?? 2.0 }

    private func pointerEvent(_ kind: pointloom.PointerKind, _ event: NSEvent) -> pointloom.PointerEvent {
        let location = convert(event.locationInWindow, from: nil)
        var e = pointloom.PointerEvent()
        e.kind = kind
        e.x = Float(location.x * scale)
        e.y = Float((bounds.height - location.y) * scale)
        e.modifiers = Self.modifiers(event.modifierFlags)
        e.clickCount = Int32(event.type == .scrollWheel || event.type == .magnify ? 0 : event.clickCount)
        return e
    }

    static func modifiers(_ flags: NSEvent.ModifierFlags) -> UInt32 {
        KeyTranslation.modifiers(flags)
    }

    private func send(_ event: pointloom.PointerEvent) {
        MainActor.assumeIsolated { model?.handlePointer(event) }
    }

    override func mouseDown(with event: NSEvent) {
        window?.makeFirstResponder(self)  // keys then report Focus.Viewport
        send(pointerEvent(.LeftDown, event))
    }
    override func mouseUp(with event: NSEvent) { send(pointerEvent(.LeftUp, event)) }
    override func rightMouseDown(with event: NSEvent) { send(pointerEvent(.RightDown, event)) }
    override func rightMouseUp(with event: NSEvent) { send(pointerEvent(.RightUp, event)) }

    override func mouseDragged(with event: NSEvent) {
        var e = pointerEvent(.LeftDrag, event)
        e.dx = Float(event.deltaX * scale)
        e.dy = Float(event.deltaY * scale)  // NSEvent deltas grow downward
        send(e)
    }

    override func rightMouseDragged(with event: NSEvent) {
        var e = pointerEvent(.RightDrag, event)
        e.dx = Float(event.deltaX * scale)
        e.dy = Float(event.deltaY * scale)
        send(e)
    }

    override func scrollWheel(with event: NSEvent) {
        var e = pointerEvent(.Scroll, event)
        e.precise = event.hasPreciseScrollingDeltas
        // Trackpad deltas are in points; wheel deltas are in lines.
        let factor = event.hasPreciseScrollingDeltas ? scale : 1.0
        e.dx = Float(event.scrollingDeltaX * factor)
        e.dy = Float(event.scrollingDeltaY * factor)
        send(e)
    }

    override func magnify(with event: NSEvent) {
        var e = pointerEvent(.Magnify, event)
        e.magnify = Float(event.magnification)
        send(e)
    }

    override func viewDidChangeBackingProperties() {
        super.viewDidChangeBackingProperties()
        reportViewport()
    }

    func reportViewport(size newSize: CGSize? = nil) {
        let size = newSize ?? drawableSize
        guard size.width >= 1, size.height >= 1 else { return }
        MainActor.assumeIsolated {
            model?.setViewport(widthPx: UInt32(size.width), heightPx: UInt32(size.height), backingScale: Float(scale))
        }
    }
}

extension PointloomMetalView: ViewportRedrawing {
    func setNeedsRedraw() { needsDisplay = true }

    func setContinuousRedraw(_ continuous: Bool) {
        // Draw on demand unless the core animates (inertia, held keys, centring).
        if continuous == !isPaused { return }
        isPaused = !continuous
        enableSetNeedsDisplay = !continuous
        if !continuous { needsDisplay = true }
    }
}

/// Embeds the MTKView in SwiftUI.
struct ViewportView: NSViewRepresentable {
    let model: EngineModel
    var pickingPivot = false

    func makeCoordinator() -> Coordinator { Coordinator(model: model) }

    func makeNSView(context: Context) -> PointloomMetalView {
        let view = PointloomMetalView(frame: .zero, device: model.metalDevice)
        view.model = model
        view.delegate = context.coordinator
        view.colorPixelFormat = pointloom.mac.MetalViewRenderer.colorPixelFormat()
        view.depthStencilPixelFormat = pointloom.mac.MetalViewRenderer.depthPixelFormat()
        view.clearDepth = 0.0  // reverse-Z
        view.framebufferOnly = true
        view.isPaused = true
        view.enableSetNeedsDisplay = true
        view.autoResizeDrawable = true
        // bgra8Unorm drawable + sRGB layer colourspace: the shader writes sRGB values (SPEC 7.4).
        if let layer = view.layer as? CAMetalLayer {
            layer.colorspace = CGColorSpace(name: CGColorSpace.sRGB)
        }
        model.viewport = view
        return view
    }

    func updateNSView(_ nsView: PointloomMetalView, context: Context) {
        nsView.pickingPivot = pickingPivot
    }

    final class Coordinator: NSObject, MTKViewDelegate {
        let model: EngineModel

        init(model: EngineModel) { self.model = model }

        func mtkView(_ view: MTKView, drawableSizeWillChange size: CGSize) {
            (view as? PointloomMetalView)?.reportViewport(size: size)
        }

        func draw(in view: MTKView) {
            MainActor.assumeIsolated {
                // Fetch the pass descriptor first: it acquires the drawable.
                let pass = view.currentRenderPassDescriptor
                model.draw(drawable: view.currentDrawable, pass: pass)
            }
        }
    }
}
