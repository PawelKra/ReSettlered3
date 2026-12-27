import AppKit
import CoreGraphics
import Foundation

// Generates a 1024x1024 original macOS HIG squircle icon for Install ReSettlered III.app.
// 100% procedural open-source artwork (no copyrighted game assets).

func makeSquirclePath(rect: CGRect, cornerRadius: CGFloat) -> CGPath {
    // Continuous-corner Apple HIG squircle approximation via NSBezierPath superellipse
    let path = CGMutablePath()
    let cx = rect.midX
    let cy = rect.midY
    let half = rect.width / 2.0
    let flat = half - cornerRadius
    let n: CGFloat = 2.55
    let steps = 512

    for i in 0...steps {
        let theta = CGFloat(i) / CGFloat(steps) * 2.0 * .pi
        let ct = cos(theta)
        let st = sin(theta)
        let sx: CGFloat = ct >= 0 ? 1.0 : -1.0
        let sy: CGFloat = st >= 0 ? 1.0 : -1.0
        let px = cx + sx * (flat + cornerRadius * pow(abs(ct), 2.0 / n))
        let py = cy + sy * (flat + cornerRadius * pow(abs(st), 2.0 / n))
        if i == 0 {
            path.move(to: CGPoint(x: px, y: py))
        } else {
            path.addLine(to: CGPoint(x: px, y: py))
        }
    }
    path.closeSubpath()
    return path
}

func makeShieldPath(center: CGPoint, width: CGFloat, height: CGFloat) -> CGPath {
    let p = CGMutablePath()
    let topY = center.y + height * 0.48
    let shoulderY = center.y + height * 0.34
    let midY = center.y - height * 0.04
    let botY = center.y - height * 0.52
    let hw = width * 0.50

    p.move(to: CGPoint(x: center.x, y: topY))
    p.addQuadCurve(to: CGPoint(x: center.x + hw, y: shoulderY),
                   control: CGPoint(x: center.x + hw * 0.62, y: topY - height * 0.03))
    p.addCurve(to: CGPoint(x: center.x, y: botY),
               control1: CGPoint(x: center.x + hw * 0.98, y: midY),
               control2: CGPoint(x: center.x + hw * 0.42, y: botY + height * 0.14))
    p.addCurve(to: CGPoint(x: center.x - hw, y: shoulderY),
               control1: CGPoint(x: center.x - hw * 0.42, y: botY + height * 0.14),
               control2: CGPoint(x: center.x - hw * 0.98, y: midY))
    p.addQuadCurve(to: CGPoint(x: center.x, y: topY),
                   control: CGPoint(x: center.x - hw * 0.62, y: topY - height * 0.03))
    p.closeSubpath()
    return p
}

guard CommandLine.arguments.count == 2 else {
    fputs("usage: MakeInstallerIcon <out.png>\n", stderr)
    exit(1)
}
let outPath = CommandLine.arguments[1]

let size = 1024
let cs = CGColorSpaceCreateDeviceRGB()
guard let ctx = CGContext(
    data: nil,
    width: size,
    height: size,
    bitsPerComponent: 8,
    bytesPerRow: size * 4,
    space: cs,
    bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
) else {
    fputs("Failed to create CGContext\n", stderr)
    exit(1)
}

ctx.setAllowsAntialiasing(true)
ctx.setShouldAntialias(true)
ctx.interpolationQuality = .high

let sqRect = CGRect(x: 100, y: 100, width: 824, height: 824)
let sqPath = makeSquirclePath(rect: sqRect, cornerRadius: 185.4)

// 1. Soft macOS HIG drop shadow
ctx.saveGState()
ctx.setShadow(offset: CGSize(width: 0, height: -14), blur: 28,
              color: CGColor(red: 0, green: 0, blue: 0, alpha: 0.36))
ctx.addPath(sqPath)
ctx.setFillColor(CGColor(red: 0.08, green: 0.16, blue: 0.25, alpha: 1.0))
ctx.fillPath()
ctx.restoreGState()

// 2. Clipped squircle background: deep royal alpine navy with warm gold center bloom
ctx.saveGState()
ctx.addPath(sqPath)
ctx.clip()

