import AppKit
import MetalKit
import PointLoomBridge
import SwiftUI

/// The Metal viewport. Handles mouse and trackpad events directly (no SwiftUI
/// gestures), converts them to pixels with the origin at the top-left and hands
/// them to the core, which decides what they mean (SPEC 9.3).
final class PointLoomMetalView: MTKView {
    weak var model: EngineModel?

    // MARK: - Frame scheduling (SPEC 9.3)
    //
    // The view draws explicitly: MTKView is paused and ignores setNeedsDisplay,
    // so it never draws on its own, and a display link of the view's own calls
    // draw() at the next screen refresh while a redraw is pending or the core
    // animates. MetalKit's internal scheduling stopped drawing for good when
    // the App was launched by opening a folder from Finder or `open` (the
    // viewport stayed blank), so the viewport does not depend on it.
    // A file switch's first frame does not wait for the link: the model asks
    // for it right after the engine call, before SwiftUI updates the window
    // (ADR-023).

    /// Frames drawn by this view (for tests).
    private(set) var framesDrawn = 0
    /// Frames drawn at once rather than by the display link (for tests).
    private(set) var immediateFrames = 0
    private var redrawPending = false
    private var continuous = false
    /// Read in deinit, which is not on the main actor; touched only on the main thread.
    nonisolated(unsafe) private var frameLink: CADisplayLink?

