import AppKit

// Draws the updater icon: the Maestro icon with a green "download" badge (a white arrow
// pointing down) at the lower right, in the spirit of the green arrow under the logo of the
// original updater. Writes an .iconset directory with every size; build.sh turns it into .icns.
//
//   make-icon <Maestro .icns> <output .iconset directory>

let arguments = CommandLine.arguments
guard arguments.count == 3, let source = NSImage(contentsOfFile: arguments[1]) else {
    FileHandle.standardError.write(Data("usage: make-icon <source.icns> <output.iconset>\n".utf8))
    exit(2)
}
let output = URL(fileURLWithPath: arguments[2], isDirectory: true)
try? FileManager.default.createDirectory(at: output, withIntermediateDirectories: true)

func render(pixels: Int) -> NSBitmapImageRep? {
    guard let rep = NSBitmapImageRep(
        bitmapDataPlanes: nil, pixelsWide: pixels, pixelsHigh: pixels, bitsPerSample: 8, samplesPerPixel: 4,
        hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0),
        let context = NSGraphicsContext(bitmapImageRep: rep) else { return nil }
    rep.size = NSSize(width: pixels, height: pixels)
    let size = CGFloat(pixels)
    NSGraphicsContext.saveGraphicsState()
    NSGraphicsContext.current = context
    context.imageInterpolation = .high

    // The Maestro icon, from the representation made for this size.
    let best = source.representations
        .filter { $0.pixelsWide >= pixels }
        .min { $0.pixelsWide < $1.pixelsWide } ?? source.representations.max { $0.pixelsWide < $1.pixelsWide }
    best?.draw(in: NSRect(x: 0, y: 0, width: size, height: size), from: .zero, operation: .sourceOver, fraction: 1,
               respectFlipped: false, hints: nil)

    // The 16 and 32 pixel representations get their own drawing: the badge is smaller and
    // pushed further into the corner, so that the apex, the left leg, the crossbar and the top
    // of the right leg of the "A" stay visible and the letter still reads.
    let radius: CGFloat, centre: CGPoint
    switch pixels {
    case ...16:
        radius = size * 0.25
        centre = CGPoint(x: size * 0.72, y: size * 0.28)
    case ...32:
        radius = size * 0.205
        centre = CGPoint(x: size * 0.76, y: size * 0.24)
    case ...64:
        radius = size * 0.255
        centre = CGPoint(x: size * 0.705, y: size * 0.295)
    default:
        radius = size * 0.235
        centre = CGPoint(x: size * 0.715, y: size * 0.285)
    }
    let ring = pixels <= 16 ? 0.75 : max(1, radius * 0.13)
    let circle = NSRect(x: centre.x - radius, y: centre.y - radius, width: radius * 2, height: radius * 2)

    // White ring, with a soft shadow at the larger sizes, to part the badge from the icon.
    NSGraphicsContext.saveGraphicsState()
    if pixels >= 64 {
        let shadow = NSShadow()
        shadow.shadowColor = NSColor.black.withAlphaComponent(0.3)
        shadow.shadowBlurRadius = size * 0.02
        shadow.shadowOffset = NSSize(width: 0, height: -size * 0.008)
        shadow.set()
    }
    NSColor.white.setFill()
    NSBezierPath(ovalIn: circle.insetBy(dx: -ring, dy: -ring)).fill()
    NSGraphicsContext.restoreGraphicsState()

    let gradient = NSGradient(starting: NSColor(srgbRed: 0.27, green: 0.85, blue: 0.42, alpha: 1),
                              ending: NSColor(srgbRed: 0.10, green: 0.62, blue: 0.28, alpha: 1))
    gradient?.draw(in: NSBezierPath(ovalIn: circle), angle: -90)

    // The arrow: a shaft and a chevron head, round ends.
    let line = radius * (pixels <= 16 ? 0.38 : pixels <= 32 ? 0.32 : 0.24)
    let arrow = NSBezierPath()
    arrow.lineWidth = line
    arrow.lineCapStyle = .round
    arrow.lineJoinStyle = .round
    let tip = CGPoint(x: centre.x, y: centre.y - radius * 0.46)
    arrow.move(to: CGPoint(x: centre.x, y: centre.y + radius * 0.50))
    arrow.line(to: tip)
    arrow.move(to: CGPoint(x: centre.x - radius * 0.40, y: tip.y + radius * 0.40))
    arrow.line(to: tip)
    arrow.line(to: CGPoint(x: centre.x + radius * 0.40, y: tip.y + radius * 0.40))
    NSColor.white.setStroke()
    arrow.stroke()

    NSGraphicsContext.restoreGraphicsState()
    return rep
}

let files: [(String, Int)] = [
    ("icon_16x16.png", 16), ("icon_16x16@2x.png", 32), ("icon_32x32.png", 32), ("icon_32x32@2x.png", 64),
    ("icon_128x128.png", 128), ("icon_128x128@2x.png", 256), ("icon_256x256.png", 256), ("icon_256x256@2x.png", 512),
    ("icon_512x512.png", 512), ("icon_512x512@2x.png", 1024),
]
for (name, pixels) in files {
    guard let rep = render(pixels: pixels), let data = rep.representation(using: .png, properties: [:]) else {
        FileHandle.standardError.write(Data("could not draw \(name)\n".utf8))
        exit(1)
    }
    do {
        try data.write(to: output.appendingPathComponent(name))
    } catch {
        FileHandle.standardError.write(Data("could not write \(name): \(error.localizedDescription)\n".utf8))
        exit(1)
    }
}