let bgColors = [
    CGColor(red: 0.13, green: 0.30, blue: 0.44, alpha: 1.0),
    CGColor(red: 0.08, green: 0.19, blue: 0.31, alpha: 1.0),
    CGColor(red: 0.04, green: 0.10, blue: 0.19, alpha: 1.0)
] as CFArray
if let grad = CGGradient(colorsSpace: cs, colors: bgColors, locations: [0.0, 0.55, 1.0]) {
    ctx.drawLinearGradient(
        grad,
        start: CGPoint(x: 512, y: 924),
        end: CGPoint(x: 512, y: 100),
        options: []
    )
}

// Subtle warm radial glow behind shield
let glowColors = [
    CGColor(red: 0.96, green: 0.76, blue: 0.32, alpha: 0.26),
    CGColor(red: 0.25, green: 0.55, blue: 0.72, alpha: 0.10),
    CGColor(red: 0.0, green: 0.0, blue: 0.0, alpha: 0.0)
] as CFArray
if let radial = CGGradient(colorsSpace: cs, colors: glowColors, locations: [0.0, 0.55, 1.0]) {
    ctx.drawRadialGradient(
        radial,
        startCenter: CGPoint(x: 512, y: 548),
        startRadius: 20,
        endCenter: CGPoint(x: 512, y: 548),
        endRadius: 380,
        options: []
    )
}

// 3. Heraldic shield silhouette
let shieldCenter = CGPoint(x: 512, y: 525)
let outerShield = makeShieldPath(center: shieldCenter, width: 490, height: 560)
let innerShield = makeShieldPath(center: shieldCenter, width: 438, height: 502)

ctx.saveGState()
ctx.setShadow(offset: CGSize(width: 0, height: -12), blur: 24,
              color: CGColor(red: 0, green: 0, blue: 0, alpha: 0.50))
ctx.addPath(outerShield)
let goldRimColors = [
    CGColor(red: 1.00, green: 0.91, blue: 0.62, alpha: 1.0),
    CGColor(red: 0.85, green: 0.64, blue: 0.20, alpha: 1.0),
    CGColor(red: 0.58, green: 0.39, blue: 0.08, alpha: 1.0)
] as CFArray
ctx.clip()
if let rimGrad = CGGradient(colorsSpace: cs, colors: goldRimColors, locations: [0.0, 0.52, 1.0]) {
    ctx.drawLinearGradient(
        rimGrad,
        start: CGPoint(x: 512, y: 810),
        end: CGPoint(x: 512, y: 230),
        options: []
    )
}
ctx.restoreGState()

// Inner deep emerald-teal shield field
ctx.saveGState()
ctx.addPath(innerShield)
ctx.clip()
let fieldColors = [
    CGColor(red: 0.12, green: 0.39, blue: 0.33, alpha: 1.0),
    CGColor(red: 0.07, green: 0.25, blue: 0.24, alpha: 1.0),
    CGColor(red: 0.04, green: 0.14, blue: 0.16, alpha: 1.0)
] as CFArray
if let fieldGrad = CGGradient(colorsSpace: cs, colors: fieldColors, locations: [0.0, 0.55, 1.0]) {
    ctx.drawLinearGradient(
        fieldGrad,
        start: CGPoint(x: 512, y: 780),
        end: CGPoint(x: 512, y: 260),
        options: []
    )
}
ctx.restoreGState()

// Subtle inner hairline
ctx.saveGState()
ctx.addPath(innerShield)
ctx.setStrokeColor(CGColor(red: 1.0, green: 0.92, blue: 0.68, alpha: 0.35))
ctx.setLineWidth(3.0)
ctx.strokePath()
ctx.restoreGState()

// 4. Crisp bold serif Roman numeral "III" in luminous gold
NSGraphicsContext.saveGraphicsState()
let nsCtx = NSGraphicsContext(cgContext: ctx, flipped: false)
NSGraphicsContext.current = nsCtx

let font = NSFont(name: "Georgia-Bold", size: 230) ?? NSFont.boldSystemFont(ofSize: 230)
let attrs: [NSAttributedString.Key: Any] = [
    .font: font,
    .foregroundColor: NSColor(calibratedRed: 0.98, green: 0.85, blue: 0.45, alpha: 1.0),
    .kern: -8.0
]
let str = NSAttributedString(string: "III", attributes: attrs)
let textSize = str.size()
let textOrigin = CGPoint(
    x: shieldCenter.x - textSize.width / 2.0 + 4.0,
    y: shieldCenter.y - textSize.height / 2.0 + 18.0
)

