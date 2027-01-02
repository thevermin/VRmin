// The game's window on the Mac: what the left eye sees, like the one any VR game leaves on the desktop (this Alyx doesn't
// open its own).   "Half-Life Alyx" <the file shared with puente.cpp>
// 30 images a second, and none while the window can't be seen. Closing it doesn't close the game.
import AppKit
import IOSurface

let PIXELS = 4096 * 4096 * 8, BLOCK = 88 + PIXELS   // (see puente.cpp)
let map: UnsafeMutableRawPointer = {
    let fd = CommandLine.arguments.count > 1 ? open(CommandLine.arguments[1], O_RDONLY) : -1
    guard fd >= 0, let m = mmap(nil, 64 + BLOCK * 2, PROT_READ, MAP_SHARED, fd, 0), m != MAP_FAILED else { exit(1) }
    return m
}()

final class Window: NSObject, NSWindowDelegate {
    let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 960, height: 600), styleMask: [.titled, .closable, .miniaturizable, .resizable],
                          backing: .buffered, defer: false)
    let image = CALayer()
    var surfaces: [IOSurface] = [], next = 0, seen: UInt32 = 0
    override init() {
        super.init()
        window.title = "Half-Life: Alyx"
        window.backgroundColor = .black
        window.collectionBehavior = .fullScreenPrimary
        window.delegate = self
        let view = NSView()
        view.layer = image; view.wantsLayer = true
        image.backgroundColor = .black
        image.contentsGravity = .resizeAspectFill
        window.contentView = view
        window.center()
        window.setFrameAutosaveName("Alyx")
        window.orderFrontRegardless()   // (without taking the keyboard from what you were doing)
    }
    func windowWillClose(_: Notification) { exit(0) }

    func draw() {
        guard window.occlusionState.contains(.visible) else { return }
        let header = map.assumingMemoryBound(to: Int32.self)
        guard header[4] == 2 else { return }
        let block = map + 64 + BLOCK * Int(header[0] & 1), frame = block.assumingMemoryBound(to: UInt32.self)
        let number = frame[0], eye = Int(frame[1] / 2), height = Int(frame[2]), row = Int(frame[1]) * 4
        guard number != 0, number != seen, eye > 0, height > 0, row * height <= PIXELS else { return }
        let tall = min(height, eye * 10 / 16), top = (height - tall) / 2   // (its middle, as wide as a screen)
        if surfaces.first?.width != eye || surfaces.first?.height != tall {
            let format: UInt32 = frame[3] == 28 ? 0x52474241 : 0x42475241   // (RGBA, BGRA)
            surfaces = (0..<3).compactMap { _ in IOSurface(properties: [.width: eye, .height: tall, .bytesPerElement: 4, .pixelFormat: format]) }
        }
        guard surfaces.count == 3 else { return }
        let to = surfaces[next]
        to.lock(options: [], seed: nil)
        for y in 0..<tall { memcpy(to.baseAddress + y * to.bytesPerRow, block + 88 + (top + y) * row, eye * 4) }
        to.unlock(options: [], seed: nil)
        OSMemoryBarrier()
        guard frame[0] == number else { return }   // (the game was already drawing over it)
        seen = number; next = (next + 1) % 3
        CATransaction.begin(); CATransaction.setDisableActions(true)
        image.contents = to
        CATransaction.commit()
    }
}

let app = NSApplication.shared
app.setActivationPolicy(.regular)
let menu = NSMenu(), item = NSMenuItem()
item.submenu = NSMenu()
item.submenu?.addItem(withTitle: "⌘W", action: #selector(NSWindow.performClose(_:)), keyEquivalent: "w")
menu.addItem(item); app.mainMenu = menu
let window = Window()
let timer = Timer(timeInterval: 1 / 30, repeats: true) { _ in
    if getppid() == 1 { exit(0) }   // (who opened it is gone)
    window.draw()
}
RunLoop.main.add(timer, forMode: .common)
app.run()
