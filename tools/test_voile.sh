#!/bin/bash
# Test the actual renderer adapter with a temporary VRS1 producer, without Steam or a headset.
set -eu
cd "$(dirname "$0")/.."
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
{
echo 'import Foundation'
sed -n '/^enum GameFrames {/,/^\/\/ MARK: - End VRmin frame transport/p' mac/renderer/main.swift
cat <<'SWIFT'
let root = URL(fileURLWithPath: CommandLine.arguments[1]).resolvingSymlinksInPath()
let fm = FileManager.default
let relative = "drive_c/questvrbridge/cuadros_42.bin"
let raw = GameFrames.guestRoot + relative
func offer(_ path: String, _ library: String, _ nonce: UInt32 = 19, _ size: Int = 65536) -> UnsafeMutableRawPointer? {
    GameFrames.map(path, library: library, slot: size, nonce: nonce)
}
do {
    let prefix = root.appendingPathComponent("voile/VRChat/prefix")
    let file = prefix.appendingPathComponent(relative)
    try fm.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
    let length = 64 + 3 * 65536
    var frame = Data(count: length)
    frame.withUnsafeMutableBytes { (bytes: UnsafeMutableRawBufferPointer) in
        let h = bytes.bindMemory(to: UInt32.self)
        h[0] = 0x31535256; h[1] = 19; h[3] = 3; h[4] = 65536
        h[16] = 0xaabbccdd
    }
    try frame.write(to: file)
    for (path,lib) in [(file.path,""),(raw,root.path)] {
        let ptr = offer(path,lib)!
        let h = ptr.assumingMemoryBound(to: UInt32.self)
        precondition(h[16] == 0xaabbccdd)
        h[2] = 19
        munmap(ptr,length)
        let observed = try Data(contentsOf:file)
        precondition(observed[8] == 19)
    }
    precondition(offer(raw,"") == nil && offer(raw,root.path,20) == nil)
    precondition(offer(raw,root.path,19,512) == nil && offer(raw,root.path,19,Int.max) == nil)
    precondition(offer(raw + "/../other",root.path) == nil)
    try frame.prefix(64).write(to:file)
    precondition(offer(raw,root.path) == nil)
    let outside = root.appendingPathComponent("outside")
    try frame.write(to:outside)
    try fm.removeItem(at:file)
    try fm.createSymbolicLink(at:file,withDestinationURL:outside)
    precondition(offer(raw,root.path) == nil)
    precondition(GameFrames.framePath(raw,library:root.path) == nil)
    print("VRS1: native + VRmin Voile OK")
}
SWIFT
} > "$TMP/main.swift"
xcrun swift -module-cache-path "${TMPDIR:-/tmp}/vrmin-swift-tests" "$TMP/main.swift" "$TMP"
