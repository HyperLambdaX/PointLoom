// Draws the PointLoom app icon ("织点", woven points) and writes the macOS
// AppIcon set: a lattice of points on a gently curved surface, coloured by
// height, with two threads running over and under the points.
//   swift scripts/make_app_icon.swift App/Assets.xcassets/AppIcon.appiconset
import AppKit
import CoreGraphics

let outputDirectory = URL(fileURLWithPath: CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : ".")

struct RGB { var r, g, b: CGFloat }

func mix(_ a: RGB, _ b: RGB, _ t: CGFloat) -> RGB {
    RGB(r: a.r + (b.r - a.r) * t, g: a.g + (b.g - a.g) * t, b: a.b + (b.b - a.b) * t)
}

func hex(_ v: UInt32) -> RGB {
    RGB(r: CGFloat((v >> 16) & 0xFF) / 255, g: CGFloat((v >> 8) & 0xFF) / 255, b: CGFloat(v & 0xFF) / 255)
}

/// Low to high: deep blue, cyan, green, yellow, orange.
let ramp: [RGB] = [hex(0x3157F5), hex(0x1FC2E6), hex(0x4BDF80), hex(0xF4D447), hex(0xFF8438)]

func rampColor(_ t: CGFloat) -> RGB {
    let x = max(0, min(1, t)) * CGFloat(ramp.count - 1)
    let i = min(Int(x), ramp.count - 2)
    return mix(ramp[i], ramp[i + 1], x - CGFloat(i))
}

