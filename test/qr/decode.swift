// test/qr/decode.swift PNG... -- each PNG's QR code as macOS reads it
// (Core Image's detector, as a phone's camera would): one line each, the
// text or "(none)".
import CoreImage
import Foundation

let detector = CIDetector(ofType: CIDetectorTypeQRCode, context: nil, options: [CIDetectorAccuracy: CIDetectorAccuracyHigh])!
for path in CommandLine.arguments.dropFirst() {
    guard var img = CIImage(contentsOf: URL(fileURLWithPath: path)) else { print("(unreadable)"); continue }
    // small pictures (the TV's 256x192) made bigger first, each pixel a square
    if img.extent.width < 600 {
        img = img.samplingNearest().transformed(by: CGAffineTransform(scaleX: 4, y: 4))
    }
    let found = detector.features(in: img).compactMap { ($0 as? CIQRCodeFeature)?.messageString }
    print(found.first ?? "(none)")
}