    deinit {
        frameLink?.invalidate()
    }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        // A display link follows the screen of the window it was made for:
        // start over in the new window and draw its first frame there.
        frameLink?.invalidate()
        frameLink = nil
        if window != nil { redrawPending = true }
        updateFrameLink()
    }

    private func updateFrameLink() {
        let wanted = redrawPending || continuous
        if wanted && frameLink == nil && window != nil {
            let link = displayLink(target: FrameLinkTarget(view: self), selector: #selector(FrameLinkTarget.step(_:)))
            // MTKView's default rate, also on ProMotion displays.
            link.preferredFrameRateRange = CAFrameRateRange(minimum: 30, maximum: 60, preferred: 60)
            link.add(to: .main, forMode: .common)
            frameLink = link
        }
        frameLink?.isPaused = !wanted
    }

    fileprivate func frameLinkFired() {
        guard redrawPending || continuous else {
            frameLink?.isPaused = true
            return
        }
        drawFrame()
    }

    private func drawFrame() {
        redrawPending = false
        draw()  // MTKView.draw(): calls the delegate's draw(in:)
        framesDrawn += 1
        updateFrameLink()
    }

    /// P mode (SPEC 9.3): the cursor becomes a crosshair.
    var pickingPivot = false {
        didSet {
            if pickingPivot != oldValue { window?.invalidateCursorRects(for: self) }
        }
    }

    override var acceptsFirstResponder: Bool { true }

    override func resetCursorRects() {
        if pickingPivot { addCursorRect(canvasBounds, cursor: .crosshair) }
    }
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    // VoiceOver: one element for the 3D view, named after what it shows.
    override func isAccessibilityElement() -> Bool { true }
    override func accessibilityRole() -> NSAccessibility.Role? { .image }
    override func accessibilityRoleDescription() -> String? { "3D view" }
    override func accessibilityLabel() -> String? {
        MainActor.assumeIsolated { model.map { Formatting.viewportAccessibilityLabel($0.snapshot) } ?? "Point cloud view" }
    }
    override func accessibilityHelp() -> String? {
        "Drag to rotate, right-drag to pan, scroll to zoom. Up and down arrows switch files, "
            + "left and right arrows rotate, F fits the view, P picks a pivot, Option P resets the pivot."
    }

    private var scale: CGFloat { window?.backingScaleFactor ?? 2.0 }

    // Pixel alignment is shared by the scissor, pointer conversion and cursor rect.
    private(set) var canvasPixels = CGRect.zero
    private var lastRightDragPx: CGPoint?
    var canvasBounds: CGRect {
        CGRect(x: canvasPixels.minX / scale, y: bounds.height - canvasPixels.maxY / scale,
               width: canvasPixels.width / scale, height: canvasPixels.height / scale)
    }

    var canvasInsets = EdgeInsets() {
        didSet {
            if canvasInsets != oldValue { reportViewport() }
        }
    }

    override func hitTest(_ point: NSPoint) -> NSView? {
        guard canvasBounds.contains(convert(point, from: superview)) else { return nil }
        return super.hitTest(point)
    }

    private func pointerEvent(_ kind: pointloom.PointerKind, _ event: NSEvent) -> pointloom.PointerEvent {
        let location = convert(event.locationInWindow, from: nil)
        var e = pointloom.PointerEvent()
        e.kind = kind
        e.x = Float(location.x * scale - canvasPixels.minX)
        e.y = Float((bounds.height - location.y) * scale - canvasPixels.minY)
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
    override func rightMouseDown(with event: NSEvent) {
        let e = pointerEvent(.RightDown, event)
        lastRightDragPx = CGPoint(x: CGFloat(e.x), y: CGFloat(e.y))
        send(e)
    }
    override func rightMouseUp(with event: NSEvent) {
        lastRightDragPx = nil
        send(pointerEvent(.RightUp, event))
    }

    override func mouseDragged(with event: NSEvent) {
        var e = pointerEvent(.LeftDrag, event)
        e.dx = Float(event.deltaX * scale)
        e.dy = Float(event.deltaY * scale)  // NSEvent deltas grow downward
        send(e)
    }

    override func rightMouseDragged(with event: NSEvent) {
        var e = pointerEvent(.RightDrag, event)
        let curr = CGPoint(x: CGFloat(e.x), y: CGFloat(e.y))
        if let prev = lastRightDragPx {
            e.dx = Float(curr.x - prev.x)
            e.dy = Float(curr.y - prev.y)
        } else {
            e.dx = Float(event.deltaX * scale)
            e.dy = Float(event.deltaY * scale)
        }
        lastRightDragPx = curr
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
        let left = (canvasInsets.leading * scale).rounded()
        let top = (canvasInsets.top * scale).rounded()
        let width = size.width - left - (canvasInsets.trailing * scale).rounded()
        let height = size.height - top - (canvasInsets.bottom * scale).rounded()
        guard width >= 1, height >= 1 else { return }
        let next = CGRect(x: left, y: top, width: width, height: height)
        if next != canvasPixels {
            canvasPixels = next
            if pickingPivot { window?.invalidateCursorRects(for: self) }
            // A change of origin alone is invisible to the core.
            setNeedsRedraw()
        }
        MainActor.assumeIsolated {
            model?.setViewport(widthPx: UInt32(width), heightPx: UInt32(height), backingScale: Float(scale))
        }
    }
}

extension PointLoomMetalView: ViewportRedrawing {
    func setNeedsRedraw() {
        redrawPending = true
        updateFrameLink()
    }

    func setContinuousRedraw(_ continuous: Bool) {
        // Draw on demand unless the core animates (inertia, held keys, centring).
        guard continuous != self.continuous else { return }
        self.continuous = continuous
        if !continuous { redrawPending = true }  // the frame that shows where the animation ended
        updateFrameLink()
    }

    @discardableResult
    func drawPendingFrameNow() -> Bool {
        // Also while animating (the pivot marker fades after every switch):
        // the link's next frame would wait behind SwiftUI's update. The model
        // asks only for a switch's first frame and only while at most one
        // frame is on the GPU, so frames do not pile up.
        guard redrawPending || continuous, window != nil else { return false }
        drawFrame()
        immediateFrames += 1
        return true
    }
}

/// The display link's target. It holds the view weakly: the run loop keeps the
/// link and the link keeps its target, so a strong reference would keep a
/// closed viewport alive.
private final class FrameLinkTarget: NSObject {
    weak var view: PointLoomMetalView?

    init(view: PointLoomMetalView) {
        self.view = view
    }

    @objc func step(_ link: CADisplayLink) {
        MainActor.assumeIsolated {
            guard let view else {
                link.invalidate()
                return
            }
            view.frameLinkFired()
        }
    }
}

/// Embeds the MTKView in SwiftUI.
struct ViewportView: NSViewRepresentable {
    let model: EngineModel
    var pickingPivot = false
    var canvasInsets = EdgeInsets()

    func makeCoordinator() -> Coordinator { Coordinator(model: model) }

    func makeNSView(context: Context) -> PointLoomMetalView {
        let view = PointLoomMetalView(frame: .zero, device: model.metalDevice)
        view.model = model
        view.delegate = context.coordinator
        view.colorPixelFormat = pointloom.mac.MetalViewRenderer.colorPixelFormat()
        view.depthStencilPixelFormat = pointloom.mac.MetalViewRenderer.depthPixelFormat()
        view.clearDepth = 0.0  // reverse-Z
        // Eye-Dome Lighting reads the depth after the points (SPEC 8.6).
        view.depthStencilStorageMode = .private
        view.depthStencilAttachmentTextureUsage = [.renderTarget, .shaderRead]
        view.framebufferOnly = true
        // Explicit drawing: MTKView never draws on its own; the view's display link calls draw().
        view.isPaused = true
        view.enableSetNeedsDisplay = false
        view.autoResizeDrawable = true
        // bgra8Unorm drawable + sRGB layer colourspace: the shader writes sRGB values (SPEC 7.4).
        if let layer = view.layer as? CAMetalLayer {
            layer.colorspace = CGColorSpace(name: CGColorSpace.sRGB)
        }
        model.viewport = view
        return view
    }

    func updateNSView(_ nsView: PointLoomMetalView, context: Context) {
        nsView.pickingPivot = pickingPivot
        nsView.canvasInsets = canvasInsets
    }

    final class Coordinator: NSObject, MTKViewDelegate {
        let model: EngineModel

        init(model: EngineModel) { self.model = model }

        func mtkView(_ view: MTKView, drawableSizeWillChange size: CGSize) {
            (view as? PointLoomMetalView)?.reportViewport(size: size)
        }

        func draw(in view: MTKView) {
            MainActor.assumeIsolated {
                // Fetch the pass descriptor first: it acquires the drawable.
                let pass = view.currentRenderPassDescriptor
                guard let metalView = view as? PointLoomMetalView else { return }
                model.draw(drawable: view.currentDrawable, pass: pass, originPx: metalView.canvasPixels.origin)
            }
        }
    }
}
