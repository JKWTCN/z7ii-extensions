// Render the vector artwork at the standard Finder and Dock icon sizes.
import AppKit

let image = NSImage(contentsOfFile: CommandLine.arguments[1])!
let folder = URL(fileURLWithPath: CommandLine.arguments[2])
try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
for size in [16, 32, 128, 256, 512] {
    for scale in 1...2 {
        let pixels = size * scale
        let bitmap = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: pixels, pixelsHigh: pixels,
            bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
            colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: bitmap)
        image.draw(in: NSRect(x: 0, y: 0, width: pixels, height: pixels))
        NSGraphicsContext.restoreGraphicsState()
        let suffix = scale == 1 ? "" : "@2x"
        let path = folder.appendingPathComponent("icon_\(size)x\(size)\(suffix).png")
        try bitmap.representation(using: .png, properties: [:])!.write(to: path)
    }
}

// Optional Windows ICO container. The payloads are the same PNGs used in the Mac icon.
if CommandLine.arguments.count == 4 {
    let sizes = [16, 32, 128, 256]
    var directory = Data([0, 0, 1, 0, UInt8(sizes.count), 0])
    var payload = Data()
    for size in sizes {
        let png = try Data(contentsOf: folder.appendingPathComponent("icon_\(size)x\(size).png"))
        let dimension = UInt8(truncatingIfNeeded: size)
        directory.append(contentsOf: [dimension, dimension, 0, 0, 1, 0, 32, 0])
        for value in [png.count, 6 + 16 * sizes.count + payload.count] {
            withUnsafeBytes(of: UInt32(value).littleEndian) { directory.append(contentsOf: $0) }
        }
        payload.append(png)
    }
    try (directory + payload).write(to: URL(fileURLWithPath: CommandLine.arguments[3]))
}
