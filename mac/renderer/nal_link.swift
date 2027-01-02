// Copyright (C) 2026 Evgeniy Varygin, https://github.com/EugeneVM
// Based on VRmin by thevermin, https://github.com/thevermin/vrmin. Licensed under GPL-3.0 (see LICENSE).
import Foundation
import Darwin
import IOSurface
import CoreVideo

/// Writes the encoder settings the GPTK 3 interposer reads (nal_config.json in the data folder), from the values the app
/// passed to this renderer: per-eye size, fps, bitrate and codec.
func writeNalConfig() {
    guard let dir = env["QVB_DATA"], !dir.isEmpty else { return }
    let cfg: [String: Any] = [
        "eye": EYE, "fps": FPS, "mbps": BITRATE / 1_000_000,
        "codec": CODEC_HEVC ? "hevc" : "h264", "backend": "d3dmetal",
        "encoderMode": env["VRMIN_ENCODER_MODE"] ?? "real",
    ]
    guard let data = try? JSONSerialization.data(withJSONObject: cfg, options: [.sortedKeys]) else { return }
    let path = dir + "/nal_config.json"
    try? data.write(to: URL(fileURLWithPath: path), options: .atomic)
}

/// Receives composited SBS frames from the GPTK 3 interposer (inside the Wine game process) over a mach
/// service and encodes them with the built-in async encoder, exactly like the shared-memory frames.
/// Wire format (mach message): header id 0x56524D33, one port descriptor (the frame IOSurface), then
/// poseId/seq/blitMsX100. The reply port (msgh_remote_port) gets a header-only ack (id 0x56524D32) once
/// the frame has been encoded, so the interposer knows the surface is free to reuse.
final class SurfaceSink {
    private let shared: Shared
    private weak var game: GameLink?

    init(shared: Shared, game: GameLink) {
        self.shared = shared
        self.game = game
    }

    private struct SinkMsg {
        var header: mach_msg_header_t
        var body: mach_msg_body_t
        var desc: mach_msg_port_descriptor_t
        var poseId: UInt32 = 0
        var seq: UInt32 = 0
        var blitMsX100: UInt32 = 0
    }

    func start() {
        Thread.detachNewThread { [self] in
            var service: mach_port_t = 0
            guard mach_port_allocate(mach_task_self_, MACH_PORT_RIGHT_RECEIVE, &service) == KERN_SUCCESS,
                  mach_port_insert_right(mach_task_self_, service, service, UInt32(MACH_MSG_TYPE_MAKE_SEND)) == KERN_SUCCESS
            else { print("[sink] no se pudo crear el puerto"); return }
            // bootstrap_register is not exposed to Swift; BOOTSTRAP_NOT_PRIVILEGED is 1100 (bootstrap.h).
            var registered: Int32 = 1100
            "vrmin.frame.sink".withCString { name in
                for _ in 0..<50 where registered != 0 {
                    registered = qvbBootstrapRegister(bootstrap_port, name, service)
                    if registered != 0 { usleep(100_000) }
                }
            }
            guard registered == 0 else { print("[sink] no se pudo registrar el servicio"); return }
            print("[sink] esperando superficies en vrmin.frame.sink")
            while true {
                // Oversized receive buffer: an exact-size buffer fails delivery with
                // MACH_RCV_TOO_LARGE and the kernel never hands over the reply port.
                var buf = [UInt8](repeating: 0, count: 1024)
                let kr = buf.withUnsafeMutableBufferPointer { bp -> kern_return_t in
                    bp.baseAddress!.withMemoryRebound(to: mach_msg_header_t.self, capacity: 1) {
                        mach_msg($0, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, 1024, service, 5000, 0)
                    }
                }
                if kr != KERN_SUCCESS { continue }
                let msg = buf.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: 0, as: SinkMsg.self) }
                guard msg.header.msgh_id == 0x56524D33 else { continue }
                let replyPort = msg.header.msgh_remote_port
                let surf = IOSurfaceLookupFromMachPort(msg.desc.name)
                mach_port_deallocate(mach_task_self_, msg.desc.name)
                guard let surf else { ack(replyPort); continue }
                var pbUn: Unmanaged<CVPixelBuffer>?
                guard CVPixelBufferCreateWithIOSurface(nil, surf, nil, &pbUn) == kCVReturnSuccess, let pbUn else { ack(replyPort); continue }
                let pb = pbUn.takeRetainedValue()
                if msg.blitMsX100 > 0 {
                    let b = Double(msg.blitMsX100) / 100.0
                    Perf.shared.addMac(b); Perf.shared.addMacGpu(b)
                }
                let pid = msg.poseId != 0 ? msg.poseId : (shared.pose?.id ?? 0)
                guard let game else { ack(replyPort); continue }
                game.handleSurfaceFrame(pb, poseId: pid) { self.ack(replyPort) }
            }
        }
    }

    private func ack(_ port: mach_port_t) {
        guard port != 0 else { return }
        var ack = mach_msg_header_t()
        ack.msgh_bits = 18  // MACH_MSGH_BITS(MOVE_SEND_ONCE=18, local=0)
        ack.msgh_size = UInt32(MemoryLayout<mach_msg_header_t>.size)
        ack.msgh_remote_port = port
        ack.msgh_id = 0x56524D32
        let kr = mach_msg(&ack, MACH_SEND_MSG, ack.msgh_size, 0, 0, MACH_MSG_TIMEOUT_NONE, 0)
        if kr != 0 { print("[sink] ack send err \(kr)") }
    }
}

@_silgen_name("bootstrap_register")
func qvbBootstrapRegister(_ port: mach_port_t, _ name: UnsafePointer<CChar>, _ service: mach_port_t) -> Int32