func draw(size: Int) -> CGImage {
    let s = CGFloat(size) / 1024
    let space = CGColorSpace(name: CGColorSpace.sRGB)!
    let ctx = CGContext(data: nil, width: size, height: size, bitsPerComponent: 8, bytesPerRow: 0, space: space,
                        bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    ctx.scaleBy(x: s, y: s)

    // The macOS icon grid: an 824 pt body with a continuous-corner radius, a soft shadow.
    let body = CGRect(x: 100, y: 100, width: 824, height: 824)
    let shape = CGPath(roundedRect: body, cornerWidth: 186, cornerHeight: 186, transform: nil)
    ctx.saveGState()
    ctx.setShadow(offset: CGSize(width: 0, height: -10), blur: 28, color: CGColor(gray: 0, alpha: 0.45))
    ctx.addPath(shape)
    ctx.setFillColor(CGColor(srgbRed: 0.08, green: 0.09, blue: 0.11, alpha: 1))
    ctx.fillPath()
    ctx.restoreGState()
    ctx.saveGState()
    ctx.addPath(shape)
    ctx.clip()
    let background = CGGradient(colorsSpace: space, colors: [
        CGColor(srgbRed: 0x24 / 255.0, green: 0x29 / 255.0, blue: 0x33 / 255.0, alpha: 1),
        CGColor(srgbRed: 0x0E / 255.0, green: 0x10 / 255.0, blue: 0x14 / 255.0, alpha: 1),
    ] as CFArray, locations: [0, 1])!
    ctx.drawLinearGradient(background, start: CGPoint(x: 512, y: 924), end: CGPoint(x: 512, y: 100), options: [])
    let glow = CGGradient(colorsSpace: space, colors: [
        CGColor(srgbRed: 0.35, green: 0.55, blue: 1.0, alpha: 0.20),
        CGColor(srgbRed: 0.35, green: 0.55, blue: 1.0, alpha: 0.0),
    ] as CFArray, locations: [0, 1])!
    ctx.drawRadialGradient(glow, startCenter: CGPoint(x: 512, y: 470), startRadius: 0,
                           endCenter: CGPoint(x: 512, y: 470), endRadius: 430, options: [])

    // A 13 x 13 lattice on a curved surface, seen from above at an angle.
    let n = 13
    struct Dot { var x, y, depth, height: CGFloat; var i, j: Int }
    func surface(_ u: CGFloat, _ v: CGFloat) -> CGFloat {
        0.32 * sin(1.7 * u + 0.5) * cos(1.25 * v - 0.2) + 0.12 * v
    }
    let yaw: CGFloat = 0.62, pitch: CGFloat = 0.98
    func project(_ u: CGFloat, _ v: CGFloat, _ h: CGFloat) -> (CGFloat, CGFloat, CGFloat) {
        let x1 = u * cos(yaw) - v * sin(yaw)
        let y1 = u * sin(yaw) + v * cos(yaw)
        let y2 = y1 * cos(pitch) - h * sin(pitch)
        let z2 = y1 * sin(pitch) + h * cos(pitch)
        let depth = 3.2 + y2 * 0.9  // farther rows are smaller
        let scale: CGFloat = 520 / depth * 1.5
        return (512 + x1 * scale, 500 + z2 * scale * 0.95, depth)
    }
    var dots: [Dot] = []
    var minH = CGFloat.greatestFiniteMagnitude, maxH = -CGFloat.greatestFiniteMagnitude
    for i in 0..<n {
        for j in 0..<n {
            let u = CGFloat(i) / CGFloat(n - 1) * 2 - 1
            let v = CGFloat(j) / CGFloat(n - 1) * 2 - 1
            let h = surface(u, v)
            minH = min(minH, h)
            maxH = max(maxH, h)
            let (x, y, d) = project(u, v, h)
            dots.append(Dot(x: x, y: y, depth: d, height: h, i: i, j: j))
        }
    }
    func dot(_ d: Dot) {
        let t = (d.height - minH) / (maxH - minH)
        let c = rampColor(t)
        let r = 12.5 * 3.2 / d.depth
        ctx.setFillColor(CGColor(srgbRed: c.r, green: c.g, blue: c.b, alpha: 1))
        ctx.fillEllipse(in: CGRect(x: d.x - r, y: d.y - r, width: 2 * r, height: 2 * r))
    }
    let order = dots.sorted { $0.depth > $1.depth }  // back to front
    order.forEach(dot)

    // Two threads, one along a row and one along a column, over and under the points.
    func thread(_ points: [Dot], over: (Dot) -> Bool) {
        let path = CGMutablePath()
        path.move(to: CGPoint(x: points[0].x, y: points[0].y))
        for k in 1..<points.count {
            let a = points[k - 1], b = points[k]
            path.addQuadCurve(to: CGPoint(x: (a.x + b.x) / 2, y: (a.y + b.y) / 2), control: CGPoint(x: a.x, y: a.y))
        }
        path.addLine(to: CGPoint(x: points.last!.x, y: points.last!.y))
        ctx.saveGState()
        ctx.setLineCap(.round)
        ctx.setLineJoin(.round)
        ctx.addPath(path)
        ctx.setStrokeColor(CGColor(gray: 0, alpha: 0.35))
        ctx.setLineWidth(16)
        ctx.strokePath()
        ctx.addPath(path)
        ctx.setStrokeColor(CGColor(srgbRed: 0.96, green: 0.97, blue: 1.0, alpha: 0.95))
        ctx.setLineWidth(8.5)
        ctx.strokePath()
        ctx.restoreGState()
        points.filter { !over($0) }.forEach(dot)  // where the thread passes under
    }
    thread(dots.filter { $0.j == 4 }.sorted { $0.i < $1.i }, over: { $0.i % 2 == 0 })
    thread(dots.filter { $0.i == 8 }.sorted { $0.j < $1.j }, over: { $0.j % 2 == 1 })
    ctx.restoreGState()

    // A fine rim light along the top of the body.
    ctx.addPath(CGPath(roundedRect: body.insetBy(dx: 1.5, dy: 1.5), cornerWidth: 185, cornerHeight: 185, transform: nil))
    ctx.setStrokeColor(CGColor(gray: 1, alpha: 0.10))
    ctx.setLineWidth(3)
    ctx.strokePath()
    return ctx.makeImage()!
}

func write(_ image: CGImage, to url: URL) {
    let rep = NSBitmapImageRep(cgImage: image)
    try! rep.representation(using: .png, properties: [:])!.write(to: url)
}

try! FileManager.default.createDirectory(at: outputDirectory, withIntermediateDirectories: true)
var images: [[String: String]] = []
for points in [16, 32, 128, 256, 512] {
    for scale in [1, 2] {
        let pixels = points * scale
        let name = "icon_\(points)x\(points)\(scale == 2 ? "@2x" : "").png"
        write(draw(size: pixels), to: outputDirectory.appendingPathComponent(name))
        images.append(["idiom": "mac", "size": "\(points)x\(points)", "scale": "\(scale)x", "filename": name])
    }
}
let contents: [String: Any] = ["images": images, "info": ["author": "xcode", "version": 1]]
let json = try! JSONSerialization.data(withJSONObject: contents, options: [.prettyPrinted, .sortedKeys])
try! json.write(to: outputDirectory.appendingPathComponent("Contents.json"))
print("wrote \(images.count) icons to \(outputDirectory.path)")
