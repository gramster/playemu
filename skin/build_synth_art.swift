// SPDX-License-Identifier: GPL-2.0-or-later
// Generate the static Synth faceplate. Run from the repository root:
// swift -module-cache-path .build/swift-cache skin/build_synth_art.swift | python3 skin/pack_synth_art.py
import AppKit

let layout = try String(contentsOfFile: "qemu/synth-panel-layout.h", encoding: .utf8)
func captures(_ pattern: String) -> [[String]] {
    let regex = try! NSRegularExpression(pattern: pattern)
    return regex.matches(in: layout, range: NSRange(layout.startIndex..., in: layout)).map { match in
        (1..<match.numberOfRanges).map { String(layout[Range(match.range(at: $0), in: layout)!]) }
    }
}
let geometry = Dictionary(uniqueKeysWithValues: captures(#"#define (SYNTH_\w+) (\d+)"#).map { ($0[0], Int($0[1])!) })
func g(_ name: String) -> CGFloat { CGFloat(geometry["SYNTH_" + name]!) }
let width = Int(g("PANEL_W")), height = Int(g("PANEL_H"))
let bitmap = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: width, pixelsHigh: height,
                              bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
                              colorSpaceName: .deviceRGB, bytesPerRow: width * 4, bitsPerPixel: 32)!
NSGraphicsContext.saveGraphicsState()
NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: bitmap)
func color(_ hex: UInt32) -> NSColor {
    NSColor(deviceRed: CGFloat((hex >> 16) & 255) / 255,
            green: CGFloat((hex >> 8) & 255) / 255, blue: CGFloat(hex & 255) / 255, alpha: 1)
}
func box(_ x: CGFloat, _ y: CGFloat, _ w: CGFloat, _ h: CGFloat) -> CGRect {
    CGRect(x: x, y: CGFloat(height) - y - h, width: w, height: h)
}
func rounded(_ rect: CGRect, _ radius: CGFloat, _ fill: UInt32, _ edge: UInt32? = nil) {
    let path = NSBezierPath(roundedRect: rect, xRadius: radius, yRadius: radius)
    color(fill).setFill()
    path.fill()
    if let edge = edge {
        color(edge).setStroke()
        path.lineWidth = 1
        path.stroke()
    }
}
func gradient(_ rect: CGRect, _ radius: CGFloat, _ top: UInt32, _ bottom: UInt32) {
    let path = NSBezierPath(roundedRect: rect, xRadius: radius, yRadius: radius)
    NSGradient(starting: color(bottom), ending: color(top))!.draw(in: path, angle: 90)
}
func text(_ value: String, _ x: CGFloat, _ y: CGFloat, _ size: CGFloat,
          _ tint: UInt32, centered: Bool = false) {
    let label = NSAttributedString(string: value, attributes: [
        .font: NSFont.systemFont(ofSize: size, weight: .medium),
        .foregroundColor: color(tint)])
    let bounds = label.size()
    label.draw(at: CGPoint(x: centered ? x - bounds.width / 2 : x,
                           y: CGFloat(height) - y - bounds.height))
}

rounded(box(0, 0, CGFloat(width), CGFloat(height)), 0, 0x111418)
let chassis = box(8, 8, CGFloat(width - 16), CGFloat(height - 16))
gradient(chassis, 19, 0x343b44, 0x171b21)
color(0x454e59).setStroke()
NSBezierPath(roundedRect: chassis, xRadius: 19, yRadius: 19).stroke()
text("SynthEmu", 1008, 36, 32, 0xe8edf2)
text("Multi-engine Polyphonic Synthesizer", 742, 51, 14, 0xbbc6d1)

let dx = g("DISPLAY_X"), dy = g("DISPLAY_Y"), dw = g("DISPLAY_W"), dh = g("DISPLAY_H")
rounded(box(dx - 7, dy - 7, dw + 14, dh + 14), 6, 0x0b0d10, 0x535b65)
rounded(box(dx, dy, dw, dh), 0, 0x000000)
rounded(box(g("KNOB_X") + 1.5 * g("KNOB_STEP_X"), 94, 1, 274), 0, 0x4b535e)

func knob(_ x: CGFloat, _ y: CGFloat, _ r: CGFloat) {
    rounded(box(x - r - 3, y - r + 1, 2*r + 6, 2*r + 6), r + 3, 0x101317)
    gradient(box(x - r, y - r, 2*r, 2*r), r, 0x687481, 0x20252c)
    gradient(box(x - r + 3, y - r + 3, 2*r - 6, 2*r - 6), r - 3, 0x424b56, 0x282e36)
}
let left = ["Volume", "Tempo", "Pitchbend"]
for row in 0..<3 {
    for col in 0..<5 {
        let x = g("KNOB_X") + CGFloat(col) * g("KNOB_STEP_X")
        let y = g("KNOB_Y") + CGFloat(row) * g("KNOB_STEP_Y")
        let radius = g("KNOB_RADIUS")
        knob(x, y, radius)
        rounded(box(x - 0.5, y - radius + 4, 1, 2 * radius - 8), 0, 0x85919d)
        if col < 2 {
            text(col == 0 ? left[row] : "C\(row + 1)", x, y + 31, 14, 0xc5cfd8, centered: true)
        }
    }
}
let encoderX = g("ENCODER_X"), encoderY = g("ENCODER_Y")
let encoderRadius = g("ENCODER_RADIUS"), pushHalf = g("ENCODER_PUSH_HALF_WIDTH")
knob(encoderX, encoderY, encoderRadius)
rounded(box(encoderX - pushHalf, encoderY - encoderRadius + 5, 2 * pushHalf,
            2 * encoderRadius - 10), 4, 0x343c46, 0x85919d)
for button in captures(#"X\((\d+), (\d+), (\d+), (\d+), "([^"]*)", "([^"]*)"\)"#) {
    let n = button.prefix(4).map { CGFloat(Int($0)!) }
    let (x, y, w, h) = (n[0], n[1], n[2], n[3])
    if w == 0 { continue }
    rounded(box(x - 2, y + 1, w + 4, h + 4), 8, 0x12161b)
    gradient(box(x, y, w, h), 7, 0x47515d, 0x1e242c)
    rounded(box(x + 2, y + 2, w - 4, h - 4), 5, 0x272e37, 0x46505a)
    text(button[4], x + 8, y + (button[5].isEmpty ? 43 : 32), 13, 0xe9eff4)
    text(button[5], x + 8, y + 49, 12, 0x9caab7)
}
let size = g("PAD_SIZE")
for row in 0..<Int(g("PAD_ROWS")) {
    for col in 0..<Int(g("PAD_COLS")) {
        let x = g("PAD_X") + CGFloat(col) * g("PAD_STEP")
        let y = g("PAD_Y") + CGFloat(row) * g("PAD_STEP")
        rounded(box(x - 3, y - 2, size + 6, size + 6), 8, 0x101318)
        gradient(box(x, y, size, size), 6, 0x495461, 0x292f38)
    }
}
NSGraphicsContext.restoreGraphicsState()
if CommandLine.arguments.contains("--preview") {
    FileHandle.standardOutput.write(bitmap.representation(using: .png, properties: [:])!)
} else {
    let rgba = bitmap.bitmapData!
    var rgb = Data(capacity: width * height * 3)
    for i in 0..<(width * height) {
        let offset = 4 * i
        rgb.append(rgba[offset])
        rgb.append(rgba[offset + 1])
        rgb.append(rgba[offset + 2])
    }
    FileHandle.standardOutput.write(rgb)
}
