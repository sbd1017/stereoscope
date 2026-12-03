// Build an Apple spatial photo (stereo-pair HEIC, the format iPhone and Vision Pro write)
// from a left and a right image, with ImageIO, so the bridge's HEIC path can be tested
// without a real iPhone photo. macOS only.
//
//     swift tests/make_spatial.swift LEFT.png RIGHT.png OUT.heic

import Foundation
import ImageIO
import UniformTypeIdentifiers

let args = CommandLine.arguments
guard args.count == 4 else {
    FileHandle.standardError.write("usage: make_spatial.swift LEFT RIGHT OUT.heic\n".data(using: .utf8)!)
    exit(2)
}

func load(_ path: String) -> CGImage {
    let src = CGImageSourceCreateWithURL(URL(fileURLWithPath: path) as CFURL, nil)!
    return CGImageSourceCreateImageAtIndex(src, 0, nil)!
}

let left = load(args[1]), right = load(args[2])
let out = URL(fileURLWithPath: args[3])
guard let dest = CGImageDestinationCreateWithURL(out as CFURL, UTType.heic.identifier as CFString, 2, nil) else {
    fatalError("cannot create HEIC destination")
}

let width = Double(left.width)
let focal = width * 0.8  // pixels; any plausible pinhole camera will do for a test file
let intrinsics: [Double] = [focal, 0, width / 2, 0, focal, Double(left.height) / 2, 0, 0, 1]
let baseline = 0.064  // metres, between the two cameras

func props(isLeft: Bool) -> [CFString: Any] {
    [
        kCGImagePropertyGroups: [
            kCGImagePropertyGroupIndex: 0,
            kCGImagePropertyGroupType: kCGImagePropertyGroupTypeStereoPair,
            (isLeft ? kCGImagePropertyGroupImageIsLeftImage : kCGImagePropertyGroupImageIsRightImage): true,
            kCGImagePropertyGroupImageDisparityAdjustment: 0,
        ] as [CFString: Any],
        kCGImagePropertyHEIFDictionary: [
            kIIOMetadata_CameraModelKey: [
                kIIOCameraModel_Intrinsics: intrinsics,
                kIIOCameraModel_ModelType: kIIOCameraModelType_SimplifiedPinhole,
            ] as [CFString: Any],
            kIIOMetadata_CameraExtrinsicsKey: [
                kIIOCameraExtrinsics_Position: [isLeft ? 0 : baseline, 0, 0],
                kIIOCameraExtrinsics_Rotation: [1.0, 0, 0, 0, 1, 0, 0, 0, 1],
            ] as [CFString: Any],
        ] as [CFString: Any],
        kCGImagePropertyHasAlpha: false,
    ]
}

CGImageDestinationAddImage(dest, left, props(isLeft: true) as CFDictionary)
CGImageDestinationAddImage(dest, right, props(isLeft: false) as CFDictionary)
CGImageDestinationSetProperties(dest, [kCGImagePropertyPrimaryImage: 0] as CFDictionary)
guard CGImageDestinationFinalize(dest) else { fatalError("could not write \(out.path)") }

// Read it back: ImageIO must see a stereo pair, or the file is no use as a fixture.
let check = CGImageSourceCreateWithURL(out as CFURL, nil)!
let groups = (CGImageSourceCopyProperties(check, nil) as? [CFString: Any])?[kCGImagePropertyGroups] as? [[CFString: Any]] ?? []
let stereo = groups.contains { ($0[kCGImagePropertyGroupType] as? String) == (kCGImagePropertyGroupTypeStereoPair as String) }
print("wrote \(out.path): \(CGImageSourceGetCount(check)) images, stereo pair group: \(stereo)")
if !stereo { exit(1) }