ctx.saveGState()
ctx.setShadow(offset: CGSize(width: 0, height: -8), blur: 14,
              color: CGColor(red: 0, green: 0, blue: 0, alpha: 0.55))
str.draw(at: textOrigin)
ctx.restoreGState()
NSGraphicsContext.restoreGraphicsState()

// 5. Bottom-right crisp macOS install down-arrow badge
let badgeCenter = CGPoint(x: 742, y: 276)
let badgeRadius: CGFloat = 114
ctx.saveGState()
ctx.setShadow(offset: CGSize(width: 0, height: -8), blur: 18,
              color: CGColor(red: 0, green: 0, blue: 0, alpha: 0.45))
let badgeRect = CGRect(x: badgeCenter.x - badgeRadius, y: badgeCenter.y - badgeRadius,
                       width: badgeRadius * 2, height: badgeRadius * 2)
ctx.setFillColor(CGColor(red: 0.16, green: 0.55, blue: 0.96, alpha: 1.0))
ctx.fillEllipse(in: badgeRect)
ctx.restoreGState()

// Badge gradient fill
ctx.saveGState()
ctx.addEllipse(in: badgeRect)
ctx.clip()
let badgeColors = [
    CGColor(red: 0.28, green: 0.67, blue: 1.00, alpha: 1.0),
    CGColor(red: 0.08, green: 0.42, blue: 0.86, alpha: 1.0)
] as CFArray
if let bGrad = CGGradient(colorsSpace: cs, colors: badgeColors, locations: [0.0, 1.0]) {
    ctx.drawLinearGradient(
        bGrad,
        start: CGPoint(x: badgeCenter.x, y: badgeCenter.y + badgeRadius),
        end: CGPoint(x: badgeCenter.x, y: badgeCenter.y - badgeRadius),
        options: []
    )
}
ctx.restoreGState()

// White rim around badge
ctx.saveGState()
ctx.setStrokeColor(CGColor(red: 1.0, green: 1.0, blue: 1.0, alpha: 0.92))
ctx.setLineWidth(10.0)
ctx.strokeEllipse(in: badgeRect.insetBy(dx: 5, dy: 5))
ctx.restoreGState()

// Crisp white download/install arrow inside badge
ctx.saveGState()
ctx.setStrokeColor(CGColor(red: 1.0, green: 1.0, blue: 1.0, alpha: 1.0))
ctx.setLineWidth(20.0)
ctx.setLineCap(.round)
ctx.setLineJoin(.round)
// Shaft
ctx.move(to: CGPoint(x: badgeCenter.x, y: badgeCenter.y + 46))
ctx.addLine(to: CGPoint(x: badgeCenter.x, y: badgeCenter.y - 34))
// Arrowhead
ctx.move(to: CGPoint(x: badgeCenter.x - 36, y: badgeCenter.y - 4))
ctx.addLine(to: CGPoint(x: badgeCenter.x, y: badgeCenter.y - 40))
ctx.addLine(to: CGPoint(x: badgeCenter.x + 36, y: badgeCenter.y - 4))
// Tray line
ctx.move(to: CGPoint(x: badgeCenter.x - 42, y: badgeCenter.y - 58))
ctx.addLine(to: CGPoint(x: badgeCenter.x + 42, y: badgeCenter.y - 58))
ctx.strokePath()
ctx.restoreGState()

// 6. Subtle top rim highlight bevel on the squircle
ctx.saveGState()
ctx.addPath(sqPath)
ctx.setStrokeColor(CGColor(red: 1.0, green: 1.0, blue: 1.0, alpha: 0.22))
ctx.setLineWidth(5.0)
ctx.strokePath()
ctx.restoreGState()

ctx.restoreGState() // unclip squircle

guard let cgImg = ctx.makeImage() else {
    fputs("Failed to finalize CGImage\n", stderr)
    exit(1)
}
let rep = NSBitmapImageRep(cgImage: cgImg)
guard let pngData = rep.representation(using: .png, properties: [:]) else {
    fputs("Failed to encode PNG\n", stderr)
    exit(1)
}
do {
    try pngData.write(to: URL(fileURLWithPath: outPath))
} catch {
    fputs("Failed to write \(outPath): \(error)\n", stderr)
    exit(1)
}
