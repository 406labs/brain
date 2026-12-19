// Run from the repository root. See app/icon/README.md for packaging.
import AppKit

let folder = URL(fileURLWithPath: CommandLine.arguments[1])
func blue(_ r: CGFloat, _ g: CGFloat, _ b: CGFloat) -> NSColor {
    NSColor(srgbRed: r / 255, green: g / 255, blue: b / 255, alpha: 1)
}

func draw(_ size: Int) -> Data {
    let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: size, pixelsHigh: size,
        bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
        colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
    NSGraphicsContext.saveGraphicsState()
    defer { NSGraphicsContext.restoreGraphicsState() }
    NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)!
    let ctx = NSGraphicsContext.current!.cgContext
    ctx.scaleBy(x: CGFloat(size)/1024, y: CGFloat(size)/1024)
    ctx.translateBy(x: 512, y: 512)
    let tile = NSBezierPath()
    // A continuous curve into the straight edges keeps the silhouette soft at Dock size.
    tile.move(to: NSPoint(x: -136, y: -412))
    for quarter in 0..<4 {
        let turn = AffineTransform(rotationByDegrees: CGFloat(quarter * 90))
        func corner(_ x: CGFloat, _ y: CGFloat) -> NSPoint {
            turn.transform(NSPoint(x: x, y: y))
        }
        tile.line(to: corner(136, -412))
        tile.curve(to: corner(412, -136), controlPoint1: corner(348, -412),
                   controlPoint2: corner(412, -348))
    }
    tile.close()
    ctx.saveGState()
    ctx.setShadow(offset: CGSize(width: 0, height: -12), blur: 24,
                  color: NSColor.black.withAlphaComponent(0.25).cgColor)
    blue(12, 61, 155).setFill()
    tile.fill()
    ctx.restoreGState()
    NSGradient(colors: [blue(15, 54, 164), blue(13, 99, 222), blue(57, 163, 255)])!
        .draw(in: tile, angle: 73)
    tile.lineWidth = 5
    NSColor.white.withAlphaComponent(0.26).setStroke()
    tile.stroke()

    // Reflect the same outer lobes as the home glyph. Keep the smaller sizes uncluttered.
    ctx.scaleBy(x: 28, y: -28)
    ctx.translateBy(x: 0, y: -12)
    ctx.setLineCap(.round)
    ctx.setLineJoin(.round)
    ctx.setStrokeColor(NSColor.white.cgColor)
    ctx.setLineWidth(size <= 32 ? 2.1 : 1.66)
    ctx.setShadow(offset: CGSize(width: 0, height: -CGFloat(size)/160),
                  blur: CGFloat(size)/90, color: blue(0, 46, 135).withAlphaComponent(0.45).cgColor)
    func point(_ x: CGFloat, _ y: CGFloat) -> CGPoint { CGPoint(x: x, y: y) }
    ctx.move(to: point(0, 5))
    ctx.addLine(to: point(0, 19))
    for sign: CGFloat in [-1, 1] {
        ctx.saveGState()
        ctx.scaleBy(x: sign, y: 1)
        ctx.move(to: point(0, 5))
        ctx.addCurve(to: point(6, 5), control1: point(0, 1), control2: point(6, 1))
        ctx.addCurve(to: point(9, 12), control1: point(10, 5), control2: point(11, 10))
        ctx.addCurve(to: point(7, 19), control1: point(12, 16), control2: point(9, 19))
        ctx.addCurve(to: point(0, 19), control1: point(6, 23), control2: point(0, 23))
        ctx.move(to: point(9, 12))
        ctx.addQuadCurve(to: point(5, 14), control: point(6, 11))
        if size > 16 {
            ctx.move(to: point(6, 5))
            ctx.addQuadCurve(to: point(4, 8), control: point(6, 8))
            ctx.move(to: point(0, 15))
            ctx.addQuadCurve(to: point(2.9, 17.6), control: point(2.9, 15))
        }
        ctx.restoreGState()
    }
    ctx.strokePath()
    if size >= 64 {
        ctx.setShadow(offset: .zero, blur: 0, color: nil)
        ctx.setLineWidth(0.44)
        ctx.setFillColor(blue(95, 235, 229).cgColor)
        for pt in [point(-4, 8), point(5, 14)] {
            ctx.addEllipse(in: CGRect(x: pt.x-1.26, y: pt.y-1.26, width: 2.52, height: 2.52))
            ctx.drawPath(using: .fillStroke)
        }
    }
    return rep.representation(using: .png, properties: [:])!
}
for points in [16, 32, 128, 256, 512] {
    for scale in [1, 2] {
        let name = "icon_\(points)x\(points)" + (scale == 2 ? "@2x" : "") + ".png"
        try draw(points * scale).write(to: folder.appendingPathComponent(name))
    }
}
