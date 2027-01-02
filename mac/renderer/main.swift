// QuestRenderer - etapa 2 de QuestVRBridge.
// Recibe la pose del Quest (vía server.py), renderiza la escena estéreo con Metal,
// la codifica en H.264 con el codificador por hardware del M2 (VideoToolbox)
// y devuelve cada cuadro al servidor para que lo mande al visor.
//
// Compilar:  xcrun swiftc -O renderer/main.swift -o renderer/QuestRenderer

import Foundation
import Security
import Metal
import CoreVideo
import CoreMedia
import VideoToolbox
import simd
import Accelerate
import CoreGraphics
import ImageIO
import UniformTypeIdentifiers
import CoreAudio
import AudioToolbox
import CoreText
import ScreenCaptureKit
import ApplicationServices
import Compression
import AppKit
import AVFoundation
import Vision
import CoreML
import CoreImage
import MetalFX
import Photos

/// Idioma de los mensajes que se ven en el Quest: inglés (por defecto) o español (VRMIN_LANG=es, lo pasa VRmin Host)
let IDIOMA_ES = ProcessInfo.processInfo.environment["VRMIN_LANG"] == "es"
func tr(_ es: String, _ en: String) -> String { IDIOMA_ES ? es : en }

setvbuf(stdout, nil, _IOLBF, 0)
signal(SIGPIPE, SIG_IGN)

/// VRmin OS, como visionOS: mientras ves la pantalla de la Mac en el visor, la pantalla de la MacBook se apaga (brillo en 0)
/// y vuelve sola al brillo que tenía cuando la cerrás, cuando el visor se desconecta o cuando se cierra VRmin Host.
/// Si se cerró de golpe con la pantalla apagada, al volver a abrirlo la pantalla vuelve como estaba.
/// (Usa DisplayServices, lo mismo que usan las teclas de brillo; las teclas de brillo también la vuelven a prender.)
final class BuiltinDim {
    static let shared = BuiltinDim()
    private typealias GetFn = @convention(c) (CGDirectDisplayID, UnsafeMutablePointer<Float>) -> Int32
    private typealias SetFn = @convention(c) (CGDirectDisplayID, Float) -> Int32
    private var getB: GetFn?, setB: SetFn?
    private var saved: Float = -1
    private let lock = NSLock()
    private let key = "vrminOsDimmedFrom"

    private init() {
        if let h = dlopen("/System/Library/PrivateFrameworks/DisplayServices.framework/DisplayServices", RTLD_NOW) {
            if let g = dlsym(h, "DisplayServicesGetBrightness") { getB = unsafeBitCast(g, to: GetFn.self) }
            if let st = dlsym(h, "DisplayServicesSetBrightness") { setB = unsafeBitCast(st, to: SetFn.self) }
        }
        let left = UserDefaults.standard.float(forKey: key)
        if left > 0, let id = builtin(), let setB {
            _ = setB(id, left)
            UserDefaults.standard.removeObject(forKey: key)
            print("[pantalla] La pantalla de la MacBook había quedado apagada: vuelve al brillo de antes")
        }
    }

    private func builtin() -> CGDirectDisplayID? {
        var ids = [CGDirectDisplayID](repeating: 0, count: 16), n: UInt32 = 0
        CGGetOnlineDisplayList(16, &ids, &n)
        return ids.prefix(Int(n)).first { CGDisplayIsBuiltin($0) != 0 }
    }

    /// Apagada mientras se ve en el visor. Al dejar de verla, vuelve un momento después (así, cuando la captura arranca de
    /// nuevo, por ejemplo al cambiar al ultrawide, la pantalla no parpadea).
    private var want = false
    func dim(_ on: Bool) {
        // (sin el permiso de Accesibilidad no se apaga: hay que poder aceptarlo en la Mac. Al aceptarlo, ver pointer)
        if on && !MouseBridge.shared.trusted { return }
        lock.lock(); want = on; lock.unlock()
        if on { apply(true); return }
        DispatchQueue.global().asyncAfter(deadline: .now() + 0.6) { [self] in
            lock.lock(); let w = want; lock.unlock()
            if !w { apply(false) }
        }
    }
    var wanted: Bool { lock.lock(); defer { lock.unlock() }; return want }
    func restoreNow() { lock.lock(); want = false; lock.unlock(); apply(false) }
    /// Después de rearmar las pantallas macOS le puede devolver el brillo a la de la MacBook: otra vez en 0 (los monitores
    /// los mira el reloj de externals)
    func again() {
        for wait in [0.5, 2.0] {
            DispatchQueue.global().asyncAfter(deadline: .now() + wait) { [self] in
                lock.lock(); defer { lock.unlock() }
                var b: Float = 0
                guard want, saved >= 0, let id = builtin(), let getB, let setB, getB(id, &b) == 0, b > 0 else { return }
                _ = setB(id, 0)
                print("[pantalla] macOS había prendido la pantalla de la MacBook al cambiar las pantallas: apagada otra vez")
            }
        }
    }

    // En un escritorio extendido no reconfiguramos las pantallas físicas.
    // Conservar los espacios de macOS evita que Finder y otras apps migren sus ventanas.
    static func extendedDesktop() -> Bool {
        var ids = [CGDirectDisplayID](repeating: 0, count: 32), n: UInt32 = 0
        guard CGGetOnlineDisplayList(32, &ids, &n) == .success else { return true }
        return ids.prefix(Int(n)).filter {
            CGDisplayVendorNumber($0) != 0x5156 && CGDisplayMirrorsDisplay($0) == 0
        }.count > 1
    }
    private var externalOff = false
    private var mirrored: [CGDirectDisplayID: CGPoint] = [:]   // (cada monitor que se puso en espejo, y dónde estaba)
    private var blackTimer: DispatchSourceTimer?   // (lo mantiene en negro)
    private func externals(_ on: Bool) {
        if on {
            guard !externalOff else { return }
            var ids = [CGDirectDisplayID](repeating: 0, count: 16), n: UInt32 = 0
            CGGetOnlineDisplayList(16, &ids, &n)
            let main = CGMainDisplayID()
            // (los que son espejo de otra pantalla, como la de la MacBook con el ultrawide, o pantallas virtuales, no)
            let ext = ids.prefix(Int(n)).filter { CGDisplayIsBuiltin($0) == 0 && $0 != main && CGDisplayMirrorsDisplay($0) == 0 && CGDisplayVendorNumber($0) != 0x5156 }
            // (VRmin OS: aunque no haya ninguno para poner en espejo —ya lo estaban—, igual se apagan: antes quedaban prendidos)
            if !Self.extendedDesktop() { ExternalWindows.saveNow() }
            var cfg: CGDisplayConfigRef?
            if !Self.extendedDesktop(), !ext.isEmpty, CGBeginDisplayConfiguration(&cfg) == .success, let cfg {
                var origins: [CGDirectDisplayID: CGPoint] = [:]
                for d in ext { origins[d] = CGDisplayBounds(d).origin; _ = CGConfigureDisplayMirrorOfDisplay(cfg, d, main) }
                if CGCompleteDisplayConfiguration(cfg, .forSession) == .success {
                    mirrored = origins
                    // (anotado: si el Host se cierra de golpe, al abrirse otra vez los saca del espejo)
                    UserDefaults.standard.set(origins.map { "\($0.key),\(Int($0.value.x)),\(Int($0.value.y))" }, forKey: Self.mirrorKey)
                    print("[pantalla] \(ext.count) monitor(es) externo(s) en espejo: sus ventanas pasan a la pantalla principal")
                }
                else { CGCancelDisplayConfiguration(cfg); print("[pantalla] macOS no aceptó poner los monitores externos en espejo") }
            }
            if Self.extendedDesktop() { DispatchQueue.main.async { DeskTransfer.enter() } }
            externalOff = true
            // (en negro, y se vuelve a poner en negro cada 1,5 s mientras dure: macOS les devuelve sus colores un rato
            //  después de armar el espejo, y a veces otra vez más tarde; el monitor volvía a mostrar lo mismo que el visor)
            blackTimer?.cancel()
            let tm = DispatchSource.makeTimerSource(queue: .global())
            var first = true
            tm.schedule(deadline: .now() + 0.3, repeating: 1.5)
            tm.setEventHandler { [self] in
                lock.lock(); defer { lock.unlock() }
                guard externalOff else { return }
                var okN = 0
                let zero = [CGGammaValue](repeating: 0, count: 2)
                // (VRmin OS: todos los monitores de verdad que haya ahora, no solo los del principio: con la pantalla del visor
                //  pasan a ser espejo de ella y antes quedaban prendidos; la principal no, salvo que sea la del visor)
                var now = [CGDirectDisplayID](repeating: 0, count: 16), nn: UInt32 = 0
                CGGetOnlineDisplayList(16, &now, &nn)
                let mainNow = CGMainDisplayID(), vrMain = CGDisplayVendorNumber(mainNow) == 0x5156, extended = Self.extendedDesktop()
                let targets = Set(ext).union(now.prefix(Int(nn)).filter { CGDisplayIsBuiltin($0) == 0 && CGDisplayVendorNumber($0) != 0x5156 && ($0 != mainNow || vrMain || extended) })
                for d in targets {
                    // (¿le devolvió los colores? Queda anotado: sin esto no se sabía si un monitor se había vuelto a prender)
                    var rd = [CGGammaValue](repeating: 0, count: 256), gn = rd, bl = rd, got: UInt32 = 0
                    if !first, CGGetDisplayTransferByTable(d, 256, &rd, &gn, &bl, &got) == .success, got > 0, (rd.max() ?? 0) > 0.01 {
                        print("[pantalla] macOS le había devuelto la imagen a un monitor (\(d)): en negro otra vez")
                    }
                    var r = CGSetDisplayTransferByFormula(d, 0, 0, 1, 0, 0, 1, 0, 0, 1)
                    if r != .success { r = CGSetDisplayTransferByTable(d, 2, zero, zero, zero) }
                    if r == .success { okN += 1 } else if first { print("[pantalla] macOS no dejó apagar un monitor externo (\(r.rawValue))") }
                }
                if first { print("[pantalla] \(okN) de \(targets.count) monitor(es) externo(s) apagado(s) mientras ves la Mac en el visor"); first = false }
            }
            tm.resume()
            blackTimer = tm
        } else if externalOff {
            blackTimer?.cancel(); blackTimer = nil
            if !mirrored.isEmpty { unmirror(mirrored, tries: 4) }
            mirrored = [:]
            CGDisplayRestoreColorSyncSettings()
            DispatchQueue.main.async { DeskTransfer.leave() }
            externalOff = false
            print("[pantalla] Monitores externos prendidos otra vez")
            DispatchQueue.main.asyncAfter(deadline: .now() + 2.0) { ExternalWindows.restore() }
        }
    }

    /// Saca del espejo los monitores y los devuelve a su lugar. Se confirma: si macOS no lo hizo (por ejemplo, porque
    /// justo se apagó la pantalla ultrawide de la que eran espejo), se reintenta; así un monitor no queda duplicado.
    private static let mirrorKey = "vrminMirroredDisplays"
    private func unmirror(_ ds: [CGDirectDisplayID: CGPoint], tries: Int) {
        var cfg: CGDisplayConfigRef?
        if CGBeginDisplayConfiguration(&cfg) == .success, let cfg {
            for (d, o) in ds {
                _ = CGConfigureDisplayMirrorOfDisplay(cfg, d, kCGNullDirectDisplay)
                _ = CGConfigureDisplayOrigin(cfg, d, Int32(o.x), Int32(o.y))
            }
            if CGCompleteDisplayConfiguration(cfg, .forSession) != .success { CGCancelDisplayConfiguration(cfg) }
        }
        DispatchQueue.global().asyncAfter(deadline: .now() + 1.0) { [self] in
            // (VRmin OS: si mientras tanto volviste a ver la Mac en el visor, queda en espejo: si no, se lo sacaba de la
            //  pantalla del visor, quedaba como pantalla aparte y las ventanas —Finder— se iban a él)
            if externalOff { return }
            let still = ds.filter { CGDisplayIsOnline($0.key) != 0 && CGDisplayMirrorsDisplay($0.key) != 0 }
            if still.isEmpty { UserDefaults.standard.removeObject(forKey: Self.mirrorKey); return }
            if tries > 1 { print("[pantalla] Un monitor externo seguía en espejo: otra vez"); unmirror(still, tries: tries - 1) }
            else { print("[pantalla] macOS no sacó del espejo un monitor externo: Ajustes del Sistema → Pantallas") }
        }
    }
    /// Al abrir el Host: si quedaron monitores en espejo de la vez anterior (se cerró de golpe), vuelven a ser aparte
    func fixLeftoverMirror() {
        guard let saved = UserDefaults.standard.array(forKey: Self.mirrorKey) as? [String], !saved.isEmpty else { return }
        var ds: [CGDirectDisplayID: CGPoint] = [:]
        for e in saved {
            let p = e.split(separator: ",").compactMap { Int($0) }
            if p.count == 3 { ds[CGDirectDisplayID(p[0])] = CGPoint(x: p[1], y: p[2]) }
        }
        let still = ds.filter { CGDisplayIsOnline($0.key) != 0 && CGDisplayMirrorsDisplay($0.key) != 0 }
        if still.isEmpty { UserDefaults.standard.removeObject(forKey: Self.mirrorKey); return }
        print("[pantalla] Habían quedado \(still.count) monitor(es) en espejo: vuelven a ser aparte")
        unmirror(still, tries: 4)
    }

    private func apply(_ on: Bool) {
        lock.lock(); defer { lock.unlock() }
        externals(on)
        guard let id = builtin(), let getB, let setB else { return }
        if on {
            guard saved < 0 else { return }
            var b: Float = 0
            guard getB(id, &b) == 0, b > 0 else { return }
            saved = b
            UserDefaults.standard.set(b, forKey: key)
            _ = setB(id, 0)
            print("[pantalla] Pantalla de la MacBook apagada mientras la ves en el visor")
        } else {
            guard saved >= 0 else { return }
            _ = setB(id, saved)
            saved = -1
            UserDefaults.standard.removeObject(forKey: key)
            print("[pantalla] Pantalla de la MacBook prendida otra vez")
        }
    }
}
BuiltinDim.shared.fixLeftoverMirror()   // (si había quedado apagada, o un monitor en espejo, vuelve ya)

/// VRmin OS, como el mouse de la Mac en visionOS: con la pantalla de la Mac en el visor, si llevás el mouse contra el borde
/// izquierdo, derecho o de arriba y seguís empujando, sale de la Mac y pasa a manejar las ventanas del visor (el puntero
/// de la Mac queda quieto y los movimientos, clics y la rueda van al visor). Cuando el puntero del visor vuelve a la
/// pantalla de la Mac, el mouse vuelve a la Mac en ese lugar. Usa el permiso de Accesibilidad (el mismo que el teclado).
final class MouseBridge {
    static let shared = MouseBridge()
    var send: (String) -> Void = { _ in }
    /// Si algo no anda (por ejemplo, falta el permiso), se dice en la app Mac del visor
    private(set) var problem = ""
    private let lock = NSLock()
    private var active = false, inVR = false
    private var push = 0.0
    private var moved = 0
    private var mainID: CGDirectDisplayID = 0
    // VRmin OS: el mouse está en el monitor virtual (volvió por su ventana del visor). Se guarda la pantalla, no su
    // rectángulo: los límites se leen en el momento (si el monitor cambió de tamaño, se movió o se cerró, un
    // rectángulo guardado dejaba el mouse donde antes estaba el monitor)
    private var monID: CGDirectDisplayID = 0
    // VRmin OS: o dentro de una ventana sacada al visor (su número): el mouse se mueve de verdad sobre ella —en la
    // pantalla escondida—, como en el monitor virtual, y contra su borde vuelve a salir al visor
    private var winID: UInt32 = 0
    private var landing: (window: UInt32, point: CGPoint, until: Double)?
    private var bounds: CGRect { CGDisplayBounds(mainID == 0 ? CGMainDisplayID() : mainID) }
    private var tap: CFMachPort?, retrying = false
    private var pendX = 0.0, pendY = 0.0, flushing = false
    /// VRmin OS: el monitor virtual (0 = no hay). La Mac lo acomoda pegado a su pantalla como en el visor: entre esas
    /// dos el mouse pasa directo, como en una Mac con dos pantallas (pasando por el visor, el espacio entre las dos es
    /// muy chico y con un temblor de la mano volvía a la de origen)
    var virtualDisplay: () -> CGDirectDisplayID = { 0 }
    /// (el visor avisa si hay una ventana entre las dos: ahí el mouse sale al visor, para pasar por ella)
    var direct = true

    /// ¿Tiene el permiso de Accesibilidad? Sin él no se sabe adónde va el puntero, así que el visor no lo puede dibujar: va en
    /// el video, y la pantalla de la Mac no se apaga (ahí es donde hay que aceptarlo). ready avisa cuando se sabe, y otra vez al
    /// aceptarlo: no hace falta cerrar nada.
    private var allowed = false, asked = false
    var trusted: Bool { lock.lock(); defer { lock.unlock() }; return allowed }
    var ready: (Bool) -> Void = { _ in }
    func askPermission() {
        lock.lock(); let first = !asked; asked = true; lock.unlock()
        guard first, !AXIsProcessTrustedWithOptions([kAXTrustedCheckOptionPrompt.takeUnretainedValue() as String: true] as CFDictionary) else { return }
        print("[mouse] Falta el permiso de Accesibilidad: macOS lo está pidiendo en la Mac")
        // (desde macOS 27.3 el cartel no siempre sale, y la app se elige a mano de una lista: se abre esa lista)
        if Self.macOS(27), let u = URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility") { NSWorkspace.shared.open(u) }
    }
    private static func macOS(_ major: Int, _ minor: Int = 0) -> Bool {
        ProcessInfo.processInfo.isOperatingSystemAtLeast(OperatingSystemVersion(majorVersion: major, minorVersion: minor, patchVersion: 0))
    }
    /// Cómo se da el permiso: el mismo cambió de nombre en macOS 27.0 y otra vez en 27.3 (ahí «Accesibilidad» es otra cosa)
    private static var howTo: String {
        if macOS(27, 3) {
            return tr("Para usar el mouse en el visor: en la Mac, Ajustes del Sistema → Privacidad y seguridad → «System & App Protection Override» → + → VRmin Host, y elegí «Override System Protections» (con «Choose Apps» no alcanza). Si no anda enseguida, cerrá y abrí VRmin Host.",
                      "To use the mouse in the headset: on your Mac, System Settings → Privacy & Security → System & App Protection Override → + → VRmin Host, then pick “Override System Protections” (“Choose Apps” isn't enough). If it doesn't work right away, quit and reopen VRmin Host.")
        }
        let name = macOS(27) ? "«Device Control and Data Access»" : "Accesibilidad"
        return tr("Para usar el mouse en el visor: en la Mac, Ajustes del Sistema → Privacidad y seguridad → \(name) → activá VRmin Host",
                  "To use the mouse in the headset: on your Mac, System Settings → Privacy & Security → \(macOS(27) ? "Device Control and Data Access" : "Accessibility") → turn on VRmin Host")
    }

    func setActive(_ on: Bool, display: CGDirectDisplayID) {
        DispatchQueue.main.async { [self] in
            lock.lock(); active = on; mainID = display; let wasVR = inVR; lock.unlock()
            // (al visor también se le dice: si no, seguía creyendo que lo tenía)
            if !on && wasVR { send("{\"type\":\"vmouse\",\"off\":true}"); back(u: 0.5, v: 0.5) }
            if on { ensureTap() }
        }
    }

    // Re-publish the actual pointer after a display mode change, even if still.
    // Never warp it or steal it back from a detached window.
    func resyncDesktop(_ display: CGDirectDisplayID) {
        DispatchQueue.main.async { [self] in
            lock.lock()
            let here = active && allowed && mainID == display && !inVR && monID == 0 && winID == 0
            lock.unlock()
            guard here, let point = CGEvent(source: nil)?.location else { return }
            let b = bounds
            guard b.width > 1, b.height > 1, b.contains(point) else { return }
            CursorFeed.shared.moved(u: (point.x-b.minX)/b.width, v: (point.y-b.minY)/b.height, w: b.width)
        }
    }

    // El gesto de tres dedos lo resuelve Mission Control en la pantalla del puntero.
    func selectScreen(_ display: CGDirectDisplayID) {
        DispatchQueue.main.async { [self] in
            lock.lock()
            guard active else { lock.unlock(); return }
            mainID = display; winID = 0; monID = 0
            let wasVR = inVR
            inVR = false
            lock.unlock()
            if wasVR { send("{\"type\":\"vmouse\",\"off\":true}"); Self.capture(false) }
            push = 0; pendX = 0; pendY = 0; landing = nil
            let b = bounds
            CGWarpMouseCursorPosition(CGPoint(x:b.midX,y:b.midY))
            CursorFeed.shared.moved(u:0.5,v:0.5)
        }
    }

    private func ensureTap() {
        if let t = tap {
            if !CGEvent.tapIsEnabled(tap: t) { CGEvent.tapEnable(tap: t, enable: true) }
            if CGEvent.tapIsEnabled(tap: t) { return }
            // (sacaron el permiso y quizá lo volvieron a dar: ese ya no sirve, hace falta uno nuevo)
            CFMachPortInvalidate(t); tap = nil
            lock.lock(); allowed = false; lock.unlock()
        }
        let types: [CGEventType] = [.mouseMoved, .leftMouseDragged, .rightMouseDragged, .otherMouseDragged,
                                    .leftMouseDown, .leftMouseUp, .rightMouseDown, .rightMouseUp, .otherMouseDown, .otherMouseUp, .scrollWheel, .keyDown, .keyUp]
        let mask = types.reduce(CGEventMask(0)) { $0 | (CGEventMask(1) << CGEventMask($1.rawValue)) }
        let cb: CGEventTapCallBack = { _, type, ev, refcon in
            guard let refcon else { return Unmanaged.passUnretained(ev) }
            return Unmanaged<MouseBridge>.fromOpaque(refcon).takeUnretainedValue().handle(type, ev)
        }
        guard let t = CGEvent.tapCreate(tap: .cgSessionEventTap, place: .headInsertEventTap, options: .defaultTap,
                                        eventsOfInterest: mask, callback: cb, userInfo: Unmanaged.passUnretained(self).toOpaque()) else {
            if problem.isEmpty {
                problem = Self.howTo
                print("[mouse] No se pudo escuchar el mouse (falta el permiso de Accesibilidad): el puntero va en el video y la pantalla de la Mac queda prendida")
                askPermission()
                ready(false)
            }
            // (mientras la Mac se vea en el visor, se prueba cada segundo: apenas lo aceptás, anda)
            guard !retrying else { return }
            retrying = true
            DispatchQueue.main.asyncAfter(deadline: .now() + 1) { [self] in
                retrying = false
                lock.lock(); let on = active; lock.unlock()
                if on { ensureTap() }
            }
            return
        }
        tap = t
        problem = ""
        lock.lock(); allowed = true; lock.unlock()
        ready(true)
        CFRunLoopAddSource(CFRunLoopGetMain(), CFMachPortCreateRunLoopSource(nil, t, 0), .commonModes)
        CGEvent.tapEnable(tap: t, enable: true)
        print("[mouse] Listo: el mouse puede pasar de la Mac al visor por los bordes")
    }

    private func handle(_ type: CGEventType, _ ev: CGEvent) -> Unmanaged<CGEvent>? {
        let pass = Unmanaged.passUnretained(ev)
        if type == .tapDisabledByTimeout || type == .tapDisabledByUserInput { if let t = tap { CGEvent.tapEnable(tap: t, enable: true) }; return pass }
        if (type == .keyDown || type == .keyUp) && ev.flags.contains(.maskControl) {
            let k = ev.getIntegerValueField(.keyboardEventKeycode)
            if k == 123 || k == 124 { return pass }
        }
        if ev.getIntegerValueField(.eventSourceUserData) == WindowTear.mark { return pass }   // (lo mandó VRmin: soltar una ventana)
        lock.lock()
        // (el monitor virtual ya no está: el mouse vuelve a la pantalla principal)
        if monID != 0 && CGDisplayIsOnline(monID) == 0 { monID = 0 }
        let win = winID, vrNow = inVR
        lock.unlock()
        // (la ventana ya no está —se cerró o volvió a la Mac—: el mouse vuelve a la pantalla principal)
        let wr = win != 0 && !vrNow ? WindowTear.region(win) : nil
        if win != 0 && !vrNow && wr == nil { lock.lock(); winID = 0; lock.unlock() }
        lock.lock()
        let on = active, vr = inVR, mon = monID != 0, b = wr ?? (mon ? CGDisplayBounds(monID) : bounds)
        lock.unlock()
        guard on else { return pass }
        // (los movimientos vienen como números enteros: leídos como «double» daban 0 y el mouse nunca salía de la Mac)
        let dx = Double(ev.getIntegerValueField(.mouseEventDeltaX)), dy = Double(ev.getIntegerValueField(.mouseEventDeltaY))
        if !vr {
            // Al saltar entre monitores queda a veces un movimiento en cola con
            // coordenadas de la pantalla anterior. Conservar solo su desplazamiento.
            if type == .mouseMoved, let dest = landing {
                landing = nil
                let r = b
                if !mon, win == dest.window, CACurrentMediaTime() <= dest.until,
                   hypot(ev.location.x - dest.point.x, ev.location.y - dest.point.y) > 32 + 2 * hypot(dx, dy) {
                    let point = CGPoint(x: min(r.maxX - 2, max(r.minX + 1, dest.point.x + dx)),
                                        y: min(r.maxY - 2, max(r.minY + 1, dest.point.y + dy)))
                    landing = (win, point, dest.until)
                    Self.warp(point, window: win)
                    CursorFeed.shared.moved(u: (point.x-r.minX)/r.width, v: (point.y-r.minY)/r.height, win: win, w: r.width)
                    return nil
                }
            }
            // VRmin OS: dónde está el puntero en la pantalla de la Mac (el visor lo dibuja; afuera de ella, no)
            if type == .mouseMoved || type == .leftMouseDragged || type == .rightMouseDragged {
                let lp = ev.location, db = bounds
                if wr == nil && !mon && db.contains(lp) { CursorFeed.shared.moved(u: (lp.x - db.minX) / db.width, v: (lp.y - db.minY) / db.height) }
                // (VRmin OS: en una ventana sacada o en el monitor virtual, el visor lo dibuja también, sobre ella)
                else if let r = wr ?? (mon ? b : nil), r.contains(lp) {
                    CursorFeed.shared.moved(u: (lp.x - r.minX) / r.width, v: (lp.y - r.minY) / r.height, win: wr != nil ? win : VirtualMonitor.streamId, w: r.width)
                }
                else { CursorFeed.shared.off() }
            }
            if type == .keyDown { TypingWatch.shared.key(send) }   // (escribiendo en la Mac: el visor muestra tu teclado real)
            if type == .leftMouseDown { WindowTear.shared.mouseDown(at: ev.location); FileShare.shared.mouseDown() }   // (¿agarraste una ventana de su barra? ¿o archivos?)
            // Moviendo el mouse hacia una ventana del visor: contra cualquier borde de la pantalla de la Mac, y seguir
            // empujando un poco, el mouse pasa al visor (por ese lugar del borde)
            guard type == .mouseMoved || type == .leftMouseDragged else { return pass }
            var p = ev.location
            // (entre la pantalla de la Mac y el monitor virtual, directo: la Mac lo lleva a la otra)
            let vd = virtualDisplay()
            if wr == nil && direct && vd != 0 && CGDisplayIsOnline(vd) != 0 && !b.insetBy(dx: -0.5, dy: -0.5).contains(p) {
                let other = mon ? bounds : CGDisplayBounds(vd)
                if other.contains(p) {
                    lock.lock(); monID = mon ? 0 : vd; lock.unlock()
                    push = 0
                    return pass
                }
            }
            // (como en visionOS, da igual cómo estén acomodadas las otras pantallas en la Mac: el mouse no se va solo a
            //  otra pantalla de la Mac; contra el borde sigue de largo al visor, y ahí vas a la ventana que quieras. El
            //  movimiento que lo sacaba no le llega a la Mac: si no, igual lo llevaba a la otra pantalla)
            let outside = !b.insetBy(dx: -0.5, dy: -0.5).contains(p)
            if outside {
                p = CGPoint(x: min(max(p.x, b.minX), b.maxX - 1), y: min(max(p.y, b.minY), b.maxY - 1))
                CGWarpMouseCursorPosition(p)
            }
            var along = 0.0
            var bottom = false
            var side: Character = " "   // (por qué borde: l, r, u —arriba—, d —abajo—)
            if p.x <= b.minX + 1 && dx < 0 { along = -dx; side = "l" } else if p.x >= b.maxX - 2 && dx > 0 { along = dx; side = "r" } else if p.y <= b.minY + 1 && dy < 0 { along = -dy; side = "u" }
            else if p.y >= b.maxY - 2 && dy > 0 { along = dy; bottom = wr == nil; side = "d" }   // (por abajo también: ahí están la barrita y el puntito de la pantalla)
            if along == 0 { push = 0; return outside ? nil : pass }
            push += along
            // VRmin OS: entre la pantalla de la Mac y una ventana sacada que está al lado en el visor (sin otra ventana en el
            // medio), el mouse pasa directo, como con el monitor virtual
            if push >= 7, type == .mouseMoved, !mon, let (to, at) = directHop(from: wr != nil ? win : 0, side: side, p: p, b: b) {
                push = 0
                lock.lock(); winID = to; lock.unlock()
                if to != 0 { focusAfterHop(to) }
                positionCursor(at, window: to)
                // (después de mover el puntero así, macOS frena el mouse un cuarto de segundo: re-engancharlo lo evita)
                CGAssociateMouseAndMouseCursorPosition(1)
                print("[ventanas] El mouse pasa directo \(to != 0 ? "a la ventana \(to)" : "a la pantalla de la Mac") en \(Int(at.x)),\(Int(at.y))" +
                      (to != 0 ? " (su pantalla: \(WindowTear.region(to).map { "\(Int($0.minX)),\(Int($0.minY)) \(Int($0.width))×\(Int($0.height))" } ?? "?"))" : ""))
                // (para el registro: dónde quedó de verdad un rato después)
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.1) { if let e = CGEvent(source: nil) { print("[ventanas] … el mouse quedó en \(Int(e.location.x)),\(Int(e.location.y))") } }
                if to != 0 { if let r = WindowTear.region(to) { CursorFeed.shared.moved(u: (at.x - r.minX) / r.width, v: (at.y - r.minY) / r.height, win: to, w: r.width) } }
                else { let db = bounds; CursorFeed.shared.moved(u: (at.x - db.minX) / db.width, v: (at.y - db.minY) / db.height) }
                return nil
            }
            // (hay que seguir empujando contra el borde: así no pasa sin querer; abajo, un poco más, por si ahí está el Dock)
            if push < (type == .leftMouseDragged ? 12 : (bottom ? 54 : 24)) { return outside ? nil : pass }
            push = 0
            lock.lock(); inVR = true; lock.unlock()
            Self.capture(true)
            moved = 0
            let u = (p.x - b.minX) / max(1, b.width), v = (p.y - b.minY) / max(1, b.height)
            send(String(format: "{\"type\":\"vmouse\",\"enter\":true,\"u\":%.4f,\"v\":%.4f,\"w\":%.0f%@}", u, v, b.width,
                        wr != nil ? ",\"win\":\(win)" : mon ? ",\"mon\":true" : ""))
            print("[mouse] El mouse pasó al visor")
            // arrastrando una ventana: sale al visor con el mouse (el botón sigue apretado: lo suelta el visor)
            if type == .leftMouseDragged && wr == nil && !WindowTear.shared.dragOut(at: p) && FileShare.shared.dragOut(at: p) {
                send("{\"type\":\"vmouse\",\"btn\":1,\"down\":true}")
            }
            return nil
        }
        switch type {
        case .mouseMoved, .leftMouseDragged, .rightMouseDragged, .otherMouseDragged:
            // (como Deskflow: el puntero de la Mac está escondido y desenganchado del mouse; vale el movimiento crudo del
            //  mouse, sin reubicar nada: reubicarlo frenaba el mouse y sumaba saltos)
            let mx = dx, my = dy
            pendX += mx; pendY += my
            moved += 1
            if !flushing { flushing = true; DispatchQueue.main.asyncAfter(deadline: .now() + 0.004) { [self] in flush() } }
        case .leftMouseDown, .leftMouseUp, .rightMouseDown, .rightMouseUp:
            flush()
            let left = type == .leftMouseDown || type == .leftMouseUp, down = type == .leftMouseDown || type == .rightMouseDown
            send("{\"type\":\"vmouse\",\"btn\":\(left ? 1 : 2),\"down\":\(down)}")
            if type == .leftMouseUp && WindowTear.shared.draggingWindow {
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.025) { WindowTear.shared.drop() }
                return pass
            }
        case .otherMouseDown, .otherMouseUp:   // (VRmin OS: el botón del medio; en el aire, en el visor: todo al frente)
            flush()
            send("{\"type\":\"vmouse\",\"btn\":3,\"down\":\(type == .otherMouseDown)}")
        case .keyDown:
            let code = ev.getIntegerValueField(.keyboardEventKeycode)
            // Esc: el mouse vuelve a la Mac (por si algo falla en el visor, la Mac nunca queda sin mouse)
            if code == 53 {
                send("{\"type\":\"vmouse\",\"off\":true}")
                back(u: 0.5, v: 0.5)
                return nil
            }
            // Como en visionOS: con el mouse en el visor, el teclado de la Mac escribe en la ventana del visor
            let named: [Int64: String] = [36: "return", 76: "return", 51: "delete", 48: "tab", 123: "left", 124: "right", 125: "down", 126: "up", 117: "fdelete"]
            let cmd = ev.flags.contains(.maskCommand)
            if let k = named[code] {
                send("{\"type\":\"vkey\",\"k\":\"\(k)\"\(cmd ? ",\"cmd\":true" : "")}")
            } else if let ch = NSEvent(cgEvent: ev)?.charactersIgnoringModifiers, !ch.isEmpty {
                let text = cmd ? ch.lowercased() : (NSEvent(cgEvent: ev)?.characters ?? ch)
                if let d = try? JSONSerialization.data(withJSONObject: ["type": "vkey", "text": text, "cmd": cmd]), let js = String(data: d, encoding: .utf8) { send(js) }
            }
            return nil
        case .keyUp:
            return nil   // (mientras el mouse está en el visor, las teclas van al visor)
        case .scrollWheel:
            let sc = Double(ev.getIntegerValueField(.scrollWheelEventPointDeltaAxis1))
            if let e = NSEvent(cgEvent: ev), e.hasPreciseScrollingDeltas,
               abs(e.scrollingDeltaX) > max(0.5, abs(e.scrollingDeltaY)*1.4) {
                if e.momentumPhase.isEmpty {
                    let dx = e.scrollingDeltaX * (e.isDirectionInvertedFromDevice ? 1 : -1)
                    send("{\"type\":\"vmouse\",\"orbit\":\(Int(dx.rounded()))}")
                }
                return nil
            }
            if sc != 0 { send(String(format: "{\"type\":\"vmouse\",\"scroll\":%.1f}", sc)) }
        default:
            return pass
        }
        return nil   // (mientras está en el visor, la Mac no lo recibe)
    }

    /// VRmin OS: cómo están las ventanas sacadas respecto de la pantalla de la Mac en el visor (lo manda el visor): de qué
    /// lado (l, r, u, d), qué parte del borde ocupan (a0…a1, de 0 a 1 a lo largo de ese borde de la pantalla) y si no hay
    /// otra ventana en el medio
    struct TornPos { let side: Character; let a0: Double; let a1: Double; let direct: Bool }
    var tornLayout: [UInt32: TornPos] = [:]   // (solo desde el hilo principal)
    /// Si desde ese borde se pasa directo a otro lado: a qué ventana (0 = la pantalla de la Mac) y a qué punto
    private func directHop(from win: UInt32, side: Character, p: CGPoint, b: CGRect) -> (UInt32, CGPoint)? {
        let opp: [Character: Character] = ["l": "r", "r": "l", "u": "d", "d": "u"]
        let alongT = side == "l" || side == "r" ? (p.y - b.minY) / max(1, b.height) : (p.x - b.minX) / max(1, b.width)
        if win == 0 {
            // de la pantalla de la Mac a la ventana de ese lado que cubra ese punto del borde
            for (id, t) in tornLayout where t.direct && t.side == side && t.a1 > t.a0 {
                let k = (alongT - t.a0) / (t.a1 - t.a0)
                guard k > 0.01, k < 0.99, let r = WindowTear.region(id) else { continue }
                switch side {
                case "l": return (id, CGPoint(x: r.maxX - 3, y: r.minY + k * r.height))
                case "r": return (id, CGPoint(x: r.minX + 2, y: r.minY + k * r.height))
                case "u": return (id, CGPoint(x: r.minX + k * r.width, y: r.maxY - 3))
                default: return (id, CGPoint(x: r.minX + k * r.width, y: r.minY + 2))
                }
            }
            return nil
        }
        // de una ventana sacada a la pantalla de la Mac, por el borde que la mira
        guard let t = tornLayout[win], t.direct, opp[t.side] == side else { return nil }
        let k = t.a0 + alongT * (t.a1 - t.a0)
        guard k > 0.005, k < 0.995 else { return nil }
        let d = bounds
        switch t.side {
        case "l": return (0, CGPoint(x: d.minX + 2, y: d.minY + k * d.height))
        case "r": return (0, CGPoint(x: d.maxX - 3, y: d.minY + k * d.height))
        case "u": return (0, CGPoint(x: d.minX + k * d.width, y: d.minY + 2))
        default: return (0, CGPoint(x: d.minX + k * d.width, y: d.maxY - 3))
        }
    }

    private var lastReport = Date()
    private func flush() {
        flushing = false
        if Date().timeIntervalSince(lastReport) > 2 { lastReport = Date(); print("[mouse] En el visor: \(moved) movimientos en 2 s"); moved = 0 }
        if pendX == 0 && pendY == 0 { return }
        send(String(format: "{\"type\":\"vmouse\",\"dx\":%.1f,\"dy\":%.1f}", pendX, pendY))
        pendX = 0; pendY = 0
    }

    /// El mouse pasa al visor (true): el puntero de la Mac se esconde y se desengancha del mouse (queda quieto); o vuelve
    /// (false). En ese orden: esconderlo vuelve a engancharlo. (Lo mismo que hace Deskflow.)
    private typealias ConnFn = @convention(c) () -> Int32
    private typealias PropFn = @convention(c) (Int32, Int32, CFString, CFTypeRef) -> Int32
    private typealias SuppFn = @convention(c) (Double) -> Int32
    private static let sym = { (n: String) in dlsym(UnsafeMutableRawPointer(bitPattern: -2), n) }   // (RTLD_DEFAULT)
    static func capture(_ on: Bool) {
        // (que macOS deje esconder el puntero aunque VRmin Host no esté adelante)
        if let c = sym("_CGSDefaultConnection"), let st = sym("CGSSetConnectionProperty") {
            let conn = unsafeBitCast(c, to: ConnFn.self)()
            _ = unsafeBitCast(st, to: PropFn.self)(conn, conn, "SetsCursorInBackground" as CFString, kCFBooleanTrue)
        }
        if let f = sym("CGSetLocalEventsSuppressionInterval") { _ = unsafeBitCast(f, to: SuppFn.self)(on ? 0.0001 : 0) }
        if on {
            CGDisplayHideCursor(CGMainDisplayID())
            CGAssociateMouseAndMouseCursorPosition(0)
        } else {
            CGAssociateMouseAndMouseCursorPosition(1)
            CGDisplayShowCursor(CGMainDisplayID())
        }
    }

    /// El visor pide el mouse (miraste otra ventana del visor): la Mac lo suelta y sus movimientos van al visor
    func enter() {
        DispatchQueue.main.async { [self] in
            lock.lock(); let ok = active && !inVR; if ok { inVR = true }; lock.unlock()
            guard ok else { if !active { send("{\"type\":\"vmouse\",\"off\":true}") }; return }
            pendX = 0; pendY = 0
            Self.capture(true)
            print("[mouse] El mouse pasó al visor (miraste otra ventana)")
        }
    }

    // La pantalla virtual puede estar separada de la principal por un espacio vacío.
    // Usar coordenadas locales evita que macOS limite el salto al vértice más próximo.
    private func focusAfterHop(_ id: UInt32) {
        // No bloquear el event tap consultando Accesibilidad durante el salto.
        DispatchQueue.main.async { [self] in
            lock.lock(); let here = active && !inVR && winID == id; lock.unlock()
            if here { WindowTear.shared.focus(id) }
        }
    }

    private func positionCursor(_ point: CGPoint, window: UInt32) {
        landing = (window, point, CACurrentMediaTime() + 0.10)
        Self.warp(point, window: window)
    }

    private static func warp(_ point: CGPoint, window: UInt32) {
        if window != 0, let id = WindowTear.shared.displayOf(window), id != 0 {
            let b = CGDisplayBounds(id)
            let local = CGPoint(x: point.x - b.minX, y: point.y - b.minY)
            if CGDisplayMoveCursorToPoint(id, local) == .success,
               let actual = CGEvent(source: nil)?.location,
               hypot(actual.x - point.x, actual.y - point.y) < 2 { return }
        }
        CGWarpMouseCursorPosition(point)
    }

    /// El puntero volvió a la pantalla de la Mac (u, v de 0 a 1): el mouse vuelve a la Mac ahí (o al monitor virtual:
    /// `on` son sus límites)
    func back(u: Double, v: Double, on: CGDirectDisplayID = 0, win: UInt32 = 0) {
        DispatchQueue.main.async { [self] in
            let wr = win != 0 ? WindowTear.region(win) : nil
            lock.lock(); let was = inVR; inVR = false; monID = wr == nil ? on : 0; winID = wr == nil ? 0 : win
            let b = wr ?? (on != 0 ? CGDisplayBounds(on) : bounds); lock.unlock()
            guard was else { return }
            if wr != nil { focusAfterHop(win) }   // (el teclado de la Mac escribe en ella)
            pendX = 0; pendY = 0
            push = 0   // (lo empujado antes no cuenta: yendo y viniendo rápido, volvía a salir con un empujoncito)
            Self.capture(false)
            positionCursor(CGPoint(x: b.minX + min(max(u, 0.01), 0.99) * b.width,
                                        y: b.minY + min(max(v, 0.01), 0.99) * b.height), window: wr == nil ? 0 : win)
            if wr == nil && on == 0 { CursorFeed.shared.moved(u: min(max(u, 0.01), 0.99), v: min(max(v, 0.01), 0.99)) }
            else { CursorFeed.shared.moved(u: min(max(u, 0.01), 0.99), v: min(max(v, 0.01), 0.99), win: wr != nil ? win : VirtualMonitor.streamId, w: b.width) }
            print("[mouse] El mouse volvió a la Mac")
        }
    }
}
/// VRmin OS: el puntero del mouse lo dibuja el visor, no viaja dentro del video: la Mac manda solo dónde está (unos bytes,
/// apenas se mueve) y, cuando cambia, su forma (la flecha, la manito, la barrita de texto…). Así el puntero se mueve sin la
/// demora del video (capturar, codificar, mandar, decodificar), como en las apps de escritorio remoto buenas.
final class CursorFeed {
    static let shared = CursorFeed()
    var send: (String) -> Void = { _ in }
    private let lock = NSLock()
    private var lastAt = 0.0, pend: (Double, Double, UInt32, Double)?, flushing = false, isOn = false
    private var lastWidth: CGFloat = 0
    private var timer: Timer?, lastImg = Data(), seenImg = Data(), seenN = 0, shapesSent = 0, shapesAt = 0.0

    /// (como mucho cada 4 ms: un mouse gamer manda hasta 1000 movimientos por segundo)
    /// win: una ventana sacada o el monitor virtual (su número en el visor; 0 = la pantalla de la Mac); w: su ancho en puntos
    func moved(u: Double, v: Double, win: UInt32 = 0, w: Double = 0) {
        lock.lock()
        let now = CACurrentMediaTime()
        if now - lastAt >= 0.004 { pend = nil; lastAt = now; isOn = true; lock.unlock(); post(u, v, win, w); return }
        pend = (u, v, win, w)
        let sched = !flushing; flushing = true
        lock.unlock()
        if sched {
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.004) { [self] in
                lock.lock(); let p = pend; pend = nil; flushing = false; lastAt = CACurrentMediaTime(); if p != nil { isOn = true }; lock.unlock()
                if let p { post(p.0, p.1, p.2, p.3) }
            }
        }
    }
    func off() {
        lock.lock(); let was = isOn; isOn = false; pend = nil; lock.unlock()
        if was { send("{\"type\":\"cur\",\"on\":0}") }
    }
    private func post(_ u: Double, _ v: Double, _ win: UInt32, _ w: Double) {
        send(String(format: "{\"type\":\"cur\",\"on\":1,\"u\":%.5f,\"v\":%.5f,\"win\":%u,\"ww\":%.1f}", u, v, win, w))
    }

    /// La forma del puntero: se mira cada 0,1 s mientras la Mac se ve en el visor; se manda solo si cambió
    func setActive(_ on: Bool) {
        DispatchQueue.main.async { [self] in
            timer?.invalidate(); timer = nil
            lastImg = Data()
            if !on { off(); return }
            timer = Timer.scheduledTimer(withTimeInterval: 0.1, repeats: true) { [weak self] _ in self?.checkShape() }
        }
    }
    private func checkShape() {
        // (VRmin OS: si macOS no dice cuál es, queda el de antes: con la flecha en su lugar, el puntero parpadeaba)
        guard let cur = NSCursor.currentSystem else { return }
        let img = cur.image, pts = img.size
        guard pts.width > 1, pts.height > 1 else { return }
        let k = min(2.0, 64.0 / max(pts.width, pts.height))   // (al doble, como en Retina; hasta 64 píxeles)
        let w = max(1, Int((pts.width * k).rounded())), h = max(1, Int((pts.height * k).rounded()))
        guard let cg = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4,
                                 space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return }
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = NSGraphicsContext(cgContext: cg, flipped: false)
        img.draw(in: NSRect(x: 0, y: 0, width: w, height: h))
        NSGraphicsContext.restoreGraphicsState()
        guard let base = cg.data else { return }
        var px = Data(bytes: base, count: w * h * 4)   // (filas de arriba hacia abajo, colores ya multiplicados por la transparencia)
        let hs = cur.hotSpot
        px.append(contentsOf: [UInt8(min(255, Int(hs.x * k))), UInt8(min(255, Int(hs.y * k)))])
        // macOS may briefly report an invisible shape during a mode switch.
        guard stride(from: 3, to: w*h*4, by: 4).contains(where: { px[$0] > 0 }) else { return }
        let dw = CGDisplayBounds(CGMainDisplayID()).width
        if px == lastImg && dw == lastWidth { seenN = 0; return }
        // (una forma nueva se manda recién si se ve dos veces seguidas —0,2 s—: macOS, con VRmin Host atrás, a veces da
        //  otra forma un instante y el puntero del visor parpadeaba entre las dos)
        if px != seenImg { seenImg = px; seenN = 1; return }
        seenN += 1
        if seenN < 2 { return }
        lastWidth = dw
        lastImg = px
        shapesSent += 1
        let now = CACurrentMediaTime()
        if now - shapesAt > 30 { if shapesSent > 20 { print("[puntero] \(shapesSent) formas en 30 s") }; shapesSent = 0; shapesAt = now }
        px.removeLast(2)
        send(String(format: "{\"type\":\"curimg\",\"w\":%d,\"h\":%d,\"hx\":%.1f,\"hy\":%.1f,\"pw\":%.1f,\"dw\":%.1f,\"px\":\"%@\"}",
                    w, h, hs.x * k, hs.y * k, pts.width, dw, px.base64EncodedString()))
    }
}

/// Como en visionOS: mientras escribís con el teclado de la Mac, el visor muestra tu teclado real (solo avisa que
/// estás escribiendo: no manda qué)
final class TypingWatch {
    static let shared = TypingWatch()
    private var last = Date.distantPast
    func key(_ send: @escaping (String) -> Void) {
        let now = Date()
        guard now.timeIntervalSince(last) > 0.3 else { return }
        last = now
        send("{\"type\":\"typing\"}")
    }
}

/// VRmin OS: sacar una ventana de la Mac al visor arrastrándola. Mientras arrastrás una ventana (de su barra), el mouse
/// pasa al visor por el borde de la pantalla: ahí la ventana se suelta en la Mac y pasa a una pantalla escondida («la
/// guardería»: un monitor virtual que no se ve en ningún lado, ni en la Mac ni en el visor), y en el visor aparece su
/// ventana de VRmin ya agarrada por el mouse. Al soltar el botón queda donde la dejaste. Al cerrarla en el visor (o al
/// desconectarse el visor, o al cerrar VRmin Host) vuelve a la pantalla de la Mac, donde estaba.
final class WindowTear {
    static let shared = WindowTear()
    var send: (String) -> Void = { _ in }
    /// (los eventos que manda VRmin llevan esta marca: el que escucha el mouse los deja pasar)
    static let mark: Int64 = 0x56524D49
    private struct Down { let id: UInt32; let pid: pid_t; let frame: CGRect; let app: String; let title: String; let grabX: Int }
    private var down: Down?
    // VRmin OS: cada ventana sacada tiene su propia pantalla virtual, del tamaño de la ventana más la barra de menú de
    // arriba, y el visor muestra esa pantalla entera (como el monitor virtual): se ven sus menús, el clic derecho, los
    // desplegables, la barra de la app; el mouse entra en ella de verdad. La clave es el número de su pantalla en el visor
    // (el bit de pantalla + el número de pantalla de macOS), no el de la ventana.
    static let displayBit: UInt32 = 0x4000_0000
    static let menuH: CGFloat = 24        // (la barra de menú de macOS en una pantalla sin muesca, en puntos)
    static let maxTorn = 4                // (cada una es un video más)
    private struct Torn { let win: UInt32; let pid: pid_t; let origin: CGPoint; let size: CGSize; let vm: VirtualMonitor; let app: String; let title: String }
    private var torn: [UInt32: Torn] = [:]
    private var placed: Set<UInt32> = []   // (las que ya están adentro de su pantalla: recién ahí se manda la imagen)
    private let lock = NSLock()
    func isPlaced(_ sid: UInt32) -> Bool { lock.lock(); defer { lock.unlock() }; return placed.contains(sid) }

    private static func info(_ id: UInt32) -> [String: Any]? {
        (CGWindowListCopyWindowInfo([.optionIncludingWindow], CGWindowID(id)) as? [[String: Any]])?.first
    }
    private static func frame(_ i: [String: Any]) -> CGRect? {
        guard let b = i[kCGWindowBounds as String] as? NSDictionary else { return nil }
        return CGRect(dictionaryRepresentation: b)
    }

    /// Apretaste el botón en la Mac: qué ventana hay debajo (la de más adelante, de una app normal)
    func mouseDown(at p: CGPoint) {
        down = nil
        let me = ProcessInfo.processInfo.processIdentifier
        guard let list = CGWindowListCopyWindowInfo([.optionOnScreenOnly, .excludeDesktopElements], kCGNullWindowID) as? [[String: Any]] else { return }
        for i in list {
            guard (i[kCGWindowLayer as String] as? Int) == 0, let pid = i[kCGWindowOwnerPID as String] as? pid_t, pid != me,
                  let f = Self.frame(i), f.contains(p), f.width >= 200, f.height >= 120,
                  let id = i[kCGWindowNumber as String] as? UInt32 else { continue }
            // (las que VRmin no muestra en el visor —VRmin Host, el Dock…— no salen: quedaban «conectando» sin imagen)
            if let b = NSRunningApplication(processIdentifier: pid)?.bundleIdentifier, Lobby.hiddenApps.contains(b) { return }
            // (solo agarrando la barra de arriba: ahí se arrastra una ventana)
            guard p.y - f.minY < 52, !isTornWindow(id) else { return }   // (una que ya está en el visor no sale de nuevo)
            down = Down(id: id, pid: pid, frame: f, app: i[kCGWindowOwnerName as String] as? String ?? "",
                        title: i[kCGWindowName as String] as? String ?? "",
                        grabX: Int(((p.x - f.minX) / f.width * 1000).rounded()))
            return
        }
    }

    /// El mouse pasó al visor arrastrando: si lo que arrastrabas era una ventana (se movió), sale al visor. true si salió.
    func dragOut(at p: CGPoint) -> Bool {
        guard let d = down, let i = Self.info(d.id), let f = Self.frame(i) else { return false }
        down = nil
        guard abs(f.minX - d.frame.minX) > 3 || abs(f.minY - d.frame.minY) > 3 else { return false }   // (no la estabas moviendo)
        // Dejar que llegue el mouseUp físico a la aplicación que inició el arrastre.
        // Un mouseUp sintético en HID alteraba el estado que consulta watchRelease.
        lock.lock(); let used = Set(torn.values.map { $0.vm.serial }); let n = torn.count; lock.unlock()
        guard n < Self.maxTorn else { print("[ventanas] Ya hay \(Self.maxTorn) ventanas sacadas: «\(d.app)» queda en la Mac"); return true }
        // su pantalla: del tamaño de la ventana, con la barra de menú arriba
        let slot = (0..<Self.maxTorn).first { s in !used.contains(0x0500 + UInt32(s)) } ?? 0
        // (nunca más grande que la pantalla de la Mac: una ventana que había quedado enorme —Finder, de 1840 puntos en una
        //  pantalla de 1358— salía como una pantalla ultrawide)
        // (una más grande que la pantalla: al 70 % de la pantalla, así no sale como pantalla completa)
        let m = CGDisplayBounds(CGMainDisplayID())
        let big = d.frame.width > m.width || d.frame.height > m.height - Self.menuH
        let scale = big ? min(0.7 * m.width / d.frame.width, 0.7 * (m.height - Self.menuH) / d.frame.height) : 1.0
        let fw = d.frame.width * scale, fh = d.frame.height * scale
        let W = UInt32(fw.rounded()) & ~1, H = UInt32((fh + Self.menuH).rounded()) & ~1
        let vm = VirtualMonitor(name: "VRmin: \(d.app)", product: 5 + UInt32(slot), maxW: 3840, maxH: 2400, height: H)
        vm.alone = true; vm.hiDPI = false; vm.serial = 0x0500 + UInt32(slot)
        vm.fixedSize = (W, H)
        // (VRmin OS: su pantalla se crea recién al soltarla en el visor —ver drop—: crear una pantalla frena a macOS un
        //  momento y el mouse se cortaba mientras la traías. Mientras tanto, su número es propio: no el de la pantalla)
        Self.nextSid = Self.nextSid >= 0xFFFF ? 1 : Self.nextSid + 1
        let sid = Self.displayBit | 0x0800_0000 | Self.nextSid
        lock.lock(); torn[sid] = Torn(win: d.id, pid: d.pid, origin: d.frame.origin, size: d.frame.size, vm: vm, app: d.app, title: d.title); pending.insert(sid); lock.unlock()
        DispatchQueue.main.asyncAfter(deadline: .now() + 10) { [self] in drop(only: sid) }   // (por si el botón no llega a soltarse)
        // (sh: el alto de la pantalla de la Mac, en puntos: en el visor sale del mismo tamaño que tenía al lado de esa pantalla)
        // El visor debe recibir el botón antes de crear la ventana, incluso con un cuadro entre paquetes.
        send("{\"type\":\"vmouse\",\"btn\":1,\"down\":true}")
        let o: [String: Any] = ["type": "tear", "id": sid, "grabX": d.grabX, "app": d.app, "title": d.title, "w": Int(W), "h": Int(H),
                                "sh": Int(CGDisplayBounds(CGMainDisplayID()).height)]
        if let js = try? JSONSerialization.data(withJSONObject: o), let s = String(data: js, encoding: .utf8) { send(s) }
        print("[ventanas] «\(d.app)» sale al visor (\(W)×\(H) puntos): su pantalla, al soltarla")
        watchRelease(sid, tries: 500)
        return true
    }

    // Respaldo si macOS omite el evento. No hace falta dejar quieto el puntero.
    private func watchRelease(_ sid: UInt32, tries: Int) {
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.03) { [self] in
            lock.lock(); let waiting = pending.contains(sid); lock.unlock()
            guard waiting else { return }
            if CGEventSource.buttonState(.hidSystemState, button: .left) && tries > 0 {
                watchRelease(sid, tries: tries - 1); return
            }
            send("{\"type\":\"vmouse\",\"btn\":1,\"down\":false}")
            drop(only: sid)
        }
    }

    /// Soltaste en el visor la ventana que traías (o pasaron 10 s): recién ahora su pantalla —del tamaño de la ventana,
    /// lejos de las demás, en Retina— y la ventana adentro, debajo de la barra de menú
    private static var nextSid: UInt32 = 0
    private var pending: Set<UInt32> = []
    var draggingWindow: Bool { lock.lock(); defer { lock.unlock() }; return !pending.isEmpty }
    func drop(only target: UInt32? = nil) {
        lock.lock()
        let ids = pending.filter { target == nil || target == $0 }
        pending.subtract(ids)
        let ts = ids.compactMap { id in torn[id].map { (id, $0) } }; lock.unlock()
        for (sid, t) in ts {
            if let e = t.vm.create(aspect: Double(t.vm.fixedSize?.0 ?? 16) / Double(max(1, t.vm.fixedSize?.1 ?? 9))) {
                print("[ventanas] No se pudo crear la pantalla de «\(t.app)»: \(e)"); failed(sid); continue
            }
            print("[ventanas] «\(t.app)» soltada: su pantalla es la \(t.vm.displayID)")
            place(sid, tries: 12)
        }
    }
    /// La pantalla de una ventana sacada (0 mientras la traés, antes de soltarla); nil si no es una ventana sacada
    func displayOf(_ sid: UInt32) -> CGDirectDisplayID? { lock.lock(); defer { lock.unlock() }; return torn[sid]?.vm.displayID }

    private func failed(_ sid: UInt32) {
        untear(sid)
        send("{\"type\":\"tear\",\"id\":\(sid),\"failed\":true}")
    }

    private func place(_ sid: UInt32, tries: Int) {
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.1) { [self] in
            lock.lock(); let t = torn[sid]; lock.unlock()
            guard let t, t.vm.displayID != 0 else { return }
            let id = t.vm.displayID
            if CGDisplayIsOnline(id) == 0 { if tries > 1 { place(sid, tries: tries - 1) } else { print("[ventanas] Su pantalla no apareció"); failed(sid) }; return }
            // Una unidad de escritorio por píxel, sin escalar la ventana a media resolución.
            if !t.vm.forceMode() && tries > 1 { place(sid, tries: tries - 1); return }
            var ids = [CGDirectDisplayID](repeating: 0, count: 16), n: UInt32 = 0
            CGGetOnlineDisplayList(16, &ids, &n)
            var far = CGPoint.zero
            // Compartir un borde en vez de una única esquina con el escritorio.
            for o in ids.prefix(Int(n)) where o != id {
                let b = CGDisplayBounds(o)
                if b.maxX > far.x { far = CGPoint(x: b.maxX, y: b.minY) }
            }
            var cfg: CGDisplayConfigRef?
            if CGBeginDisplayConfiguration(&cfg) == .success, let cfg {
                _ = CGConfigureDisplayOrigin(cfg, id, Int32(far.x), Int32(far.y))
                if CGCompleteDisplayConfiguration(cfg, .forSession) != .success { CGCancelDisplayConfiguration(cfg) }
            }
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.05) { self.putIn(sid, tries: 8) }
        }
    }
    /// (algunas apps —Safari— no dejan mover la ventana mientras todavía la sienten arrastrada: se reintenta un rato)
    private func putIn(_ sid: UInt32, tries: Int) {
        lock.lock(); let t = torn[sid]; lock.unlock()
        guard let t, t.vm.displayID != 0 else { return }
        let b = CGDisplayBounds(t.vm.displayID)
        // (primero del tamaño de su pantalla y después adentro: una ventana más grande que la pantalla —Finder, enorme— macOS
        //  la dejaba en la de antes y la pantalla nueva quedaba vacía)
        guard let requested = t.vm.fixedSize,
              abs(b.width - CGFloat(requested.0)) <= 2, abs(b.height - CGFloat(requested.1)) <= 2 else {
            if tries > 1 {
                t.vm.forceMode()
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.2) { self.putIn(sid, tries: tries - 1) }
            } else { print("[ventanas] macOS no respetó la escala de la ventana"); failed(sid) }
            return
        }
        var sz = CGSize(width: CGFloat(requested.0), height: CGFloat(requested.1) - Self.menuH)
        if let w = Self.axWindow(t.win, pid: t.pid), let v = AXValueCreate(.cgSize, &sz) { AXUIElementSetAttributeValue(w, kAXSizeAttribute as CFString, v) }
        var r = Self.move(t.win, pid: t.pid, to: CGPoint(x: b.minX, y: b.minY + Self.menuH), title: t.title, size: t.size)
        if r == "", let w = Self.axWindow(t.win, pid: t.pid), let v = AXValueCreate(.cgSize, &sz) { AXUIElementSetAttributeValue(w, kAXSizeAttribute as CFString, v) }
        if r == "" {
            let m = CGDisplayCopyDisplayMode(t.vm.displayID)
            print("[ventanas] «\(t.app)» en su pantalla: \(Int(b.width))×\(Int(b.height)) puntos, \(m?.pixelWidth ?? 0)×\(m?.pixelHeight ?? 0) píxeles")
            lock.lock(); placed.insert(sid); lock.unlock()
            // (se revisa que haya quedado adentro de verdad: si no, otra vez)
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.6) { [self] in
                lock.lock(); let still = torn[sid] != nil; lock.unlock()
                guard still, let i = Self.info(t.win), let f = Self.frame(i) else { return }
                if b.contains(CGPoint(x: f.midX, y: f.midY)) { return }
                lock.lock(); placed.remove(sid); lock.unlock()
                print("[ventanas] «\(t.app)» no quedó en su pantalla (está en \(Int(f.minX)),\(Int(f.minY)) \(Int(f.width))×\(Int(f.height)); su pantalla \(Int(b.minX)),\(Int(b.minY)))" + (tries > 1 ? ": otra vez" : ""))
                if tries > 1 { putIn(sid, tries: tries - 1) } else { failed(sid) }
            }
            return
        }
        if tries > 1 { DispatchQueue.main.asyncAfter(deadline: .now() + 0.25) { self.putIn(sid, tries: tries - 1) }; return }
        r = "No se pudo mover «\(t.app)»: \(r)"; print("[ventanas] \(r)")
        failed(sid)
    }

    /// La ventana se cerró en el visor: vuelve a la pantalla de la Mac, donde estaba, y su pantalla se va
    private static func originalScreen(_ t: Torn) -> CGRect {
        var ids = [CGDirectDisplayID](repeating: 0, count: 32), n: UInt32 = 0
        CGGetOnlineDisplayList(32, &ids, &n)
        let original = CGRect(origin: t.origin, size: t.size)
        let center = CGPoint(x: original.midX, y: original.midY)
        for id in ids.prefix(Int(n)) where CGDisplayVendorNumber(id) != 0x5156 && CGDisplayMirrorsDisplay(id) == 0 {
            let b = CGDisplayBounds(id)
            if b.contains(center) { return b }
        }
        return CGDisplayBounds(CGMainDisplayID())
    }

    func untear(_ sid: UInt32) {
        lock.lock(); let t = torn.removeValue(forKey: sid); placed.remove(sid); pending.remove(sid); lock.unlock()
        guard let t else { return }
        DispatchQueue.main.async {
            let m = Self.originalScreen(t)
            let o = CGPoint(x: min(max(t.origin.x, m.minX), m.maxX - 200), y: min(max(t.origin.y, m.minY + 30), m.maxY - 120))
            _ = Self.move(t.win, pid: t.pid, to: o)
            if let w = Self.axWindow(t.win, pid: t.pid) {
                let big = t.size.width > m.width || t.size.height > m.height - Self.menuH   // (que no vuelva enorme: al 70 %, como salió)
                var sz = big ? CGSize(width: m.width * 0.7, height: (m.height - Self.menuH) * 0.7) : t.size
                if let v = AXValueCreate(.cgSize, &sz) { AXUIElementSetAttributeValue(w, kAXSizeAttribute as CFString, v) }
            }
            print("[ventanas] «\(t.app)» vuelve a la Mac")
            // (si ya no ves la Mac en el visor, las demás ya volvieron a su monitor: esta también)
            if !BuiltinDim.shared.wanted { DispatchQueue.main.asyncAfter(deadline: .now() + 0.5) { DeskTransfer.leave() } }
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.3) { t.vm.destroy() }
        }
    }
    func untearAll() { lock.lock(); let ids = Array(torn.keys); lock.unlock(); for id in ids { untear(id) } }
    /// Para que se cierre VRmin Host: de vuelta ya, sin esperar
    func untearAllNow() {
        lock.lock(); let all = torn; torn = [:]; placed = []; lock.unlock()
        for t in all.values { let m = Self.originalScreen(t); _ = Self.move(t.win, pid: t.pid, to: CGPoint(x: min(max(t.origin.x, m.minX), m.maxX - 200), y: min(max(t.origin.y, m.minY + 30), m.maxY - 120))) }
    }
    /// Agrandaste o achicaste en el visor una ventana sacada: su pantalla y la ventana, del tamaño nuevo (en puntos)
    func resize(_ sid: UInt32, w qw: Int, h qh: Int) -> Bool {
        lock.lock(); let t = torn[sid]; lock.unlock()
        guard let t else { return false }
        // (todavía la traés: su pantalla, al soltarla, ya de ese tamaño)
        if t.vm.displayID == 0 { t.vm.fixedSize = (UInt32(qw) & ~1, UInt32(qh) & ~1); return true }
        t.vm.fixedSize = (UInt32(qw) & ~1, UInt32(qh) & ~1)
        guard t.vm.apply(aspect: Double(qw) / Double(qh)) else { return true }
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.6) { [self] in t.vm.forceMode(); putIn(sid, tries: 4) }
        return true
    }

    /// VRmin OS: ventanas que quedaron fuera de todas las pantallas (por ejemplo, una app que guardó su lugar en la pantalla
    /// escondida o en la del visor, y al abrirse vuelve ahí aunque esa pantalla ya no exista): vuelven a la principal
    static func rescueOffscreen() {
        guard AXIsProcessTrusted(), let list = CGWindowListCopyWindowInfo([.optionOnScreenOnly, .excludeDesktopElements], kCGNullWindowID) as? [[String: Any]] else { return }
        var ids = [CGDirectDisplayID](repeating: 0, count: 16), n: UInt32 = 0
        CGGetOnlineDisplayList(16, &ids, &n)
        let screens = ids.prefix(Int(n)).map { CGDisplayBounds($0) }
        let me = ProcessInfo.processInfo.processIdentifier, m = CGDisplayBounds(CGMainDisplayID())
        for i in list {
            guard (i[kCGWindowLayer as String] as? Int) == 0, let pid = i[kCGWindowOwnerPID as String] as? pid_t, pid != me,
                  let id = i[kCGWindowNumber as String] as? UInt32, !shared.isTornWindow(id), let f = frame(i), f.width >= 100, f.height >= 60 else { continue }
            if screens.contains(where: { $0.intersects(f.insetBy(dx: 40, dy: 20)) }) { continue }
            // (solo las que quedaron abajo o a la derecha de las pantallas, donde VRmin pone las suyas: algunas apps esconden
            //  ventanas a propósito muy a la izquierda o arriba —en negativo— y esas no se tocan)
            let all = screens.reduce(CGRect.null) { $0.union($1) }
            guard f.minX >= all.minX - 50, f.minY >= all.minY - 50, f.minX < all.maxX + 6000, f.minY < all.maxY + 6000 else { continue }
            let r = move(id, pid: pid, to: CGPoint(x: m.minX + 60, y: m.minY + 60))
            print("[ventanas] «\(i[kCGWindowOwnerName as String] as? String ?? "?")» estaba fuera de las pantallas: \(r.isEmpty ? "vuelve a la principal" : r)")
        }
    }

    /// VRmin OS: dónde se mueve el mouse en una ventana sacada: su pantalla entera (con la barra de menú)
    static func region(_ sid: UInt32) -> CGRect? {
        shared.lock.lock(); let t = shared.torn[sid]; shared.lock.unlock()
        guard let t, t.vm.displayID != 0, CGDisplayIsOnline(t.vm.displayID) != 0 else { return nil }
        return CGDisplayBounds(t.vm.displayID)
    }
    /// El mouse entró en una ventana sacada: su app pasa adelante (así el teclado de la Mac escribe en ella y su barra de
    /// menú es la de arriba)
    func focus(_ sid: UInt32) {
        lock.lock(); let t = torn[sid]; lock.unlock()
        guard let t else { return }
        NSRunningApplication(processIdentifier: t.pid)?.activate(options: [])
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            guard let w = Self.axWindow(t.win, pid: t.pid), self?.isPlaced(sid) == true else { return }
            AXUIElementSetMessagingTimeout(w, 0.15)
            AXUIElementPerformAction(w, kAXRaiseAction as CFString)
        }
    }
    func isTorn(_ sid: UInt32) -> Bool { lock.lock(); defer { lock.unlock() }; return torn[sid] != nil }
    /// (esa ventana de la Mac ya está sacada: no sale de nuevo, y no se la mueve como «perdida»)
    func tornIDs() -> [UInt32] { lock.lock(); defer { lock.unlock() }; return Array(torn.keys) }
    func isTornDisplay(_ d: CGDirectDisplayID) -> Bool { lock.lock(); defer { lock.unlock() }; return torn.values.contains { $0.vm.displayID == d } }
    func isTornWindow(_ win: UInt32) -> Bool { lock.lock(); defer { lock.unlock() }; return torn.values.contains { $0.win == win } }

    /// Mueve una ventana de otra app (con Accesibilidad): se busca entre las de su app la que tiene ese número
    private typealias GetWin = @convention(c) (AXUIElement, UnsafeMutablePointer<CGWindowID>) -> AXError
    private static let getWin: GetWin? = {
        guard let f = dlsym(UnsafeMutableRawPointer(bitPattern: -2), "_AXUIElementGetWindow") else { return nil }
        return unsafeBitCast(f, to: GetWin.self)
    }()
    /// "" si la movió; si no, por qué (para el registro)
    @discardableResult
    static func move(_ id: UInt32, pid: pid_t, to p: CGPoint, title: String = "", size: CGSize = .zero) -> String {
        guard AXIsProcessTrusted() else { return "falta el permiso de Accesibilidad" }
        let app = AXUIElementCreateApplication(pid)
        AXUIElementSetMessagingTimeout(app, 0.18)
        var v: CFTypeRef?
        let e = AXUIElementCopyAttributeValue(app, kAXWindowsAttribute as CFString, &v)
        guard e == .success, let wins = v as? [AXUIElement] else { return "la app no da sus ventanas (error \(e.rawValue))" }
        guard let w = axWindow(id, in: wins, title: title, size: size) else { return "no se encontró la ventana entre las \(wins.count) de la app" }
        var pt = p
        guard let val = AXValueCreate(.cgPoint, &pt) else { return "error interno" }
        let r = AXUIElementSetAttributeValue(w, kAXPositionAttribute as CFString, val)
        return r == .success ? "" : "macOS no dejó moverla (error \(r.rawValue))"
    }
    static func axWindow(_ id: UInt32, pid: pid_t) -> AXUIElement? {
        guard AXIsProcessTrusted() else { return nil }
        var v: CFTypeRef?
        guard AXUIElementCopyAttributeValue(AXUIElementCreateApplication(pid), kAXWindowsAttribute as CFString, &v) == .success,
              let wins = v as? [AXUIElement] else { return nil }
        return axWindow(id, in: wins, title: "", size: .zero)
    }
    private static func axWindow(_ id: UInt32, in wins: [AXUIElement], title: String, size: CGSize) -> AXUIElement? {
        // (por su número; si la app no lo dice, la de ese título y tamaño)
        var target: AXUIElement?
        for w in wins { var wid: CGWindowID = 0; if let getWin, getWin(w, &wid) == .success, wid == id { target = w; break } }
        if target == nil, size != .zero {
            target = wins.first { w in
                var t: CFTypeRef?, sz: CFTypeRef?, s = CGSize.zero
                AXUIElementCopyAttributeValue(w, kAXTitleAttribute as CFString, &t)
                AXUIElementCopyAttributeValue(w, kAXSizeAttribute as CFString, &sz)
                if let sz { AXValueGetValue(sz as! AXValue, .cgSize, &s) }
                return (t as? String ?? "") == title && abs(s.width - size.width) < 4 && abs(s.height - size.height) < 4
            }
        }
        return target
    }
}

/// VRmin OS: pasar archivos entre la Mac y el visor (la app Archivos). Van aparte de la conexión del visor —por su propio
/// puerto, 9102— así el video no se traba. Solo los pide o los manda el Quest conectado, y cada archivo con una clave
/// que vale para ese archivo nomás (la clave viaja por la conexión emparejada).
///  - De la Mac al visor: arrastrás archivos en el Finder más allá del borde de la pantalla: el arrastre se cancela en la
///    Mac (no se suelta en ningún lado) y el visor los baja (GET /f/clave).
///  - Del visor a la Mac: el visor avisa (tipo files, op put) y los sube (PUT /f/clave): quedan en Descargas.
final class FileShare {
    static let shared = FileShare()
    static let port: UInt16 = 9102
    var send: (String) -> Void = { _ in }
    private let lock = NSLock()
    private var questIP = "", questEncrypted = false
    private var offers: [String: URL] = [:]
    private var uploads: [String: String] = [:]
    private var dragCount = 0

    func setQuest(_ ip: String, encrypted: Bool) { lock.lock(); questIP = ip; questEncrypted = encrypted; lock.unlock() }

    private static func token() -> String {
        var b = [UInt8](repeating: 0, count: 16)
        _ = SecRandomCopyBytes(kSecRandomDefault, b.count, &b)
        return b.map { String(format: "%02x", $0) }.joined()
    }

    /// Apretaste el botón en la Mac: lo que había en el portapapeles de arrastrar (para ver después si empezaste a arrastrar archivos)
    func mouseDown() { dragCount = NSPasteboard(name: .drag).changeCount }

    /// El mouse pasó al visor arrastrando: si eran archivos del Finder, van al visor. true si eran archivos.
    func dragOut(at p: CGPoint) -> Bool {
        let pb = NSPasteboard(name: .drag)
        guard pb.changeCount != dragCount,
              let urls = pb.readObjects(forClasses: [NSURL.self], options: [.urlReadingFileURLsOnly: true]) as? [URL], !urls.isEmpty else { return false }
        dragCount = pb.changeCount
        // el arrastre se cancela en la Mac (Esc y soltar): si no, el archivo se soltaba donde quedó el mouse
        for down in [true, false] {
            let e = CGEvent(keyboardEventSource: nil, virtualKey: 53, keyDown: down)
            e?.setIntegerValueField(.eventSourceUserData, value: WindowTear.mark)
            e?.post(tap: .cghidEventTap)
        }
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.05) {
            let up = CGEvent(mouseEventSource: nil, mouseType: .leftMouseUp, mouseCursorPosition: p, mouseButton: .left)
            up?.setIntegerValueField(.eventSourceUserData, value: WindowTear.mark)
            up?.post(tap: .cghidEventTap)
        }
        // (aparte: recorrer una carpeta grande acá trababa el mouse)
        DispatchQueue.global(qos: .userInitiated).async { self.offer(urls) }
        return true
    }

    /// Le avisa al visor qué archivos bajar, con todo lo que hay adentro de las carpetas
    private func offer(_ urls: [URL]) {
        let group = Self.token()
        var files: [[String: Any]] = [], count = 0
        func flush() {
            guard !files.isEmpty else { return }
            let o: [String: Any] = ["type": "files", "op": "drag", "port": Int(Self.port), "grp": group, "files": files]
            if let js = try? JSONSerialization.data(withJSONObject: o), let s = String(data: js, encoding: .utf8) { send(s) }
            files = []
        }
        for (u, dir) in Self.contents(urls) {
            let t = Self.token()
            lock.lock(); offers[t] = u; lock.unlock()
            files.append(["tok": t, "fname": u.lastPathComponent, "dir": dir, "fsize": (try? u.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? 0])
            count += 1
            if files.count >= 200 { flush() }
        }
        flush()
        print("[archivos] \(count) archivo(s) al visor: \(urls.map { $0.lastPathComponent }.joined(separator: ", "))")
    }

    /// Los archivos arrastrados y los de adentro de las carpetas, cada uno con la carpeta donde va («Viaje/Día 1», "" si
    /// venía suelto). Sin los ocultos ni los enlaces, que pueden llevar a cualquier lado.
    static func contents(_ urls: [URL]) -> [(URL, String)] {
        let keys: Set<URLResourceKey> = [.isRegularFileKey, .isDirectoryKey, .isSymbolicLinkKey]
        var out: [(URL, String)] = []
        func add(_ u: URL, _ dir: String) {
            guard let v = try? u.resourceValues(forKeys: keys), v.isSymbolicLink != true else { return }
            if v.isRegularFile == true { out.append((u, dir)); return }
            guard v.isDirectory == true,
                  let inside = try? FileManager.default.contentsOfDirectory(at: u, includingPropertiesForKeys: Array(keys), options: [.skipsHiddenFiles]) else { return }
            let sub = dir.isEmpty ? u.lastPathComponent : dir + "/" + u.lastPathComponent
            for f in inside.sorted(by: { $0.lastPathComponent < $1.lastPathComponent }) { add(f, sub) }
        }
        for u in urls { add(u, "") }
        return out
    }

    /// El visor va a subir un archivo (su clave y su nombre)
    func expect(tok: String, name: String) {
        lock.lock(); uploads[tok] = (name as NSString).lastPathComponent; lock.unlock()
    }

    func start() {
        Thread.detachNewThread { [self] in
            let ls = socket(AF_INET6, SOCK_STREAM, 0)
            var one: Int32 = 1, zero: Int32 = 0
            setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, socklen_t(MemoryLayout<Int32>.size))
            setsockopt(ls, Int32(IPPROTO_IPV6), IPV6_V6ONLY, &zero, socklen_t(MemoryLayout<Int32>.size))
            var addr = sockaddr_in6()
            addr.sin6_len = UInt8(MemoryLayout<sockaddr_in6>.size)
            addr.sin6_family = sa_family_t(AF_INET6)
            addr.sin6_port = Self.port.bigEndian
            addr.sin6_addr = in6addr_any
            let r = withUnsafePointer(to: &addr) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { Darwin.bind(ls, $0, socklen_t(MemoryLayout<sockaddr_in6>.size)) } }
            if r != 0 || listen(ls, 4) != 0 { print("[archivos] No se pudo abrir el puerto \(Self.port)"); return }
            while true {
                var peer = sockaddr_in6()
                var plen = socklen_t(MemoryLayout<sockaddr_in6>.size)
                let c = withUnsafeMutablePointer(to: &peer) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { accept(ls, $0, &plen) } }
                if c < 0 { continue }
                var ipBuf = [CChar](repeating: 0, count: Int(INET6_ADDRSTRLEN))
                var a6 = peer.sin6_addr
                inet_ntop(AF_INET6, &a6, &ipBuf, socklen_t(ipBuf.count))
                var ip = String(cString: ipBuf)
                if ip.hasPrefix("::ffff:") { ip = String(ip.dropFirst(7)) }
                Thread.detachNewThread { self.serve(c, ip: ip) }
            }
        }
    }

    /// Dónde termina la cabecera (la línea vacía: \r\n\r\n)
    private static func blankLine(_ b: [UInt8]) -> Int? {
        guard b.count >= 4 else { return nil }
        for i in 0...(b.count - 4) where b[i] == 13 && b[i + 1] == 10 && b[i + 2] == 13 && b[i + 3] == 10 { return i }
        return nil
    }

    private func reply(_ c: Int32, _ code: String, _ body: String = "") {
        let h = "HTTP/1.1 \(code)\r\nContent-Length: \(body.utf8.count)\r\nConnection: close\r\n\r\n\(body)"
        _ = writeAll(c, Array(h.utf8)[...])
    }

    private func writeAll(_ c: Int32, _ b: ArraySlice<UInt8>) -> Bool {
        var off = b.startIndex
        while off < b.endIndex {
            let n = b[off...].withUnsafeBytes { red_mandar(c, $0.baseAddress!, $0.count, -1) }
            if n <= 0 { return false }
            off += n
        }
        return true
    }

    private func serve(_ c: Int32, ip: String) {
        defer { red_cerrar(c) }
        var one: Int32 = 1
        setsockopt(c, SOL_SOCKET, SO_NOSIGPIPE, &one, socklen_t(MemoryLayout<Int32>.size))
        let secure = red_atender(c, 5000)
        guard secure >= 0 else { return }
        // la cabecera (hasta la línea vacía); lo que vino de más es el principio del archivo
        var head = [UInt8](), extra = [UInt8]()
        var buf = [UInt8](repeating: 0, count: 64 << 10)
        while head.count < 16 << 10 {
            let n = red_recibir(c, &buf, buf.count, 30000)
            if n <= 0 { return }
            head += buf[0..<n]
            if let i = Self.blankLine(head) { extra = Array(head[(i + 4)...]); head = Array(head[..<i]); break }
        }
        let lines = String(decoding: head, as: UTF8.self).components(separatedBy: "\r\n")
        let parts = (lines.first ?? "").split(separator: " ")
        lock.lock(); let okIP = !questIP.isEmpty && (ip == questIP || ip.hasPrefix("fe80")) && (secure == 1 || !questEncrypted); lock.unlock()
        guard parts.count >= 2, okIP, parts[1].hasPrefix("/f/") else { reply(c, "403 Forbidden"); return }
        let tok = String(parts[1].dropFirst(3))
        if parts[0] == "GET" {
            lock.lock(); let url = offers[tok]; lock.unlock()
            guard let url, let fh = try? FileHandle(forReadingFrom: url) else { reply(c, "404 Not Found"); return }
            defer { try? fh.close() }
            let size = (try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? 0
            guard writeAll(c, Array("HTTP/1.1 200 OK\r\nContent-Length: \(size)\r\nContent-Type: application/octet-stream\r\nConnection: close\r\n\r\n".utf8)[...]) else { return }
            var sent = 0
            while let d = try? fh.read(upToCount: 1 << 20), !d.isEmpty {
                guard writeAll(c, [UInt8](d)[...]) else { print("[archivos] Se cortó al mandar «\(url.lastPathComponent)»"); return }
                sent += d.count
            }
            guard sent == size else { print("[archivos] Tamaño incorrecto al enviar"); return }
            lock.lock(); offers[tok] = nil; lock.unlock()
            print("[archivos] «\(url.lastPathComponent)» llegó al visor (\(sent) bytes)")
        } else if parts[0] == "PUT" {
            lock.lock(); let name = uploads.removeValue(forKey: tok); lock.unlock()
            guard let name, !name.isEmpty, name != ".", name != ".." else { reply(c, "404 Not Found"); return }
            let len = lines.dropFirst().compactMap { l -> Int? in
                let kv = l.split(separator: ":", maxSplits: 1)
                return kv.count == 2 && kv[0].lowercased() == "content-length" ? Int(kv[1].trimmingCharacters(in: .whitespaces)) : nil
            }.first ?? -1
            guard len >= 0 else { reply(c, "411 Length Required"); return }
            let dir = FileManager.default.urls(for: .downloadsDirectory, in: .userDomainMask)[0]
            var dest = dir.appendingPathComponent(name)
            let base = (name as NSString).deletingPathExtension, ext = (name as NSString).pathExtension
            var i = 1
            while FileManager.default.fileExists(atPath: dest.path) {
                dest = dir.appendingPathComponent(ext.isEmpty ? "\(base) (\(i))" : "\(base) (\(i)).\(ext)"); i += 1
            }
            let part = dir.appendingPathComponent(".vrmin-"+UUID().uuidString)
            guard extra.count<=len, FileManager.default.createFile(atPath: part.path, contents:nil) else {
                reply(c,"400 Bad Request"); return
            }
            var got=0
            do {
                let fh=try FileHandle(forWritingTo:part)
                defer { try? fh.close() }
                if !extra.isEmpty { try fh.write(contentsOf:Data(extra)); got=extra.count }
                while got<len {
                    let n=red_recibir(c,&buf,min(buf.count,len-got),30000)
                    guard n>0 else { throw CocoaError(.fileReadUnknown) }
                    try fh.write(contentsOf:Data(buf[0..<n])); got+=n
                }
                try fh.synchronize()
                try fh.close()
                try FileManager.default.moveItem(at:part,to:dest)
            } catch {
                try? FileManager.default.removeItem(at:part)
                print("[archivos] No se pudo recibir «\(name)» · \(error.localizedDescription)")
                reply(c,"500 Internal Server Error"); return
            }
            reply(c, "200 OK")
            print("[archivos] «\(dest.lastPathComponent)» llegó del visor a Descargas (\(got) bytes)")
        } else { reply(c, "405 Method Not Allowed") }
    }
}

// al cerrar VRmin Host (servidor.sh manda SIGTERM), la pantalla vuelve antes de salir
var signalSources: [DispatchSourceSignal] = []
for sg in [SIGTERM, SIGINT, SIGHUP] {
    signal(sg, SIG_IGN)
    let src = DispatchSource.makeSignalSource(signal: sg, queue: .global())
    src.setEventHandler { BuiltinDim.shared.restoreNow(); MouseBridge.capture(false); WindowTear.shared.untearAllNow(); CGRestorePermanentDisplayConfiguration(); DeskTransfer.leaveNow(); exit(0) }
    src.resume()
    signalSources.append(src)
}

// MARK: - Configuración (se puede cambiar con variables de entorno)
let env = ProcessInfo.processInfo.environment
let EYE = Int(env["VR_EYE"] ?? "") ?? 1024          // resolución por ojo (cuadrada)
// Foveated encoding (VR_FOV = "nivel,centro,cx izq,cx der,cy"; nivel 0 = apagado): antes de codificar, el borde de
// cada ojo se achica y el centro queda igual; el Quest lo vuelve a estirar. Se codifica una imagen más chica:
// menos demora y más calidad en el centro con los mismos Mbps. El juego dibuja igual (EYE por ojo).
struct Fovea {
    var level = 0, size = 1
    var cx: [Double] = [0.5, 0.5], cy = 0.5
    init(_ s: String) {
        let p = s.split(separator: ",").map { Double($0.trimmingCharacters(in: .whitespaces)) ?? 0 }
        if p.count >= 1 { level = max(0, min(3, Int(p[0]))) }
        if p.count >= 2 { size = max(0, min(2, Int(p[1]))) }
        if p.count >= 5 { cx = [min(0.8, max(0.2, p[2])), min(0.8, max(0.2, p[3]))]; cy = min(0.8, max(0.2, p[4])) }
    }
    var on: Bool { level > 0 }
    var text: String { String(format: "%d,%d,%.4f,%.4f,%.4f", level, size, cx[0], cx[1], cy) }
    // La misma cuenta que en el Quest: densidad 1 en el centro, que baja suave hasta «m» en el borde
    var params: (m: Double, r0: Double, r1: Double) {
        let m = [1, 0.62, 0.48, 0.36][level]
        let r = [(0.10, 0.30), (0.16, 0.38), (0.24, 0.46)][size]
        return (m, r.0, r.1)
    }
    /// E(s): cuántos píxeles codificados hay desde 0 hasta s (2049 valores, sin normalizar)
    func cumulative(_ c: Double) -> [Double] {
        let (m, r0, r1) = params, n = 2048
        var out = [Double](repeating: 0, count: n + 1), acc = 0.0
        for i in 0..<n {
            let t = (Double(i) + 0.5) / Double(n), d = abs(t - c)
            let x = max(0, min(1, (d - r0) / (r1 - r0))), sm = x * x * (3 - 2 * x)
            acc += (1 - (1 - m) * sm) / Double(n)
            out[i + 1] = acc
        }
        return out
    }
    func ratio(_ c: Double) -> Double { cumulative(c).last ?? 1 }
    /// Del codificado (0..1) a la imagen del juego (0..1): 1024 valores
    func forward(_ c: Double) -> [Float] {
        let E = cumulative(c), tot = E.last ?? 1, n = E.count - 1
        var out = [Float](repeating: 0, count: 1024), j = 0
        for i in 0..<1024 {
            let e = Double(i) / 1023 * tot
            while j < n - 1 && E[j + 1] < e { j += 1 }
            let a = E[j], b = E[j + 1], k = b > a ? (e - a) / (b - a) : 0
            out[i] = Float((Double(j) + k) / Double(n))
        }
        return out
    }
}
let FOVEA = Fovea(env["VR_FOV"] ?? "0")
/// (de a 64 píxeles: los tamaños «redondos» son los que el codificador por hardware acepta siempre)
func round16(_ v: Double) -> Int { max(256, Int((v / 64).rounded()) * 64) }
let SW = EYE * 2, SH = EYE                            // lo que dibuja el juego (los dos ojos, lado a lado)
let W = FOVEA.on ? round16(Double(EYE) * FOVEA.ratio(0.5)) * 2 : SW   // lo que se codifica y se manda
let H = FOVEA.on ? round16(Double(EYE) * FOVEA.ratio(FOVEA.cy)) : SH

/// Achica el borde de cada ojo (foveated encoding) en la GPU: de la imagen completa (con mipmaps, para que lo
/// achicado no titile) a la imagen codificada
/// VRmin OS: las fotos de la app Fotos de la Mac, para la app Fotos del visor. Se mandan en paquetes
/// [10][tipo: 1 miniatura · 2 foto · 3 profundidad][largo del id u16][id] + JPEG (o PNG gris para la profundidad)
final class MacPhotos {
    static let shared = MacPhotos()
    var sendText: (String) -> Void = { _ in }
    var sendData: (Data) -> Void = { _ in }
    var depth: (CGImage, @escaping (Data?) -> Void) -> Void = { _, done in done(nil) }
    private let q = DispatchQueue(label: "fotos", qos: .userInitiated)

    func handle(_ m: InMsg) {
        q.async { [self] in
            switch m.op ?? "" {
            case "list": list(offset: m.offset ?? 0, count: min(m.count ?? 120, 600), favs: m.mode == "fav")
            case "fav":   // marcar o desmarcar como favorita (el corazón)
                if let id = m.pid, let a = asset(id) {
                    PHPhotoLibrary.shared().performChanges({ PHAssetChangeRequest(for: a).isFavorite = m.on ?? !a.isFavorite }) { ok, _ in
                        self.reply(["op": "fav", "pid": id, "on": ok ? (m.on ?? !a.isFavorite) : a.isFavorite])
                    }
                }
            case "thumbs": for id in m.ids ?? [] { image(id, side: 360, kind: 1) }
            case "full": if let id = m.pid { image(id, side: 4096, kind: 2) }
            case "depth":
                if let b = m.data, let d = Data(base64Encoded: b), let src = CGImageSourceCreateWithData(d as CFData, nil),
                   let img = CGImageSourceCreateImageAtIndex(src, 0, nil) {
                    depthOf(img, id: m.pid ?? "")   // (una foto del Quest)
                } else if let id = m.pid, let a = asset(id) {
                    fetch(a, side: 1024) { img in if let img = img { self.depthOf(img, id: id) } }
                }
            default: break
            }
        }
    }

    private func reply(_ o: [String: Any]) {
        var o = o; o["type"] = "photos"
        if let d = try? JSONSerialization.data(withJSONObject: o), let js = String(data: d, encoding: .utf8) { sendText(js) }
    }

    private func list(offset: Int, count: Int, favs: Bool) {
        let go = { [self] in
            q.async { [self] in
                let opts = PHFetchOptions()
                opts.sortDescriptors = [NSSortDescriptor(key: "creationDate", ascending: false)]
                if favs { opts.predicate = NSPredicate(format: "favorite == YES") }
                let r = PHAsset.fetchAssets(with: .image, options: opts)
                var items: [[String: Any]] = []
                let end = min(r.count, offset + count)
                if offset < end { for i in offset..<end {
                    let a = r.object(at: i)
                    items.append(["id": a.localIdentifier, "w": a.pixelWidth, "h": a.pixelHeight, "t": (a.creationDate ?? Date()).timeIntervalSince1970, "fav": a.isFavorite])
                } }
                reply(["op": "list", "offset": offset, "total": r.count, "items": items, "fav": favs])
                print("[fotos] lista: \(items.count) de \(r.count)")
            }
        }
        switch PHPhotoLibrary.authorizationStatus(for: .readWrite) {
        case .authorized, .limited: go()
        case .notDetermined:
            PHPhotoLibrary.requestAuthorization(for: .readWrite) { st in
                if st == .authorized || st == .limited { go() } else { self.reply(["op": "list", "err": "permiso"]) }
            }
        default: reply(["op": "list", "err": "permiso"])
        }
    }

    private func asset(_ id: String) -> PHAsset? { PHAsset.fetchAssets(withLocalIdentifiers: [id], options: nil).firstObject }

    private func fetch(_ a: PHAsset, side: CGFloat, done: @escaping (CGImage?) -> Void) {
        let o = PHImageRequestOptions()
        o.deliveryMode = .highQualityFormat; o.isNetworkAccessAllowed = true; o.resizeMode = .fast
        let k = min(1, side / CGFloat(max(a.pixelWidth, a.pixelHeight, 1)))
        let size = CGSize(width: CGFloat(a.pixelWidth) * k, height: CGFloat(a.pixelHeight) * k)
        PHImageManager.default().requestImage(for: a, targetSize: size, contentMode: .aspectFit, options: o) { img, _ in
            done(img?.cgImage(forProposedRect: nil, context: nil, hints: nil))
        }
    }

    private func image(_ id: String, side: CGFloat, kind: UInt8) {
        guard let a = asset(id) else { return }
        fetch(a, side: side) { [self] img in
            guard let img = img, let jpg = Self.encode(img, type: UTType.jpeg, quality: kind == 1 ? 0.75 : 0.9) else { return }
            sendData(packet(kind, id, jpg))
        }
    }

    private func depthOf(_ img: CGImage, id: String) {
        depth(img) { [self] png in
            if let png = png { sendData(packet(3, id, png)) } else { reply(["op": "depth", "pid": id, "err": "ia"]) }
        }
    }

    private func packet(_ kind: UInt8, _ id: String, _ body: Data) -> Data {
        let idd = Data(id.utf8)
        var p = Data([10, kind]); var l = UInt16(idd.count).bigEndian
        p.append(Data(bytes: &l, count: 2)); p.append(idd); p.append(body)
        return p
    }

    static func encode(_ img: CGImage, type: UTType, quality: Double) -> Data? {
        let out = NSMutableData()
        guard let d = CGImageDestinationCreateWithData(out, type.identifier as CFString, 1, nil) else { return nil }
        CGImageDestinationAddImage(d, img, [kCGImageDestinationLossyCompressionQuality as String: quality] as CFDictionary)
        return CGImageDestinationFinalize(d) ? out as Data : nil
    }
}

/// VRmin OS: las notificaciones de la Mac en el visor (como en visionOS). macOS no deja leerlas directamente: se leen
/// los avisos que aparecen en pantalla (con el permiso de Accesibilidad, el mismo del mouse), solo mientras la pantalla
/// de la Mac está en el visor, y se manda el título y el texto.
final class NotifWatch {
    static let shared = NotifWatch()
    var send: (String) -> Void = { _ in }
    private var timer: Timer?
    private var seen = Set<String>()
    private var pending: (token: String, key: String, window: AXUIElement, until: TimeInterval)?

    func set(_ on: Bool) {
        DispatchQueue.main.async { [self] in
            if on, timer == nil, AXIsProcessTrusted() {
                seen = Set(banners().map { $0.key })   // (lo que ya estaba en pantalla no se manda)
                timer = Timer.scheduledTimer(withTimeInterval: 1.0, repeats: true) { [weak self] _ in self?.check() }
                print("[avisos] Las notificaciones de la Mac pasan al visor")
            } else if !on, let t = timer { t.invalidate(); timer = nil; pending = nil }
        }
    }

    private func check() {
        let now = banners()
        if let item = pending, ProcessInfo.processInfo.systemUptime > item.until ||
            !now.contains(where: { $0.key == item.key && CFEqual($0.window, item.window) }) { pending = nil }
        for banner in now where !seen.contains(banner.key) {
            let b = banner.key
            let parts = b.components(separatedBy: "\u{1F}").filter { !$0.isEmpty }
            guard !parts.isEmpty else { continue }
            let token = UUID().uuidString
            pending = (token, b, banner.window, ProcessInfo.processInfo.systemUptime + 20)
            let o: [String: Any] = ["type": "notif", "token": token, "title": parts[0], "body": parts.dropFirst().prefix(2).joined(separator: "\n")]
            if let d = try? JSONSerialization.data(withJSONObject: o), let js = String(data: d, encoding: .utf8) { send(js) }
        }
        seen = Set(now.map { $0.key })
    }

    /// Los avisos que se ven ahora: los textos de cada uno, juntos
    private func banners() -> [(key: String, window: AXUIElement)] {
        guard let app = NSRunningApplication.runningApplications(withBundleIdentifier: "com.apple.notificationcenterui").first else { return [] }
        let el = AXUIElementCreateApplication(app.processIdentifier)
        var wins: CFTypeRef?
        guard AXUIElementCopyAttributeValue(el, kAXWindowsAttribute as CFString, &wins) == .success, let ws = wins as? [AXUIElement] else { return [] }
        var out: [(String, AXUIElement)] = []
        for w in ws {
            var texts: [String] = []
            collect(w, &texts, 0)
            if !texts.isEmpty { out.append((texts.joined(separator: "\u{1F}"), w)) }
        }
        return out
    }

    // Solo el último aviso visible, una vez. Nunca pulsar botones de acciones
    // (aceptar, responder o borrar) ni simular un clic en coordenadas de pantalla.
    func open(_ token: String) {
        guard timer != nil, let item = pending, item.token == token else { return }
        pending = nil
        let current = banners().filter { $0.key == item.key && CFEqual($0.window, item.window) }
        let ok = ProcessInfo.processInfo.systemUptime <= item.until && current.count == 1
            && pressBanner(item.window, item.key, 0)
        if let data = try? JSONSerialization.data(withJSONObject:
            ["type": "notif", "result": ok, "token": token] as [String: Any]),
           let message = String(data: data, encoding: .utf8) { send(message) }
    }

    private func pressBanner(_ element: AXUIElement, _ key: String, _ depth: Int) -> Bool {
        guard depth < 10 else { return false }
        var role: CFTypeRef?
        guard AXUIElementCopyAttributeValue(element, kAXRoleAttribute as CFString, &role) == .success,
              let kind = role as? String, kind == "AXGroup" || kind == "AXWindow" ||
              kind == "AXScrollArea" || kind == "AXList" else { return false }
        var children: CFTypeRef?
        if AXUIElementCopyAttributeValue(element, kAXChildrenAttribute as CFString, &children) == .success,
           let list = children as? [AXUIElement] {
            for child in list.prefix(24) where pressBanner(child, key, depth + 1) { return true }
        }
        guard kind == "AXGroup" else { return false }
        var texts: [String] = []
        collect(element, &texts, 0)
        guard texts.joined(separator: "\u{1F}") == key else { return false }
        return AXUIElementPerformAction(element, kAXPressAction as CFString) == .success
    }

    private func collect(_ e: AXUIElement, _ texts: inout [String], _ depth: Int) {
        if depth > 12 || texts.count > 6 { return }
        var role: CFTypeRef?
        AXUIElementCopyAttributeValue(e, kAXRoleAttribute as CFString, &role)
        if (role as? String) == (kAXStaticTextRole as String) {
            var v: CFTypeRef?
            if AXUIElementCopyAttributeValue(e, kAXValueAttribute as CFString, &v) == .success, let t = v as? String,
               !t.trimmingCharacters(in: .whitespaces).isEmpty { texts.append(t) }
        }
        var kids: CFTypeRef?
        if AXUIElementCopyAttributeValue(e, kAXChildrenAttribute as CFString, &kids) == .success, let ks = kids as? [AXUIElement] {
            for k in ks { collect(k, &texts, depth + 1) }
        }
    }
}

/// VRmin OS: como el portapapeles universal: lo que copiás en la Mac se pega en el visor, y al revés (solo texto)
/// VRmin OS: las notas de la app Notas de la Mac, en la app Notas del visor (para los dos lados). Se leen y se escriben
/// con JavaScript para automatización (la primera vez, macOS pregunta si VRmin Host puede usar Notas). Las notas con
/// candado no se tocan.
final class MacNotes {
    static let shared = MacNotes()
    var send: (String) -> Void = { _ in }
    private let q = DispatchQueue(label: "notas")
    // Reintento de creación al reconectar. Solo identificadores, nunca texto.
    private var creations: [String:String] = [:]

    private static let listJS = """
    function run(argv) {
      const N = Application('Notes');
      const ids = N.notes.id(), txt = N.notes.plaintext(), mod = N.notes.modificationDate(), lock = N.notes.passwordProtected();
      const out = [];
      for (let i = 0; i < ids.length; i++) if (!lock[i]) out.push({id: ids[i], text: txt[i], at: mod[i].getTime()});
      out.sort((a, b) => b.at - a.at);
      return JSON.stringify(out.slice(0, 300));
    }
    """
    private static let saveJS = """
    function run(argv) {
      const N = Application('Notes');
      const esc = s => s.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
      const html = argv[1].split('\\n').map(l => '<div>' + (l.length ? esc(l) : '<br>') + '</div>').join('');
      if (argv[0]) {
        const n = N.notes.byId(argv[0]);
        if (+argv[2] > 0 && n.modificationDate().getTime() !== +argv[2]) return 'conflict';
        n.body = html;
        return JSON.stringify({id:n.id(), at:n.modificationDate().getTime()});
      }
      const n = N.make({new: 'note', withProperties: {body: html}});
      return JSON.stringify({id:n.id(), at:n.modificationDate().getTime()});
    }
    """

    private func osa(_ js: String, _ args: [String]) -> (String?, String) {
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/usr/bin/osascript")
        p.arguments = ["-l", "JavaScript", "-e", js] + args
        let out = Pipe(), err = Pipe()
        p.standardOutput = out; p.standardError = err
        do { try p.run() } catch { return (nil, "\(error)") }
        let o = out.fileHandleForReading.readDataToEndOfFile(), e = err.fileHandleForReading.readDataToEndOfFile()
        p.waitUntilExit()
        let es = String(data: e, encoding: .utf8) ?? ""
        return (p.terminationStatus == 0 ? String(data: o, encoding: .utf8)?.trimmingCharacters(in: .whitespacesAndNewlines) : nil, es)
    }

    private func reply(_ o: [String: Any]) {
        if let d = try? JSONSerialization.data(withJSONObject: o), let js = String(data: d, encoding: .utf8) { send(js) }
    }

    func handle(_ m: InMsg) {
        q.async { [self] in
            if m.msg == "list" {
                let (r, e) = osa(Self.listJS, [])
                guard let r, let d = r.data(using: .utf8), var arr = try? JSONSerialization.jsonObject(with: d) as? [[String:Any]] else {
                    print("[notas] No se pudieron leer: \(e.prefix(200))")
                    reply(["type": "notes", "err": e.contains("-1743") ? "permiso" : "leer"])
                    return
                }
                for i in arr.indices {
                    if let id=arr[i]["id"] as? String, let token=creations[id] { arr[i]["creation"]=token }
                }
                print("[notas] Mac → visor: \(arr.count) notas")
                reply(["type": "notes", "list": arr])
            } else if m.msg == "save", let t = m.text {
                if (m.nid ?? "").isEmpty, let token=m.noteToken, creations.values.contains(token) {
                    reply(["type":"notes","err":"guardar","lid":m.lid ?? "","token":token])
                    return
                }
                let (r, e) = osa(Self.saveJS, [m.nid ?? "", t, String(m.noteBase ?? 0)])
                guard let r, let d = r.data(using: .utf8),
                      var saved = try? JSONSerialization.jsonObject(with: d) as? [String: Any] else {
                    reply(["type":"notes", "err": r == "conflict" ? "conflict" : e.contains("-1743") ? "permiso" : "guardar",
                           "lid":m.lid ?? "", "token":m.noteToken ?? ""])
                    return
                }
                if (m.nid ?? "").isEmpty, let token=m.noteToken, let id=saved["id"] as? String {
                    if creations.count>=300, let first=creations.keys.first {creations.removeValue(forKey:first)}
                    creations[id]=token
                }
                saved["lid"] = m.lid ?? ""
                saved["token"] = m.noteToken ?? ""
                reply(["type":"notes","saved":saved])
            }
        }
    }
}

/// VRmin OS: la app Música del visor maneja la música de la Mac (Spotify o Música): qué suena, pausar, saltar y adelantar.
/// Solo con una de las dos ya abierta: preguntarle algo a una app cerrada la abre (y eso no lo pediste).
final class MacMusic {
    static let shared = MacMusic()
    var send: (String) -> Void = { _ in }
    private let q = DispatchQueue(label: "musica")
    private static let apps = [("Spotify", "com.spotify.client"), ("Music", "com.apple.Music")]

    private static let statusJS = """
    function run(argv) {
      const a = Application(argv[0]);
      const st = a.playerState();
      if (st === 'stopped') return JSON.stringify({state: 'stopped', app: argv[0]});
      const t = a.currentTrack;
      let dur = t.duration(), art = '';
      if (argv[0] === 'Spotify') { dur = dur / 1000; try { art = t.artworkUrl(); } catch (e) {} }
      return JSON.stringify({state: st, app: argv[0], title: t.name(), artist: t.artist(), album: t.album(),
                             pos: a.playerPosition(), dur: dur, art: art});
    }
    """
    private static let cmdJS = """
    function run(argv) {
      const a = Application(argv[0]);
      if (argv[1] === 'playpause') a.playpause();
      else if (argv[1] === 'next') a.nextTrack();
      else if (argv[1] === 'prev') a.previousTrack();
      else if (argv[1] === 'seek') a.playerPosition = parseFloat(argv[2]);
      return 'ok';
    }
    """

    private func osa(_ js: String, _ args: [String]) -> (String?, String) {
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/usr/bin/osascript")
        p.arguments = ["-l", "JavaScript", "-e", js] + args
        let out = Pipe(), err = Pipe()
        p.standardOutput = out; p.standardError = err
        do { try p.run() } catch { return (nil, "\(error)") }
        let o = out.fileHandleForReading.readDataToEndOfFile(), e = err.fileHandleForReading.readDataToEndOfFile()
        p.waitUntilExit()
        return (p.terminationStatus == 0 ? String(data: o, encoding: .utf8)?.trimmingCharacters(in: .whitespacesAndNewlines) : nil,
                String(data: e, encoding: .utf8) ?? "")
    }

    /// La que está abierta (si están las dos, la que está sonando; si ninguna suena, Spotify)
    private func openApps() -> [String] {
        let running = Set(NSWorkspace.shared.runningApplications.compactMap { $0.bundleIdentifier })
        return Self.apps.filter { running.contains($0.1) }.map { $0.0 }
    }

    private func status() -> [String: Any] {
        let open = openApps()
        if open.isEmpty { return ["type": "music", "state": "none"] }
        var first: [String: Any]?
        for name in open {
            let (r, e) = osa(Self.statusJS, [name])
            if r == nil, e.contains("-1743") { return ["type": "music", "state": "permiso", "app": name] }
            guard let r, let d = r.data(using: .utf8), var o = try? JSONSerialization.jsonObject(with: d) as? [String: Any] else { continue }
            o["type"] = "music"
            if (o["state"] as? String) == "playing" { return o }
            if first == nil { first = o }
        }
        return first ?? ["type": "music", "state": "none"]
    }

    private func reply(_ o: [String: Any]) {
        if let d = try? JSONSerialization.data(withJSONObject: o), let js = String(data: d, encoding: .utf8) { send(js) }
    }

    func handle(_ m: InMsg) {
        q.async { [self] in
            if let c = m.msg, c != "status", let app = (m.game.flatMap { $0.isEmpty ? nil : $0 } ?? openApps().first) {
                _ = osa(Self.cmdJS, [app, c, String(m.off ?? 0)])
                print("[música] \(app): \(c)")
            }
            reply(status())
        }
    }
}

final class ClipSync {
    static let shared = ClipSync()
    var send: (String) -> Void = { _ in }
    private var count = NSPasteboard.general.changeCount
    private var timer: Timer?

    func start() {
        DispatchQueue.main.async { [self] in
            guard timer == nil else { return }
            count = NSPasteboard.general.changeCount   // (lo que ya estaba copiado no se manda)
            timer = Timer.scheduledTimer(withTimeInterval: 0.5, repeats: true) { [weak self] _ in self?.check() }
        }
    }

    private func check() {
        let pb = NSPasteboard.general
        guard pb.changeCount != count else { return }
        count = pb.changeCount
        guard let t = pb.string(forType: .string), !t.isEmpty, t.count <= 200_000,
              let d = try? JSONSerialization.data(withJSONObject: ["type": "clip", "text": t]), let js = String(data: d, encoding: .utf8) else { return }
        send(js)
        print("[portapapeles] Mac → visor (\(t.count) letras)")
    }

    /// Lo que copiaste en el visor
    func fromQuest(_ t: String) {
        DispatchQueue.main.async { [self] in
            let pb = NSPasteboard.general
            pb.clearContents()
            pb.setString(t, forType: .string)
            count = pb.changeCount   // (no se le devuelve al visor)
            print("[portapapeles] visor → Mac (\(t.count) letras)")
        }
    }
}

final class Foveator {
    /// Un panel flotante del juego (menú, HUD) tal como lo manda el runtime: su imagen y sus 4 esquinas en cada ojo
    /// (posiciones de recorte: abajo-izq., abajo-der., arriba-izq., arriba-der.). flags: 1 mezcla, 2 premult., 4 dado vuelta, 8 RGBA
    struct GameQuad { let w: Int, h: Int, flags: UInt32, clip: [[SIMD4<Float>]], pixels: UnsafeRawPointer, offset: Int }   // (offset: en la memoria compartida)
    struct QuadVertex { var pos: SIMD4<Float>; var uv: SIMD2<Float>; var pad: SIMD2<Float> }
    /// (siempre: también agranda con MetalFX la imagen del juego dibujada más chica y la ubica si se recortó el campo de visión)
    static let shared: Foveator? = Foveator()
    let dev: MTLDevice, queue: MTLCommandQueue, pipe: MTLRenderPipelineState, directPipe: MTLRenderPipelineState, copyPipe: MTLRenderPipelineState, quadPipe: MTLRenderPipelineState, lut: MTLTexture
    let cache: CVMetalTextureCache
    private var src: MTLTexture?
    init?() {
        guard let d = MTLCreateSystemDefaultDevice(), let q = d.makeCommandQueue() else { return nil }
        dev = d; queue = q
        let code = """
        #include <metal_stdlib>
        using namespace metal;
        struct FO { float4 pos [[position]]; };
        vertex FO fvert(uint vid [[vertex_id]]) {
            float2 p = float2(float((vid << 1) & 2), float(vid & 2));
            FO o; o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0); return o;
        }
        static float lutAt(texture2d<float, access::read> l, float e, uint row, thread float &d) {
            float f = clamp(e, 0.0, 1.0) * 1023.0; uint i = min(uint(f), 1022u); float t = f - float(i);
            float a = l.read(uint2(i, row)).r, b = l.read(uint2(i + 1, row)).r;
            d = (b - a) * 1023.0; return mix(a, b, t);
        }
        // copiar una imagen a una parte de otra (el tamaño lo da el viewport)
        struct FC { float4 pos [[position]]; float2 uv; };
        vertex FC cvert(uint vid [[vertex_id]]) {
            float2 p = float2(float((vid << 1) & 2), float(vid & 2));
            FC o; o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0); o.uv = float2(p.x, 1.0 - p.y); return o;
        }
        fragment float4 fcopy(FC in [[stage_in]], texture2d<float> src [[texture(0)]]) {
            constexpr sampler smp(filter::linear, address::clamp_to_edge);
            return src.sample(smp, in.uv);
        }
        // panel flotante del juego (menú, HUD): 4 esquinas ya proyectadas en el ojo; fl: 1 mezcla, 2 premultiplicado
        struct QV { float4 pos; float2 uv; float2 pad; };
        vertex FC qvert(uint vid [[vertex_id]], constant QV *v [[buffer(0)]]) {
            FC o; o.pos = v[vid].pos; o.uv = v[vid].uv; return o;
        }
        fragment float4 fquad(FC in [[stage_in]], texture2d<float> src [[texture(0)]], constant uint &fl [[buffer(0)]]) {
            constexpr sampler smp(filter::linear, address::clamp_to_edge);
            float4 c = src.sample(smp, in.uv);
            if ((fl & 1u) == 0u) return float4(c.rgb, 1.0);
            if ((fl & 2u) == 0u) c.rgb *= c.a;
            return c;
        }
        // p: ancho y alto codificados de un ojo, ancho y alto de un ojo en la imagen del juego
        fragment float4 ffov(FO in [[stage_in]], texture2d<float> src [[texture(0)]], texture2d<float, access::read> lut [[texture(1)]],
                             constant float4 &p [[buffer(0)]]) {
            float2 g = in.pos.xy;
            uint eye = g.x >= p.x ? 1u : 0u;
            float ex = (g.x - float(eye) * p.x) / p.x, ey = g.y / p.y;
            float dx, dy;
            float sx = lutAt(lut, ex, eye, dx), sy = lutAt(lut, ey, 2u, dy);
            float lod = max(log2(max(1.0, dx * p.z / p.x)), log2(max(1.0, dy * p.w / p.y)));
            constexpr sampler smp(filter::linear, mip_filter::linear, address::clamp_to_edge);
            float hx = 0.5 / p.z;
            float u = (float(eye) + clamp(sx, hx, 1.0 - hx)) * 0.5;
            return src.sample(smp, float2(u, sy), level(lod));
        }
        // lo mismo, leyendo directo la imagen de cada ojo (sin la imagen completa ni sus copias reducidas)
        // r: dónde va cada ojo dentro de su imagen completa (x, y, ancho, alto, en 0..1); lo de afuera es negro
        fragment float4 fdirect(FO in [[stage_in]], texture2d<float> left [[texture(0)]], texture2d<float> right [[texture(1)]],
                                texture2d<float, access::read> lut [[texture(2)]],
                                constant float4 &p [[buffer(0)]], constant float4 *r [[buffer(1)]]) {
            float2 g = in.pos.xy;
            uint eye = g.x >= p.x ? 1u : 0u;
            float ex = (g.x - float(eye) * p.x) / p.x, ey = g.y / p.y;
            float dx, dy;
            float sx = lutAt(lut, ex, eye, dx), sy = lutAt(lut, ey, 2u, dy);
            float4 q = r[eye];
            float2 uv = (float2(sx, sy) - q.xy) / q.zw;
            if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0) return float4(0.0, 0.0, 0.0, 1.0);
            // lo que tapa este punto en la imagen: donde es más de un píxel (el borde), el promedio de cuatro lecturas
            float2 size = eye == 0u ? float2(left.get_width(), left.get_height()) : float2(right.get_width(), right.get_height());
            float2 f = float2(dx / p.x, dy / p.y) / q.zw;
            float2 o = 0.25 * f * saturate(f * size - 1.0);
            constexpr sampler smp(filter::linear, address::clamp_to_edge);
            float4 c = float4(0.0);
            for (int i = 0; i < 4; i++) {
                float2 at = uv + o * float2((i & 1) == 0 ? -1.0 : 1.0, (i & 2) == 0 ? -1.0 : 1.0);
                c += eye == 0u ? left.sample(smp, at, level(0.0)) : right.sample(smp, at, level(0.0));
            }
            return float4(c.rgb * 0.25, 1.0);
        }
        """
        do {
            let lib = try d.makeLibrary(source: code, options: nil)
            let pd = MTLRenderPipelineDescriptor()
            pd.vertexFunction = lib.makeFunction(name: "fvert")
            pd.fragmentFunction = lib.makeFunction(name: "ffov")
            pd.colorAttachments[0].pixelFormat = .bgra8Unorm
            pipe = try d.makeRenderPipelineState(descriptor: pd)
            pd.fragmentFunction = lib.makeFunction(name: "fdirect")
            directPipe = try d.makeRenderPipelineState(descriptor: pd)
            let cd = MTLRenderPipelineDescriptor()
            cd.vertexFunction = lib.makeFunction(name: "cvert")
            cd.fragmentFunction = lib.makeFunction(name: "fcopy")
            cd.colorAttachments[0].pixelFormat = .bgra8Unorm
            copyPipe = try d.makeRenderPipelineState(descriptor: cd)
            // (los paneles flotantes del juego, encima: alfa premultiplicado)
            let qd = MTLRenderPipelineDescriptor()
            qd.vertexFunction = lib.makeFunction(name: "qvert")
            qd.fragmentFunction = lib.makeFunction(name: "fquad")
            qd.colorAttachments[0].pixelFormat = .bgra8Unorm
            qd.colorAttachments[0].isBlendingEnabled = true
            qd.colorAttachments[0].sourceRGBBlendFactor = .one; qd.colorAttachments[0].destinationRGBBlendFactor = .oneMinusSourceAlpha
            qd.colorAttachments[0].sourceAlphaBlendFactor = .one; qd.colorAttachments[0].destinationAlphaBlendFactor = .oneMinusSourceAlpha
            quadPipe = try d.makeRenderPipelineState(descriptor: qd)
        } catch { print("ERROR (foveated encoding): \(error)"); return nil }
        let ld = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .r32Float, width: 1024, height: 3, mipmapped: false)
        ld.usage = .shaderRead
        guard let l = d.makeTexture(descriptor: ld) else { return nil }
        for (row, c) in [FOVEA.cx[0], FOVEA.cx[1], FOVEA.cy].enumerated() {
            // (sin foveated encoding, la tabla no cambia nada: cada punto va a su mismo lugar)
            let v = FOVEA.on ? FOVEA.forward(c) : (0..<1024).map { Float($0) / 1023 }
            v.withUnsafeBytes { l.replace(region: MTLRegionMake2D(0, row, 1024, 1), mipmapLevel: 0, withBytes: $0.baseAddress!, bytesPerRow: 4096) }
        }
        lut = l
        var tc: CVMetalTextureCache?
        CVMetalTextureCacheCreate(nil, nil, d, nil, &tc)
        guard let t = tc else { return nil }
        cache = t
        if FOVEA.on { print("[juego] Foveated encoding: nivel \(FOVEA.level), centro \(FOVEA.size) · se codifica \(W)x\(H) en lugar de \(SW)x\(SH)") }
    }
    /// La imagen completa (se rehace si cambia el tamaño o el formato)
    func source(_ w: Int, _ h: Int, _ fmt: MTLPixelFormat) -> MTLTexture? {
        if let s = src, s.width == w, s.height == h, s.pixelFormat == fmt { return s }
        let td = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: fmt, width: w, height: h, mipmapped: true)
        td.usage = [.shaderRead, .renderTarget]
        td.storageMode = .private   // (solo la usa la GPU: privada es más rápida que compartida)
        src = dev.makeTexture(descriptor: td)
        return src
    }
    /// De la imagen completa a la codificada (en el mismo buffer de comandos)
    func warp(_ cb: MTLCommandBuffer, _ s: MTLTexture, into dst: MTLTexture) {
        if let b = cb.makeBlitCommandEncoder() { b.generateMipmaps(for: s); b.endEncoding() }
        let rp = MTLRenderPassDescriptor()
        rp.colorAttachments[0].texture = dst
        rp.colorAttachments[0].loadAction = .dontCare
        rp.colorAttachments[0].storeAction = .store
        guard let e = cb.makeRenderCommandEncoder(descriptor: rp) else { return }
        e.setRenderPipelineState(pipe)
        e.setFragmentTexture(s, index: 0)
        e.setFragmentTexture(lut, index: 1)
        var p = SIMD4<Float>(Float(W / 2), Float(H), Float(s.width / 2), Float(s.height))
        e.setFragmentBytes(&p, length: 16, index: 0)
        e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
        e.endEncoding()
    }
    /// De la imagen de cada ojo a la codificada, sin pasos intermedios (menos trabajo para la GPU, que es la del juego)
    /// rects: dónde va cada ojo dentro de su imagen completa (0..1)
    private func warpDirect(_ cb: MTLCommandBuffer, _ eyes: [MTLTexture], rects: [SIMD4<Float>], into dst: MTLTexture) {
        let rp = MTLRenderPassDescriptor()
        rp.colorAttachments[0].texture = dst
        rp.colorAttachments[0].loadAction = .dontCare
        rp.colorAttachments[0].storeAction = .store
        guard let e = cb.makeRenderCommandEncoder(descriptor: rp) else { return }
        e.setRenderPipelineState(directPipe)
        e.setFragmentTexture(eyes[0], index: 0)
        e.setFragmentTexture(eyes[1], index: 1)
        e.setFragmentTexture(lut, index: 2)
        var p = SIMD4<Float>(Float(W / 2), Float(H), Float(EYE), Float(SH)), r = rects
        e.setFragmentBytes(&p, length: 16, index: 0)
        e.setFragmentBytes(&r, length: 32, index: 1)
        e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
        e.endEncoding()
    }
    // Cada ojo del juego, tal como llega, y (si hay que agrandarlo) lo que sale de MetalFX
    private var eyeIn: [MTLTexture?] = [nil, nil], eyeUp: [MTLTexture?] = [nil, nil]
    private var scalers: [String: MTLFXSpatialScaler] = [:]
    private var loggedUp = ""
    private func tex(_ w: Int, _ h: Int, _ fmt: MTLPixelFormat, _ usage: MTLTextureUsage, _ mode: MTLStorageMode, reuse: MTLTexture?) -> MTLTexture? {
        if let t = reuse, t.width == w, t.height == h, t.pixelFormat == fmt, t.storageMode == mode { return t }
        let td = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: fmt, width: w, height: h, mipmapped: false)
        td.usage = usage; td.storageMode = mode
        return dev.makeTexture(descriptor: td)
    }
    private func scaler(_ iw: Int, _ ih: Int, _ ow: Int, _ oh: Int, _ fmt: MTLPixelFormat) -> MTLFXSpatialScaler? {
        let k = "\(iw)x\(ih)>\(ow)x\(oh)/\(fmt.rawValue)"
        if let s = scalers[k] { return s }
        let d = MTLFXSpatialScalerDescriptor()
        d.inputWidth = iw; d.inputHeight = ih; d.outputWidth = ow; d.outputHeight = oh
        d.colorTextureFormat = fmt; d.outputTextureFormat = fmt
        d.colorProcessingMode = .perceptual
        guard MTLFXSpatialScalerDescriptor.supportsDevice(dev), let s = d.makeSpatialScaler(device: dev) else { return nil }
        if scalers.count > 6 { scalers.removeAll() }
        scalers[k] = s
        return s
    }

    /// Cuadro del juego (en memoria): lo sube a la GPU; si el juego lo dibujó más chico (escala de render) lo agranda con
    /// MetalFX; si se recortó el campo de visión lo ubica en su lugar (con el borde negro); y le achica el borde
    /// (foveated encoding, si está activado). Lo deja en pb, listo para codificar.
    /// rects: dónde va cada ojo dentro de la imagen completa de un ojo (x, y, ancho, alto, en 0..1)
    /// quads: paneles flotantes del juego (menú, HUD) que se dibujan encima, ya a la resolución del visor
    /// gpu: la memoria compartida vista por la GPU y dónde empieza el cuadro: la imagen se copia en la GPU directo desde
    /// ahí (sin pasar por el procesador: menos espera). Sin ella, se copia con el procesador.
    func warpPixels(_ ptr: UnsafeRawPointer, ew: Int, eh: Int, isRGBA: Bool, rects: [SIMD4<Float>], into pb: CVPixelBuffer,
                    quads: [GameQuad] = [], gpu: (MTLBuffer, Int)? = nil) -> Bool {
        let fmt: MTLPixelFormat = isRGBA ? .rgba8Unorm : .bgra8Unorm
        let mode: MTLStorageMode = gpu != nil ? .private : .shared
        var qt: [(MTLTexture, GameQuad)] = []
        for (i, q) in quads.enumerated() where i < 8 {
            let qf: MTLPixelFormat = q.flags & 8 != 0 ? .rgba8Unorm : .bgra8Unorm
            guard let tx = tex(q.w, q.h, qf, [.shaderRead], mode, reuse: quadTex[i]) else { continue }
            quadTex[i] = tx
            if gpu == nil { tx.replace(region: MTLRegionMake2D(0, 0, q.w, q.h), mipmapLevel: 0, withBytes: q.pixels, bytesPerRow: q.w * 4) }
            qt.append((tx, q))
        }
        return warpCore(ew: ew, eh: eh, store: fmt, view: fmt, inMode: mode, rects: rects, into: pb, quads: qt) { cb, e, inT in
            guard let g = gpu else {
                inT.replace(region: MTLRegionMake2D(0, 0, ew, eh), mipmapLevel: 0, withBytes: ptr + e * ew * 4, bytesPerRow: ew * 2 * 4)
                return
            }
            let (buf, off) = g
            guard let b = cb.makeBlitCommandEncoder() else { return }
            b.copy(from: buf, sourceOffset: off + e * ew * 4, sourceBytesPerRow: ew * 2 * 4, sourceBytesPerImage: ew * 2 * 4 * eh,
                   sourceSize: MTLSize(width: ew, height: eh, depth: 1), to: inT, destinationSlice: 0, destinationLevel: 0,
                   destinationOrigin: MTLOrigin(x: 0, y: 0, z: 0))
            if e == 0 {   // (los paneles, una vez)
                for (tx, q) in qt {
                    b.copy(from: buf, sourceOffset: q.offset, sourceBytesPerRow: q.w * 4, sourceBytesPerImage: q.w * 4 * q.h,
                           sourceSize: MTLSize(width: q.w, height: q.h, depth: 1), to: tx, destinationSlice: 0, destinationLevel: 0,
                           destinationOrigin: MTLOrigin(x: 0, y: 0, z: 0))
                }
            }
            b.endEncoding()
        }
    }
    private var quadTex: [MTLTexture?] = Array(repeating: nil, count: 8)
    /// Lo mismo, con el cuadro ya en la GPU (copia directa: una textura compartida con el juego, los dos ojos lado a lado)
    /// onSourceRead: se llama cuando la GPU terminó de copiar src (el juego ya puede volver a usar su textura)
    func warpTexture(_ src: MTLTexture, ew: Int, eh: Int, rects: [SIMD4<Float>], into pb: CVPixelBuffer, quads: [GameQuad] = [], onSourceRead: (() -> Void)? = nil) -> Bool {
        // (se lee como colores sin convertir, igual que los píxeles por memoria)
        let view: MTLPixelFormat = src.pixelFormat == .rgba8Unorm_srgb ? .rgba8Unorm : src.pixelFormat == .bgra8Unorm_srgb ? .bgra8Unorm : src.pixelFormat
        var qt: [(MTLTexture, GameQuad)] = []   // (paneles flotantes: los sube el procesador, son chicos)
        for (i, q) in quads.enumerated() where i < 8 {
            let qf: MTLPixelFormat = q.flags & 8 != 0 ? .rgba8Unorm : .bgra8Unorm
            guard let tx = tex(q.w, q.h, qf, [.shaderRead], .shared, reuse: quadTex[i]) else { continue }
            quadTex[i] = tx
            tx.replace(region: MTLRegionMake2D(0, 0, q.w, q.h), mipmapLevel: 0, withBytes: q.pixels, bytesPerRow: q.w * 4)
            qt.append((tx, q))
        }
        return warpCore(ew: ew, eh: eh, store: src.pixelFormat, view: view, inMode: .private, rects: rects, into: pb, quads: qt, onFilled: onSourceRead) { cb, e, inT in
            guard let b = cb.makeBlitCommandEncoder() else { return }
            b.copy(from: src, sourceSlice: 0, sourceLevel: 0, sourceOrigin: MTLOrigin(x: e * ew, y: 0, z: 0), sourceSize: MTLSize(width: ew, height: eh, depth: 1),
                   to: inT, destinationSlice: 0, destinationLevel: 0, destinationOrigin: MTLOrigin(x: 0, y: 0, z: 0))
            b.endEncoding()
        }
    }
    private var eyeView: [MTLTexture?] = [nil, nil]
    /// store: formato de la imagen de cada ojo · view: cómo se lee (sin pasar de sRGB a lineal) · fill: la llena (en cb)
    /// inMode: memoria de la imagen de cada ojo (compartida si la llena la CPU; privada si la llena la GPU)
    private func warpCore(ew: Int, eh: Int, store: MTLPixelFormat, view: MTLPixelFormat, inMode: MTLStorageMode, rects: [SIMD4<Float>], into pb: CVPixelBuffer,
                          quads: [(MTLTexture, GameQuad)] = [], onFilled: (() -> Void)? = nil, fill: (MTLCommandBuffer, Int, MTLTexture) -> Void) -> Bool {
        let fmt = view
        var cvt: CVMetalTexture?
        let cr = CVMetalTextureCacheCreateTextureFromImage(nil, cache, pb, nil, .bgra8Unorm, W, H, 0, &cvt)
        guard let c = cvt, let dst = CVMetalTextureGetTexture(c) else { fail("la imagen a codificar no se pudo usar en la GPU (\(cr))"); return false }
        // (la copia de cada ojo va en su propio buffer de comandos: al terminar, la imagen del juego queda libre
        // antes de que termine el resto)
        guard let cbFill = queue.makeCommandBuffer(), let cb = queue.makeCommandBuffer() else { fail("sin buffer de comandos"); return false }
        var draw: [(MTLTexture, MTLViewport)] = []
        var placed: [SIMD4<Float>] = []   // (lo mismo que los viewports, en 0..1 de la imagen de cada ojo)
        for e in 0..<2 {
            let r = rects[e]
            let tx = Int((r.x * Float(EYE)).rounded()), ty = Int((r.y * Float(SH)).rounded())
            let tw = max(16, Int((r.z * Float(EYE)).rounded())), th = max(16, Int((r.w * Float(SH)).rounded()))
            // Algunos juegos cambian de resolución a cada rato (Half-Life: Alyx): con MetalFX la imagen de entrada queda del
            // tamaño más grande que se vio y se usa solo la parte que trae cada cuadro, así no hay que rehacer nada
            let enlarge = (tw > ew + 8 || th > eh + 8) && MTLFXSpatialScalerDescriptor.supportsDevice(dev)
            var iw = ew, ih = eh
            if enlarge, let t = eyeIn[e], t.width <= max(tw, ew), t.height <= max(th, eh) { iw = max(ew, t.width); ih = max(eh, t.height) }
            guard let inStore = tex(iw, ih, store, store == view ? [.shaderRead] : [.shaderRead, .pixelFormatView], inMode, reuse: eyeIn[e]) else { fail("no se pudo crear la imagen del ojo"); return false }
            eyeIn[e] = inStore
            fill(cbFill, e, inStore)
            if store != view && (eyeView[e] == nil || eyeView[e]?.parent !== inStore) { eyeView[e] = inStore.makeTextureView(pixelFormat: view) }
            guard let inT = store == view ? inStore : eyeView[e] else { fail("no se pudo leer la imagen del ojo"); return false }
            var use: MTLTexture = inT
            // Más chico de lo que va en pantalla: MetalFX lo agranda (mejor que estirarlo)
            if enlarge, let sc = scaler(iw, ih, tw, th, fmt),
               let up = tex(tw, th, fmt, sc.outputTextureUsage.union([.shaderRead, .renderTarget]), .private, reuse: eyeUp[e]) {
                eyeUp[e] = up
                sc.colorTexture = inT
                sc.outputTexture = up
                sc.inputContentWidth = ew; sc.inputContentHeight = eh
                sc.encode(commandBuffer: cb)
                use = up
                let msg = "\(tw)x\(th)"   // (una vez: el tamaño de entrada puede cambiar en cada cuadro)
                if msg != loggedUp { loggedUp = msg; print("[juego] Escala de render: el juego dibuja \(ew)x\(eh) por ojo y MetalFX lo agranda a \(tw)x\(th)") }
            }
            placed.append(SIMD4<Float>(Float(tx) / Float(EYE), Float(ty) / Float(SH), Float(tw) / Float(EYE), Float(th) / Float(SH)))
            draw.append((use, MTLViewport(originX: Double(e * EYE + tx), originY: Double(ty), width: Double(tw), height: Double(th), znear: 0, zfar: 1)))
        }
        if let onFilled { cbFill.addCompletedHandler { _ in onFilled() } }
        cbFill.commit()   // (antes que cb: la GPU los hace en ese orden)
        if quads.isEmpty {
            warpDirect(cb, draw.map { $0.0 }, rects: placed, into: dst)
        } else {
            guard let full = source(SW, SH, .bgra8Unorm) else { fail("no se pudo crear la imagen completa"); return false }
            // La imagen completa de los dos ojos (negro donde el campo de visión se recortó)
            let rp = MTLRenderPassDescriptor()
            rp.colorAttachments[0].texture = full
            rp.colorAttachments[0].loadAction = .clear
            rp.colorAttachments[0].clearColor = MTLClearColor(red: 0, green: 0, blue: 0, alpha: 1)
            rp.colorAttachments[0].storeAction = .store
            if let enc = cb.makeRenderCommandEncoder(descriptor: rp) {
                enc.setRenderPipelineState(copyPipe)
                for (t, vp) in draw {
                    enc.setViewport(vp)
                    enc.setFragmentTexture(t, index: 0)
                    enc.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
                }
                // los paneles flotantes, proyectados en cada ojo (en su rectángulo)
                enc.setRenderPipelineState(quadPipe)
                for (e, (_, vp)) in draw.enumerated() {
                    enc.setViewport(vp)
                    for (tx, q) in quads {
                        let c = q.clip[e]
                        guard c.allSatisfy({ $0.w > 1e-3 }) else { continue }   // (alguna esquina detrás del ojo)
                        let v0: Float = q.flags & 4 != 0 ? 0 : 1, v1: Float = 1 - v0
                        var vs: [QuadVertex] = [QuadVertex(pos: c[0], uv: SIMD2(0, v0), pad: .zero), QuadVertex(pos: c[1], uv: SIMD2(1, v0), pad: .zero),
                                                QuadVertex(pos: c[2], uv: SIMD2(0, v1), pad: .zero), QuadVertex(pos: c[3], uv: SIMD2(1, v1), pad: .zero)]
                        var fl = q.flags
                        enc.setVertexBytes(&vs, length: MemoryLayout<QuadVertex>.stride * 4, index: 0)
                        enc.setFragmentBytes(&fl, length: 4, index: 0)
                        enc.setFragmentTexture(tx, index: 0)
                        enc.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4)
                    }
                }
                enc.endEncoding()
            }
            warp(cb, full, into: dst)
        }
        cb.commit()
        cb.waitUntilCompleted()
        withExtendedLifetime(c) { }
        lastGpuMs = cb.gpuEndTime > cb.gpuStartTime ? (cb.gpuEndTime - min(cb.gpuStartTime, cbFill.gpuStartTime > 0 ? cbFill.gpuStartTime : cb.gpuStartTime)) * 1000 : 0
        if cb.status == .error { fail("la GPU dio un error: \(cb.error.map { "\($0)" } ?? "?")"); return false }
        okFrames += 1
        if okFrames == 1 { print("[juego] Imagen del juego en la GPU: \(ew)x\(eh) por ojo → \(W)x\(H) para el visor") }
        return true
    }
    private var okFrames = 0, failCount = 0, lastFail = ""
    /// Lo que la GPU tardó en armar el último cuadro (ms)
    private(set) var lastGpuMs = 0.0
    private func fail(_ why: String) {
        failCount += 1
        if why != lastFail || failCount % 300 == 1 { lastFail = why; print("[juego] ERROR armando la imagen del juego: \(why) (\(failCount) veces)") }
    }
}
/// Libera una sola vez un lugar de la memoria compartida (lo puede pedir la GPU al terminar de copiar, o el hilo que
/// recibe el cuadro)
final class SlotRelease {
    private let state: UnsafeMutablePointer<Int32>, lock = NSLock()
    private var done = false
    init(_ state: UnsafeMutablePointer<Int32>) { self.state = state }
    func fire() {
        lock.lock(); defer { lock.unlock() }
        if done { return }
        done = true
        OSMemoryBarrier()
        state.pointee = 0
    }
}
/// Copia directa: abre las texturas que el juego comparte (DXMT las registra en el sistema con un nombre)
enum GpuShare {
    private typealias LookUp = @convention(c) (mach_port_t, UnsafePointer<CChar>, UnsafeMutablePointer<mach_port_t>) -> kern_return_t
    private typealias AllocFn = @convention(c) (AnyClass, Selector) -> UnsafeMutableRawPointer?
    private typealias InitFn = @convention(c) (UnsafeMutableRawPointer, Selector, mach_port_t) -> UnsafeMutableRawPointer?
    static func open(_ name: String, device: MTLDevice) -> MTLTexture? {
        guard let sym = dlsym(UnsafeMutableRawPointer(bitPattern: -2), "bootstrap_look_up") else { print("[juego] Copia directa: no está bootstrap_look_up"); return nil }
        var bp: mach_port_t = 0
        guard task_get_special_port(mach_task_self_, TASK_BOOTSTRAP_PORT, &bp) == KERN_SUCCESS else { return nil }
        var port: mach_port_t = 0
        let kr = name.withCString { unsafeBitCast(sym, to: LookUp.self)(bp, $0, &port) }
        guard kr == KERN_SUCCESS, port != 0 else { print("[juego] Copia directa: no encontré «\(name)» (\(kr))"); return nil }
        guard let cls = NSClassFromString("MTLSharedTextureHandle"),
              let am = class_getClassMethod(cls, NSSelectorFromString("alloc")),
              let im = class_getInstanceMethod(cls, NSSelectorFromString("initWithMachPort:")) else { print("[juego] Copia directa: esta versión de macOS no permite abrir la textura"); return nil }
        guard let raw = unsafeBitCast(method_getImplementation(am), to: AllocFn.self)(cls, NSSelectorFromString("alloc")),
              let h = unsafeBitCast(method_getImplementation(im), to: InitFn.self)(raw, NSSelectorFromString("initWithMachPort:"), port) else { return nil }
        let handle = Unmanaged<MTLSharedTextureHandle>.fromOpaque(h).takeRetainedValue()
        return device.makeSharedTexture(handle: handle)
    }
}
let FPS = Int(env["VR_FPS"] ?? "") ?? 72
let BITRATE = (Int(env["VR_MBPS"] ?? "") ?? 25) * 1_000_000
/// Códec del video de los juegos: HEVC (H.265, por defecto) o H.264 (VR_CODEC=h264). Si la Mac no puede HEVC, se usa H.264.
var CODEC_HEVC = (env["VR_CODEC"] ?? "hevc") != "h264"
/// Los ajustes generales de los juegos (los de «Todos los juegos»). Los que corren ahora (VR_EYE…) pueden ser los de un juego.
let GEN_EYE = Int(env["VR_GEN_EYE"] ?? "") ?? Int(env["VR_EYE"] ?? "") ?? 1024
let GEN_FPS = Int(env["VR_GEN_FPS"] ?? "") ?? Int(env["VR_FPS"] ?? "") ?? 72
let GEN_MBPS = Int(env["VR_GEN_MBPS"] ?? "") ?? Int(env["VR_MBPS"] ?? "") ?? 25
let GEN_FOV = env["VR_GEN_FOV"] ?? env["VR_FOV"] ?? "0"
let EXTRA_CUBES = Int(env["VR_CUBES"] ?? "") ?? 0    // carga extra para la GPU (pruebas)
// Escritorio y ventanas (se cambian en vivo desde Ajustes en el Quest)
var DESK_MAX_W = 2560, DESK_FPS = 60, DESK_MBPS = 20
var DESK_AUDIO = 0   // sonido de la Mac fuera de los juegos: 0 solo en la Mac, 1 solo en el visor, 2 en los dos
let SERVER_PORT = UInt16(env["RENDER_PORT"] ?? "") ?? 9000
let GAME_PORT = UInt16(env["GAME_PORT"] ?? "") ?? 9002


// MARK: - Estado compartido
struct EyeView { var proj: simd_float4x4; var view: simd_float4x4 }
struct Pose { var id: UInt32; var eyes: [EyeView] }

// Like Obelisk FX's adaptive streaming, but the TLS link exposes queue depth,
// not UDP loss. Count persistent backlog, never a single large key frame.
struct GameRate {
    let ceiling: Int
    private(set) var target: Int
    private var since: UInt64?
    private var previous: UInt64?
    private var busy = 0, samples = 0, clean = 0
    init(_ ceiling: Int) { self.ceiling = ceiling; target = ceiling }

    static func congested(_ bytes: Int, _ target: Int) -> Bool { bytes > max(64000, target / 100) }

    mutating func sample(bytes: Int, now: UInt64) {
        if let last = previous, now &- last > 2_000_000_000 { self = GameRate(ceiling) }
        previous = now
        if since == nil { since = now }
        samples += 1
        // At least 80 ms of traffic at the current rate, with a floor for small streams.
        if Self.congested(bytes, target) { busy += 1 }
        guard let start = since, now &- start >= 500_000_000 else { return }
        defer { since = now; samples = 0; busy = 0 }
        guard samples >= 5 else { clean = 0; return }
        if busy * 3 >= samples {
            target = max(min(ceiling, max(4_000_000, ceiling / 3)), target * 4 / 5)
            clean = 0
        } else if busy * 10 <= samples {
            clean += 1
            if clean >= 4 {
                target = min(ceiling, target + max(500_000, ceiling / 12))
                clean = 0
            }
        } else { clean = 0 }
    }
}

// One stable sample per second for the existing HUD. Backlog is bytes still
// waiting for the Mac sender, not round-trip latency or packet loss.
struct GameBacklog {
    private var start: UInt64?
    private var previous: UInt64?
    private var busy = 0, samples = 0, peak = 0, skipped = 0
    private var report = [String: Int]()
    mutating func add(bytes: Int, target: Int, now: UInt64, discarded: Bool) {
        if let previous, now &- previous > 2_000_000_000 { self = GameBacklog() }
        previous = now
        if start == nil { start = now }
        samples += 1
        peak = max(peak, bytes)
        if GameRate.congested(bytes, target) { busy += 1 }
        if discarded { skipped += 1 }
        guard let start, now &- start >= 1_000_000_000 else { return }
        report = ["targetKbps": target / 1000, "queueKiB": peak / 1024,
                  "networkSkips": skipped, "networkBusy": samples >= 5 && busy * 3 >= samples ? 1 : 0]
        self.start = now
        samples = 0; busy = 0; skipped = 0; peak = 0
    }
    func snapshot(_ now: UInt64) -> [String: Int] {
        guard let previous, now &- previous <= 2_000_000_000 else { return [:] }
        return report
    }
}

final class Shared {
    private let lock = NSLock()
    private var _gameRate = BITRATE
    var gameRate: Int {
        get { lock.lock(); defer { lock.unlock() }; return _gameRate }
        set { lock.lock(); _gameRate = newValue; lock.unlock() }
    }
    private var _pose: Pose?
    private var _forceKey = true
    private var _inFlight = 0

    var pose: Pose? { lock.lock(); defer { lock.unlock() }; return _pose }
    func setPose(_ p: Pose) { lock.lock(); _pose = p; lock.unlock() }
    func requestKey() { lock.lock(); _forceKey = true; lock.unlock() }
    func takeKey() -> Bool { lock.lock(); defer { lock.unlock() }; let k = _forceKey; _forceKey = false; return k }
    func beginFrame() -> Bool {
        lock.lock(); defer { lock.unlock() }
        if _inFlight >= 2 { return false }
        _inFlight += 1
        return true
    }
    func endFrame() { lock.lock(); _inFlight = max(0, _inFlight - 1); lock.unlock() }
    var inFlightCount: Int { lock.lock(); defer { lock.unlock() }; return _inFlight }

    private var _frameNo: Int64 = 0
    func nextFrameNo() -> Int64 { lock.lock(); defer { lock.unlock() }; _frameNo += 1; return _frameNo }

    private var _xr: [Float] = []
    var xr: [Float] { lock.lock(); defer { lock.unlock() }; return _xr }
    func setXR(_ a: [Float]) { lock.lock(); _xr = a; lock.unlock() }

    private var _lastGameFrame: UInt64 = 0
    func markGameFrame() { lock.lock(); _lastGameFrame = DispatchTime.now().uptimeNanoseconds; lock.unlock() }
    /// true si el juego mandó un cuadro en el último medio segundo
    var gameActive: Bool {
        lock.lock(); defer { lock.unlock() }
        return _lastGameFrame != 0 && DispatchTime.now().uptimeNanoseconds - _lastGameFrame < 500_000_000
    }
}

func mat4(_ a: [Float]) -> simd_float4x4? {
    guard a.count == 16 else { return nil }
    return simd_float4x4(columns: (
        SIMD4<Float>(a[0], a[1], a[2], a[3]),
        SIMD4<Float>(a[4], a[5], a[6], a[7]),
        SIMD4<Float>(a[8], a[9], a[10], a[11]),
        SIMD4<Float>(a[12], a[13], a[14], a[15])))
}

func trs(_ x: Float, _ y: Float, _ z: Float, _ sx: Float, _ sy: Float, _ sz: Float) -> simd_float4x4 {
    simd_float4x4(columns: (
        SIMD4<Float>(sx, 0, 0, 0), SIMD4<Float>(0, sy, 0, 0),
        SIMD4<Float>(0, 0, sz, 0), SIMD4<Float>(x, y, z, 1)))
}

func rotY(_ a: Float) -> simd_float4x4 {
    let c = cos(a), s = sin(a)
    return simd_float4x4(columns: (
        SIMD4<Float>(c, 0, -s, 0), SIMD4<Float>(0, 1, 0, 0),
        SIMD4<Float>(s, 0, c, 0), SIMD4<Float>(0, 0, 0, 1)))
}

func rotX(_ a: Float) -> simd_float4x4 {
    let c = cos(a), s = sin(a)
    return simd_float4x4(columns: (
        SIMD4<Float>(1, 0, 0, 0), SIMD4<Float>(0, c, s, 0),
        SIMD4<Float>(0, -s, c, 0), SIMD4<Float>(0, 0, 0, 1)))
}

// WebXR usa profundidad de -1 a 1 (OpenGL); Metal usa 0 a 1.
let zFix = simd_float4x4(columns: (
    SIMD4<Float>(1, 0, 0, 0), SIMD4<Float>(0, 1, 0, 0),
    SIMD4<Float>(0, 0, 0.5, 0), SIMD4<Float>(0, 0, 0.5, 1)))

// MARK: - Conexión con server.py (TCP local)
final class Link {
    private var fd: Int32 = -1
    private let wlock = NSLock()

    var isConnected: Bool { fd >= 0 }

    func open(port: UInt16) -> Bool {
        let s = socket(AF_INET, SOCK_STREAM, 0)
        if s < 0 { return false }
        var addr = sockaddr_in()
        addr.sin_len = UInt8(MemoryLayout<sockaddr_in>.size)
        addr.sin_family = sa_family_t(AF_INET)
        addr.sin_port = port.bigEndian
        addr.sin_addr.s_addr = inet_addr("127.0.0.1")
        let r = withUnsafePointer(to: &addr) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                Darwin.connect(s, $0, socklen_t(MemoryLayout<sockaddr_in>.size))
            }
        }
        if r != 0 { Darwin.close(s); return false }
        var one: Int32 = 1
        setsockopt(s, Int32(IPPROTO_TCP), TCP_NODELAY, &one, socklen_t(MemoryLayout<Int32>.size))
        wlock.lock(); fd = s; wlock.unlock()
        return true
    }

    /// También se manda a la app nativa del Quest (si está conectada)
    static var mirror: ((Data) -> Void)?

    func send(_ payload: Data) {
        Link.mirror?(payload)
        wlock.lock(); defer { wlock.unlock() }
        guard fd >= 0 else { return }
        var len = UInt32(payload.count).bigEndian
        var buf = Data(bytes: &len, count: 4)
        buf.append(payload)
        buf.withUnsafeBytes { (raw: UnsafeRawBufferPointer) in
            var off = 0
            while off < raw.count {
                let n = Darwin.write(fd, raw.baseAddress! + off, raw.count - off)
                if n <= 0 { break }
                off += n
            }
        }
    }

    /// Lee líneas (JSON) hasta que se corta la conexión.
    func readLines(_ onLine: (Data) -> Void) {
        var pending = Data()
        var chunk = [UInt8](repeating: 0, count: 65536)
        while true {
            let n = chunk.withUnsafeMutableBytes { Darwin.read(fd, $0.baseAddress!, $0.count) }
            if n <= 0 { break }
            pending.append(contentsOf: chunk[0..<n])
            while let i = pending.firstIndex(of: 0x0A) {
                let line = pending.subdata(in: pending.startIndex..<i)
                pending.removeSubrange(pending.startIndex...i)
                if !line.isEmpty { onLine(line) }
            }
        }
        wlock.lock(); Darwin.close(fd); fd = -1; wlock.unlock()
    }
}

// MARK: - Codificador H.264 por hardware
final class Encoder {
    // Las entregas de Metal y la recuperación de VideoToolbox llegan por colas distintas.
    private let sessionLock = NSLock()
    private var session: VTCompressionSession!
    private var appliedRate = BITRATE
    private var nextRateCheck: UInt64 = 0
    private let link: Link
    private let shared: Shared

    init?(link: Link, shared: Shared) {
        self.link = link
        self.shared = shared
        if !makeSession(lowLatency: true) { print("ERROR: no se pudo crear el codificador de video"); return nil }
    }

    /// Si el codificador descarta todos los cuadros (le pasa a algunos tamaños en el modo de baja latencia), se arma de
    /// nuevo sin ese modo. Cuenta lo que sale para el registro.
    private let statLock = NSLock()
    private var outs = 0, drops = 0, errs = 0, inARow = 0, rebuilt = 0, statAt = DispatchTime.now().uptimeNanoseconds
    private func note(ok: Bool, dropped: Bool) {
        statLock.lock()
        if ok { outs += 1; inARow = 0 } else { if dropped { drops += 1 } else { errs += 1 }; inARow += 1 }
        let bad = inARow >= 20 && rebuilt < 2
        let now = DispatchTime.now().uptimeNanoseconds
        let report = now - statAt > 5_000_000_000 && (drops + errs > 0)
        let o = outs, d = drops, e = errs
        if report { statAt = now; outs = 0; drops = 0; errs = 0 }
        if bad { inARow = 0; rebuilt += 1 }
        let r = rebuilt
        statLock.unlock()
        if report { print("[mac] Codificador \(W)x\(H): \(o) cuadros codificados, \(d) descartados, \(e) con error (últimos 5 s)") }
        if bad {
            print("[mac] ERROR: el codificador descartó 20 cuadros seguidos a \(W)x\(H). Lo armo de nuevo\(r == 1 ? " sin el modo de baja latencia" : "")…")
            DispatchQueue.global().async { [self] in
                sessionLock.lock()
                defer { sessionLock.unlock() }
                if let s = session { VTCompressionSessionInvalidate(s) }
                session = nil
                _ = makeSession(lowLatency: false)
                shared.requestKey()
            }
        }
    }

    @discardableResult
    private func makeSession(lowLatency ll: Bool) -> Bool {
        let lowLatency = [kVTVideoEncoderSpecification_EnableLowLatencyRateControl as String: true] as CFDictionary
        // HEVC primero (si se eligió); si la Mac no puede, H.264. Si VideoToolbox elige la CPU (pasa con imágenes
        // muy grandes: en H.264, más de 4096 de ancho), primero se prueba el otro códec por hardware; la CPU, al final
        var cpu: (VTCompressionSession, Bool, Bool)? = nil
        search: for hevc in (CODEC_HEVC ? [true, false] : [false, true]) {
            for spec in (ll ? [lowLatency, nil] : [nil]) as [CFDictionary?] {
                var s: VTCompressionSession?
                let st = VTCompressionSessionCreate(
                    allocator: nil, width: Int32(W), height: Int32(H),
                    codecType: hevc ? kCMVideoCodecType_HEVC : kCMVideoCodecType_H264, encoderSpecification: spec,
                    imageBufferAttributes: nil, compressedDataAllocator: nil,
                    outputCallback: nil, refcon: nil, compressionSessionOut: &s)
                guard st == noErr, let s = s else { continue }
                var v: Unmanaged<CFTypeRef>?
                let hw = VTSessionCopyProperty(s, key: kVTCompressionPropertyKey_UsingHardwareAcceleratedVideoEncoder,
                                               allocator: nil, valueOut: &v) == noErr ? (v?.takeRetainedValue() as? Bool) : nil
                if hw == false {   // (sin dato, como en el modo baja latencia: es el de hardware)
                    if cpu == nil { cpu = (s, hevc, spec != nil) } else { VTCompressionSessionInvalidate(s) }
                    continue
                }
                if !CODEC_HEVC && hevc { print("Codificador: H.264 no puede por hardware a \(W)x\(H); uso HEVC") }
                session = s
                CODEC_HEVC = hevc
                print("Codificador: \(hevc ? "HEVC" : "H.264") por hardware" + (spec != nil ? ", modo baja latencia" : " (sin modo baja latencia)"))
                break search
            }
        }
        if let (s, hevc, lowLat) = cpu {
            if session == nil {
                session = s
                CODEC_HEVC = hevc
                print("Codificador: \(hevc ? "HEVC" : "H.264") por CPU a \(W)x\(H), más lento: bajá la calidad" + (lowLat ? ", modo baja latencia" : ""))
            } else { VTCompressionSessionInvalidate(s) }
        }
        if session == nil { return false }

        set(kVTCompressionPropertyKey_RealTime, kCFBooleanTrue)
        if CODEC_HEVC {
            set(kVTCompressionPropertyKey_ProfileLevel, kVTProfileLevel_HEVC_Main_AutoLevel, quiet: true)
        } else if !set(kVTCompressionPropertyKey_ProfileLevel, kVTProfileLevel_H264_ConstrainedHigh_AutoLevel, quiet: true) {
            set(kVTCompressionPropertyKey_ProfileLevel, kVTProfileLevel_H264_High_AutoLevel, quiet: true)
        }
        set(kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse)
        // Menos espera por cuadro: velocidad antes que calidad (la calidad la da la tasa de bits) y sin modo de ahorro
        set(kVTCompressionPropertyKey_PrioritizeEncodingSpeedOverQuality, kCFBooleanTrue, quiet: true)
        set(kVTCompressionPropertyKey_MaximizePowerEfficiency, kCFBooleanFalse, quiet: true)
        appliedRate = shared.gameRate
        set(kVTCompressionPropertyKey_AverageBitRate, NSNumber(value: appliedRate))
        set(kVTCompressionPropertyKey_ExpectedFrameRate, NSNumber(value: FPS))
        set(kVTCompressionPropertyKey_MaxKeyFrameInterval, NSNumber(value: FPS * 2))
        VTCompressionSessionPrepareToEncodeFrames(session)
        return true
    }

    @discardableResult
    private func set(_ key: CFString, _ value: CFTypeRef, quiet: Bool = false) -> Bool {
        let r = VTSessionSetProperty(session, key: key, value: value)
        if r != noErr && !quiet { print("Aviso: el codificador no aceptó \(key) (\(r))") }
        return r == noErr
    }

    func encode(_ pb: CVPixelBuffer, frameNo: Int64, poseId: UInt32, forceKey: Bool, start: UInt64) {
        let props: CFDictionary? = forceKey
            ? [kVTEncodeFrameOptionKey_ForceKeyFrame as String: true] as CFDictionary : nil
        let pts = CMTime(value: frameNo, timescale: CMTimeScale(FPS))
        let link = self.link, shared = self.shared
        let encT = DispatchTime.now().uptimeNanoseconds
        // No acumular imágenes mientras se vuelve a crear la sesión.
        guard sessionLock.try() else {
            if forceKey { shared.requestKey() }
            shared.endFrame()
            Perf.shared.addDrop()
            return
        }
        defer { sessionLock.unlock() }
        guard let session else { shared.endFrame(); return }
        if encT >= nextRateCheck {
            nextRateCheck = encT + 250_000_000
            let requested = shared.gameRate
            if requested != appliedRate {
                if set(kVTCompressionPropertyKey_AverageBitRate, NSNumber(value: requested)) {
                    appliedRate = requested
                    print("[quest] Video del juego: \(requested / 1000) kbps (máximo \(BITRATE / 1000))")
                } else { nextRateCheck = encT + 5_000_000_000 }
            }
        }
        let st = VTCompressionSessionEncodeFrame(
            session, imageBuffer: pb, presentationTimeStamp: pts, duration: .invalid,
            frameProperties: props, infoFlagsOut: nil
        ) { [weak self] status, flags, sb in
            defer { shared.endFrame() }
            self?.note(ok: status == noErr && sb != nil, dropped: flags.contains(.frameDropped))
            guard status == noErr, let sb = sb, let res = Encoder.toAnnexB(sb) else {
                if forceKey { shared.requestKey() }
                return
            }
            Perf.shared.addEnc(Double(DispatchTime.now().uptimeNanoseconds - encT) / 1e6)
            Perf.shared.noteEncoderFrame()
            let annexB = res.0, isKey = res.1
            let elapsed = Double(DispatchTime.now().uptimeNanoseconds - start) / 100_000.0 // décimas de ms
            var payload = Data([1])
            var idBE = poseId.bigEndian
            payload.append(Data(bytes: &idBE, count: 4))
            payload.append(isKey ? 1 : 0)
            var msBE = UInt16(min(65535.0, elapsed)).bigEndian
            payload.append(Data(bytes: &msBE, count: 2))
            payload.append(annexB)
            link.send(payload)
        }
        if st != noErr {
            if forceKey { shared.requestKey() }
            note(ok: false, dropped: false)
            shared.endFrame()
        }
    }

    /// Convierte la salida de VideoToolbox (AVCC) a Annex-B, que es lo que espera WebCodecs.
    static func toAnnexB(_ sb: CMSampleBuffer) -> (Data, Bool)? {
        var isKey = true
        if let arr = CMSampleBufferGetSampleAttachmentsArray(sb, createIfNecessary: false) as? [NSDictionary],
           let first = arr.first,
           let notSync = first[kCMSampleAttachmentKey_NotSync as String] as? Bool {
            isKey = !notSync
        }
        let startCode: [UInt8] = [0, 0, 0, 1]
        var out = Data()
        if isKey, let fmt = CMSampleBufferGetFormatDescription(sb) {
            // (HEVC trae VPS, SPS y PPS; H.264, SPS y PPS)
            let hevc = CMFormatDescriptionGetMediaSubType(fmt) == kCMVideoCodecType_HEVC
            let getPS = { (i: Int, p: UnsafeMutablePointer<UnsafePointer<UInt8>?>?, sz: UnsafeMutablePointer<Int>?, n: UnsafeMutablePointer<Int>?) -> OSStatus in
                hevc ? CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt, parameterSetIndex: i, parameterSetPointerOut: p, parameterSetSizeOut: sz,
                                                                           parameterSetCountOut: n, nalUnitHeaderLengthOut: nil)
                     : CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, parameterSetIndex: i, parameterSetPointerOut: p, parameterSetSizeOut: sz,
                                                                           parameterSetCountOut: n, nalUnitHeaderLengthOut: nil)
            }
            var count = 0
            _ = getPS(0, nil, nil, &count)
            for i in 0..<count {
                var ptr: UnsafePointer<UInt8>?
                var size = 0
                _ = getPS(i, &ptr, &size, nil)
                if let ptr = ptr {
                    out.append(contentsOf: startCode)
                    out.append(ptr, count: size)
                }
            }
        }
        guard let bb = CMSampleBufferGetDataBuffer(sb) else { return nil }
        let total = CMBlockBufferGetDataLength(bb)
        var raw = [UInt8](repeating: 0, count: total)
        let copied = raw.withUnsafeMutableBytes {
            CMBlockBufferCopyDataBytes(bb, atOffset: 0, dataLength: total, destination: $0.baseAddress!)
        }
        guard copied == kCMBlockBufferNoErr else { return nil }
        var off = 0
        while off + 4 <= total {
            let n = Int(raw[off]) << 24 | Int(raw[off + 1]) << 16 | Int(raw[off + 2]) << 8 | Int(raw[off + 3])
            off += 4
            guard n > 0, off + n <= total else { break }
            out.append(contentsOf: startCode)
            out.append(contentsOf: raw[off..<(off + n)])
            off += n
        }
        return (out, isKey)
    }
}

// MARK: - Renderizador Metal
struct Inst { var model: simd_float4x4; var color: SIMD4<Float> }

let shaderSource = """
#include <metal_stdlib>
using namespace metal;
struct Inst { float4x4 model; float4 color; };
struct VOut { float4 pos [[position]]; float4 color; };
vertex VOut vmain(uint vid [[vertex_id]], uint iid [[instance_id]],
                  const device packed_float3* verts [[buffer(0)]],
                  const device Inst* insts [[buffer(1)]],
                  constant float4x4& vp [[buffer(2)]]) {
    float3 p = float3(verts[vid]);
    VOut o;
    o.pos = vp * insts[iid].model * float4(p, 1.0);
    float shade = 0.75 + 0.5 * p.y + 0.3 * p.x;
    o.color = float4(insts[iid].color.rgb * shade, 1.0);
    return o;
}
fragment float4 fmain(VOut in [[stage_in]]) { return in.color; }
struct QOut { float4 pos [[position]]; float2 uv; };
vertex QOut vquad(uint vid [[vertex_id]], constant float4* c [[buffer(0)]], constant float4x4& vp [[buffer(1)]]) {
    uint idx[6] = {0, 1, 2, 0, 2, 3};
    float2 uvs[4] = {float2(0, 1), float2(1, 1), float2(1, 0), float2(0, 0)};
    uint i = idx[vid];
    QOut o; o.pos = vp * c[i]; o.uv = uvs[i]; return o;
}
fragment float4 fquad(QOut in [[stage_in]], texture2d<float> t [[texture(0)]]) {
    constexpr sampler s(filter::linear, address::clamp_to_edge);
    return float4(t.sample(s, in.uv).rgb, 1.0);
}
"""

final class Renderer {
    let device: MTLDevice
    let queue: MTLCommandQueue
    let pipeline: MTLRenderPipelineState
    let quadPipeline: MTLRenderPipelineState
    var lobby: Lobby?
    let depthState: MTLDepthStencilState
    let depthTex: MTLTexture
    let cubeBuf: MTLBuffer
    var instBuffers: [MTLBuffer] = []
    var bufIndex = 0
    var frameNo: Int64 = 0
    var pool: CVPixelBufferPool!
    var texCache: CVMetalTextureCache!
    let encoder: Encoder
    let shared: Shared
    let extra: [(SIMD3<Float>, Float, SIMD4<Float>)]

    init?(encoder: Encoder, shared: Shared) {
        guard let dev = MTLCreateSystemDefaultDevice(), let q = dev.makeCommandQueue() else {
            print("ERROR: Metal no disponible"); return nil
        }
        device = dev; queue = q
        self.encoder = encoder; self.shared = shared
        do {
            let lib = try dev.makeLibrary(source: shaderSource, options: nil)
            let pd = MTLRenderPipelineDescriptor()
            pd.vertexFunction = lib.makeFunction(name: "vmain")
            pd.fragmentFunction = lib.makeFunction(name: "fmain")
            pd.colorAttachments[0].pixelFormat = .bgra8Unorm
            pd.depthAttachmentPixelFormat = .depth32Float
            pipeline = try dev.makeRenderPipelineState(descriptor: pd)
            let qd = MTLRenderPipelineDescriptor()
            qd.vertexFunction = lib.makeFunction(name: "vquad")
            qd.fragmentFunction = lib.makeFunction(name: "fquad")
            qd.colorAttachments[0].pixelFormat = .bgra8Unorm
            qd.depthAttachmentPixelFormat = .depth32Float
            quadPipeline = try dev.makeRenderPipelineState(descriptor: qd)
        } catch {
            print("ERROR compilando shaders: \(error)"); return nil
        }
        let dd = MTLDepthStencilDescriptor()
        dd.depthCompareFunction = .lessEqual
        dd.isDepthWriteEnabled = true
        depthState = dev.makeDepthStencilState(descriptor: dd)!
        let td = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .depth32Float, width: SW, height: SH, mipmapped: false)
        td.usage = .renderTarget
        td.storageMode = .private
        depthTex = dev.makeTexture(descriptor: td)!

        // Cubo unitario: 6 caras x 2 triángulos
        let faces: [[Float]] = [
            [-1,-1,1, 1,-1,1, 1,1,1, -1,1,1], [1,-1,-1, -1,-1,-1, -1,1,-1, 1,1,-1],
            [-1,-1,-1, -1,-1,1, -1,1,1, -1,1,-1], [1,-1,1, 1,-1,-1, 1,1,-1, 1,1,1],
            [-1,1,1, 1,1,1, 1,1,-1, -1,1,-1], [-1,-1,-1, 1,-1,-1, 1,-1,1, -1,-1,1]]
        var verts: [Float] = []
        for f in faces { for i in [0, 1, 2, 0, 2, 3] { verts += [f[i*3] * 0.5, f[i*3+1] * 0.5, f[i*3+2] * 0.5] } }
        cubeBuf = dev.makeBuffer(bytes: verts, length: verts.count * 4, options: .storageModeShared)!

        // Cubos extra en posiciones pseudoaleatorias fijas
        var seed: UInt32 = 12345
        func rnd() -> Float { seed = seed &* 1664525 &+ 1013904223; return Float(seed >> 8) / Float(1 << 24) }
        var ex: [(SIMD3<Float>, Float, SIMD4<Float>)] = []
        for _ in 0..<EXTRA_CUBES {
            let a = rnd() * 2 * .pi, r = 3.5 + rnd() * 6, y = 0.3 + rnd() * 5
            ex.append((SIMD3<Float>(cos(a) * r, y, sin(a) * r), 0.1 + rnd() * 0.3,
                       SIMD4<Float>(0.3 + rnd() * 0.7, 0.3 + rnd() * 0.7, 0.3 + rnd() * 0.7, 1)))
        }
        extra = ex

        let maxInst = 160 + EXTRA_CUBES
        for _ in 0..<3 {
            instBuffers.append(dev.makeBuffer(length: maxInst * MemoryLayout<Inst>.stride, options: .storageModeShared)!)
        }

        let attrs: [String: Any] = [
            kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_32BGRA,
            kCVPixelBufferWidthKey as String: W,
            kCVPixelBufferHeightKey as String: H,
            kCVPixelBufferMetalCompatibilityKey as String: true,
            kCVPixelBufferIOSurfacePropertiesKey as String: [String: Any]()]
        var p: CVPixelBufferPool?
        CVPixelBufferPoolCreate(nil, nil, attrs as CFDictionary, &p)
        var tc: CVMetalTextureCache?
        CVMetalTextureCacheCreate(nil, nil, dev, nil, &tc)
        guard let pp = p, let tcc = tc else { print("ERROR: no se pudo crear el pool de imágenes"); return nil }
        pool = pp; texCache = tcc
        print("GPU: \(dev.name) · \(W)x\(H) (\(EYE) por ojo) · \(FPS) fps · \(BITRATE / 1_000_000) Mbps · \(EXTRA_CUBES) cubos extra")
    }

    func scene(_ t: Float) -> [Inst] {
        var out: [Inst] = []
        let grid = SIMD4<Float>(0.35, 0.3, 0.5, 1)
        for i in -5...5 {
            out.append(Inst(model: trs(Float(i), 0, 0, 0.02, 0.01, 10), color: grid))
            out.append(Inst(model: trs(0, 0, Float(i), 10, 0.01, 0.02), color: grid))
        }
        // Anillo de cubos de colores alrededor tuyo
        for i in 0..<12 {
            let a = Float(i) / 12 * 2 * .pi + t * 0.2
            let x = cos(a) * 2.2, z = sin(a) * 2.2, y = 1.3 + 0.2 * sin(t * 1.5 + Float(i))
            let hue = Float(i) / 12
            let col = SIMD4<Float>(0.5 + 0.5 * cos(6.28 * hue), 0.5 + 0.5 * cos(6.28 * (hue - 0.33)),
                                   0.5 + 0.5 * cos(6.28 * (hue - 0.66)), 1)
            out.append(Inst(model: trs(x, y, z, 1, 1, 1) * rotY(t + Float(i)) * rotX(t * 0.7) * trs(0, 0, 0, 0.35, 0.35, 0.35), color: col))
        }
        for (x, z) in [(-3, -3), (3, -3), (-3, 3), (3, 3)] as [(Float, Float)] {
            out.append(Inst(model: trs(x, 1.5, z, 0.25, 3, 0.25), color: SIMD4<Float>(0.9, 0.6, 0.3, 1)))
        }
        for (p, s, c) in extra {
            out.append(Inst(model: trs(p.x, p.y, p.z, 1, 1, 1) * rotY(t * 0.5 + p.x) * trs(0, 0, 0, s, s, s), color: c))
        }
        return out
    }

    func render(pose: Pose, t: Float) {
        guard shared.beginFrame() else { return }
        let start = DispatchTime.now().uptimeNanoseconds
        var pbOut: CVPixelBuffer?
        CVPixelBufferPoolCreatePixelBuffer(nil, pool, &pbOut)
        var cvTexOut: CVMetalTexture?
        if let pb = pbOut {
            CVMetalTextureCacheCreateTextureFromImage(nil, texCache, pb, nil, .bgra8Unorm, W, H, 0, &cvTexOut)
        }
        guard let pb = pbOut, let cvTex = cvTexOut, let tex = CVMetalTextureGetTexture(cvTex),
              let cb = queue.makeCommandBuffer() else { shared.endFrame(); return }

        lobby?.update(pose: pose)
        var insts = lobby?.cubes() ?? scene(t)
        if insts.count > 160 + EXTRA_CUBES { insts.removeLast(insts.count - 160 - EXTRA_CUBES) }
        let quads = lobby?.quads() ?? []
        let ib = instBuffers[bufIndex]
        bufIndex = (bufIndex + 1) % instBuffers.count
        insts.withUnsafeBytes { _ = memcpy(ib.contents(), $0.baseAddress!, $0.count) }

        let rp = MTLRenderPassDescriptor()
        // (con foveated encoding se dibuja la imagen completa y después se achica el borde)
        let fv = Foveator.shared, full = fv?.source(SW, SH, .bgra8Unorm)
        rp.colorAttachments[0].texture = full ?? tex
        rp.colorAttachments[0].loadAction = .clear
        rp.colorAttachments[0].clearColor = MTLClearColor(red: 0.10, green: 0.06, blue: 0.14, alpha: 1)
        rp.colorAttachments[0].storeAction = .store
        rp.depthAttachment.texture = depthTex
        rp.depthAttachment.loadAction = .clear
        rp.depthAttachment.clearDepth = 1
        rp.depthAttachment.storeAction = .dontCare
        guard let enc = cb.makeRenderCommandEncoder(descriptor: rp) else { shared.endFrame(); return }
        enc.setRenderPipelineState(pipeline)
        enc.setDepthStencilState(depthState)
        enc.setVertexBuffer(cubeBuf, offset: 0, index: 0)
        enc.setVertexBuffer(ib, offset: 0, index: 1)
        for (i, eye) in pose.eyes.prefix(2).enumerated() {
            enc.setViewport(MTLViewport(originX: Double(i * EYE), originY: 0, width: Double(EYE), height: Double(SH), znear: 0, zfar: 1))
            var vp = zFix * eye.proj * eye.view
            enc.setVertexBytes(&vp, length: MemoryLayout<simd_float4x4>.stride, index: 2)
            enc.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 36, instanceCount: insts.count)
            if !quads.isEmpty {
                enc.setRenderPipelineState(quadPipeline)
                for q in quads {
                    var c = q.corners
                    enc.setVertexBytes(&c, length: MemoryLayout<SIMD4<Float>>.stride * 4, index: 0)
                    enc.setVertexBytes(&vp, length: MemoryLayout<simd_float4x4>.stride, index: 1)
                    enc.setFragmentTexture(q.texture, index: 0)
                    enc.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 6)
                }
                enc.setRenderPipelineState(pipeline)
                enc.setVertexBuffer(cubeBuf, offset: 0, index: 0)
                enc.setVertexBuffer(ib, offset: 0, index: 1)
            }
        }
        enc.endEncoding()
        if let fv, let full { fv.warp(cb, full, into: tex) }

        let n = shared.nextFrameNo()
        let key = shared.takeKey()
        let encoder = self.encoder
        let poseId = pose.id
        cb.addCompletedHandler { _ in
            withExtendedLifetime(cvTex) {
                encoder.encode(pb, frameNo: n, poseId: poseId, forceKey: key, start: start)
            }
        }
        cb.commit()
    }
}


/// El modelo del Quest conectado (Build.MODEL, del mensaje con que se empareja) y la resolución por ojo que recomienda
/// su OpenXR
enum QuestModel {
    static var name = ""
    static var nativeEye: (w: Int, h: Int)? {
        let n = name.lowercased()
        if n.contains("quest 3s") || n.contains("quest 2") { return (1832, 1920) }
        if n.contains("quest 3") { return (2064, 2208) }
        if n.contains("quest pro") { return (1800, 1920) }
        return nil
    }
    /// Los controles del visor, para que SteamVR muestre los mismos: Touch Plus (Quest 3 y 3S), Touch Pro (Quest Pro)
    /// o los de Quest 2 (sin saber cuál es)
    static var controllers: String {
        let n = name.lowercased()
        if n.contains("quest 3") { return "plus" }
        if n.contains("quest pro") { return "pro" }
        return "quest2"
    }
}

// MARK: - Ajustes avanzados por juego
/// Escala de render (el juego dibuja menos píxeles y MetalFX lo agranda), escala automática (se ajusta sola entre
/// sesiones según los cuadros por segundo), campo de visión recortado y emular controles de Index. Hay unos para todos
/// los juegos ("") y cada juego guarda solo lo que se cambió para él. Se guardan en perfiles_juegos.json.
final class GameProfiles {
    static let shared = GameProfiles()
    struct P: Codable { var scale: Double?; var auto: Bool?; var fovk: Double?; var index: Bool?; var vive: Bool?
                        var eye: Int?; var fps: Int?; var mbps: Int?; var fov: String? }   // (calidad propia del juego)
    private let lock = NSLock()
    private var data: [String: P] = [:]
    private let file = URL(fileURLWithPath: "perfiles_juegos.json")
    private(set) var current = ""          // el juego abierto ("" = ninguno)
    private var _activeK = 1.0
    var activeK: Double { lock.lock(); defer { lock.unlock() }; return _activeK }         // campo de visión del juego abierto (lo que se le pidió)
    private var autoN = 0, autoFps = 0.0, autoGame = 0.0, autoHz = 0.0, autoSince = 0.0
    private var mtime: Date?
    /// Juegos que solo muestran sus controles y punteros con controles de Vive (vale si no se eligió otra cosa)
    static let viveByDefault: Set<String> = ["Kayak VR"]
    init() { reload() }
    /// Lee el archivo si cambió (VRmin Host también lo edita, desde sus Ajustes)
    private func reload() {
        let t = (try? FileManager.default.attributesOfItem(atPath: file.path))?[.modificationDate] as? Date
        guard t != mtime else { return }
        mtime = t
        if let d = try? Data(contentsOf: file), let o = try? JSONDecoder().decode([String: P].self, from: d) { data = o }
    }
    private func save() {
        if let d = try? JSONEncoder().encode(data) { try? d.write(to: file) }
        mtime = (try? FileManager.default.attributesOfItem(atPath: file.path))?[.modificationDate] as? Date
    }
    /// Lo que vale para un juego: lo de todos los juegos con lo suyo encima
    func effective(_ key: String) -> (scale: Double, auto: Bool, fovk: Double, index: Bool, vive: Bool) {
        lock.lock(); defer { lock.unlock() }
        reload()
        let a = data[""] ?? P(), g = key.isEmpty ? P() : (data[key] ?? P())
        return (min(1, max(0.5, g.scale ?? a.scale ?? 1)), g.auto ?? a.auto ?? false, min(1, max(0.75, g.fovk ?? a.fovk ?? 1)), g.index ?? a.index ?? false,
                g.vive ?? (GameProfiles.viveByDefault.contains(key) ? true : a.vive ?? false))
    }
    func hasOwn(_ key: String) -> Bool { lock.lock(); defer { lock.unlock() }; return !key.isEmpty && data[key] != nil }
    /// El juego que se abrió: por su carpeta (la misma clave que usan VRmin Host y el Quest) o, si no se encuentra, por el
    /// nombre que da el juego
    func begin(app: String) {
        // (SteamVR real se abre antes que el juego: sus ajustes son los del juego que abrió jugar.sh, de lanzando.txt)
        let key = app == "SteamVR" ? GameProfiles.launchingFolder() ?? GameProfiles.steamFolder() ?? app
                                   : GameProfiles.steamFolder() ?? GameProfiles.launchingFolder() ?? app
        lock.lock(); reload()
        // (lo que se había guardado con el nombre del juego, cuando no se encontraba su carpeta, pasa a ella)
        if key != app, app != "SteamVR", data[key] == nil, let old = data.removeValue(forKey: app) { data[key] = old; save() }
        current = key; autoN = 0; autoFps = 0; autoGame = 0; autoSince = Date().timeIntervalSince1970; lock.unlock()
        let e = effective(key)
        lock.lock(); _activeK = e.fovk; lock.unlock()
        print("[juego] Ajustes de «\(key)»: escala \(Int(e.scale * 100)) %\(e.auto ? " (automática)" : ""), campo de visión \(Int(e.fovk * 100)) %\(e.index ? ", controles de Index" : "")\(e.vive ? ", controles de Vive" : "")")
    }
    /// La línea "config" para el runtime (con «pv»: son los ajustes de este juego). «nw»/«nh»: la resolución de la
    /// pantalla del Quest por ojo, para el driver de SteamVR: con SteamVR real el juego dibuja a la resolución de VRmin
    /// («eye», con la forma de la pantalla del Quest), igual que con OpenComposite. «sres»: «SteamVR elige la resolución»
    /// en VRmin Host (archivo «steamvr_resolucion»): la de la pantalla del Quest y el ajuste de resolución de SteamVR
    func configLine(fps: Int, hello: Bool) -> String {
        let e = effective(current)
        let eye = max(256, Int((Double(EYE) * e.scale * e.fovk / 8).rounded()) * 8)
        let native = QuestModel.nativeEye.map { ",\"nw\":\($0.w),\"nh\":\($0.h)" } ?? ""
        // «vg»: Modo Centinela (el runtime adelanta las poses al momento en que se ve el cuadro: no hay reproyección)
        return "{\"type\":\"config\",\"eye\":\(eye),\"fps\":\(fps),\"fovk\":\(String(format: "%.3f", e.fovk)),\"index\":\(e.index ? 1 : 0),\"vive\":\(e.vive ? 1 : 0),\"vg\":\(Vigia.shared.on ? 1 : 0)\(native),\"ctl\":\"\(QuestModel.controllers)\"\(FileManager.default.fileExists(atPath: "steamvr_resolucion") ? ",\"sres\":1" : "")\(hello ? ",\"pv\":1" : "")}"
    }
    /// Desde el Quest: cambiar lo de un juego ("game": el abierto; "key:<carpeta>": cualquiera) o lo de todos ("all"),
    /// o volver a lo de todos
    func apply(scope: String, scale: Double?, auto: Bool?, fovk: Double?, index: Bool?, vive: Bool? = nil, reset: Bool,
               eye: Int? = nil, fps: Int? = nil, mbps: Int? = nil, fov: String? = nil) {
        lock.lock()
        reload()
        let key = scope == "game" ? current : scope.hasPrefix("key:") ? String(scope.dropFirst(4)) : ""
        if scope != "all" && key.isEmpty { lock.unlock(); return }
        if reset { data[key] = nil }
        else {
            var p = data[key] ?? P()
            if let v = scale { p.scale = min(1, max(0.5, v)) }
            if let v = auto { p.auto = v }
            if let v = fovk { p.fovk = min(1, max(0.75, v)) }
            if let v = index { p.index = v }
            if let v = vive { p.vive = v }
            if !key.isEmpty {   // (la calidad de «todos» es la general de VRmin Host, no va acá)
                if eye == 0 { p.eye = nil; p.fps = nil; p.mbps = nil; p.fov = nil }   // («Como todos los juegos»: su calidad vuelve a la general)
                if let v = eye, (512...2560).contains(v) { p.eye = v }
                if let v = fps, [72, 80, 90, 120].contains(v) { p.fps = v }
                if let v = mbps, (10...300).contains(v) { p.mbps = v }
                if let v = fov, v.count < 80 { p.fov = v }
            }
            data[key] = p
        }
        save()
        lock.unlock()
        print("[juego] Ajustes avanzados de \(key.isEmpty ? "todos los juegos" : "«\(key)»") guardados (se aplican la próxima vez que se abra el juego)")
    }
    /// Lo que ve el Quest en Ajustes › Avanzado
    func state() -> [String: Any] {
        let a = effective("")
        var o: [String: Any] = ["all": ["scale": a.scale, "auto": a.auto, "fovk": a.fovk, "index": a.index, "vive": a.vive]]
        // Los juegos con ajustes propios (lo que eligió el usuario para cada uno; lo demás sale de «all»)
        lock.lock()
        var own: [String: Any] = [:]
        for (k, p) in data where !k.isEmpty {
            var g: [String: Any] = [:]
            if let v = p.scale { g["scale"] = v }; if let v = p.auto { g["auto"] = v }
            if let v = p.fovk { g["fovk"] = v }; if let v = p.index { g["index"] = v }; if let v = p.vive { g["vive"] = v }
            if let v = p.eye { g["eye"] = v }; if let v = p.fps { g["fps"] = v }; if let v = p.mbps { g["mbps"] = v }; if let v = p.fov { g["fov"] = v }
            own[k] = g
        }
        lock.unlock()
        o["own"] = own
        if !current.isEmpty {
            let g = effective(current)
            o["game"] = ["name": current, "scale": g.scale, "auto": g.auto, "fovk": g.fovk, "index": g.index, "vive": g.vive, "own": hasOwn(current),
                         "steamvr": game.steamVROn, "steamvrPage": game.steamVROn && game.steamVRPage]   // (con SteamVR real los controles los maneja SteamVR)
        }
        return o
    }
    func end() { lock.lock(); current = ""; _activeK = 1; lock.unlock() }
    /// La calidad que quiere un juego (la suya o la general) y si es distinta de la que corre ahora
    func quality(for key: String) -> (eye: Int, fps: Int, mbps: Int, fov: String, differs: Bool) {
        lock.lock(); reload(); let p = key.isEmpty ? P() : (data[key] ?? P()); lock.unlock()
        let eye = p.eye ?? GEN_EYE, fps = p.fps ?? GEN_FPS, mbps = p.mbps ?? GEN_MBPS, fov = p.fov ?? GEN_FOV
        let fv = Fovea(fov)   // (solo nivel y tamaño: el centro se ajusta solo)
        let differs = eye != EYE || fps != FPS || mbps * 1_000_000 != BITRATE || fv.level != FOVEA.level || (fv.on && fv.size != FOVEA.size)
        return (eye, fps, mbps, fov, differs)
    }
    /// Escala automática: cada 20 s mira si el juego llega a los cuadros por segundo del visor. Si no llega, baja la escala
    /// un 5 %; si sobra (el juego tarda menos del 70 % del tiempo de un cuadro), la sube. Queda para la próxima vez.
    func autoTick(_ d: Data) {
        guard let o = try? JSONSerialization.jsonObject(with: d) as? [String: Any],
              let fps = o["fps"] as? Double, let hz = (o["hz"] as? Double) ?? (o["hz"] as? Int).map(Double.init), hz > 0 else { return }
        let game = o["juego"] as? Double ?? 0
        let key = current
        guard !key.isEmpty, effective(key).auto else { return }
        lock.lock()
        autoN += 1; autoFps += fps; autoGame += game; autoHz = hz
        let ready = autoN >= 20
        var p = data[key] ?? P()
        var changed = false
        if ready {
            let f = autoFps / Double(autoN), g = autoGame / Double(autoN)
            let cur = p.scale ?? data[""]?.scale ?? 1
            if f < autoHz * 0.93 && cur > 0.5 { p.scale = max(0.5, cur - 0.05); changed = true }
            else if f >= autoHz * 0.98 && g < 700 / autoHz && cur < 1 { p.scale = min(1, cur + 0.05); changed = true }
            autoN = 0; autoFps = 0; autoGame = 0
            if changed { data[key] = p; save() }
        }
        lock.unlock()
        if changed { print("[juego] Escala automática de «\(key)»: \(Int((p.scale ?? 1) * 100)) % (se usa la próxima vez que lo abras)") }
    }
    /// La carpeta de Steam del juego que está corriendo (steamapps\common\<carpeta>)
    /// La carpeta del juego que jugar.sh está abriendo (hace menos de 4 minutos), si la hay
    static func launchingFolder() -> String? {
        let path = "lanzando.txt"
        guard let m = (try? FileManager.default.attributesOfItem(atPath: path))?[.modificationDate] as? Date,
              Date().timeIntervalSince(m) < 240, let txt = try? String(contentsOfFile: path, encoding: .utf8) else { return nil }
        let f = txt.trimmingCharacters(in: .whitespacesAndNewlines).components(separatedBy: "\t")
        return f.count >= 5 && !f[4].isEmpty ? f[4] : nil
    }
    static func steamFolder() -> String? {
        let p = Process(); p.executableURL = URL(fileURLWithPath: "/bin/ps"); p.arguments = ["-axo", "command="]
        let pipe = Pipe(); p.standardOutput = pipe; p.standardError = FileHandle.nullDevice
        guard (try? p.run()) != nil else { return nil }
        let out = String(decoding: pipe.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
        p.waitUntilExit()
        // (abierto directo, sin Steam, la ruta es la de la Mac: con «/»)
        for (mark, sep) in [("steamapps\\common\\", Character("\\")), ("steamapps/common/", Character("/"))] {
            for l in out.split(separator: "\n") {
                guard let r = l.range(of: mark, options: .caseInsensitive) else { continue }
                let rest = l[r.upperBound...]
                if let e = rest.firstIndex(of: sep), rest[..<e] != "SteamVR" { return String(rest[..<e]) }
            }
        }
        return nil
    }
}

// MARK: - VRmin frame transport
// Voile reports Wine paths relative to the Linux guest. Resolve only VRS1
// frame files in VRmin's dedicated guest, once per offer (never per frame).
enum GameFrames {
    static let guestRoot = "/home/user/prefix/"
    static func framePath(_ raw: String, library: String) -> String? {
        guard !raw.utf8.contains(0) else { return nil }
        guard raw.hasPrefix(guestRoot) else { return raw }
        let relative = String(raw.dropFirst(guestRoot.count))
        guard relative.range(of: #"^drive_c/questvrbridge/cuadros_[0-9]{1,10}\.bin\z"#, options: .regularExpression) != nil,
              library.hasPrefix("/") else { return nil }
        let root = URL(fileURLWithPath: library).resolvingSymlinksInPath()
        let host = root.appendingPathComponent("voile/VRChat/prefix")
        let file = host.appendingPathComponent(relative)
        guard file.resolvingSymlinksInPath().path == file.path else { return nil }
        return file.path
    }

    static func map(_ raw: String, library: String, slot: Int, nonce: UInt32) -> UnsafeMutableRawPointer? {
        // (the GPTK 3 runtime reserves up to 4096 per eye; the guest, 2560)
        let most = raw.hasPrefix(guestRoot) ? 2560 * 2560 * 8 : 4096 * 4096 * 8
        guard slot > 0, slot <= most, nonce != 0,
              let path = framePath(raw, library: library) else { return nil }
        let fd = open(path, O_RDWR | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)
        guard fd >= 0 else { return nil }
        defer { close(fd) }
        var info = stat()
        let total = 64 + slot * 3
        guard fstat(fd, &info) == 0, (info.st_mode & S_IFMT) == S_IFREG,
              info.st_uid == geteuid(), info.st_size >= total,
              let ptr = mmap(nil, total, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0),
              ptr != MAP_FAILED else { return nil }
        let hdr = ptr.assumingMemoryBound(to: UInt32.self)
        guard hdr[0] == 0x31535256, hdr[1] == nonce, hdr[3] == 3, hdr[4] == UInt32(slot) else {
            munmap(ptr, total)
            return nil
        }
        return ptr
    }
}
// MARK: - End VRmin frame transport

// MARK: - Conexión con el juego (runtime OpenXR dentro de GameHub)
final class GameLink {
    /// Generación de cuadros en el Quest: el juego dibuja a la mitad de cuadros (el Quest inventa los intermedios)
    var halfRate = false {
        didSet { if halfRate != oldValue { sendLine(Data(configLine.utf8)); print("[juego] Generación de cuadros \(halfRate ? "activada: el juego dibuja a \(FPS / 2) cuadros/s" : "apagada: el juego dibuja a \(FPS) cuadros/s")") } }
    }
    var configLine: String { GameProfiles.shared.configLine(fps: halfRate ? FPS / 2 : FPS, hello: false) }
    /// Mensajes para la app del Quest (la vibración de los controles)
    var sendNative: (Data) -> Void = { _ in }
    /// La conexión del driver de SteamVR (-1: no hay): con SteamVR real el Quest muestra tus manos reales en el juego
    private var steamVRFd: Int32 = -1
    private(set) var steamVRPage = false   // (la pantalla de controles de SteamVR se puede abrir en el visor: ver SteamVRPage)
    var steamVROn: Bool { lock.lock(); defer { lock.unlock() }; return steamVRFd >= 0 }
    /// Le dice al Quest si el juego corre con SteamVR real (también cuando el Quest se vuelve a conectar)
    func sendSteamVR() {
        lock.lock(); let on = steamVRFd >= 0; lock.unlock()
        var d = Data([3]); d.append(Data("{\"type\":\"steamvr\",\"on\":\(on)}".utf8)); sendNative(d)
    }
    /// Todas las conexiones de juegos abiertas (puede haber copias viejas en segundo plano).
    private var clients: [Int32: Int] = [:]      // fd -> envíos fallidos seguidos
    private let lock = NSLock()
    private let frameLock = NSLock()
    private let encodeQueue = DispatchQueue(label: "game-encode", qos: .userInteractive)
    /// Para diagnóstico: en qué paso está el lector del juego y desde cuándo
    private var stage = "esperando"
    private var stageSince = DispatchTime.now().uptimeNanoseconds
    private var framesThisSecond = 0
    private func setStage(_ st: String) { stage = st; stageSince = DispatchTime.now().uptimeNanoseconds }
    /// Para diagnóstico: en qué paso está el hilo que acepta las conexiones de los juegos
    private let acceptLock = NSLock()
    private var acceptStage = "esperando", acceptSince = DispatchTime.now().uptimeNanoseconds
    private func setAcceptStage(_ st: String) { acceptLock.lock(); acceptStage = st; acceptSince = DispatchTime.now().uptimeNanoseconds; acceptLock.unlock() }
    private let encoder: Encoder
    private let shared: Shared
    /// El último cuadro mandado al visor: mientras el juego carga (no manda cuadros pero sigue conectado) se vuelve a
    /// mandar, así el visor muestra el juego quieto y no se va a la sala
    private var pool: CVPixelBufferPool!
    private let holdLock = NSLock()
    private var holdPB: CVPixelBuffer?, holdPose: UInt32 = 0, holdAt: UInt64 = 0
    private func hold(_ pb: CVPixelBuffer, _ pose: UInt32) {
        holdLock.lock(); holdPB = pb; holdPose = pose; holdAt = DispatchTime.now().uptimeNanoseconds; holdLock.unlock()
    }

    init(encoder: Encoder, shared: Shared) {
        self.encoder = encoder
        self.shared = shared
        Vigia.shared.onChange = { [weak self] in if let self { self.sendLine(Data(self.configLine.utf8)) } }
        let attrs: [String: Any] = [
            kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_32BGRA,
            kCVPixelBufferWidthKey as String: W,
            kCVPixelBufferHeightKey as String: H,
            kCVPixelBufferMetalCompatibilityKey as String: true,
            kCVPixelBufferIOSurfacePropertiesKey as String: [String: Any]()]
        var p: CVPixelBufferPool?
        CVPixelBufferPoolCreate(nil, nil, attrs as CFDictionary, &p)
        pool = p
    }

    func start(port: UInt16) {
        // Juego cargando (conectado pero sin cuadros desde hace más de 0,3 s, hasta 2 min): repetir el último cuadro
        // Mantener la señal de actividad cada 100 ms. Tras dos segundos basta con
        // repetir la imagen cada 200 ms, sin alterar el ritmo de un juego activo.
        Thread.detachNewThread { [self] in
            var lastRepeat: UInt64 = 0
            while true {
                usleep(100_000)
                lock.lock(); let open = clients.count; lock.unlock()
                holdLock.lock(); let pb = holdPB, pose = holdPose, at = holdAt; if open == 0 { holdPB = nil }; holdLock.unlock()
                guard open > 0, let pb, at > 0 else { continue }
                let now = DispatchTime.now().uptimeNanoseconds, age = now - at
                guard age > 300_000_000, age < 120_000_000_000 else { continue }
                shared.markGameFrame()
                if age > 2_000_000_000 && now - lastRepeat < 200_000_000 { continue }
                guard shared.beginFrame() else { continue }
                lastRepeat = now
                let fn = shared.nextFrameNo(), enc = encoder
                encodeQueue.async { [self] in
                    // Si el juego ya produjo otro cuadro, no volver a la pantalla de carga.
                    holdLock.lock()
                    let current = holdAt == at && holdPB != nil
                    holdLock.unlock()
                    guard current else { shared.endFrame(); return }
                    enc.encode(pb, frameNo: fn, poseId: pose, forceKey: shared.takeKey(), start: now)
                }
            }
        }
        // Vigilante: cada 3 s avisa si el lector del juego quedó trabado en algún paso
        Thread.detachNewThread { [self] in
            var lastFrames = 0
            while true {
                sleep(3)
                // (antes de tomar el candado de las conexiones: si alguien lo tiene trabado, igual se avisa)
                acceptLock.lock(); let ast = acceptStage, asecs = Double(DispatchTime.now().uptimeNanoseconds - acceptSince) / 1e9; acceptLock.unlock()
                if ast != "esperando" && asecs > 2 {
                    print("[mac] Las conexiones nuevas de juegos no se están aceptando: el hilo que las acepta está «\(ast)» hace \(String(format: "%.1f", asecs)) s")
                }
                lock.lock(); let open = clients.count; lock.unlock()
                if open == 0 { continue }
                let secs = Double(DispatchTime.now().uptimeNanoseconds - stageSince) / 1e9
                let fps = (frames - lastFrames) / 3
                lastFrames = frames
                if fps < 20 || (stage != "leyendo cabecera" && secs > 1) {
                    print("[mac] Cuadros del juego recibidos: \(fps)/s · paso actual: \(stage) (hace \(String(format: "%.1f", secs)) s) · en codificación: \(shared.inFlightCount)")
                }
            }
        }
        Thread.detachNewThread { [self] in
            let ls = socket(AF_INET, SOCK_STREAM, 0)
            var one: Int32 = 1
            setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, socklen_t(MemoryLayout<Int32>.size))
            var addr = sockaddr_in()
            addr.sin_len = UInt8(MemoryLayout<sockaddr_in>.size)
            addr.sin_family = sa_family_t(AF_INET)
            addr.sin_port = port.bigEndian
            addr.sin_addr.s_addr = inet_addr("127.0.0.1")
            let r = withUnsafePointer(to: &addr) {
                $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                    Darwin.bind(ls, $0, socklen_t(MemoryLayout<sockaddr_in>.size))
                }
            }
            if r != 0 || listen(ls, 8) != 0 { print("ERROR: no se pudo abrir el puerto \(port) para el juego"); return }
            print("[VRmin] GAME_PORT_READY")
            while true {
                setAcceptStage("esperando")
                let c = accept(ls, nil, nil)
                if c < 0 { continue }
                setAcceptStage("ajustando la conexión")
                setsockopt(c, Int32(IPPROTO_TCP), TCP_NODELAY, &one, socklen_t(MemoryLayout<Int32>.size))
                var big: Int32 = 16 << 20
                setsockopt(c, SOL_SOCKET, SO_RCVBUF, &big, socklen_t(MemoryLayout<Int32>.size))
                // Que no bloquee nunca: un envío que esperara (con el candado de las conexiones tomado) frenaría todo
                // lo demás; pasaba con el segundo programa de The Lab (Robot Repair) hasta que se cerraba
                _ = fcntl(c, F_SETFL, fcntl(c, F_GETFL) | O_NONBLOCK)
                // Nunca cerramos a nadie: cada conexión vive en su propio hilo hasta que el juego la corta. Este hilo solo
                // acepta: lo demás va en el de la conexión, así nada demora a la siguiente (un juego puede abrir otro
                // programa con VR mientras sigue abierto: The Lab abre Robot Repair)
                setAcceptStage("anotando la conexión")
                lock.lock(); clients[c] = 0; let total = clients.count; lock.unlock()
                setAcceptStage("abriendo su hilo")
                Thread.detachNewThread { [self] in
                    Thread.current.qualityOfService = .userInteractive   // (la GPU de Apple atiende antes el trabajo de hilos con más prioridad)
                    print("[juego] Un juego se conectó a QuestVRBridge (conexiones abiertas: \(total))")
                    sendTo(c, Data(configLine.utf8))
                    shared.requestKey()
                    readLoop(c)
                    lock.lock(); clients[c] = nil; pending[c] = nil; let left = clients.count
                    let wasSteamVR = steamVRFd == c; if wasSteamVR { steamVRFd = -1 }; lock.unlock()
                    if wasSteamVR { sendSteamVR() }
                    Darwin.close(c)
                    print("[juego] Conexión con un juego cerrada (quedan: \(left))")
                    if left == 0 { GameProfiles.shared.end(); hideSteamSoon() }
                }
            }
        }
    }

    /// Sin juegos conectados (se cerró el juego, o SteamVR): Steam suele mostrar su ventana ahí, y con la Biblioteca de
    /// VRmin se vuelve a esconder (esconder_steam.sh, de fondo)
    private func hideSteamSoon() {
        let script = URL(fileURLWithPath: CommandLine.arguments[0]).deletingLastPathComponent().appendingPathComponent("esconder_steam.sh")
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/bin/bash")
        p.arguments = [script.path]
        p.standardOutput = FileHandle.nullDevice; p.standardError = FileHandle.nullDevice
        try? p.run()
    }

    /// Bytes que quedaron sin entregar a cada conexión (nunca esperamos a nadie).
    private var pending: [Int32: Data] = [:]

    /// Envía sin bloquear jamás. Si una conexión no lee (por ejemplo, una copia del juego
    /// congelada), sus datos se acumulan aparte y las demás conexiones no se enteran.
    private func sendTo(_ fd: Int32, _ line: Data) {
        lock.lock(); defer { lock.unlock() }
        guard clients[fd] != nil else { return }
        var buf = pending[fd] ?? Data()
        if buf.count > 64 * 1024 {
            // Lleva rato sin leer: descartamos lo viejo; la próxima pose completa reemplaza a todo
            if (clients[fd] ?? 0) > 600 { Darwin.shutdown(fd, SHUT_RDWR) }
            clients[fd] = (clients[fd] ?? 0) + 1
            return
        }
        buf.append(line)
        buf.append(0x0A)
        let n = buf.withUnsafeBytes { raw -> Int in
            Darwin.send(fd, raw.baseAddress!, raw.count, Int32(MSG_DONTWAIT))
        }
        if n >= buf.count {
            pending[fd] = nil
            clients[fd] = 0
        } else {
            if n > 0 { buf.removeFirst(n) }
            pending[fd] = buf
            clients[fd] = (clients[fd] ?? 0) + 1
        }
    }

    func sendLine(_ line: Data) {
        lock.lock(); let fds = Array(clients.keys); lock.unlock()
        for fd in fds { sendTo(fd, line) }
    }

    private func readExact(_ fd: Int32, _ p: UnsafeMutableRawPointer, _ n: Int) -> Bool {
        var off = 0
        while off < n {
            let r = Darwin.recv(fd, p + off, n - off, 0)
            if r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                // (la conexión no bloquea: se espera a que lleguen datos, sin ningún candado tomado)
                var pfd = pollfd(fd: fd, events: Int16(POLLIN), revents: 0)
                _ = poll(&pfd, 1, -1)
                continue
            }
            if r <= 0 { return false }
            off += r
        }
        return true
    }

    private func readLoop(_ fd: Int32) {
        var buf = [UInt8](repeating: 0, count: 16 << 20)
        var hdr = [UInt8](repeating: 0, count: 4)
        // Memoria compartida con el runtime (archivo mapeado): los cuadros no pasan por la red
        var shm: UnsafeMutableRawPointer? = nil
        var shmLen = 0, shmSlot = 0, firstGuestFrame = false
        var shmBuf: MTLBuffer? = nil   // (la misma memoria compartida, vista por la GPU)
        var gpuTex: [MTLTexture] = []   // copia directa: las texturas compartidas del juego (una por lugar)
        defer { if let m = shm { munmap(m, shmLen) } }
        while true {
            setStage("leyendo cabecera")
            guard hdr.withUnsafeMutableBytes({ readExact(fd, $0.baseAddress!, 4) }) else { return }
            setStage("leyendo imagen")
            let n = Int(hdr[0]) << 24 | Int(hdr[1]) << 16 | Int(hdr[2]) << 8 | Int(hdr[3])
            if n <= 0 || n > 128 << 20 { return }
            if n > buf.count { buf = [UInt8](repeating: 0, count: n) }
            guard buf.withUnsafeMutableBytes({ readExact(fd, $0.baseAddress!, n) }) else { return }
            switch buf[0] {
            case 3:
                print("[juego] " + (String(bytes: buf[1..<n], encoding: .utf8) ?? "?"))
            case 14:
                // Vibración de un control: el runtime ya la manda como mensaje para el Quest
                var d = Data([3]); d.append(contentsOf: buf[1..<n]); sendNative(d)
            case 7:
                Perf.shared.setRuntime(Data(buf[1..<n]))
                GameProfiles.shared.autoTick(Data(buf[1..<n]))
            case 9:
                // El runtime dice qué juego es: se le mandan sus ajustes (resolución, campo de visión, controles de Index)
                // (Alyx ARM64 agrega, en otro renglón, que sus controles son de un SteamVR: también es SteamVR real)
                let said = String(decoding: buf[1..<n], as: UTF8.self).split(separator: "\n").map(String.init), app = said.first ?? ""
                let page = said.count > 1 && said[1] == "SteamVR"
                Perf.shared.beginRuntime()
                GameProfiles.shared.begin(app: app)
                sendTo(fd, Data(GameProfiles.shared.configLine(fps: halfRate ? FPS / 2 : FPS, hello: true).utf8))
                if app == "SteamVR" || page { lock.lock(); steamVRFd = fd; steamVRPage = page; lock.unlock(); sendSteamVR() }
            case 4:
                // Esta conexión es solo de imágenes: no le mandamos poses
                lock.lock(); clients[fd] = nil; pending[fd] = nil; let left = clients.count; lock.unlock()
                print("[juego] Conexión de imágenes identificada (conexiones de control: \(left))")
            case 5:
                // Oferta de memoria compartida: nonce, tamaño de cada lugar, ruta del archivo en la Mac
                guard n > 9 else { break }
                let nonce = UInt32(buf[1]) << 24 | UInt32(buf[2]) << 16 | UInt32(buf[3]) << 8 | UInt32(buf[4])
                let slot = Int(buf[5]) << 24 | Int(buf[6]) << 16 | Int(buf[7]) << 8 | Int(buf[8])
                let path = String(decoding: buf[9..<n], as: UTF8.self)
                shmBuf = nil
                if let m = shm { munmap(m, shmLen); shm = nil }
                let total = 64 + slot * 3
                let guest = path.hasPrefix(GameFrames.guestRoot)
                if let mm = GameFrames.map(path, library: env["QVB_DATA"] ?? "", slot: slot, nonce: nonce) {
                    let h = mm.assumingMemoryBound(to: UInt32.self)
                    firstGuestFrame = guest
                    if guest { print("[Voile] VRS1") }
                    shm = mm; shmLen = total; shmSlot = slot
                    let page = Int(getpagesize()), rounded = (total + page - 1) / page * page
                    shmBuf = Foveator.shared?.dev.makeBuffer(bytesNoCopy: mm, length: rounded, options: .storageModeShared, deallocator: nil)
                    print("[juego] Memoria compartida \(shmBuf != nil ? "también vista por la GPU (sin copias en la Mac)" : "solo por el procesador")")
                    OSMemoryBarrier()
                    h[7] = 0x33564F50   // reserved[2] «POV3»: sé dibujar los paneles flotantes del juego (tipos 12 y 13)
                    OSMemoryBarrier()
                    h[2] = nonce   // confirmación: el runtime pasa a usarla
                    print("[juego] Memoria compartida activa (los cuadros ya no pasan por la red)")
                } else {
                    print(guest ? "[Voile] TCP" : "[juego] Memoria compartida no disponible. Se mantiene TCP.")
                }
            case 6, 12:
                // Cuadro listo en la memoria compartida (12: con paneles flotantes después de la imagen)
                guard n >= (buf[0] == 12 ? 12 : 11), let m = shm else { break }
                let slot = Int(buf[1])
                guard slot < 3 else { break }
                let state = (m + 32 + slot * 4).assumingMemoryBound(to: Int32.self)
                OSMemoryBarrier()
                let ew = Int(buf[7]) << 8 | Int(buf[8]), eh = Int(buf[9]) << 8 | Int(buf[10])
                let poseId = UInt32(buf[2]) << 24 | UInt32(buf[3]) << 16 | UInt32(buf[4]) << 8 | UInt32(buf[5])
                let nq = buf[0] == 12 ? Int(buf[11]) : 0
                if ew > 0, eh > 0, ew * 2 * eh * 4 <= shmSlot {
                    if firstGuestFrame {
                        firstGuestFrame = false
                        print("[Voile] FRAME \(ew)x\(eh)")
                    }
                    setStage("esperando turno")
                    frameLock.lock()
                    setStage("procesando imagen")
                    let base = UnsafeRawPointer(m + 64 + slot * shmSlot)
                    let quads = readQuads(base, slot: slot, slotSize: shmSlot, from: ew * 2 * eh * 4, count: nq)
                    handlePixels(base, poseId: poseId, isRGBA: buf[6] == 1, ew: ew, eh: eh, quads: quads,
                                 gpu: shmBuf.map { ($0, 64 + slot * shmSlot) })
                    frameLock.unlock()
                }
                OSMemoryBarrier()
                state.pointee = 0   // lugar libre para el próximo cuadro
            case 10:
                // Copia directa: el juego comparte sus texturas (generación, ancho y alto de un ojo, formato, 3 nombres)
                guard n >= 10 + 3 * 56, let m = shm else { break }   // [10][gen 4][ancho 2][alto 2][formato][3 nombres de 56]
                let h = m.assumingMemoryBound(to: UInt32.self)
                let gen = UInt32(buf[1]) << 24 | UInt32(buf[2]) << 16 | UInt32(buf[3]) << 8 | UInt32(buf[4])
                let ew = Int(buf[5]) << 8 | Int(buf[6]), eh = Int(buf[7]) << 8 | Int(buf[8])
                var list: [MTLTexture] = []
                if let dev = Foveator.shared?.dev {
                    for i in 0..<3 {
                        let bytes = buf[(10 + i * 56)..<(10 + i * 56 + 56)].prefix { $0 != 0 }
                        if let t = GpuShare.open(String(decoding: bytes, as: UTF8.self), device: dev), t.width >= ew * 2, t.height >= eh { list.append(t) }
                    }
                }
                gpuTex = list.count == 3 ? list : []
                h[6] = gen   // reserved[1]
                OSMemoryBarrier()
                h[5] = gpuTex.isEmpty ? 0x4c494146 : 0x31555047   // reserved[0]: «FAIL» o «GPU1»
                print(gpuTex.isEmpty ? "[juego] Copia directa: no pude abrir las texturas del juego; sigue la memoria compartida"
                                     : "[juego] Copia directa activa: el cuadro del juego no sale de la GPU (\(ew)x\(eh) por ojo, \(list[0].pixelFormat.rawValue))")
            case 11, 13:
                // Cuadro listo en una textura compartida (13: con paneles flotantes al principio de su lugar en la memoria)
                guard n >= (buf[0] == 13 ? 12 : 10), let m = shm else { break }
                let slot = Int(buf[1])
                guard slot < 3 else { break }
                let state = (m + 32 + slot * 4).assumingMemoryBound(to: Int32.self)
                OSMemoryBarrier()
                let ew = Int(buf[7]) << 8 | Int(buf[8]), eh = Int(buf[9]) << 8 | Int(buf[10])
                let poseId = UInt32(buf[2]) << 24 | UInt32(buf[3]) << 16 | UInt32(buf[4]) << 8 | UInt32(buf[5])
                if slot < gpuTex.count {
                    setStage("esperando turno")
                    frameLock.lock()
                    setStage("procesando imagen")
                    let quads = buf[0] == 13 ? readQuads(UnsafeRawPointer(m + 64 + slot * shmSlot), slot: slot, slotSize: shmSlot, from: 0, count: Int(buf[11])) : []
                    // (el lugar se libera apenas la GPU copió la imagen, así el juego no tiene que descartar cuadros
                    // mientras se termina de armar este)
                    let free = SlotRelease(state)
                    handleTexture(gpuTex[slot], poseId: poseId, ew: ew, eh: eh, quads: quads, release: free.fire)
                    frameLock.unlock()
                    free.fire()   // (si no se llegó a copiar; si se copió, la GPU ya terminó: warpTexture espera)
                } else {
                    OSMemoryBarrier()
                    state.pointee = 0
                }
            case 2:
                if n > 10 {
                    setStage("esperando turno")
                    frameLock.lock()
                    setStage("procesando imagen")
                    buf.withUnsafeBytes { handleFrame($0.baseAddress!, n) }
                    frameLock.unlock()
                }
            default:
                break
            }
        }
    }

    private var frames = 0
    private var lastSnapshot: UInt64 = 0

    /// Guarda una captura (a la mitad de tamaño) del cuadro del juego en capturas/juego.png
    private func saveSnapshot(_ base: UnsafeMutableRawPointer, _ bpr: Int) {
        let cs = CGColorSpaceCreateDeviceRGB()
        let info = CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue)
        guard let ctx = CGContext(data: base, width: W, height: H, bitsPerComponent: 8, bytesPerRow: bpr, space: cs, bitmapInfo: info.rawValue),
              let img = ctx.makeImage() else { return }
        let small = CGContext(data: nil, width: W / 2, height: H / 2, bitsPerComponent: 8, bytesPerRow: 0, space: cs,
                              bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue)
        small?.interpolationQuality = .medium
        small?.draw(img, in: CGRect(x: 0, y: 0, width: W / 2, height: H / 2))
        guard let out = small?.makeImage() else { return }
        try? FileManager.default.createDirectory(atPath: "capturas", withIntermediateDirectories: true)
        let url = URL(fileURLWithPath: "capturas/juego.png") as CFURL
        if let dest = CGImageDestinationCreateWithURL(url, UTType.png.identifier as CFString, 1, nil) {
            CGImageDestinationAddImage(dest, out, nil)
            CGImageDestinationFinalize(dest)
        }
    }

    private func handleFrame(_ p: UnsafeRawPointer, _ n: Int) {
        let b = p.assumingMemoryBound(to: UInt8.self)
        let poseId = UInt32(b[1]) << 24 | UInt32(b[2]) << 16 | UInt32(b[3]) << 8 | UInt32(b[4])
        let isRGBA = b[5] == 1
        let ew = Int(b[6]) << 8 | Int(b[7])
        let eh = Int(b[8]) << 8 | Int(b[9])
        guard ew > 0, eh > 0, n >= 10 + ew * 2 * eh * 4 else { return }
        handlePixels(p + 10, poseId: poseId, isRGBA: isRGBA, ew: ew, eh: eh)
    }

    private func handlePixels(_ srcPtr: UnsafeRawPointer, poseId: UInt32, isRGBA: Bool, ew: Int, eh: Int, quads: [Foveator.GameQuad] = [], gpu: (MTLBuffer, Int)? = nil) {
        guard ew > 0, eh > 0 else { return }
        frames += 1
        if frames == 1 { print("[juego] Primer cuadro recibido: \(ew)x\(eh) por ojo, \(isRGBA ? "RGBA" : "BGRA") · GPU \(Foveator.shared != nil ? "lista" : "NO disponible") · se manda \(W)x\(H)") }
        shared.markGameFrame()
        guard shared.beginFrame() else { Perf.shared.addDrop(); return }   // el codificador está atrasado: descartar
        let start = DispatchTime.now().uptimeNanoseconds
        // Modo Centinela: el juego se ve en la ventana de la Mac tal como lo dibujó (sin achicar ni agrandar: lo escala
        // la ventana en la GPU), y al visor apoyado va solo 1 cuadro de cada 20. Así la Mac libera cada cuadro enseguida
        // y el juego no tiene que descartar cuadros (eso eran los tirones).
        if Vigia.shared.on {
            if let f = vigiaFrame(srcPtr, isRGBA: isRGBA, ew: ew, eh: eh) { Vigia.shared.show(f) }
            vigiaSkip += 1
            if vigiaSkip % 20 != 0 { shared.endFrame(); return }
        }
        if let fv = Foveator.shared, FOVEA.on || ew != EYE || eh != SH || GameProfiles.shared.activeK < 0.999 || !quads.isEmpty || gpu != nil {
            var po: CVPixelBuffer?
            CVPixelBufferPoolCreatePixelBuffer(nil, pool, &po)
            guard let pb = po, fv.warpPixels(srcPtr, ew: ew, eh: eh, isRGBA: isRGBA, rects: eyeRects(), into: pb, quads: quads, gpu: gpu) else { shared.endFrame(); return }
            Perf.shared.addMac(Double(DispatchTime.now().uptimeNanoseconds - start) / 1e6)
            let fn = shared.nextFrameNo(), key = shared.takeKey(), enc = encoder
            hold(pb, poseId); encodeQueue.async { enc.encode(pb, frameNo: fn, poseId: poseId, forceKey: key, start: start) }
            return
        }
        var pbOut: CVPixelBuffer?
        CVPixelBufferPoolCreatePixelBuffer(nil, pool, &pbOut)
        guard let pb = pbOut else { shared.endFrame(); return }
        CVPixelBufferLockBaseAddress(pb, [])
        let dstBase = CVPixelBufferGetBaseAddress(pb)!
        let dstBPR = CVPixelBufferGetBytesPerRow(pb)
        let srcBPR = ew * 2 * 4
        let src = UnsafeMutableRawPointer(mutating: srcPtr)
        if ew == EYE && eh == H {
            for y in 0..<H { _ = memcpy(dstBase + y * dstBPR, src + y * srcBPR, W * 4) }
        } else {
            for e in 0..<2 {
                var s = vImage_Buffer(data: src + e * ew * 4, height: vImagePixelCount(eh), width: vImagePixelCount(ew), rowBytes: srcBPR)
                var d = vImage_Buffer(data: dstBase + e * EYE * 4, height: vImagePixelCount(H), width: vImagePixelCount(EYE), rowBytes: dstBPR)
                _ = vImageScale_ARGB8888(&s, &d, nil, vImage_Flags(kvImageNoFlags))
            }
        }
        if isRGBA {
            var d1 = vImage_Buffer(data: dstBase, height: vImagePixelCount(H), width: vImagePixelCount(W), rowBytes: dstBPR)
            var d2 = d1
            let map: [UInt8] = [2, 1, 0, 3]
            _ = vImagePermuteChannels_ARGB8888(&d1, &d2, map, vImage_Flags(kvImageNoFlags))
        }
        let nowNs = DispatchTime.now().uptimeNanoseconds
        if nowNs - lastSnapshot > 5_000_000_000 {
            lastSnapshot = nowNs
            saveSnapshot(dstBase, dstBPR)
        }
        CVPixelBufferUnlockBaseAddress(pb, [])
        Perf.shared.addMac(Double(DispatchTime.now().uptimeNanoseconds - start) / 1e6)
        let fn = shared.nextFrameNo(), key = shared.takeKey(), enc = encoder
        hold(pb, poseId); encodeQueue.async { enc.encode(pb, frameNo: fn, poseId: poseId, forceKey: key, start: start) }
    }
    /// Cuadro del juego que ya está en la GPU (copia directa)
    /// Los paneles flotantes de un lugar de la memoria compartida, desde «from»: cada uno w, h, banderas, (relleno),
    /// 2 ojos × 4 esquinas × (x, y, z, w), y después sus píxeles
    private func readQuads(_ base: UnsafeRawPointer, slot: Int, slotSize shmSlot: Int, from: Int, count: Int) -> [Foveator.GameQuad] {
        var quads: [Foveator.GameQuad] = [], off = from
        for _ in 0..<count {
            guard off + 144 <= shmSlot else { break }
            let hp = (base + off).assumingMemoryBound(to: UInt32.self)
            let qw = Int(hp[0]), qh = Int(hp[1]), fl = hp[2]
            guard qw > 0, qh > 0, off + 144 + qw * qh * 4 <= shmSlot else { break }
            let fp = (base + off + 16).assumingMemoryBound(to: Float.self)
            let clip = (0..<2).map { e in (0..<4).map { k in SIMD4<Float>(fp[e * 16 + k * 4], fp[e * 16 + k * 4 + 1], fp[e * 16 + k * 4 + 2], fp[e * 16 + k * 4 + 3]) } }
            quads.append(Foveator.GameQuad(w: qw, h: qh, flags: fl, clip: clip, pixels: base + off + 144, offset: 64 + slot * shmSlot + off + 144))
            off += 144 + qw * qh * 4
        }
        return quads
    }
    private func handleTexture(_ tex: MTLTexture, poseId: UInt32, ew: Int, eh: Int, quads: [Foveator.GameQuad] = [], release: (() -> Void)? = nil) {
        guard ew > 0, eh > 0, let fv = Foveator.shared else { return }
        frames += 1
        if frames == 1 { print("[juego] Primer cuadro recibido: \(ew)x\(eh) por ojo, copia directa en la GPU · se manda \(W)x\(H)") }
        shared.markGameFrame()
        guard shared.beginFrame() else { Perf.shared.addDrop(); return }   // el codificador está atrasado: descartar
        let start = DispatchTime.now().uptimeNanoseconds
        var po: CVPixelBuffer?
        CVPixelBufferPoolCreatePixelBuffer(nil, pool, &po)
        guard let pb = po, fv.warpTexture(tex, ew: ew, eh: eh, rects: eyeRects(), into: pb, quads: quads, onSourceRead: release) else { shared.endFrame(); return }
        Perf.shared.addMac(Double(DispatchTime.now().uptimeNanoseconds - start) / 1e6)
        if fv.lastGpuMs > 0 { Perf.shared.addMacGpu(fv.lastGpuMs) }
        let fn = shared.nextFrameNo(), key = shared.takeKey(), enc = encoder
        hold(pb, poseId); encodeQueue.async { enc.encode(pb, frameNo: fn, poseId: poseId, forceKey: key, start: start) }
    }
    private var vigiaSkip = 0
    private var vigiaPool: CVPixelBufferPool?, vigiaPoolW = 0, vigiaPoolH = 0
    /// La imagen del juego a su tamaño (los dos ojos lado a lado), para la ventana del Modo Centinela: solo copiar filas
    private func vigiaFrame(_ srcPtr: UnsafeRawPointer, isRGBA: Bool, ew: Int, eh: Int) -> CVPixelBuffer? {
        if vigiaPool == nil || vigiaPoolW != ew * 2 || vigiaPoolH != eh {
            let a: [String: Any] = [kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_32BGRA,
                                    kCVPixelBufferWidthKey as String: ew * 2, kCVPixelBufferHeightKey as String: eh,
                                    kCVPixelBufferIOSurfacePropertiesKey as String: [String: Any]()]
            var p: CVPixelBufferPool?
            CVPixelBufferPoolCreate(nil, nil, a as CFDictionary, &p)
            vigiaPool = p; vigiaPoolW = ew * 2; vigiaPoolH = eh
        }
        guard let vp = vigiaPool else { return nil }
        var po: CVPixelBuffer?
        CVPixelBufferPoolCreatePixelBuffer(nil, vp, &po)
        guard let pb = po else { return nil }
        CVPixelBufferLockBaseAddress(pb, [])
        let dst = CVPixelBufferGetBaseAddress(pb)!, dbpr = CVPixelBufferGetBytesPerRow(pb), sbpr = ew * 2 * 4
        if dbpr == sbpr { memcpy(dst, srcPtr, sbpr * eh) }
        else { for y in 0..<eh { memcpy(dst + y * dbpr, srcPtr + y * sbpr, sbpr) } }
        if isRGBA {
            var d1 = vImage_Buffer(data: dst, height: vImagePixelCount(eh), width: vImagePixelCount(ew * 2), rowBytes: dbpr)
            var d2 = d1
            let map: [UInt8] = [2, 1, 0, 3]
            _ = vImagePermuteChannels_ARGB8888(&d1, &d2, map, vImage_Flags(kvImageNoFlags))
        }
        CVPixelBufferUnlockBaseAddress(pb, [])
        return pb
    }

    /// Dónde va la imagen de cada ojo dentro de la imagen completa: todo, o (con el campo de visión recortado) la parte del
    /// centro óptico de cada lente que el juego dibujó. Sale de la vista de cada ojo que manda el Quest (tangentes).
    private func eyeRects() -> [SIMD4<Float>] {
        let k = Float(GameProfiles.shared.activeK)
        // A partial pose cannot turn the 90% game viewport into a full one
        // for a single frame. Preserve the requested scale in both eyes.
        let xr = shared.xr
        guard k < 0.999 else { return Array(repeating: SIMD4<Float>(0,0,1,1),count:2) }
        let centered = SIMD4<Float>((1-k)*0.5,(1-k)*0.5,k,k)
        var rects = [SIMD4<Float>]()
        for e in 0..<2 {
            let b = 1 + e * 11
            guard xr.count > b + 10 else { return [centered,centered] }
            let tl = xr[b + 7], tr = xr[b + 8], td = xr[b + 9], tu = xr[b + 10]
            guard tl < 0, tr > 0, td < 0, tu > 0,
                  tr-tl > 0.1, tu-td > 0.1, (tr-tl).isFinite, (tu-td).isFinite else {
                return [centered,centered]
            }
            rects.append(SIMD4<Float>(-tl/(tr-tl)*(1-k),tu/(tu-td)*(1-k),k,k))
        }
        return rects
    }

}

// MARK: - Cámara de la Mac: seguimiento de la cabeza (Modo Centinela)
// Con la cara que ve la cámara (Vision) se calcula cuánto te moviste desde que se centró: de costado, arriba/abajo,
// hacia la pantalla, y hacia dónde girás la cabeza. Se manda al Quest ~30 veces por segundo.
/// Filtro «One Euro»: quieto cuando no te movés (saca el temblor), rápido cuando te movés de verdad
struct OneEuro {
    var minCutoff: Double, beta: Double
    private var x: Double?, dx = 0.0, t = 0.0
    init(minCutoff: Double, beta: Double) { self.minCutoff = minCutoff; self.beta = beta }
    private static func alpha(_ cutoff: Double, _ dt: Double) -> Double { let tau = 1 / (2 * .pi * cutoff); return 1 / (1 + tau / dt) }
    mutating func reset() { x = nil }
    mutating func f(_ v: Double, _ now: Double) -> Double {
        guard let px = x else { x = v; t = now; return v }
        let dt = max(1e-3, now - t); t = now
        let a = OneEuro.alpha(1.0, dt)
        dx += ((v - px) / dt - dx) * a
        let cutoff = minCutoff + beta * abs(dx)
        let nx = px + (v - px) * OneEuro.alpha(cutoff, dt)
        x = nx
        return nx
    }
}

final class HeadCam: NSObject, AVCaptureVideoDataOutputSampleBufferDelegate {
    static let shared = HeadCam()
    private var session: AVCaptureSession?
    private(set) var preview: AVCaptureVideoPreviewLayer?
    private let q = DispatchQueue(label: "headcam", qos: .userInteractive)
    var send: (String) -> Void = { _ in }
    private var base: (cx: Double, cy: Double, w: Double, yaw: Double, pitch: Double)?
    private var wantRecenter = true
    // filtros: la posición de la cara (centro y tamaño) y el giro
    private var fx = OneEuro(minCutoff: 0.6, beta: 4), fy = OneEuro(minCutoff: 0.6, beta: 4), fw = OneEuro(minCutoff: 0.25, beta: 1)
    private var fyaw = OneEuro(minCutoff: 0.4, beta: 0.8), fpitch = OneEuro(minCutoff: 0.4, beta: 0.8)
    var onPreview: (AVCaptureVideoPreviewLayer) -> Void = { _ in }
    private var lastFace = Date.distantPast
    private var running = false

    func start() {
        guard !running else { return }
        running = true
        wantRecenter = true
        let go = { [self] in
            q.async { [self] in
                guard session == nil else { session?.startRunning(); return }
                guard let dev = AVCaptureDevice.default(for: .video), let input = try? AVCaptureDeviceInput(device: dev) else {
                    print("[vigía] Sin cámara: la cabeza sigue a los controles"); return
                }
                let s = AVCaptureSession()
                s.sessionPreset = .vga640x480
                guard s.canAddInput(input) else { return }
                s.addInput(input)
                let out = AVCaptureVideoDataOutput()
                out.alwaysDiscardsLateVideoFrames = true
                out.setSampleBufferDelegate(self, queue: q)
                if s.canAddOutput(out) { s.addOutput(out) }
                session = s
                DispatchQueue.main.sync {
                    let pl = AVCaptureVideoPreviewLayer(session: s)
                    pl.videoGravity = .resizeAspectFill
                    if let c = pl.connection, c.isVideoMirroringSupported { c.automaticallyAdjustsVideoMirroring = false; c.isVideoMirrored = true }
                    preview = pl
                    onPreview(pl)
                }
                s.startRunning()
                print("[vigía] Cámara de la Mac: siguiendo tu cabeza")
            }
        }
        switch AVCaptureDevice.authorizationStatus(for: .video) {
        case .authorized: go()
        case .notDetermined: AVCaptureDevice.requestAccess(for: .video) { ok in if ok { go() } else { print("[vigía] Sin permiso de cámara") } }
        default: print("[vigía] Sin permiso de cámara (Ajustes del Sistema › Privacidad › Cámara › VRmin Host)")
        }
    }
    func stop() {
        running = false
        q.async { [self] in session?.stopRunning() }
        send("{\"type\":\"vigiahead\",\"ok\":false}")
    }
    func recenter() { q.async { [self] in wantRecenter = true; fx.reset(); fy.reset(); fw.reset(); fyaw.reset(); fpitch.reset() } }

    /// Muñecas vistas por la cámara (posición en la imagen, de 0 a 1, y cuánta confianza): el Quest aprende cómo
    /// se corresponden con la posición de los controles mientras los ve, y las usa cuando deja de verlos
    private var lw = (OneEuro(minCutoff: 1.0, beta: 6), OneEuro(minCutoff: 1.0, beta: 6)), rw = (OneEuro(minCutoff: 1.0, beta: 6), OneEuro(minCutoff: 1.0, beta: 6))
    private func sendWrists(_ o: VNHumanBodyPoseObservation?) {
        let now = CACurrentMediaTime()
        func pt(_ j: VNHumanBodyPoseObservation.JointName, _ f: inout (OneEuro, OneEuro)) -> (Double, Double, Double) {
            guard let o, let p = try? o.recognizedPoint(j), p.confidence > 0.2 else { return (0, 0, 0) }
            return (f.0.f(Double(p.location.x), now), f.1.f(Double(p.location.y), now), Double(p.confidence))
        }
        let l = pt(.leftWrist, &lw), r = pt(.rightWrist, &rw)
        send(String(format: "{\"type\":\"vigiahands\",\"lx\":%.4f,\"ly\":%.4f,\"lc\":%.2f,\"rx\":%.4f,\"ry\":%.4f,\"rc\":%.2f}",
                    l.0, l.1, l.2, r.0, r.1, r.2))
    }

    func captureOutput(_ output: AVCaptureOutput, didOutput sb: CMSampleBuffer, from connection: AVCaptureConnection) {
        guard running, let pb = CMSampleBufferGetImageBuffer(sb) else { return }
        let req = VNDetectFaceRectanglesRequest()
        if #available(macOS 12.0, *) { req.revision = VNDetectFaceRectanglesRequestRevision3 }
        // También las muñecas (el cuerpo): ayudan al visor cuando no ve un control
        let body = VNDetectHumanBodyPoseRequest()
        try? VNImageRequestHandler(cvPixelBuffer: pb, options: [:]).perform([req, body])
        sendWrists(body.results?.first)
        // la cara más grande (la más cerca)
        guard let f = (req.results ?? []).max(by: { $0.boundingBox.width < $1.boundingBox.width }) else {
            if Date().timeIntervalSince(lastFace) > 0.5 { send("{\"type\":\"vigiahead\",\"ok\":false}") }
            return
        }
        lastFace = Date()
        let bb = f.boundingBox
        let now = CACurrentMediaTime()
        let cx = fx.f(Double(bb.midX), now), cy = fy.f(Double(bb.midY), now), w = fw.f(Double(bb.width), now)
        var yawRaw = 0.0, pitchRaw = 0.0
        if #available(macOS 12.0, *) { yawRaw = fyaw.f(f.yaw?.doubleValue ?? 0, now); pitchRaw = fpitch.f(f.pitch?.doubleValue ?? 0, now) }
        // Al centrar se toma cómo te ve la cámara mirando la pantalla del juego: si la cámara está a un costado
        // (en diagonal), ese giro pasa a ser «adelante»
        if wantRecenter || base == nil { base = (cx, cy, w, yawRaw, pitchRaw); wantRecenter = false }
        guard let b = base else { return }
        // Cámara de ≈ 70° de ancho: una cara de 15 cm ocupa 0,107/distancia del ancho de la imagen
        let dist = 0.107 / max(0.03, w), dist0 = 0.107 / max(0.03, b.w)
        let cdx = -(cx - b.cx) * 1.4 * dist         // a la derecha, visto desde la cámara (la imagen está al revés que vos)
        let dy = (cy - b.cy) * 0.79 * dist          // arriba
        // hacia la cámara (sale del tamaño de la cara, lo más ruidoso: zona muerta de 5 cm y a la mitad)
        let rz = dist0 - dist
        let cdz = (abs(rz) < 0.05 ? 0 : rz - (rz > 0 ? 0.05 : -0.05)) * 0.5
        // de la cámara a tu cuerpo: girado lo que estabas girado respecto de la cámara al centrar
        let th = max(-1.1, min(1.1, b.yaw)), c = cos(th), sn = sin(th)
        let dx = cdx * c + cdz * sn, dz = -cdx * sn + cdz * c
        // zona muerta: los movimientos muy chicos (temblor) no cuentan
        func dead(_ v: Double, _ z: Double) -> Double { abs(v) < z ? 0 : v - (v > 0 ? z : -z) }
        // (la distancia sale del tamaño de la cara, que es lo más ruidoso: se usa a la mitad)
        // Más fuerza que lo medido: sentado o parado frente a la Mac te movés menos que en el juego (agacharte, esquivar)
        let gainX = 2.0, gainY = 2.5, gainZ = 1.5
        // Solo la posición (agacharte, inclinarte, esquivar): hacia dónde girás la cabeza NO mueve la vista del juego,
        // porque mirás la pantalla de la Mac (si la vista te siguiera, se iría para el costado)
        send(String(format: "{\"type\":\"vigiahead\",\"ok\":true,\"dx\":%.3f,\"dy\":%.3f,\"dz\":%.3f,\"yaw\":0,\"pitch\":0}",
                    max(-1.5, min(1.5, dead(dx, 0.015) * gainX)), max(-1.2, min(0.6, dead(dy, 0.015) * gainY)), max(-1.0, min(1.0, dz * gainZ))))
    }
}

// MARK: - Modo Centinela
// El visor queda apoyado en el escritorio mirándote y sigue los controles; el juego se ve acá, a pantalla completa
// (el ojo izquierdo de lo que dibuja el juego), con indicaciones encima. Esc o «Salir» lo terminan.
final class VigiaWindow: NSWindow {
    var onEsc: () -> Void = {}
    override var canBecomeKey: Bool { true }
    override func keyDown(with e: NSEvent) { if e.keyCode == 53 { onEsc() } else { super.keyDown(with: e) } }
}

final class Vigia: NSObject, NSWindowDelegate {
    static let shared = Vigia()
    /// Cerrar la ventana (botón rojo) = salir del Modo Centinela
    func windowShouldClose(_ sender: NSWindow) -> Bool { exitPressed(); return false }
    var lastPoseAt = Date.distantPast   // (el visor está mandando su posición: los juegos lo van a encontrar)
    private(set) var on = false { didSet { if on != oldValue { onChange?() } } }
    var onChange: (() -> Void)?   // (el enlace con el juego le vuelve a mandar los ajustes al runtime)
    private var win: VigiaWindow?
    private var image = CALayer()
    private var text = CATextLayer()
    private var held: CVPixelBuffer?
    private let lock = NSLock()
    private var pending: CVPixelBuffer?
    private var scheduled = false
    var onExit: () -> Void = {}

    func set(_ v: Bool) {
        DispatchQueue.main.async { [self] in
            guard v != on else { return }
            on = v
            if v { open() } else { close() }
            print(v ? "[vigía] Modo Centinela: el juego se ve en la Mac" : "[vigía] Modo Centinela terminado")
        }
        if !v { lock.lock(); pending = nil; lock.unlock() }
    }

    func say(_ code0: String) {
        let t: String
        // sin juego todavía: el aviso es abrir un juego
        let code = (code0 == "sincalibrar" && !hadFrames) ? "esperando" : code0
        if code == "listo" || code == "recentrado" { HeadCam.shared.recenter() }
        switch code {
        case "calibrar": t = tr("Centrando en 3 segundos: mirá la pantalla donde ves el juego, con los dos controles delante del pecho", "Centering in 3 seconds: look at the screen where you see the game, with both controllers in front of your chest")
        case "listo": t = tr("¡Listo! Centrado: adelante en el juego es hacia el visor", "Done! Centered: forward in the game is toward the headset")
        case "sincontroles": t = tr("El visor no ve los dos controles: ponete delante del visor, a 1–2 m, con los controles a la vista (si alguno no responde, apretá un botón)", "The headset can't see both controllers: stand in front of it, 1–2 m away, with the controllers in view (if one doesn't respond, press a button)")
        case "sincalibrar": t = tr("Si el juego mira para otro lado o te ves desde afuera: mirá al visor con los controles delante del pecho y mantené el botón de menú izquierdo (centra y calibra)", "If the game faces the wrong way or you see yourself from outside: look at the headset with the controllers in front of your chest and hold the left menu button (centers and calibrates)")
        case "sintracking": t = tr("El visor perdió el seguimiento (no sabe dónde está): asegurate de que vea la habitación con luz; si sigue, levantalo, mové un poco la cabeza con él y volvé a apoyarlo", "The headset lost tracking: make sure it sees a lit room; if it continues, pick it up, move it around a bit and set it down again")
        case "dormidoizq": t = tr("El control izquierdo parece dormido: apretá cualquier botón para despertarlo", "The left controller seems asleep: press any button to wake it")
        case "dormidoder": t = tr("El control derecho parece dormido: apretá cualquier botón para despertarlo", "The right controller seems asleep: press any button to wake it")
        case "esperando": t = tr("Modo Centinela listo. Abrí un juego desde VRmin Host (Jugar): se va a ver acá", "Sentinel Mode ready. Open a game from VRmin Host (Play): it will show here")
        case "recentrado": t = tr("Centrado: adelante en el juego es hacia el visor", "Centered: forward in the game is toward the headset")
        default: t = code
        }
        DispatchQueue.main.async { [self] in
            text.string = t
            text.opacity = 1
            let id = UUID(); lastSayId = id
            DispatchQueue.main.asyncAfter(deadline: .now() + (code == "listo" ? 4 : 8)) { [self] in if lastSayId == id && code != "calibrar" && code != "esperando" { text.opacity = 0.0 } }
        }
    }
    private var lastSayId = UUID()

    private func open() {
        guard let scr = NSScreen.main else { return }
        hadFrames = false; launching = ""; gamesKey = ""
        // Ventana normal (se mueve a otro monitor, se agranda o se pone a pantalla completa con el botón verde)
        let size = NSSize(width: min(1440, scr.visibleFrame.width * 0.85), height: min(1440, scr.visibleFrame.width * 0.85) / 1.54)
        let w = VigiaWindow(contentRect: NSRect(origin: .zero, size: size), styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
        w.title = tr("VRmin · Modo Centinela", "VRmin · Sentinel Mode")
        w.backgroundColor = .black
        w.isReleasedWhenClosed = false
        w.collectionBehavior = [.fullScreenPrimary]
        w.delegate = self
        w.center()
        w.setFrameAutosaveName("VRminVigia")   // (recuerda dónde la dejaste)
        w.onEsc = { [weak self] in self?.exitPressed() }
        let v = NSView(frame: NSRect(origin: .zero, size: size))
        v.wantsLayer = true
        v.layer?.backgroundColor = NSColor.black.cgColor
        image = CALayer()
        image.frame = v.bounds
        // El juego dibuja cada ojo cuadrado pero con un campo de visión de pantalla (≈ 1,54:1): se estira a toda la
        // pantalla para que quede con sus proporciones reales
        image.contentsGravity = .resize
        image.minificationFilter = .trilinear; image.magnificationFilter = .linear
        image.contentsRect = CGRect(x: 0, y: 0, width: 0.5, height: 1)   // ojo izquierdo
        image.autoresizingMask = [.layerWidthSizable, .layerHeightSizable]
        v.layer?.addSublayer(image)
        text = CATextLayer()
        text.contentsScale = scr.backingScaleFactor
        text.fontSize = 22
        text.foregroundColor = NSColor.white.cgColor
        text.backgroundColor = NSColor(white: 0, alpha: 0.6).cgColor
        text.cornerRadius = 10
        text.isWrapped = true
        text.alignmentMode = .center
        text.frame = CGRect(x: size.width * 0.1, y: 24, width: size.width * 0.8, height: 64)
        text.autoresizingMask = [.layerWidthSizable]
        v.layer?.addSublayer(text)
        let b = NSButton(title: tr("Salir del Modo Centinela (Esc)", "Exit Sentinel Mode (Esc)"), target: self, action: #selector(exitButton))
        b.bezelStyle = .rounded
        b.sizeToFit()
        b.frame.origin = CGPoint(x: size.width - b.frame.width - 16, y: size.height - b.frame.height - 12)
        b.autoresizingMask = [.minXMargin, .minYMargin]
        v.addSubview(b)
        // Lista de juegos (mientras todavía no hay juego): se elige acá mismo, con el mouse
        let list = NSStackView()
        list.orientation = .vertical
        list.alignment = .centerX
        list.spacing = 10
        list.translatesAutoresizingMaskIntoConstraints = false
        v.addSubview(list)
        NSLayoutConstraint.activate([list.centerXAnchor.constraint(equalTo: v.centerXAnchor), list.centerYAnchor.constraint(equalTo: v.centerYAnchor)])
        gamesView = list
        refreshGames()
        // Cámara de la Mac: sigue tu cabeza (de verdad) mientras el visor apoyado sigue los controles
        let cam = HeadCam.shared
        let attach: (AVCaptureVideoPreviewLayer) -> Void = { [weak v] pl in
            guard let v else { return }
            pl.removeFromSuperlayer()
            pl.frame = CGRect(x: 16, y: 100, width: 240, height: 180)
            pl.autoresizingMask = [.layerMaxXMargin, .layerMaxYMargin]
            pl.cornerRadius = 10; pl.masksToBounds = true
            pl.zPosition = 10
            pl.isHidden = UserDefaults.standard.bool(forKey: "vigiaCamHidden")
            v.layer?.addSublayer(pl)
        }
        cam.onPreview = attach
        if let pl = cam.preview { attach(pl) }
        cam.start()
        let cb = NSButton(title: UserDefaults.standard.bool(forKey: "vigiaCamHidden") ? tr("Mostrar cámara", "Show camera") : tr("Ocultar cámara", "Hide camera"), target: self, action: #selector(toggleCam(_:)))
        cb.bezelStyle = .rounded
        cb.sizeToFit()
        cb.frame.origin = CGPoint(x: 16, y: 64)
        cb.autoresizingMask = [.maxXMargin, .maxYMargin]
        v.addSubview(cb)
        w.contentView = v
        w.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
        win = w
        say("esperando")
        proximity(true)
        lastFrameAt = Date(); hadFrames = false
        watch?.invalidate()
        watch = Timer.scheduledTimer(withTimeInterval: 2, repeats: true) { [weak self] _ in
            guard let self, self.on else { return }
            // Se cerró el juego (sin cuadros hace 6 s): se termina el Modo Centinela y el sensor vuelve a la normalidad
            // (solo si ya hubo un juego: con «Solo Modo Centinela» se puede empezar antes de abrir el juego)
            // Se cerró el juego: el Modo Centinela sigue (se sale a mano); vuelve la lista de juegos
            if self.hadFrames && Date().timeIntervalSince(self.lastFrameAt) > 5 {
                self.hadFrames = false; self.launching = ""; self.gamesKey = ""
                self.image.contents = nil; self.held = nil
                self.gamesView?.isHidden = false
            }
            // Mientras el juego sigue abierto: se vuelve a avisar cada minuto (por si el visor se reinició)
            if Date().timeIntervalSince(self.proxAt) > 30 { self.proximity(true) }
            self.refreshGames()
        }
    }
    private var watch: Timer?
    private var gamesView: NSStackView?
    var listGames: () -> [Lobby.GameEntry] = { [] }   // (se conectan abajo, cuando existe la sala)
    var launchGame: (InMsg) -> Void = { _ in }
    private var gamesKey = ""
    private var launching = ""

    /// Lista de juegos de la biblioteca: un botón por juego (se esconde cuando ya se ve el juego)
    private func refreshGames() {
        guard let list = gamesView else { return }
        if hadFrames { list.isHidden = true; return }
        renderQueue.async {
            let gs = self.listGames()
            DispatchQueue.main.async { [self] in
                let ready = Date().timeIntervalSince(lastPoseAt) < 2
                let key = gs.map { $0.id }.joined(separator: ",") + launching + "\(ready)"
                guard key != gamesKey, let list = gamesView else { return }
                gamesKey = key
                list.arrangedSubviews.forEach { $0.removeFromSuperview() }
                let t = NSTextField(labelWithString: !launching.isEmpty ? tr("Abriendo \(launching)…", "Opening \(launching)…")
                    : !ready ? tr("Esperando al visor…", "Waiting for the headset…") : gs.isEmpty ? tr("Todavía no hay juegos: instalalos desde Steam", "No games yet: install them from Steam") : tr("Elegí un juego", "Pick a game"))
                t.font = .systemFont(ofSize: 30, weight: .bold); t.textColor = .white
                list.addArrangedSubview(t)
                if !ready && launching.isEmpty {
                    // sin el visor mandando su posición, el juego abriría como si no hubiera visor (negro o sin VR)
                    let h = NSTextField(wrappingLabelWithString: tr("Los juegos se pueden abrir cuando el visor esté listo. Si tarda, tocá «Empezar» en VRmin Host otra vez o apretá una vez el botón de encendido del visor.", "Games can be opened once the headset is ready. If it takes long, click “Start” in VRmin Host again or press the headset's power button once."))
                    h.textColor = .lightGray; h.alignment = .center; h.preferredMaxLayoutWidth = 520
                    list.addArrangedSubview(h)
                }
                guard launching.isEmpty, ready else { return }
                // En orden alfabético, con la imagen de cada juego (de Steam), de a 3 por fila
                let sorted = gs.sorted { $0.name.localizedCaseInsensitiveCompare($1.name) == .orderedAscending }
                var row: NSStackView?
                for (i, g) in sorted.enumerated() {
                    if i % 3 == 0 {
                        let r = NSStackView(); r.orientation = .horizontal; r.spacing = 14; r.alignment = .top
                        list.addArrangedSubview(r); row = r
                    }
                    let b = NSButton(title: g.name, target: self, action: #selector(pickGame(_:)))
                    b.isBordered = false
                    b.imagePosition = .imageAbove
                    b.font = .systemFont(ofSize: 14, weight: .semibold)
                    b.contentTintColor = .white
                    b.attributedTitle = NSAttributedString(string: g.name, attributes: [.foregroundColor: NSColor.white, .font: NSFont.systemFont(ofSize: 14, weight: .semibold)])
                    b.identifier = NSUserInterfaceItemIdentifier(g.id)
                    b.image = gameImage(g.id) { [weak b] img in b?.image = img }
                    b.widthAnchor.constraint(equalToConstant: 240).isActive = true
                    row?.addArrangedSubview(b)
                }
            }
        }
    }
    /// Imagen del juego (la cabecera de Steam, 460×215): de la memoria, o se baja una vez
    private var imgCache: [String: NSImage] = [:]
    private func gameImage(_ id: String, _ done: @escaping (NSImage) -> Void) -> NSImage {
        let size = NSSize(width: 240, height: 112)
        if let c = imgCache[id] { return c }
        let ph = NSImage(size: size, flipped: false) { r in NSColor(white: 1, alpha: 0.08).setFill(); NSBezierPath(roundedRect: r, xRadius: 8, yRadius: 8).fill(); return true }
        if let u = URL(string: "https://cdn.cloudflare.steamstatic.com/steam/apps/\(id)/header.jpg") {
            URLSession.shared.dataTask(with: u) { [weak self] d, _, _ in
                guard let d, let src = NSImage(data: d) else { return }
                let img = NSImage(size: size, flipped: false) { r in
                    NSBezierPath(roundedRect: r, xRadius: 8, yRadius: 8).addClip(); src.draw(in: r); return true }
                DispatchQueue.main.async { self?.imgCache[id] = img; done(img) }
            }.resume()
        }
        return ph
    }
    @objc private func pickGame(_ b: NSButton) {
        guard let id = b.identifier?.rawValue,
              let m = try? JSONDecoder().decode(InMsg.self, from: Data("{\"type\":\"launch\",\"game\":\"\(id)\"}".utf8)) else { return }
        launching = b.title
        refreshGames()
        renderQueue.async { self.launchGame(m) }
        // si en un rato no aparece el juego, vuelve la lista

    }
    private var lastFrameAt = Date()
    private var hadFrames = false
    private var proxAt = Date.distantPast

    @objc private func toggleCam(_ b: NSButton) {
        guard let pl = HeadCam.shared.preview else { return }
        pl.isHidden.toggle()
        UserDefaults.standard.set(pl.isHidden, forKey: "vigiaCamHidden")
        b.title = pl.isHidden ? tr("Mostrar cámara", "Show camera") : tr("Ocultar cámara", "Hide camera")
        b.sizeToFit()
    }
    private func close() {
        HeadCam.shared.stop()
        HeadCam.shared.preview?.removeFromSuperlayer()
        watch?.invalidate(); watch = nil
        win?.orderOut(nil); win = nil
        gamesView = nil; launching = ""; gamesKey = ""
        held = nil
        proximity(false)
    }

    @objc private func exitButton() { exitPressed() }
    private func exitPressed() { set(false); onExit() }

    /// Cuadro nuevo del juego (desde el hilo del juego): se muestra en el próximo paso del hilo principal
    func show(_ pb: CVPixelBuffer) {
        lock.lock(); pending = pb; let go = !scheduled; scheduled = true; lock.unlock()
        guard go else { return }
        DispatchQueue.main.async { [self] in
            lock.lock(); let p = pending; pending = nil; scheduled = false; lock.unlock()
            lastFrameAt = Date()
            if !hadFrames { hadFrames = true; gamesView?.isHidden = true }
            guard on, let p = p, let surf = CVPixelBufferGetIOSurface(p)?.takeUnretainedValue() else { return }
            CATransaction.begin(); CATransaction.setDisableActions(true)
            image.contents = surf
            CATransaction.commit()
            held = p   // (se guarda hasta el próximo, para que el codificador no lo reuse mientras se ve)
        }
    }

    /// Si el Quest está conectado por cable con el modo desarrollador y adb autorizado: que no se apague la pantalla
    /// al sacarte el visor (sin modo desarrollador no hay forma: hay que tapar el sensor)
    private func proximity(_ keepOn: Bool) {
        // (primero el que instala VRmin Host con un botón: <datos>/herramientas/platform-tools/adb)
        let data = ProcessInfo.processInfo.environment["QVB_DATA"] ?? (NSHomeDirectory() + "/Library/Application Support/QuestVRBridge")
        let cands = [data + "/herramientas/platform-tools/adb", "/opt/homebrew/bin/adb", "/usr/local/bin/adb", NSHomeDirectory() + "/Library/Android/sdk/platform-tools/adb"]
        guard let adb = cands.first(where: { FileManager.default.isExecutableFile(atPath: $0) }) else {
            if keepOn && proxAt == .distantPast { print("[vigía] Sin adb: para que el visor no apague la pantalla, instalá las herramientas en VRmin Host (o tapá el sensor)") }
            proxAt = Date(); return
        }
        if keepOn { proxAt = Date() } else { proxAt = .distantPast }
        DispatchQueue.global(qos: .utility).async {
            let args = keepOn ? ["shell", "am", "broadcast", "-a", "com.oculus.vrpowermanager.prox_close"]
                              : ["shell", "am", "broadcast", "-a", "com.oculus.vrpowermanager.automation_disable"]
            let p = Process(); p.executableURL = URL(fileURLWithPath: adb); p.arguments = args
            p.standardOutput = FileHandle.nullDevice; p.standardError = FileHandle.nullDevice
            do { try p.run(); p.waitUntilExit(); print("[vigía] adb: sensor de proximidad " + (keepOn ? "ignorado" : "normal") + " (código \(p.terminationStatus))") }
            catch { }
            if keepOn {   // (y que no se duerma: si el visor apagó la pantalla, los controles dejan de responder)
                let w = Process(); w.executableURL = URL(fileURLWithPath: adb); w.arguments = ["shell", "input", "keyevent", "KEYCODE_WAKEUP"]
                w.standardOutput = FileHandle.nullDevice; w.standardError = FileHandle.nullDevice
                try? w.run(); w.waitUntilExit()
            }
        }
    }
}

// MARK: - Sonido de los juegos (Wine) -> Quest
// Usa los "process taps" de Core Audio (macOS 14.2+): escucha solo los procesos de Wine,
// sin drivers virtuales. El sonido se manda como PCM de 16 bits en bloques de 20 ms.
func caRead<T>(_ obj: AudioObjectID, _ sel: AudioObjectPropertySelector, _ value: T,
               scope: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal) -> T? {
    var addr = AudioObjectPropertyAddress(mSelector: sel, mScope: scope, mElement: kAudioObjectPropertyElementMain)
    var size = UInt32(MemoryLayout<T>.size)
    var v = value
    let err = withUnsafeMutablePointer(to: &v) { AudioObjectGetPropertyData(obj, &addr, 0, nil, &size, $0) }
    return err == noErr ? v : nil
}

// Solo la salida predeterminada si macOS admite volumen principal por software.
// No cambiar la ruta, desmutear ni controlar una pantalla HDMI de volumen fijo.
private func macOutputVolume(_ requested: Float? = nil) -> Int {
    guard let device = caRead(AudioObjectID(kAudioObjectSystemObject),
        kAudioHardwarePropertyDefaultOutputDevice, AudioObjectID(kAudioObjectUnknown)),
        device != kAudioObjectUnknown else { return -1 }
    let scope = kAudioObjectPropertyScopeOutput
    for selector in [kAudioHardwareServiceDeviceProperty_VirtualMainVolume, kAudioDevicePropertyVolumeScalar] {
        var address = AudioObjectPropertyAddress(mSelector:selector, mScope:scope, mElement:kAudioObjectPropertyElementMain)
        var writable: DarwinBoolean = false
        guard AudioObjectHasProperty(device,&address),
              AudioObjectIsPropertySettable(device,&address,&writable)==noErr, writable.boolValue else { continue }
        if var volume = requested {
            guard volume.isFinite, (0...1).contains(volume),
                  AudioObjectSetPropertyData(device,&address,0,nil,UInt32(MemoryLayout<Float>.size),&volume)==noErr else { return -1 }
        }
        if let scalar = caRead(device,selector,Float(0),scope:scope), scalar.isFinite {
            return Int((max(0,min(1,scalar))*100).rounded())
        }
    }
    return -1
}

@available(macOS 14.2, *)
final class AudioTap {
    private let link: Link
    private let gameMute: Bool
    private var muteMac: Bool
    private var global = false
    var deskActive: () -> Bool = { false }   // hay una ventana del Quest conectada mirando la Mac
    var gameActive: () -> Bool = { false }
    private let ioQueue = DispatchQueue(label: "audio-io", qos: .userInteractive)
    private let sendQueue = DispatchQueue(label: "audio-send", qos: .userInteractive)
    private var tapID = AudioObjectID(kAudioObjectUnknown)
    private var aggID = AudioObjectID(kAudioObjectUnknown)
    private var procID: AudioDeviceIOProcID?
    private var current: [AudioObjectID] = []
    private var rate: Double = 48000
    private var channels = 2
    private var interleaved = true
    // Acumulador (solo se usa en ioQueue)
    private var acc: [Int16] = []
    private var peak: Float = 0
    private let peakLock = NSLock()
    private var silentSince: UInt64 = 0
    private var warnedSilent = false
    private var receivedSignal = false
    private var sentChunks = 0, quietChunks = 0
    private var tapDesc: CATapDescription?
    private var retargetFails = false   // (esta Mac no deja cambiar la lista: no se vuelve a intentar)

    var gameEnabled = true   // VR_AUDIO=0: el sonido de los juegos queda en la Mac
    init(link: Link, muteMac: Bool) { self.link = link; self.gameMute = muteMac; self.muteMac = muteMac }

    /// Procesos de Wine que usan audio (cualquier Wine: el del prototipo o el de GameHub), y Alyx ARM64, que va sin Wine
    private func wineProcesses() -> [AudioObjectID] {
        let sys = AudioObjectID(kAudioObjectSystemObject)
        var addr = AudioObjectPropertyAddress(mSelector: kAudioHardwarePropertyProcessObjectList,
                                              mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain)
        var size: UInt32 = 0
        guard AudioObjectGetPropertyDataSize(sys, &addr, 0, nil, &size) == noErr, size > 0 else { return [] }
        var ids = [AudioObjectID](repeating: 0, count: Int(size) / MemoryLayout<AudioObjectID>.size)
        guard AudioObjectGetPropertyData(sys, &addr, 0, nil, &size, &ids) == noErr else { return [] }
        var out: [AudioObjectID] = []
        for id in ids {
            guard let pid = caRead(id, kAudioProcessPropertyPID, pid_t(0)), pid > 0 else { continue }
            var buf = [CChar](repeating: 0, count: 4096)
            if proc_pidpath(pid, &buf, UInt32(buf.count)) > 0 {
                let path = String(cString: buf).lowercased()
                if path.contains("wine") || path.hasSuffix("/alyx_host") { out.append(id) }
            }
        }
        return out.sorted()
    }

    func start() {
        Thread.detachNewThread { [self] in
            var lastKey = ""
            var retries = 0, retryIn = 0
            while true {
                // Con un juego: solo el sonido de Wine (según el ajuste de juegos).
                // Sin juego, si se eligió escuchar el escritorio en el visor: todo el sonido de la Mac.
                let wantGlobal = !gameActive() && DESK_AUDIO != 0 && deskActive()
                let procs = wantGlobal ? [] : (gameEnabled && !Vigia.shared.on ? wineProcesses() : [])   // (Modo Centinela: el sonido queda en la Mac)
                let mute = wantGlobal ? DESK_AUDIO == 1 : gameMute
                let output = wantGlobal ? caRead(AudioObjectID(kAudioObjectSystemObject),
                    kAudioHardwarePropertyDefaultOutputDevice, AudioObjectID(kAudioObjectUnknown)) : nil
                let key = "\(wantGlobal)|\(mute)|\(procs)|\(output ?? 0)"
                if key != lastKey { retries = 0; retryIn = 0 }
                if key != lastKey && !wantGlobal && !global && mute == muteMac && retarget(procs) { lastKey = key }
                if key != lastKey || (wantGlobal && aggID == kAudioObjectUnknown && retries < 3 && retryIn <= 0) {
                    lastKey = key
                    stopTap()
                    current = procs; global = wantGlobal; muteMac = mute
                    if wantGlobal || !procs.isEmpty { startTap(procs) }
                    if wantGlobal && aggID == kAudioObjectUnknown { retries += 1; retryIn = retries * 5 }
                }
                if retryIn > 0 { retryIn -= 1 }
                checkSilence()
                sleep(1)
            }
        }
    }

    /// Apareció o se fue un proceso de Wine: se cambia la lista de la captura que ya anda. (Antes se desarmaba y se creaba
    /// otro dispositivo de sonido cada vez, unas 10 veces mientras abre un juego, y el sonido se cortaba)
    private func retarget(_ procs: [AudioObjectID]) -> Bool {
        guard !retargetFails, aggID != kAudioObjectUnknown, !procs.isEmpty, var desc = tapDesc else { return false }
        desc.processes = procs
        var addr = AudioObjectPropertyAddress(mSelector: kAudioTapPropertyDescription,
                                              mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain)
        let err = AudioObjectSetPropertyData(tapID, &addr, 0, nil, UInt32(MemoryLayout<CATapDescription>.size), &desc)
        guard err == noErr else { retargetFails = true; print("[audio] No se pudo cambiar la lista de procesos (error \(err)): se arma de nuevo"); return false }
        current = procs
        print("[audio] Sonido de Wine: ahora \(procs.count) proceso(s), sin cortar")
        return true
    }

    private func stopTap() {
        if global && aggID != kAudioObjectUnknown { print("[audio] Fin del audio del escritorio") }
        if aggID != kAudioObjectUnknown {
            AudioDeviceStop(aggID, procID)
            if let p = procID { AudioDeviceDestroyIOProcID(aggID, p) }
            AudioHardwareDestroyAggregateDevice(aggID)
        }
        if tapID != kAudioObjectUnknown { AudioHardwareDestroyProcessTap(tapID) }
        aggID = AudioObjectID(kAudioObjectUnknown); tapID = AudioObjectID(kAudioObjectUnknown); procID = nil
        tapDesc = nil
    }

    private func startTap(_ procs: [AudioObjectID]) {
        let desc = global ? CATapDescription(stereoGlobalTapButExcludeProcesses: []) : CATapDescription(stereoMixdownOfProcesses: procs)
        desc.uuid = UUID()
        desc.name = "QuestVRBridge"
        desc.isPrivate = true
        desc.muteBehavior = muteMac ? .mutedWhenTapped : .unmuted
        var tap = AudioObjectID(kAudioObjectUnknown)
        var err = AudioHardwareCreateProcessTap(desc, &tap)
        guard err == noErr else { print("[audio] No se pudo capturar el sonido (error \(err))"); return }
        tapID = tap; tapDesc = desc
        guard let fmt = caRead(tap, kAudioTapPropertyFormat, AudioStreamBasicDescription()) else {
            print("[audio] No se pudo leer el formato del sonido"); stopTap(); return
        }
        guard (8000...192000).contains(fmt.mSampleRate), fmt.mChannelsPerFrame > 0, fmt.mFormatID == kAudioFormatLinearPCM, fmt.mFormatFlags & kAudioFormatFlagIsFloat != 0, fmt.mBitsPerChannel == 32 else {
            print("[audio] Formato de sonido inesperado (\(fmt.mFormatID) \(fmt.mBitsPerChannel) bits)"); stopTap(); return
        }
        rate = fmt.mSampleRate
        channels = max(1, Int(fmt.mChannelsPerFrame))
        interleaved = fmt.mFormatFlags & kAudioFormatFlagIsNonInterleaved == 0

        var agg: [String: Any] = [
            kAudioAggregateDeviceNameKey: "QuestVRBridge-Audio",
            kAudioAggregateDeviceUIDKey: UUID().uuidString,
            kAudioAggregateDeviceIsPrivateKey: true,
            kAudioAggregateDeviceIsStackedKey: false,
            kAudioAggregateDeviceTapAutoStartKey: true,
            kAudioAggregateDeviceTapListKey: [[kAudioSubTapDriftCompensationKey: true,
                                               kAudioSubTapUIDKey: desc.uuid.uuidString]],
        ]
        // Escritorio: el tap estéreo es la única entrada. Un monitor o interfaz dúplex
        // puede anteponer sus propios canales (incluso un micrófono) al audio del tap.
        if !global {
            let sys = AudioObjectID(kAudioObjectSystemObject)
            guard let outDev = caRead(sys, kAudioHardwarePropertyDefaultSystemOutputDevice, AudioObjectID(kAudioObjectUnknown)),
                  let uid = caRead(outDev, kAudioDevicePropertyDeviceUID, "" as CFString) else {
                print("[audio] No encontré la salida de sonido de la Mac"); stopTap(); return
            }
            agg[kAudioAggregateDeviceMainSubDeviceKey] = uid
            agg[kAudioAggregateDeviceSubDeviceListKey] = [[kAudioSubDeviceUIDKey: uid]]
        }
        var aggOut = AudioObjectID(kAudioObjectUnknown)
        err = AudioHardwareCreateAggregateDevice(agg as CFDictionary, &aggOut)
        guard err == noErr else { print("[audio] No se pudo crear el dispositivo de captura (error \(err))"); stopTap(); return }
        aggID = aggOut
        // El sonido llega al ritmo de la salida de la Mac (el dispositivo principal), no al del formato del tap:
        // si la Mac está en 44,1 kHz y se avisaba 48 kHz, el Quest se quedaba sin sonido cada ≈ 2 s (un corte)
        if let nominal = caRead(aggOut, kAudioDevicePropertyNominalSampleRate, Float64(0)), (8000...192000).contains(nominal), abs(nominal - rate) > 1 {
            print("[audio] La salida de la Mac va a \(Int(nominal)) Hz (el tap decía \(Int(rate)) Hz): se usa \(Int(nominal)) Hz")
            rate = nominal
        }
        ioQueue.sync { acc.removeAll(keepingCapacity: true); sentChunks = 0; quietChunks = 0 }
        peakLock.lock(); peak = 0; peakLock.unlock()
        warnedSilent = false; receivedSignal = false
        err = AudioDeviceCreateIOProcIDWithBlock(&procID, aggID, ioQueue) { [weak self] _, inData, _, _, _ in
            self?.process(inData)
        }
        guard err == noErr else { print("[audio] Error preparando la captura (\(err))"); stopTap(); return }
        err = AudioDeviceStart(aggID, procID)
        guard err == noErr else { print("[audio] Error iniciando la captura (\(err))"); stopTap(); return }
        silentSince = DispatchTime.now().uptimeNanoseconds
        print((global ? "[audio] Capturando el escritorio de la Mac (\(Int(rate)) Hz)"
                      : "[audio] Enviando el sonido de Wine al Quest (\(procs.count) proceso(s), \(Int(rate)) Hz)")
              + (muteMac ? " · la Mac queda en silencio mientras tanto" : ""))
    }

    /// Corre en ioQueue: convierte a 16 bits estéreo intercalado y manda bloques de 20 ms
    private func process(_ inData: UnsafePointer<AudioBufferList>) {
        let abl = UnsafeMutableAudioBufferListPointer(UnsafeMutablePointer(mutating: inData))
        guard abl.count > 0, let d0 = abl[0].mData else { return }
        var localPeak: Float = 0
        func put(_ l: Float, _ r: Float) {
            localPeak = max(localPeak, abs(l), abs(r))
            acc.append(Int16(max(-1, min(1, l)) * 32767))
            acc.append(Int16(max(-1, min(1, r)) * 32767))
        }
        if interleaved {
            let ch = channels
            let p = d0.assumingMemoryBound(to: Float.self)
            let frames = Int(abl[0].mDataByteSize) / (4 * ch)
            for i in 0..<frames { put(p[i * ch], ch > 1 ? p[i * ch + 1] : p[i * ch]) }
        } else {
            let pl = d0.assumingMemoryBound(to: Float.self)
            let right = channels > 1 ? 1 : 0
            guard abl.count > right, let dr = abl[right].mData else { return }
            let pr = dr.assumingMemoryBound(to: Float.self)
            let frames = Int(min(abl[0].mDataByteSize, abl[right].mDataByteSize)) / 4
            for i in 0..<frames { put(pl[i], pr[i]) }
        }
        peakLock.lock(); peak = max(peak, localPeak); peakLock.unlock()
        let chunk = Int(rate / 50) * 2           // 20 ms, 2 canales
        while acc.count >= chunk {
            // Después de 3 s de silencio no se manda más hasta que suene algo (Steam abierto sin juego mandaba silencio
            // 50 veces por segundo todo el tiempo)
            quietChunks = acc[..<chunk].allSatisfy { $0 == 0 } ? quietChunks + 1 : 0
            if quietChunks > 150 { acc.removeFirst(chunk); continue }
            var payload = Data([2, 0, 0, 0])
            var rBE = UInt32(rate).bigEndian
            payload.append(Data(bytes: &rBE, count: 4))
            acc.withUnsafeBufferPointer { payload.append(UnsafeBufferPointer(start: $0.baseAddress, count: chunk)) }
            acc.removeFirst(chunk)
            let link = self.link
            sentChunks += 1
            sendQueue.async { link.send(payload) }
        }
    }

    /// Si hay juego pero solo llega silencio, casi seguro falta el permiso de grabación de audio
    private func checkSilence() {
        guard aggID != kAudioObjectUnknown else { return }
        peakLock.lock(); let p = peak; peak = 0; peakLock.unlock()
        let now = DispatchTime.now().uptimeNanoseconds
        if p > 0.0001 {
            if global && !receivedSignal {
                print("[audio] Señal de audio del escritorio detectada")
                receivedSignal = true
            }
            silentSince = now; warnedSilent = false; return
        }
        if !warnedSilent && now - silentSince > 20_000_000_000 {
            warnedSilent = true
            if global {
                receivedSignal = false
                let chunks = ioQueue.sync { sentChunks }
                print("[audio] Escritorio sin señal durante 20 s (\(chunks) bloques PCM). Si hay audio en la Mac, revisá el permiso de grabación de audio del sistema para VRmin Host.")
                return
            }
            print("[audio] Llevo 20 s recibiendo silencio de Wine. Si el juego debería sonar: Ajustes del Sistema >"
                  + " Privacidad y seguridad > Grabación de pantalla y audio del sistema > activá \"VRmin Host\" y volvé a abrirlo")
        }
    }
}

// MARK: - Sala de inicio (lo que se ve en el visor cuando no hay un juego abierto)
// Lista de juegos instalados (se apunta con el control y se aprieta el gatillo) y,
// opcionalmente, una pantalla con el escritorio de la Mac que se puede usar con el control.

let LOBBY_NOT_GAMES: Set<String> = ["228980", "250820", "1070560", "1391110", "1628350"]
/// SteamVR (su número de Steam): no es un juego, pero va primero en la lista para abrirlo solo (abrir_steamvr.sh)
let STEAMVR_APPID = "250820"

struct LobbyQuad { var corners: [SIMD4<Float>]; let texture: MTLTexture }

@available(macOS 13.0, *)
final class DesktopCapture: NSObject, SCStreamOutput {
    private var currentConfig:SCStreamConfiguration?
    func refreshRate(limit: Int? = nil) {
        lock.lock()
        if let limit { maxFPS = limit }
        guard let s=stream, let cfg=currentConfig, !stopped else {lock.unlock();return}
        cfg.minimumFrameInterval=CMTime(value:1,timescale:CMTimeScale(min(maxFPS,DESK_FPS)))
        lock.unlock()
        s.updateConfiguration(cfg) { error in
            if let error { print("[escritorio] FPS: "+error.localizedDescription) }
        }
    }
    /// El puntero, adentro del video o no. Mientras la captura arranca, macOS ignora el cambio sin dar error (se veían dos
    /// punteros): se anota, y se aplica apenas arrancó
    func showCursor(_ on: Bool) {
        lock.lock()
        cursor = on
        guard started, let s = stream, let cfg = currentConfig, !stopped, cfg.showsCursor != on else { lock.unlock(); return }
        cfg.showsCursor = on
        lock.unlock()
        s.updateConfiguration(cfg) { error in
            if let error { print("[escritorio] Puntero: " + error.localizedDescription) }
        }
    }
    private var stream: SCStream?
    private var stopped = false, started = false
    private let lock = NSLock()
    private var latest: CVPixelBuffer?
    private(set) var bounds = CGRect(x: 0, y: 0, width: 1, height: 1)
    /// VRmin OS: la resolución real de esa pantalla, si se sabe (el monitor virtual recién cambiado de tamaño)
    var pixelSize: CGSize?
    private let queue = DispatchQueue(label: "desktop-capture", qos: .userInteractive)
    var failed: String?
    var onFrame: ((CVPixelBuffer) -> Void)?
    var displayID: CGDirectDisplayID = CGMainDisplayID()
    /// VRmin OS: capturada ya en el formato del video (4:2:0, 1,5 bytes por píxel en vez de 4): se mueve casi tres veces
    /// menos memoria y el codificador no la convierte. (La sala vieja la dibuja la Mac: esa necesita BGRA)
    var yuv = true
    /// (VRmin OS: sin el puntero: el visor lo dibuja solo, en cada cuadro —ver CursorFeed—)
    var maxFPS = 120
    var cursor = true
    /// (VRmin OS: la pantalla principal del visor: si la suya no aparece, se muestra la principal en vez de quedarse sin imagen)
    var wideDesktop = false
    var orMain = false
    var followMain = false   // (no una en particular: la que sea la principal)
    private var tries = 0

    func start() {
        SCShareableContent.getExcludingDesktopWindows(false, onScreenWindowsOnly: true) { [self] content, err in
            lock.lock(); let cancelled = stopped; lock.unlock()
            if cancelled { return }
            // (la principal: recién quitada la ultra ancha, macOS todavía contesta esa. Se mira de nuevo en cada intento, y no
            //  se espera a una que ya no va a volver: eran 4 s con la imagen vieja en el visor)
            if followMain {
                displayID = CGMainDisplayID()
                if CGDisplayIsOnline(displayID) == 0 || content?.displays.contains(where: { $0.displayID == displayID }) == false, tries < 40 {
                    tries += 1
                    DispatchQueue.global().asyncAfter(deadline: .now() + 0.1) { self.start() }
                    return
                }
            }
            // Un monitor virtual recién creado tarda un momento en aparecer (más si se acaba de cerrar otro)
            if let content, displayID != CGMainDisplayID(), !content.displays.contains(where: { $0.displayID == displayID }), tries < (orMain ? 8 : 30) {
                tries += 1
                DispatchQueue.global().asyncAfter(deadline: .now() + 0.5) { self.start() }
                return
            }
            // (una pantalla que no es la principal y no aparece: no se muestra otra en su lugar —la principal duplicada—)
            if orMain, let content, displayID != CGMainDisplayID(), !content.displays.contains(where: { $0.displayID == displayID }) {
                print("[escritorio] La pantalla \(displayID) no apareció: se muestra la principal")
                displayID = CGMainDisplayID(); tries = 0
                start(); return
            }
            if let content, displayID != CGMainDisplayID(), !content.displays.contains(where: { $0.displayID == displayID }) {
                failed = "La pantalla no apareció"
                print("[escritorio] La pantalla \(displayID) no apareció: no se captura")
                return
            }
            guard let content,
                  let d = content.displays.first(where: { $0.displayID == displayID }) ?? content.displays.first else {
                failed = "Falta el permiso de grabación de pantalla"
                print("[escritorio] No pude capturar la pantalla: \(err?.localizedDescription ?? "sin pantallas"). " +
                      "Activá QuestVRBridge en Ajustes del Sistema > Privacidad y seguridad > Grabación de pantalla y audio del sistema.")
                return
            }
            let cfg = SCStreamConfiguration()
            // Resolución real de la pantalla (píxeles, no puntos), hasta 2560 de ancho para que el texto se lea bien
            var pixW = Double(CGDisplayCopyDisplayMode(d.displayID)?.pixelWidth ?? d.width * 2)
            if let ps = self.pixelSize, ps.width > pixW {
                print("[escritorio] macOS informa \(Int(pixW)) de ancho; se captura a su resolución real, \(Int(ps.width))")
                pixW = Double(ps.width)
            }
            let pixH = pixW * Double(d.height) / Double(max(d.width, 1))
            // VRmin OS: el límite es de píxeles (lo que entra en el ancho elegido con forma 16:10), hasta 4096 de ancho
            // (el máximo del video): así las ultrawide no quedan bajitas (antes 32:9 salía de 2560 × 720)
            let budget = min(4_800_000.0, Double(DESK_MAX_W) * Double(DESK_MAX_W) * 0.625 * 1.2)
            let cap = self.wideDesktop ? min(budget, 3_600_000.0) : budget
            let scale = min(1.0, 4096 / max(pixW, 1), (cap / max(pixW * pixH, 1)).squareRoot())
            cfg.width = max(2, Int(pixW * scale) & ~1)
            cfg.height = max(2, Int(pixH * scale) & ~1)
            if self.wideDesktop, let exact=UltraTextMode.capture(pixW,pixH,cap) {
                cfg.width=exact.0
                cfg.height=exact.1
            }
            if self.wideDesktop {
                print("[ultrawide] macOS \(d.width)×\(d.height) pt · fuente \(Int(pixW))×\(Int(pixH)) px · video \(cfg.width)×\(cfg.height) px")
            }
            cfg.pixelFormat = self.yuv ? kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange : kCVPixelFormatType_32BGRA
            if self.yuv { cfg.colorMatrix = CGDisplayStream.yCbCrMatrix_ITU_R_709_2 }

            cfg.queueDepth = 3   // (lo mínimo: menos cuadros esperando, menos demora)
            lock.lock()
            defer { lock.unlock() }
            guard !stopped else { return }
            cfg.showsCursor = cursor
            cfg.minimumFrameInterval = CMTime(value: 1, timescale: CMTimeScale(min(self.maxFPS, DESK_FPS)))
            let s = SCStream(filter: SCContentFilter(display: d, excludingWindows: []), configuration: cfg, delegate: nil)
            do {
                try s.addStreamOutput(self, type: .screen, sampleHandlerQueue: queue)
            } catch { print("[escritorio] Error: \(error.localizedDescription)"); return }
            bounds = CGDisplayBounds(d.displayID)
            stream = s; currentConfig=cfg
            s.startCapture { e in
                if let e { print("[escritorio] No arrancó la captura: \(e.localizedDescription)"); return }
                print("[escritorio] Mostrando el escritorio de la Mac en el visor")
                self.lock.lock(); self.started = true; let on = self.cursor; self.lock.unlock()
                self.showCursor(on)
            }
        }
    }

    func stop() {
        lock.lock()
        stopped = true
        let old = stream
        stream = nil
        latest = nil
        lock.unlock()
        old?.stopCapture(completionHandler: nil)
    }

    var frame: CVPixelBuffer? { lock.lock(); defer { lock.unlock() }; return latest }

    // ScreenCaptureKit can go completely idle on a static desktop. Replay on
    // the capture queue so a new decoder / filter need not wait for mouse motion.
    func refreshFrame() {
        queue.async { [weak self] in
            guard let self, !Unseen.shared.has(self.streamId), let pb=self.frame else { return }
            self.onFrame?(pb)
        }
    }

    private let mover = ScreenMover()
    private var cadence = WindowCadence()
    var needsKey: (() -> Bool)?
    var streamId: UInt32 = 0   // (para saber si la estás mirando: 0 la principal)
    func stream(_ stream: SCStream, didOutputSampleBuffer sampleBuffer: CMSampleBuffer, of type: SCStreamOutputType) {
        guard type == .screen else { return }
        let changed = frameChanged(sampleBuffer)
        let pb = changed ? CMSampleBufferGetImageBuffer(sampleBuffer) : nil
        if let pb { lock.lock(); latest = pb; lock.unlock(); mover.add(sampleBuffer, pb, bounds) }
        guard cadence.shouldSend(changed: pb != nil, hidden: Unseen.shared.has(streamId),
                                 key: needsKey?() ?? false) else { return }
        lock.lock(); let image = latest; lock.unlock()
        if let image { onFrame?(image) }
    }
}

/// Qué app hace que la pantalla cambie todo el tiempo: cada cuadro nuevo se captura, se codifica, viaja y se decodifica, así
/// que algo chiquito que se mueve solo calienta la Mac y el visor. Si en 30 s cambió más de 20 veces por segundo, queda en
/// el registro de quién es la ventana (solo el nombre de la app y la zona). Se usa solo desde la cola de la captura
final class ScreenMover {
    private var frames = 0, since = CACurrentMediaTime()
    private var hits: [Int: Int] = [:]   // (cuadros en que cambió cada casilla de una grilla de 16 × 9)

    func add(_ sb: CMSampleBuffer, _ pb: CVPixelBuffer, _ screen: CGRect) {
        frames += 1
        if let atts = CMSampleBufferGetSampleAttachmentsArray(sb, createIfNecessary: false) as? [[SCStreamFrameInfo: Any]],
           let rects = atts.first?[.dirtyRects] as? [NSDictionary] {
            let w = CGFloat(CVPixelBufferGetWidth(pb)), h = CGFloat(CVPixelBufferGetHeight(pb))
            var cells = Set<Int>()
            for d in rects {
                guard let r = CGRect(dictionaryRepresentation: d), w > 0, h > 0 else { continue }
                cells.insert(min(8, max(0, Int(r.midY / h * 9))) * 16 + min(15, max(0, Int(r.midX / w * 16))))
            }
            for c in cells { hits[c, default: 0] += 1 }
        }
        let now = CACurrentMediaTime(), dt = now - since
        guard dt >= 30 else { return }
        let fps = Double(frames) / dt, top = hits.max { $0.value < $1.value }?.key
        frames = 0; since = now; hits = [:]
        guard fps > 20, let top else { return }
        let fx = (CGFloat(top % 16) + 0.5) / 16, fy = (CGFloat(top / 16) + 0.5) / 9
        let at = CGPoint(x: screen.minX + fx * screen.width, y: screen.minY + fy * screen.height)
        DispatchQueue.global(qos: .utility).async {
            let wins = CGWindowListCopyWindowInfo([.optionOnScreenOnly, .excludeDesktopElements], kCGNullWindowID) as? [[String: Any]] ?? []
            let app = wins.first { i in   // (de adelante hacia atrás)
                guard let b = i[kCGWindowBounds as String] as? NSDictionary, let r = CGRect(dictionaryRepresentation: b) else { return false }
                return r.contains(at) && (i[kCGWindowAlpha as String] as? Double ?? 1) > 0.05
            }?[kCGWindowOwnerName as String] as? String ?? "el escritorio"
            print("[escritorio] La pantalla cambió \(Int(fps)) veces por segundo durante \(Int(dt)) s: lo que más se movió es «\(app)» (al \(Int(fx * 100)) % del ancho y \(Int(fy * 100)) % del alto)")
        }
    }
}

// Updated on the serial capture queue. Never skip changed visible frames.
// Retain only the most recent buffer and resume even on an idle callback.
struct WindowCadence {
    private var paused = false
    private var sent: UInt64 = 0
    mutating func shouldSend(changed: Bool, hidden: Bool, key: Bool,
                             now: UInt64 = DispatchTime.now().uptimeNanoseconds) -> Bool {
        if hidden && sent != 0 { paused = true; return false }
        guard changed || paused || key || now - sent >= 5_000_000_000 else { return false }
        paused = false
        sent = now
        return true
    }
}

// A lost visibility packet or reconnect must never leave a stream paused.
final class Unseen {
    static let shared = Unseen()
    private let lock = NSLock()
    private var ids = Set<UInt32>()
    private var expires: UInt64 = 0
    private var away = false   // (te sacaste el visor o la app quedó tapada: no se ve nada, hasta que el visor avise o se reconecte)
    func set(_ v: [UInt32], away: Bool = false) {
        lock.lock(); defer { lock.unlock() }
        self.away = away
        ids = Set(v)
        expires = DispatchTime.now().uptimeNanoseconds + 3_000_000_000
    }
    func has(_ id: UInt32) -> Bool {
        lock.lock(); defer { lock.unlock() }
        return away || (ids.contains(id) && DispatchTime.now().uptimeNanoseconds < expires)
    }
}

/// VRmin OS: como ProMotion, una pantalla quieta manda muchos menos cuadros (macOS avisa si el cuadro trae algo nuevo:
/// si no cambió nada, se repite el último cada cinco segundos). Un video cambia en cada cuadro y va completo.
@available(macOS 13.0, *)
func frameChanged(_ sb: CMSampleBuffer) -> Bool {
    guard let atts = CMSampleBufferGetSampleAttachmentsArray(sb, createIfNecessary: false) as? [[SCStreamFrameInfo: Any]],
          let raw = atts.first?[.status] as? Int, let st = SCFrameStatus(rawValue: raw) else { return true }
    return st == .complete
}

/// Codificador aparte para el escritorio (la app del Quest lo muestra como una pantalla nítida)
// One producer for the direct OpenXR screen. Neutral frames go straight
// from ScreenCaptureKit to VideoToolbox. No full-size return stream.
final class DirectDeskFX {
    private let lock = NSLock()
    private let previewQueue = DispatchQueue(label:"VRmin.screen.colors",qos:.utility)
    private var sending = false
    private var previewAt: UInt64 = 0
    private var config: [Float] = []
    // Same wire format and OpenXR target on machines where a Core Image
    // render task fails. Work on the Host exclusively, never read back on Quest.
    private struct Relief {
        let pixels:[UInt8], width:Int, height:Int
        func point(_ x:Int,_ y:Int,_ w:Int,_ h:Int,_ strength:Float) -> Int {
            let left=x<w/2
            let u=(Float(x%(w/2))+0.5)/Float(w/2)
            let edge=min(1,min(u,1-u)/max(0.001,strength*1.6))
            let amount=(left ? strength : -strength)*edge*edge*(3-2*edge)
            let row=min(height-1,y*height/h)*width
            var q=u
            for _ in 0..<3 {
                let i=min(width-1,max(0,Int(q*Float(width))))
                q=u-amount*(Float(pixels[row+i])/255-0.3)
            }
            return min(w-1,max(0,Int(q*Float(w))))
        }
    }
    private func mapped(_ input:CVPixelBuffer,_ v:[Float],_ z:Relief?) -> (CVPixelBuffer,Bool)? {
        let w=CVPixelBufferGetWidth(input), h=CVPixelBufferGetHeight(input)
        guard w>=2, h>=2, w%2==0, let out=destination(w,h),
              CVPixelBufferLockBaseAddress(input,.readOnly)==kCVReturnSuccess else { return nil }
        defer { CVPixelBufferUnlockBaseAddress(input,.readOnly) }
        guard CVPixelBufferLockBaseAddress(out,[])==kCVReturnSuccess else { return nil }
        defer { CVPixelBufferUnlockBaseAddress(out,[]) }
        let yuv=CVPixelBufferGetPixelFormatType(input)==kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange
        guard yuv || CVPixelBufferGetPixelFormatType(input)==kCVPixelFormatType_32BGRA,
              let base=yuv ? CVPixelBufferGetBaseAddressOfPlane(input,0) : CVPixelBufferGetBaseAddress(input),
              let dst=CVPixelBufferGetBaseAddress(out) else { return nil }
        let source=base.assumingMemoryBound(to:UInt8.self)
        let stride=yuv ? CVPixelBufferGetBytesPerRowOfPlane(input,0) : CVPixelBufferGetBytesPerRow(input)
        let target=dst.assumingMemoryBound(to:UInt8.self), pitch=CVPixelBufferGetBytesPerRow(out)
        let uv=yuv ? CVPixelBufferGetBaseAddressOfPlane(input,1)?.assumingMemoryBound(to:UInt8.self) : nil
        let uvPitch=yuv ? CVPixelBufferGetBytesPerRowOfPlane(input,1) : 0
        if yuv && uv==nil { return nil }
        let gain=SIMD3<Float>(1+v[4]*0.08,1+v[4]*0.01,1-v[4]*0.10)*v[0]
        DispatchQueue.concurrentPerform(iterations:min(h,8)) { lane in
            for y in Swift.stride(from:lane,to:h,by:min(h,8)) {
                for x in 0..<w {
                    let sx=z?.point(x,y,w,h,v[5]) ?? x
                    var c:SIMD3<Float>
                    if let uv {
                        let pos=y*stride+sx
                        var l=Float(source[pos])
                        if v[3]>0 && y>0 && y<h-1 && sx>0 && sx<w-1 {
                            let avg=Int(source[pos-1])+Int(source[pos+1])+Int(source[pos-stride])+Int(source[pos+stride])
                            l+=(l-Float(avg)*0.25)*v[3]
                        }
                        let j=(y/2)*uvPitch+(sx/2)*2
                        let u=Float(uv[j])-128, b=Float(uv[j+1])-128
                        c=SIMD3<Float>(1.793*b,-0.213*u-0.533*b,2.112*u)+(l-16)*1.164
                    } else {
                        let j=y*stride+sx*4
                        c=SIMD3<Float>(Float(source[j+2]),Float(source[j+1]),Float(source[j]))
                    }
                    let lum=c.x*0.2126+c.y*0.7152+c.z*0.0722
                    c=(c-lum)*v[2]+lum
                    c=((c-127.5)*v[1]+127.5)*gain
                    let j=y*pitch+x*4
                    target[j]=UInt8(clamping:Int(c.z));target[j+1]=UInt8(clamping:Int(c.y))
                    target[j+2]=UInt8(clamping:Int(c.x));target[j+3]=255
                }
            }
        }
        return (out,z != nil)
    }
    private var depth: CIImage?
    private var relief: Relief?
    var firstDepth: (() -> Void)?
    private let hardware: Bool
    private var depthAt: UInt64 = 0
    private var generation = 0
    private let context: CIContext
    init(device: MTLDevice?) {
        hardware=device != nil
        let options:[CIContextOption:Any]=[.cacheIntermediates:false, .workingColorSpace:NSNull()]
        if let device { context=CIContext(mtlDevice:device,options:options) }
        else { context=CIContext(options:options) }
    }
    private let rgb = CGColorSpaceCreateDeviceRGB()
    private var pool: CVPixelBufferPool?
    private var dimensions = CGSize.zero
    private let renderLock = NSLock()
    private var lastError: Date?

    func reset() {
        lock.lock(); defer { lock.unlock() }
        generation &+= 1
        config = []; depth = nil; relief=nil; depthAt = 0; previewAt = 0
    }
    func configure(_ values: [Float]) -> Bool {
        guard values.count==8, values.allSatisfy({$0.isFinite && abs($0)<=4}),
              (0...0.04).contains(values[5]), (0...3).contains(values[7]) else { return false }
        lock.lock(); defer { lock.unlock() }
        guard values != config else { return false }
        config=values
        if values[7] != 1 { depth=nil; relief=nil; depthAt=0 }
        previewAt=0
        return true
    }
    func acceptDepth(_ bytes: [UInt8], _ w: Int, _ h: Int) -> Bool {
        lock.lock(); defer { lock.unlock() }
        guard config.count==8 else { return false }
        if config[7]==1 && w>0 && h>0 && bytes.count==w*h {
            let first=relief==nil
            relief=Relief(pixels:bytes,width:w,height:h)
            depth=CIImage(bitmapData:Data(bytes),bytesPerRow:w,size:CGSize(width:w,height:h),
                          format:.L8,colorSpace:nil)
            depthAt=DispatchTime.now().uptimeNanoseconds
            if first { firstDepth?() }
        }
        return true
    }
    // Same three inverse-disparity samples and edge taper as the per-window
    // 3D shader. Each eye occupies half the encoded frame. The codec flags
    // travel with each frame, even across transitions and decoder buffering.
    private static let pair = CIKernel(source:"""
        kernel vec4 pair(sampler src, sampler dep, vec2 sz, float strength) {
            vec2 d=destCoord()/sz;
            float eye=1.0-2.0*step(0.5,d.x);
            d.x=fract(d.x*2.0);
            float edge=smoothstep(0.0,max(0.001,strength*1.6),min(d.x,1.0-d.x));
            float amount=eye*strength*edge;
            vec2 q=d;
            q.x=d.x-amount*(sample(dep,samplerTransform(dep,q*sz)).r-0.3);
            q.x=d.x-amount*(sample(dep,samplerTransform(dep,q*sz)).r-0.3);
            q.x=d.x-amount*(sample(dep,samplerTransform(dep,q*sz)).r-0.3);
            return sample(src,samplerTransform(src,clamp(q*sz,vec2(0.5),sz-vec2(0.5))));
        }
        """)
    private func destination(_ width:Int,_ height:Int) -> CVPixelBuffer? {
        let size=CGSize(width:width,height:height)
        if pool==nil || dimensions != size {
            var attributes: [String:Any]=[kCVPixelBufferWidthKey as String:width,
                kCVPixelBufferHeightKey as String:height,kCVPixelBufferPixelFormatTypeKey as String:kCVPixelFormatType_32BGRA,
                kCVPixelBufferIOSurfacePropertiesKey as String:[:],kCVPixelBufferMetalCompatibilityKey as String:true]
            if !hardware {
                attributes.removeValue(forKey:kCVPixelBufferIOSurfacePropertiesKey as String)
                attributes.removeValue(forKey:kCVPixelBufferMetalCompatibilityKey as String)
            }
            pool=nil
            guard CVPixelBufferPoolCreate(nil,nil,attributes as CFDictionary,&pool)==kCVReturnSuccess else { return nil }
            dimensions=size
        }
        guard let pool else { return nil }
        var result: CVPixelBuffer?
        let limit=[kCVPixelBufferPoolAllocationThresholdKey as String:5] as CFDictionary
        guard CVPixelBufferPoolCreatePixelBufferWithAuxAttributes(nil,pool,limit,&result)==kCVReturnSuccess else { return nil }
        return result
    }
    // 420v capture uses the BT.709 video range. Sample only 6,144 pixels
    // on a utility queue. Put the bottom scanline first for OpenGL.
    static func previewBytes(_ pb:CVPixelBuffer) -> Data? {
        guard CVPixelBufferLockBaseAddress(pb,.readOnly)==kCVReturnSuccess else { return nil }
        defer { CVPixelBufferUnlockBaseAddress(pb,.readOnly) }
        let format=CVPixelBufferGetPixelFormatType(pb)
        let yuv=format==kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange
        guard yuv || format==kCVPixelFormatType_32BGRA else { return nil }
        let width=CVPixelBufferGetWidth(pb), height=CVPixelBufferGetHeight(pb)
        guard width>=2, height>=2,
              let plane=(yuv ? CVPixelBufferGetBaseAddressOfPlane(pb,0) : CVPixelBufferGetBaseAddress(pb)) else { return nil }
        let base=plane.assumingMemoryBound(to:UInt8.self)
        let stride=yuv ? CVPixelBufferGetBytesPerRowOfPlane(pb,0) : CVPixelBufferGetBytesPerRow(pb)
        let uv=yuv ? CVPixelBufferGetBaseAddressOfPlane(pb,1)?.assumingMemoryBound(to:UInt8.self) : nil
        let uvStride=yuv ? CVPixelBufferGetBytesPerRowOfPlane(pb,1) : 0
        if yuv && uv==nil { return nil }
        var data=Data(count:1+96*64*4)
        data.withUnsafeMutableBytes { (buf:UnsafeMutableRawBufferPointer) in
            let p=buf.bindMemory(to:UInt8.self)
            p[0]=75
            for row in 0..<64 {
                let y=height-1-(row*2+1)*height/128
                for col in 0..<96 {
                    let x=(col*2+1)*width/192
                    let i=1+(row*96+col)*4
                    if let uv {
                        let y0=298*(Int(base[y*stride+x])-16)+128
                        let j=(y/2)*uvStride+(x/2)*2
                        let u=Int(uv[j])-128,v=Int(uv[j+1])-128
                        p[i]=UInt8(clamping:(y0+459*v)>>8)
                        p[i+1]=UInt8(clamping:(y0-55*u-136*v)>>8)
                        p[i+2]=UInt8(clamping:(y0+541*u)>>8)
                    } else {
                        let j=y*stride+x*4
                        p[i]=base[j+2]; p[i+1]=base[j+1]; p[i+2]=base[j]
                    }
                    p[i+3]=255
                }
            }
        }
        return data
    }
    func frame(_ input: CVPixelBuffer, send: @escaping (Data)->Void) -> (CVPixelBuffer,Bool)? {
        lock.lock()
        let v=config
        guard v.count==8 else { lock.unlock(); return (input,false) }
        let now=DispatchTime.now().uptimeNanoseconds
        let map=now-depthAt<2_000_000_000 ? depth:nil
        let field=map==nil ? nil:relief
        // Only a visible lake reflection needs motion. Lights and letterbox detection stay sparse.
        // Sample every other 30 Hz frame (allow for dispatch jitter), never queue a backlog.
        let interval: UInt64 = v[6]>=2 ? 62_000_000 : v[6]>0 ? 200_000_000 : 850_000_000
        let preview = !sending && (v[6]>0 || v[7]>=2) && now-previewAt >= interval
        let token=generation
        if preview { sending=true; previewAt=now }
        lock.unlock()
        let filter=abs(v[0]-1)+abs(v[1]-1)+abs(v[2]-1)+abs(v[3])+abs(v[4])>0.0001
        let stereo=v[7]==1 && v[5]>0 && map != nil
        if preview {
            previewQueue.async { [self] in
                let bytes=Self.previewBytes(input)
                lock.lock(); let current=generation==token; sending=false; lock.unlock()
                if current, let bytes { send(bytes) }
            }
        }
        guard filter || stereo else { return (input,false) }
        renderLock.lock(); defer { renderLock.unlock() }
        let z=stereo ? field:nil
        if !hardware || (lastError.map{ Date().timeIntervalSince($0)<5 } ?? false) {
            return mapped(input,v,z)
        }
        var image=CIImage(cvPixelBuffer:input)
        let rect=image.extent
        if filter {
            if v[3]>0 {
                image=image.clampedToExtent().applyingFilter("CISharpenLuminance",parameters:[kCIInputSharpnessKey:v[3]]).cropped(to:rect)
            }
            image=image.applyingFilter("CIColorControls",parameters:[kCIInputContrastKey:v[1], kCIInputSaturationKey:v[2]])
            let b=CGFloat(v[0]), t=CGFloat(v[4])
            image=image.applyingFilter("CIColorMatrix",parameters:[
                "inputRVector":CIVector(x:b*(1+t*0.08),y:0,z:0,w:0),
                "inputGVector":CIVector(x:0,y:b*(1+t*0.01),z:0,w:0),
                "inputBVector":CIVector(x:0,y:0,z:b*(1-t*0.10),w:0)])
        }
        if stereo, let map {
            let scaled=map.transformed(by:CGAffineTransform(scaleX:rect.width/map.extent.width,y:rect.height/map.extent.height))
            guard let pair=Self.pair?.apply(extent:rect,roiCallback:{_,_ in rect},
                arguments:[image,scaled,CIVector(x:rect.width,y:rect.height),v[5]]) else {
                lastError=Date(); print("[OpenXR] Procesando el par 3D en CPU"); return mapped(input,v,z)
            }
            image=pair
        }
        guard let result=destination(Int(rect.width),Int(rect.height)) else { return nil }
        let destination=CIRenderDestination(pixelBuffer:result)
        destination.colorSpace=rgb
        do {
            let task=try context.startTask(toRender:image,to:destination)
            _=try task.waitUntilCompleted()
            return (result,stereo)
        } catch {
            if lastError==nil || Date().timeIntervalSince(lastError!)>=5 {
                lastError=Date()
                print("[OpenXR] Error procesando la imagen en Host: \(error)")
            }
            return mapped(input,v,z)
        }
    }
}

final class DeskEncoder {
    private var session: VTCompressionSession?
    private var w = 0, h = 0
    private var frameNo: Int64 = 0
    private let lock = NSLock()
    private var forceKey = true
    private let send: (Data) -> Void
    private let streamId: UInt32?
    private var bitrate: Int
    /// Cambia la calidad en vivo (sin cortar el video)
    func setBitrate(_ b: Int) {
        bitrate = b
        if let s = session { VTSessionSetProperty(s, key: kVTCompressionPropertyKey_AverageBitRate, value: NSNumber(value: b)) }
    }
    /// streamId nil: escritorio completo (paquete 7). Con número: una ventana de la Mac (paquete 8).
    init(send: @escaping (Data) -> Void, streamId: UInt32? = nil, bitrate: Int = 20_000_000) {
        self.send = send; self.streamId = streamId; self.bitrate = bitrate
    }
    var needsKey: Bool { lock.lock(); defer { lock.unlock() }; return forceKey }
    func requestKey() { lock.lock(); forceKey = true; lock.unlock() }
    /// Cada imagen de una ventana (o pantalla) pasa también por acá, para el 3D de esa ventana
    static var depthHook: ((CVPixelBuffer, UInt32) -> Void)?

    private func create(_ width: Int, _ height: Int) {
        if let s = session { VTCompressionSessionInvalidate(s); session = nil }
        var s: VTCompressionSession?
        let spec = [kVTVideoEncoderSpecification_EnableLowLatencyRateControl as String: true] as CFDictionary
        guard VTCompressionSessionCreate(allocator: nil, width: Int32(width), height: Int32(height), codecType: kCMVideoCodecType_H264,
                                         encoderSpecification: spec, imageBufferAttributes: nil, compressedDataAllocator: nil,
                                         outputCallback: nil, refcon: nil, compressionSessionOut: &s) == noErr, let s else { return }
        VTSessionSetProperty(s, key: kVTCompressionPropertyKey_RealTime, value: kCFBooleanTrue)
        VTSessionSetProperty(s, key: kVTCompressionPropertyKey_ProfileLevel, value: kVTProfileLevel_H264_High_AutoLevel)
        VTSessionSetProperty(s, key: kVTCompressionPropertyKey_AllowFrameReordering, value: kCFBooleanFalse)
        // VRmin OS: menos demora: el codificador no se guarda cuadros, y prefiere rapidez a exprimir la calidad
        VTSessionSetProperty(s, key: kVTCompressionPropertyKey_MaxFrameDelayCount, value: NSNumber(value: 0))
        VTSessionSetProperty(s, key: kVTCompressionPropertyKey_PrioritizeEncodingSpeedOverQuality, value: kCFBooleanTrue)
        // 60 cuadros por segundo; un escritorio cambia poco entre cuadros, así que 20 Mbps alcanzan
        VTSessionSetProperty(s, key: kVTCompressionPropertyKey_AverageBitRate, value: NSNumber(value: bitrate))
        VTSessionSetProperty(s, key: kVTCompressionPropertyKey_ExpectedFrameRate, value: NSNumber(value: DESK_FPS))
        VTSessionSetProperty(s, key: kVTCompressionPropertyKey_MaxKeyFrameInterval, value: NSNumber(value: 120))
        VTCompressionSessionPrepareToEncodeFrames(s)
        session = s; w = width; h = height
        requestKey()
        if streamId == nil { print("[escritorio] Enviando el escritorio a la app del Quest: \(width)x\(height)") }
    }

    private var packedLast=false
    private var inputFormat: OSType=0
    func encode(_ pb: CVPixelBuffer, packed: Bool = false) {
        if let sid = streamId { Self.depthHook?(pb, sid) }
        let pw = CVPixelBufferGetWidth(pb), ph = CVPixelBufferGetHeight(pb)
        let format=CVPixelBufferGetPixelFormatType(pb)
        if session == nil || pw != w || ph != h || inputFormat != format {
            inputFormat=format
            create(pw, ph)
        }
        if packed != packedLast { packedLast=packed; requestKey() }
        guard let s = session else { return }
        frameNo += 1
        lock.lock(); let key = forceKey; forceKey = false; lock.unlock()
        let props: CFDictionary? = key ? [kVTEncodeFrameOptionKey_ForceKeyFrame as String: true] as CFDictionary : nil
        let ww = UInt16(pw), hh = UInt16(ph), send = self.send, sid = streamId
        VTCompressionSessionEncodeFrame(s, imageBuffer: pb, presentationTimeStamp: CMClockGetTime(CMClockGetHostTimeClock()),
                                        duration: .invalid, frameProperties: props, infoFlagsOut: nil) { st, _, sb in
            guard st == noErr, let sb, let r = Encoder.toAnnexB(sb) else { return }
            var p: Data
            if let sid {
                p = Data([8]); var i = sid.bigEndian; p.append(Data(bytes: &i, count: 4)); p.append(r.1 ? 1 : 0)
            } else { p = Data([7, UInt8(r.1 ? 1 : 0) | UInt8(packed ? 2 : 0)]) }
            var a = ww.bigEndian, b = hh.bigEndian
            p.append(Data(bytes: &a, count: 2)); p.append(Data(bytes: &b, count: 2))
            p.append(r.0)
            send(p)
        }
    }
}

/// Segundo monitor virtual: la Mac cree que tiene otra pantalla conectada (misma técnica que DeskPad o BetterDisplay,
/// con una función interna de macOS). Mientras exista, podés arrastrar ventanas a ella como a un monitor de verdad.
/// VRmin OS: las ventanas que estaban en un monitor externo. Al ver la Mac en el visor, macOS las trae a la pantalla
/// del visor (los monitores pasan a ser espejo); al dejar de verla, no siempre las devolvía: quedaban todas en la
/// principal. Se anota dónde estaba cada una y vuelven ahí.
// Solo el espacio visible. Mantener la topología y devolver únicamente las ventanas trasladadas.
private enum DeskTransfer {
    struct Item {
        let id: UInt32
        let pid: pid_t
        let frame: CGRect
        let display: CGDirectDisplayID
        let uuid: String?
        let app: String
    }
    private static var generation = 0
    private static func identity(_ id: CGDirectDisplayID) -> String? {
        guard let uuid = CGDisplayCreateUUIDFromDisplayID(id)?.takeRetainedValue() else { return nil }
        return CFUUIDCreateString(nil, uuid) as String
    }
    static var pending: [Item] = []
    static func enter() {
        generation += 1
        bring(generation, pass: 0)
    }
    private static func bring(_ token: Int, pass: Int) {
        var late: [String] = []
        guard generation == token, AXIsProcessTrusted(), BuiltinDim.extendedDesktop(),
              let list = CGWindowListCopyWindowInfo([.optionOnScreenOnly, .excludeDesktopElements], kCGNullWindowID) as? [[String: Any]] else { return }
        let main = CGMainDisplayID(), b = CGDisplayBounds(main).insetBy(dx: 10, dy: 40)
        guard CGDisplayVendorNumber(main) != 0x5156, b.width > 0, b.height > 0 else { return }
        for i in list.reversed() {
            guard (i[kCGWindowLayer as String] as? Int) == 0,
                  let id = i[kCGWindowNumber as String] as? UInt32,
                  let pid = i[kCGWindowOwnerPID as String] as? pid_t,
                  let bd = i[kCGWindowBounds as String] as? [String: Any],
                  let r = CGRect(dictionaryRepresentation: bd as CFDictionary), r.width > 50, r.height > 50 else { continue }
            var screen: CGDirectDisplayID = 0, n: UInt32 = 0
            guard CGGetDisplaysWithPoint(CGPoint(x:r.midX,y:r.midY), 1, &screen, &n) == .success,
                  n == 1, screen != main, CGDisplayVendorNumber(screen) != 0x5156 else { continue }
            let src = CGDisplayBounds(screen), app = i[kCGWindowOwnerName as String] as? String ?? "?"
            // Se anota antes de moverla y sin mirar qué contesta la app: una ocupada (Safari) dice que no a tiempo y después
            // la mueve igual. Antes esa quedaba sin anotar, y al terminar se quedaba en la pantalla principal.
            if !pending.contains(where: { $0.id == id && $0.pid == pid }) {
                pending.append(Item(id:id, pid:pid,
                    frame:r.offsetBy(dx: -src.minX, dy: -src.minY),
                    display:screen, uuid:identity(screen), app:app))
            }
            guard let ax = WindowTear.axWindow(id, pid: pid) else { late.append(app); continue }
            var fullscreen: CFTypeRef?
            AXUIElementCopyAttributeValue(ax, "AXFullScreen" as CFString, &fullscreen)
            if (fullscreen as? Bool) == true { continue }
            let x = (r.minX-src.minX)/max(1,src.width-r.width)
            let y = (r.minY-src.minY)/max(1,src.height-r.height)
            var point = CGPoint(x:b.minX+min(1,max(0,x))*max(0,b.width-r.width),
                                y:b.minY+min(1,max(0,y))*max(0,b.height-r.height))
            guard let value = AXValueCreate(.cgPoint, &point),
                  AXUIElementSetAttributeValue(ax,kAXPositionAttribute as CFString,value) == .success else { late.append(app); continue }
            if r.width > b.width || r.height > b.height {
                var size = CGSize(width:min(r.width,b.width),height:min(r.height,b.height))
                if let v = AXValueCreate(.cgSize,&size) { AXUIElementSetAttributeValue(ax,kAXSizeAttribute as CFString,v) }
            }
        }
        if !pending.isEmpty { print("[pantalla] Ventanas de los monitores, anotadas: \(pending.map { $0.app }.joined(separator: ", "))" + (late.isEmpty ? "" : " · no contestaron: \(late.joined(separator: ", "))")) }
        // (la que siga en el monitor apagado, otra vez: la lista de arriba ya no trae las que se movieron)
        if !late.isEmpty, pass < 3 { DispatchQueue.main.asyncAfter(deadline: .now() + 1.0) { bring(token, pass: pass + 1) } }
    }
    static func leave() {
        generation += 1
        restore(generation, pass: 0)
    }
    private static func restore(_ token: Int, pass: Int) {
        guard generation == token, !pending.isEmpty else { return }
        let delays = [0.6, 1.2, 2.0, 3.0, 5.0]
        place(settled: pass >= 2)
        print("[pantalla] Restauración · pasada \(pass+1) · pendientes \(pending.count)" + (pending.isEmpty ? "" : ": \(pending.map { $0.app }.joined(separator: ", "))"))
        if pending.isEmpty { return }
        guard pass < delays.count else { pending.removeAll { !WindowTear.shared.isTornWindow($0.id) }; return }
        DispatchQueue.main.asyncAfter(deadline:.now()+delays[pass]) { restore(token,pass:pass+1) }
    }
    /// Una pasada: cada ventana a su monitor. Con settled, la que ya está en su lugar se da por devuelta
    private static func place(settled: Bool) {
        var ids = [CGDirectDisplayID](repeating: 0, count: 32), count: UInt32 = 0
        CGGetActiveDisplayList(32, &ids, &count)
        let screens = ids.prefix(Int(count)).filter {
            CGDisplayMirrorsDisplay($0) == 0 && CGDisplayVendorNumber($0) != 0x5156
        }
        pending = pending.filter { w in
            if WindowTear.shared.isTornWindow(w.id) { return true }   // (todavía está sacada al visor: cuando vuelva a la Mac)
            guard let id = screens.first(where: { w.uuid == nil ? $0 == w.display : identity($0) == w.uuid }) else { return true }
            let bounds = CGDisplayBounds(id)
            let target = w.frame.offsetBy(dx: bounds.minX, dy: bounds.minY)
            guard bounds.contains(CGPoint(x:target.midX,y:target.midY)) else { return true }
            guard let ax = WindowTear.axWindow(w.id,pid:w.pid) else { return true }   // (ocupada, o se cerró: otra vez en la próxima)
            var full: CFTypeRef?
            AXUIElementCopyAttributeValue(ax,"AXFullScreen" as CFString,&full)
            if (full as? Bool) == true { return false }
            var origin = target.origin, size = target.size
            var pos: CFTypeRef?, dim: CFTypeRef?
            var current = CGPoint.zero, actual = CGSize.zero
            if AXUIElementCopyAttributeValue(ax,kAXPositionAttribute as CFString,&pos) == .success,
               let pos, CFGetTypeID(pos) == AXValueGetTypeID(),
               AXValueGetValue(pos as! AXValue,.cgPoint,&current),
               AXUIElementCopyAttributeValue(ax,kAXSizeAttribute as CFString,&dim) == .success,
               let dim, CFGetTypeID(dim) == AXValueGetTypeID(),
               AXValueGetValue(dim as! AXValue,.cgSize,&actual),
               abs(current.x-origin.x)<3, abs(current.y-origin.y)<3,
               abs(actual.width-size.width)<3, abs(actual.height-size.height)<3 {
                return !settled
            }
            if let point = AXValueCreate(.cgPoint,&origin),
               AXUIElementSetAttributeValue(ax,kAXPositionAttribute as CFString,point) == .success,
               let value = AXValueCreate(.cgSize,&size) {
                AXUIElementSetAttributeValue(ax,kAXSizeAttribute as CFString,value)
                AXUIElementSetAttributeValue(ax,kAXPositionAttribute as CFString,point)
            }
            return true
        }
    }
    /// VRmin Host se está cerrando: de vuelta ahora, y se espera (hasta 2,5 s) a que estén. leave() las devuelve de a pasadas,
    /// y el programa terminaba antes de la primera: todo lo del monitor externo quedaba en la pantalla principal
    static func leaveNow() {
        let done = DispatchSemaphore(value: 0)
        DispatchQueue.main.async {
            generation += 1
            AXUIElementSetMessagingTimeout(AXUIElementCreateSystemWide(), 0.6)   // (una app ocupada no se come todo el tiempo)
            let end = Date().addingTimeInterval(2.5); var pass = 0
            while !pending.isEmpty, Date() < end { place(settled: pass >= 3); pass += 1; usleep(150_000) }
            print("[pantalla] Al cerrar VRmin Host · " + (pending.isEmpty ? "ventanas en su monitor" : "no volvieron: \(pending.map { $0.app }.joined(separator: ", "))"))
            done.signal()
        }
        _ = done.wait(timeout: .now() + 3)
    }
}

enum ExternalWindows {
    private static var saved: [(id: UInt32, pid: pid_t, frame: CGRect, app: String)] = []
    private static let lock = NSLock()
    /// Antes de armar el espejo (desde cualquier hilo): solo la primera vez, hasta que se devuelvan
    static func saveNow() {
        lock.lock(); defer { lock.unlock() }
        guard saved.isEmpty else { print("[pantalla] Ventanas: ya estaban anotadas (\(saved.count))"); return }
        guard let list = CGWindowListCopyWindowInfo([.optionOnScreenOnly, .excludeDesktopElements], kCGNullWindowID) as? [[String: Any]] else { print("[pantalla] Ventanas: macOS no dio la lista"); return }
        var ids = [CGDirectDisplayID](repeating: 0, count: 16), n: UInt32 = 0
        CGGetOnlineDisplayList(16, &ids, &n)
        // (todas las pantallas de verdad —la de la MacBook también—: cada ventana vuelve a la suya)
        let ext = ids.prefix(Int(n)).filter { CGDisplayMirrorsDisplay($0) == 0 && CGDisplayVendorNumber($0) != 0x5156 }.map { CGDisplayBounds($0) }
        guard ext.count > 1 else { print("[pantalla] Ventanas: una sola pantalla (\(n) en total): no hace falta anotarlas"); return }
        for i in list {
            guard (i[kCGWindowLayer as String] as? Int) == 0, let id = i[kCGWindowNumber as String] as? UInt32,
                  let pid = i[kCGWindowOwnerPID as String] as? pid_t, let bd = i[kCGWindowBounds as String] as? [String: Any],
                  let r = CGRect(dictionaryRepresentation: bd as CFDictionary), r.width > 50, r.height > 50,
                  ext.contains(where: { $0.contains(CGPoint(x: r.midX, y: r.midY)) }) else { continue }
            saved.append((id, pid, r, i[kCGWindowOwnerName as String] as? String ?? "?"))
        }
        if saved.isEmpty { print("[pantalla] Ventanas: ninguna para anotar (\(list.count) en la lista, \(ext.count) pantallas)") }
        if !saved.isEmpty { print("[pantalla] \(saved.count) ventana(s) anotadas: vuelven a su pantalla al dejar de ver la Mac en el visor (\(Set(saved.map { $0.app }).joined(separator: ", ")))") }
    }
    /// (en el hilo principal) Ya sin espejo: cada una a su lugar de antes (si su monitor volvió). Cuatro pasadas: macOS a
    /// veces las mueve otra vez justo después de rearmar las pantallas, y una app ocupada —Safari— contesta «ahora no».
    static func restore(pass: Int = 0) {
        lock.lock(); let saved = self.saved; lock.unlock()
        guard !saved.isEmpty else { return }
        var ids = [CGDirectDisplayID](repeating: 0, count: 16), n: UInt32 = 0
        CGGetOnlineDisplayList(16, &ids, &n)
        let screens = ids.prefix(Int(n)).filter { CGDisplayMirrorsDisplay($0) == 0 && CGDisplayVendorNumber($0) != 0x5156 }.map { CGDisplayBounds($0) }
        let now = (CGWindowListCopyWindowInfo([.optionOnScreenOnly], kCGNullWindowID) as? [[String: Any]] ?? []).reduce(into: [UInt32: CGRect]()) { m, i in
            if let id = i[kCGWindowNumber as String] as? UInt32, let bd = i[kCGWindowBounds as String] as? [String: Any],
               let r = CGRect(dictionaryRepresentation: bd as CFDictionary) { m[id] = r }
        }
        var moved = 0, fail: [String] = []
        for w in saved {
            guard let cur = now[w.id], screens.contains(where: { $0.contains(CGPoint(x: w.frame.midX, y: w.frame.midY)) }) else { continue }
            if abs(cur.minX - w.frame.minX) < 2, abs(cur.minY - w.frame.minY) < 2, abs(cur.width - w.frame.width) < 2, abs(cur.height - w.frame.height) < 2 { continue }
            let r = WindowTear.move(w.id, pid: w.pid, to: w.frame.origin, size: cur.size)
            if r.isEmpty {
                moved += 1
                if abs(cur.width - w.frame.width) > 2 || abs(cur.height - w.frame.height) > 2, let ax = WindowTear.axWindow(w.id, pid: w.pid) {
                    var sz = w.frame.size
                    if let v = AXValueCreate(.cgSize, &sz) { AXUIElementSetAttributeValue(ax, kAXSizeAttribute as CFString, v) }
                }
            } else { fail.append("\(w.app): \(r)") }
        }
        if moved > 0 || !fail.isEmpty { print("[pantalla] \(moved) ventana(s) de vuelta a su pantalla" + (fail.isEmpty ? "" : " · no se pudo: " + fail.joined(separator: "; ") + (pass < 3 ? " (otra vez en 1,5 s)" : ""))) }
        if pass < 3 { DispatchQueue.main.asyncAfter(deadline: .now() + (pass == 0 ? 2.0 : 1.5)) { restore(pass: pass + 1) } } else { lock.lock(); self.saved = []; lock.unlock() }
    }
}

// 32:9 exacto y dimensiones pares para 4:2:0, dentro de los 3,6 Mpx a 60 Hz.
// Dibujar letras a escala de captura evita reducir trazos de un píxel en el M1.
enum UltraTextMode {
    static let width = 3520, height = 990
    static func size(_ aspect: Double) -> (UInt32, UInt32)? {
        // 21:9 exacto, pares, dentro del presupuesto de 3,6 Mpx.
        if abs(aspect - 21.0/9.0) < 0.001 { return (2898,1242) }
        guard abs(aspect - 32.0/9.0) < 0.001 else { return nil }
        return (UInt32(width),UInt32(height))
    }
    static func capture(_ w: Double, _ h: Double, _ cap: Double) -> (Int,Int)? {
        guard h>0, let (x,y)=size(w/h), w>=Double(x), h>=Double(y),
              cap>=Double(x*y) else { return nil }
        return (Int(x),Int(y))
    }
}

final class VirtualMonitor {
    static let streamId: UInt32 = 0x7FFF_0002
    private var display: NSObject?
    private(set) var displayID: CGDirectDisplayID = 0
    private var modeHeight: UInt32 = 1600
    var hiDPI = true   // (VRmin OS: si macOS no acepta la ultrawide en Retina, se prueba sin)
    var refresh = 60.0 // (VRmin OS: la pantalla del visor, a 120 Hz)
    var serial: UInt32?   // (VRmin OS: la pantalla escondida de las ventanas que sacaste al visor, otro número)
    var alone = false  // (VRmin OS: el segundo monitor: nunca en espejo. La principal ultrawide sí tiene a la MacBook de espejo)
    /// La resolución pedida (píxeles): justo después de cambiarla, macOS a veces informa la mitad (sus puntos)
    private(set) var pixels = CGSize.zero
    /// (VRmin OS: el monitor virtual pide una resolución exacta —la de la pantalla principal— en vez de una forma)
    var fixedSize: (UInt32, UInt32)?
    // (VRmin OS: la pantalla principal ultrawide es otro monitor virtual, más ancho)
    private let name: String, product: UInt32, maxW: UInt32, maxH: UInt32, maxAspect: Double, mm: NSSize
    init(name: String = "QuestVRBridge", product: UInt32 = 2, maxW: UInt32 = 3840, maxH: UInt32 = 2400, height: UInt32 = 1600,
         maxAspect: Double = 2.4, mm: NSSize = NSSize(width: 600, height: 375)) {
        self.name = name; self.product = product; self.maxW = maxW; self.maxH = maxH; self.maxAspect = maxAspect; self.mm = mm
        modeHeight = height
    }

    private static func set(_ o: NSObject, _ key: String, _ v: Any) -> Bool {
        let setter = "set" + key.prefix(1).uppercased() + key.dropFirst() + ":"
        guard o.responds(to: NSSelectorFromString(setter)) else { return false }
        o.setValue(v, forKey: key)
        return true
    }

    /// Devuelve un mensaje de error, o nil si quedó creado
    func create(aspect: Double) -> String? {
        if display != nil { return nil }
        guard let descCls = NSClassFromString("CGVirtualDisplayDescriptor") as? NSObject.Type,
              let dispCls = NSClassFromString("CGVirtualDisplay") as? NSObject.Type else {
            return "Esta versión de macOS no permite monitores virtuales"
        }
        let desc = descCls.init()
        guard Self.set(desc, "queue", DispatchQueue.main) || Self.set(desc, "dispatchQueue", DispatchQueue.main) else { return "macOS cambió los monitores virtuales" }
        _ = Self.set(desc, "name", name)
        _ = Self.set(desc, "maxPixelsWide", NSNumber(value: maxW))
        _ = Self.set(desc, "maxPixelsHigh", NSNumber(value: maxH))
        _ = Self.set(desc, "sizeInMillimeters", NSValue(size: mm))
        _ = Self.set(desc, "vendorID", NSNumber(value: UInt32(0x5156)))
        _ = Self.set(desc, "productID", NSNumber(value: product))
        // (el segundo monitor, otro número de serie: macOS guarda la resolución de cada pantalla por su número y le
        //  devolvía la versión «escalada» a la mitad que le quedó guardada de antes —1866 × 800 en vez de 3732 × 1600—)
        _ = Self.set(desc, "serialNum", NSNumber(value: serial ?? UInt32(alone ? 0x0002 : 0x0001)))
        let initSel = NSSelectorFromString("initWithDescriptor:")
        guard let raw = (dispCls as AnyObject).perform(NSSelectorFromString("alloc"))?.takeUnretainedValue(),
              (raw as AnyObject).responds(to: initSel),
              let disp = (raw as AnyObject).perform(initSel, with: desc)?.takeRetainedValue() as? NSObject else {
            return "No se pudo crear el monitor virtual"
        }
        display = disp
        displayID = (disp.value(forKey: "displayID") as? NSNumber)?.uint32Value ?? 0
        if displayID == 0 || !apply(aspect: aspect) { display = nil; displayID = 0; return "No se pudo configurar el monitor virtual" }
        print("[monitor] Segundo monitor creado (pantalla \(displayID))")
        return nil
    }

    /// Cambia la resolución para que tenga la forma de la ventana del Quest (sin bordes negros)
    @discardableResult
    func apply(aspect: Double) -> Bool {
        guard let disp = display,
              let setCls = NSClassFromString("CGVirtualDisplaySettings") as? NSObject.Type,
              let modeCls = NSClassFromString("CGVirtualDisplayMode") as? NSObject.Type else { return false }
        let a = min(max(aspect, 0.5), maxAspect)
        var h = modeHeight, w = UInt32((Double(h) * a).rounded()) & ~1
        if w > maxW { w = maxW; h = UInt32((Double(w) / a).rounded()) & ~1 }
        if let f = fixedSize { w = min(f.0, maxW); h = min(f.1, maxH) }
        typealias ModeInit = @convention(c) (AnyObject, Selector, UInt32, UInt32, Double) -> Unmanaged<AnyObject>
        typealias Apply = @convention(c) (AnyObject, Selector, AnyObject) -> Bool
        let mSel = NSSelectorFromString("initWithWidth:height:refreshRate:")
        let aSel = NSSelectorFromString("applySettings:")
        guard let mImp = class_getMethodImplementation(modeCls, mSel), let aImp = class_getMethodImplementation(type(of: disp), aSel),
              disp.responds(to: aSel), modeCls.instancesRespond(to: mSel),
              let mAlloc = (modeCls as AnyObject).perform(NSSelectorFromString("alloc"))?.takeUnretainedValue() else { return false }
        let mode = unsafeBitCast(mImp, to: ModeInit.self)(mAlloc, mSel, w, h, refresh).takeRetainedValue()
        let st = setCls.init()
        _ = Self.set(st, "hiDPI", NSNumber(value: UInt32(hiDPI ? 1 : 0)))   // Retina: el texto se ve al doble de nitidez
        _ = Self.set(st, "modes", [mode])
        let ok = unsafeBitCast(aImp, to: Apply.self)(disp, aSel, st)
        if ok { print("[monitor] Resolución del segundo monitor: \(w)x\(h)"); pixels = CGSize(width: Int(w), height: Int(h)); if alone { keepApart(tries: 6) } }
        return ok
    }

    /// Si macOS le puso otra resolución (la que tenía guardada), se elige la pedida de la lista de esa pantalla, como en
    /// Configuración (a tamaño real, no «escalada»). Devuelve si ya la tiene.
    @discardableResult
    func forceMode() -> Bool {
        let id = displayID, w = Int(pixels.width), h = Int(pixels.height)
        guard id != 0, w > 0 else { return true }
        if let m = CGDisplayCopyDisplayMode(id), m.pixelWidth == w, m.width == w, m.height == h { return true }
        let opts = [kCGDisplayShowDuplicateLowResolutionModes: kCFBooleanTrue] as CFDictionary
        guard let all = CGDisplayCopyAllDisplayModes(id, opts) as? [CGDisplayMode] else { return false }
        // (a tamaño real: los puntos iguales a los píxeles; si no hay, la de esos píxeles)
        guard let pick = all.first(where: { $0.pixelWidth == w && $0.pixelHeight == h && $0.width == w })
                ?? all.first(where: { $0.pixelWidth == w && $0.pixelHeight == h }) else {
            print("[monitor] macOS no ofrece \(w)x\(h) (ofrece: \(all.map { "\($0.width)x\($0.height)" }.joined(separator: ", ")))")
            return false
        }
        var cfg: CGDisplayConfigRef?
        guard CGBeginDisplayConfiguration(&cfg) == .success, let cfg else { return false }
        _ = CGConfigureDisplayWithDisplayMode(cfg, id, pick, nil)
        let r = CGCompleteDisplayConfiguration(cfg, .forSession)
        print("[monitor] Resolución elegida de la lista: \(pick.width)x\(pick.height) (\(r == .success ? "lista" : "macOS no la aceptó"))")
        return r == .success
    }

    /// VRmin OS: la pantalla escondida va en Retina (los puntos, la mitad de los píxeles): si no, una ventana sacada al
    /// visor se veía borrosa
    @discardableResult
    func forceRetina() -> Bool {
        let id = displayID, w = Int(pixels.width), h = Int(pixels.height)
        let opts = [kCGDisplayShowDuplicateLowResolutionModes: kCFBooleanTrue] as CFDictionary
        guard id != 0, let all = CGDisplayCopyAllDisplayModes(id, opts) as? [CGDisplayMode] else { return false }
        // En una ventana sacada, conservar el tamaño lógico aun si falta el modo Retina.
        let retina = all.filter { $0.pixelWidth == $0.width * 2 }
        guard let pick = retina.first(where: { $0.width == w && $0.height == h }) ?? (serial.map { (0x0500...0x0503).contains($0) } == true
                ? all.first(where: { $0.width == w && $0.height == h })
                : retina.max(by: { $0.width < $1.width })) else {
            print("[monitor] La pantalla escondida no tiene modo Retina (modos: \(all.map { "\($0.width)x\($0.height)/\($0.pixelWidth)" }.joined(separator: " ")))"); return false
        }
        if let cur = CGDisplayCopyDisplayMode(id), cur.width == pick.width, cur.height == pick.height, cur.pixelWidth == pick.pixelWidth, cur.pixelHeight == pick.pixelHeight { return true }
        var cfg: CGDisplayConfigRef?
        guard CGBeginDisplayConfiguration(&cfg) == .success, let cfg else { return false }
        _ = CGConfigureDisplayWithDisplayMode(cfg, id, pick, nil)
        let r = CGCompleteDisplayConfiguration(cfg, .forSession)
        print("[monitor] Pantalla escondida en Retina: \(pick.width)x\(pick.height) puntos (\(r == .success ? "lista" : "macOS no la aceptó"))")
        return r == .success
    }

    /// Un monitor virtual es siempre una pantalla aparte, nunca espejo de otra: macOS a veces lo mete en un espejo al
    /// crearlo o al cambiarle la resolución (recuerda cómo estaba una pantalla con el mismo nombre), y se veía la
    /// pantalla principal duplicada. Se revisa un rato y, si está en espejo, se saca.
    private func keepApart(tries: Int) {
        let id = displayID
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.4) { [weak self] in
            guard let self, self.displayID == id, id != 0, CGDisplayIsOnline(id) != 0 else { return }
            if CGDisplayIsInMirrorSet(id) != 0 || CGDisplayMirrorsDisplay(id) != 0 {
                var cfg: CGDisplayConfigRef?
                if CGBeginDisplayConfiguration(&cfg) == .success, let cfg {
                    _ = CGConfigureDisplayMirrorOfDisplay(cfg, id, kCGNullDirectDisplay)
                    // (y los que eran espejo de él, tampoco)
                    var ids = [CGDirectDisplayID](repeating: 0, count: 16), n: UInt32 = 0
                    CGGetOnlineDisplayList(16, &ids, &n)
                    for d in ids.prefix(Int(n)) where CGDisplayMirrorsDisplay(d) == id { _ = CGConfigureDisplayMirrorOfDisplay(cfg, d, kCGNullDirectDisplay) }
                    if CGCompleteDisplayConfiguration(cfg, .forSession) != .success { CGCancelDisplayConfiguration(cfg) }
                }
                print("[monitor] macOS lo había puesto en espejo: vuelve a ser una pantalla aparte")
            }
            if tries > 1 { self.keepApart(tries: tries - 1) }
        }
    }

    func destroy() {
        if display != nil { print("[monitor] Segundo monitor quitado") }
        display = nil; displayID = 0
    }
}

/// Una ventana de una app de la Mac, capturada sola (aunque esté tapada) y enviada a su propia ventana del Quest.
@available(macOS 13.0, *)
final class WindowStream: NSObject, SCStreamOutput {
    let id: UInt32
    let encoder: DeskEncoder
    private var stream: SCStream?
    private var size = CGSize.zero
    private let queue = DispatchQueue(label: "ventana-captura", qos: .userInteractive)

    init(id: UInt32, send: @escaping (Data) -> Void) {
        self.id = id
        encoder = DeskEncoder(send: send, streamId: id, bitrate: 12_000_000)
    }

    var limit = 60
    private func config(_ w: SCWindow) -> SCStreamConfiguration {
        let cfg = SCStreamConfiguration()
        var scale = 2.0
        // (la escala de la pantalla donde está la ventana, no la de la principal: una ventana sacada al visor vive en la
        //  pantalla escondida)
        var did = CGMainDisplayID(), nd: UInt32 = 0
        CGGetDisplaysWithRect(w.frame, 1, &did, &nd)
        if let m = CGDisplayCopyDisplayMode(nd > 0 ? did : CGMainDisplayID()), m.width > 0 { scale = Double(m.pixelWidth) / Double(m.width) }
        var pw = Double(w.frame.width) * scale, ph = Double(w.frame.height) * scale
        let k = min(1.0, Double(DESK_MAX_W) / max(pw, ph, 1))   // a resolución real (Retina), hasta el máximo elegido
        pw *= k; ph *= k
        cfg.width = max(64, Int(pw) & ~1)
        cfg.height = max(64, Int(ph) & ~1)
        // (VRmin OS: las ventanas, en BGRA: con 4:2:0, Finder —con sus partes translúcidas— se veía todo negro. Son más
        //  chicas que la pantalla: la diferencia de memoria casi no se nota)
        cfg.pixelFormat = kCVPixelFormatType_32BGRA
        cfg.minimumFrameInterval = CMTime(value: 1, timescale: CMTimeScale(min(limit, DESK_FPS)))
        // (VRmin OS: sin el puntero: con dos ventanas en la pantalla escondida, el de una se veía también en la otra; el
        //  visor lo dibuja solo en la ventana donde está —ver CursorFeed—)
        cfg.showsCursor = false
        cfg.queueDepth = 3   // (lo mínimo: menos cuadros esperando, menos demora)
        if #available(macOS 14.0, *) { cfg.ignoreShadowsSingleWindow = true }
        return cfg
    }

    func start(_ w: SCWindow) {
        size = w.frame.size
        let s = SCStream(filter: SCContentFilter(desktopIndependentWindow: w), configuration: config(w), delegate: nil)
        do { try s.addStreamOutput(self, type: .screen, sampleHandlerQueue: queue) }
        catch { print("[ventanas] Error: \(error.localizedDescription)"); return }
        stream = s
        s.startCapture { e in if let e { print("[ventanas] No arrancó la captura de \(w.owningApplication?.applicationName ?? "?"): \(e.localizedDescription)") } }
    }

    private var lastFPS=0
    /// Si la ventana cambió de tamaño o de límite de FPS, la captura se adapta
    func update(_ w: SCWindow) {
        guard let s = stream, abs(w.frame.width - size.width) > 1 || abs(w.frame.height - size.height) > 1 || lastFPS != min(limit,DESK_FPS) else { return }
        lastFPS=min(limit,DESK_FPS)
        size = w.frame.size
        s.updateConfiguration(config(w)) { _ in }
    }

    func stop() { stream?.stopCapture(completionHandler: nil); stream = nil }

    private var lastPb: CVPixelBuffer?
    private var cadence = WindowCadence()
    func stream(_ stream: SCStream, didOutputSampleBuffer sampleBuffer: CMSampleBuffer, of type: SCStreamOutputType) {
        guard type == .screen else { return }
        let fresh = frameChanged(sampleBuffer) ? CMSampleBufferGetImageBuffer(sampleBuffer) : nil
        if let fresh { lastPb = fresh }
        guard let pb = lastPb,
              cadence.shouldSend(changed: fresh != nil, hidden: Unseen.shared.has(id), key: encoder.needsKey) else { return }
        if !saidFirst { saidFirst = true; Self.report(id, pb) }
        encoder.encode(pb)
    }
    private var saidFirst = false
    /// (VRmin OS: al registro, el tamaño y el brillo de la primera imagen de cada ventana: si sale negra, se ve ahí)
    private static func report(_ id: UInt32, _ pb: CVPixelBuffer) {
        guard CVPixelBufferGetPixelFormatType(pb) == kCVPixelFormatType_32BGRA else { return }
        CVPixelBufferLockBaseAddress(pb, .readOnly); defer { CVPixelBufferUnlockBaseAddress(pb, .readOnly) }
        guard let base = CVPixelBufferGetBaseAddress(pb) else { return }
        let w = CVPixelBufferGetWidth(pb), h = CVPixelBufferGetHeight(pb), row = CVPixelBufferGetBytesPerRow(pb)
        var sum = 0, n = 0
        for y in stride(from: h / 8, to: h * 7 / 8, by: max(1, h / 16)) {
            for x in stride(from: w / 8, to: w * 7 / 8, by: max(1, w / 16)) {
                let p = base.advanced(by: y * row + x * 4).assumingMemoryBound(to: UInt8.self)
                sum += Int(p[0]) + Int(p[1]) + Int(p[2]); n += 3
            }
        }
        print("[ventanas] Primera imagen de la ventana \(id): \(w)×\(h), brillo \(n > 0 ? sum / n : 0)/255\(n > 0 && sum / n < 6 ? " (negra)" : "")")
    }
}

/// 3D automático: una IA (Depth Anything V2, de Apple para Core ML) calcula la profundidad de cada imagen del escritorio
/// en el Neural Engine de la Mac; el Quest la usa para mostrar la TV con relieve (también sirve para juegos planos).
final class Depth3D {
    weak var direct: DirectDeskFX?
    var enabled = false {                     // escritorio (TV)
        didSet { if enabled && !oldValue { kick(0) } }
    }
    private var windows = Set<UInt32>()       // ventanas con su propio 3D
    private var lastRunBy: [UInt32: UInt64] = [:]
    private var range: [UInt32: (Float, Float)] = [:]
    // Última imagen (ya achicada para la IA) de cada pantalla y ventana: al activar el 3D se usa enseguida,
    // sin esperar a que la ventana cambie (una ventana quieta no manda imágenes nuevas)
    private var cache: [UInt32: CVPixelBuffer] = [:]
    private var cacheAt: [UInt32: UInt64] = [:]

    /// Prende o apaga el 3D de una ventana
    func setWindow(_ sid: UInt32, _ on: Bool) {
        lock.lock()
        let was = windows.contains(sid)
        if on { windows.insert(sid) } else { windows.remove(sid); lastRunBy[sid] = nil; range[sid] = nil }
        lock.unlock()
        if on && !was { kick(sid) }
    }

    /// Calcula ya la profundidad de la última imagen guardada (si la IA está lista y libre)
    private func kick(_ sid: UInt32) {
        lock.lock()
        guard let m = model, let pb = cache[sid], !busy else { lock.unlock(); return }
        busy = true; lastRunBy[sid] = DispatchTime.now().uptimeNanoseconds
        let r = range[sid] ?? (0, 1)
        lock.unlock()
        q.async { [self] in
            defer { lock.lock(); busy = false; lock.unlock() }
            run(m, pb, sid: sid, range: r)
        }
    }
    func clearWindows() { lock.lock(); windows.removeAll(); lastRunBy.removeAll(); range = range.filter { $0.key == 0 }; lock.unlock() }
    private(set) var statusText = ""
    private let dataDir: String
    private let send: (Data) -> Void
    private let q = DispatchQueue(label: "profundidad-3d", qos: .userInitiated)
    private let lock = NSLock()
    private var model: MLModel?
    private var loading = false
    private var busy = false
    private var inName = "", outName = ""
    private var inW = 518, inH = 392
    private let ci = CIContext(options: [.cacheIntermediates: false])
    private var inPB: CVPixelBuffer?
    private static let files = ["Manifest.json", "Data/com.apple.CoreML/model.mlmodel", "Data/com.apple.CoreML/weights/weight.bin"]
    private static let base = "https://huggingface.co/apple/coreml-depth-anything-v2-small/resolve/main/DepthAnythingV2SmallF16.mlpackage/"

    init(dataDir: String, send: @escaping (Data) -> Void) {
        self.dataDir = dataDir; self.send = send
        // Si la IA ya se bajó alguna vez, cargarla desde el principio (así el 3D arranca al instante)
        let compiled = URL(fileURLWithPath: dataDir.isEmpty ? NSTemporaryDirectory() : dataDir)
            .appendingPathComponent("modelos/DepthAnythingV2SmallF16.mlmodelc")
        if FileManager.default.fileExists(atPath: compiled.path) { prepare() }
    }

    private func setStatus(_ s: String) { lock.lock(); statusText = s; lock.unlock() }

    /// Baja el modelo la primera vez (≈50 MB), lo prepara para esta Mac y lo carga
    func prepare() {
        lock.lock()
        if model != nil || loading { lock.unlock(); return }
        loading = true
        lock.unlock()
        q.async { [self] in
            defer { lock.lock(); loading = false; lock.unlock() }
            let dir = URL(fileURLWithPath: dataDir.isEmpty ? NSTemporaryDirectory() : dataDir).appendingPathComponent("modelos")
            let compiled = dir.appendingPathComponent("DepthAnythingV2SmallF16.mlmodelc")
            let pkg = dir.appendingPathComponent("DepthAnythingV2SmallF16.mlpackage")
            let fm = FileManager.default
            do {
                if !fm.fileExists(atPath: compiled.path) {
                    for f in Self.files {
                        let dst = pkg.appendingPathComponent(f)
                        if fm.fileExists(atPath: dst.path) { continue }
                        setStatus(tr("Bajando la IA de 3D (≈50 MB, solo la primera vez)…", "Downloading the 3D AI (≈50 MB, first time only)…"))
                        try fm.createDirectory(at: dst.deletingLastPathComponent(), withIntermediateDirectories: true)
                        let sem = DispatchSemaphore(value: 0)
                        var err: Error?
                        URLSession.shared.downloadTask(with: URL(string: Self.base + f)!) { tmp, resp, e in
                            if let tmp, (resp as? HTTPURLResponse)?.statusCode == 200 {
                                do { try fm.moveItem(at: tmp, to: dst) } catch { err = error }
                            } else { err = e ?? NSError(domain: "descarga", code: (resp as? HTTPURLResponse)?.statusCode ?? -1) }
                            sem.signal()
                        }.resume()
                        sem.wait()
                        if let err { throw err }
                    }
                    setStatus(tr("Preparando la IA de 3D para esta Mac…", "Preparing the 3D AI for this Mac…"))
                    let tmp = try MLModel.compileModel(at: pkg)
                    try? fm.removeItem(at: compiled)
                    try fm.moveItem(at: tmp, to: compiled)
                }
                let cfg = MLModelConfiguration()
                if #available(macOS 13.0, *) { cfg.computeUnits = .cpuAndNeuralEngine } else { cfg.computeUnits = .all }
                let m = try MLModel(contentsOf: compiled, configuration: cfg)
                inName = m.modelDescription.inputDescriptionsByName.first(where: { $0.value.type == .image })?.key
                    ?? m.modelDescription.inputDescriptionsByName.keys.first ?? "image"
                outName = m.modelDescription.outputDescriptionsByName.keys.first ?? "depth"
                if let c = m.modelDescription.inputDescriptionsByName[inName]?.imageConstraint { inW = c.pixelsWide; inH = c.pixelsHigh }
                // Una pasada de prueba: la primera predicción prepara el motor neuronal (si no, tarda en la primera de verdad)
                var warm: CVPixelBuffer?
                CVPixelBufferCreate(nil, inW, inH, kCVPixelFormatType_32BGRA, [kCVPixelBufferIOSurfacePropertiesKey as String: [:]] as CFDictionary, &warm)
                if let warm { _ = try? m.prediction(from: MLDictionaryFeatureProvider(dictionary: [inName: MLFeatureValue(pixelBuffer: warm)])) }
                lock.lock(); model = m; lock.unlock()
                setStatus("")
                print("[3D] IA de profundidad lista (\(inW)x\(inH))")
                // Lo que ya estaba pedido mientras cargaba
                lock.lock(); let pend = Array(windows) + (enabled ? [0] : []); lock.unlock()
                for sid in pend { kick(sid) }
            } catch {
                setStatus(tr("No se pudo preparar el 3D: ", "Couldn't prepare 3D: ") + error.localizedDescription)
                print("[3D] Error: \(error)")
            }
        }
    }

    /// Una imagen nueva del escritorio (sid 0) o de una ventana: calcular su profundidad
    /// (hasta 15 por segundo cada una; la IA hace una por vez) y mandarla al Quest
    func submit(_ pb: CVPixelBuffer, sid: UInt32 = 0) {
        let now = DispatchTime.now().uptimeNanoseconds
        lock.lock()
        let on = sid == 0 ? enabled : windows.contains(sid)
        if !on {
            // Sin 3D: guardar de vez en cuando una copia chiquita, para arrancar al instante cuando se active
            let due = model != nil && now - (cacheAt[sid] ?? 0) > 500_000_000
            if due { cacheAt[sid] = now }
            lock.unlock()
            if due { q.async { [self] in if let small = smallCopy(pb) { lock.lock(); cache[sid] = small; lock.unlock() } } }
            return
        }
        guard let m = model, !busy, now - (lastRunBy[sid] ?? 0) > 66_000_000 else { lock.unlock(); return }
        busy = true; lastRunBy[sid] = now
        let r = range[sid] ?? (0, 1)
        lock.unlock()
        q.async { [self] in
            defer { lock.lock(); busy = false; lock.unlock() }
            guard let input = scaled(pb) else { return }
            run(m, input, sid: sid, range: r)
        }
    }

    /// Copia achicada (propia) de una imagen, al tamaño que pide la IA
    private func smallCopy(_ pb: CVPixelBuffer) -> CVPixelBuffer? {
        var out: CVPixelBuffer?
        CVPixelBufferCreate(nil, inW, inH, kCVPixelFormatType_32BGRA, [kCVPixelBufferIOSurfacePropertiesKey as String: [:]] as CFDictionary, &out)
        guard let o = out else { return nil }
        let img = CIImage(cvPixelBuffer: pb)
        ci.render(img.transformed(by: CGAffineTransform(scaleX: CGFloat(inW) / img.extent.width, y: CGFloat(inH) / img.extent.height)), to: o)
        return o
    }

    /// Profundidad de una imagen ya achicada → al Quest
    private func run(_ m: MLModel, _ input: CVPixelBuffer, sid: UInt32, range r: (Float, Float)) {
        var (lo, hi) = r
        do {
            guard let out = try? m.prediction(from: MLDictionaryFeatureProvider(dictionary: [inName: MLFeatureValue(pixelBuffer: input)])),
                  let fv = out.featureValue(for: outName) else { return }
            var vals: [Float] = []
            var w = 0, h = 0
            if let a = fv.multiArrayValue {
                let sh = a.shape.map { $0.intValue }
                guard sh.count >= 2 else { return }
                h = sh[sh.count - 2]; w = sh[sh.count - 1]
                vals = (0..<(w * h)).map { a[$0].floatValue }
            } else if let ob = fv.imageBufferValue {
                (vals, w, h) = Self.read(ob)
            }
            guard w > 0, h > 0, vals.count == w * h else { return }
            // Normalizar (1 = cerca) con límites que cambian despacio para que no "respire"
            var mn = Float.greatestFiniteMagnitude, mx = -Float.greatestFiniteMagnitude
            for v in vals { mn = min(mn, v); mx = max(mx, v) }
            lo = lo + (mn - lo) * 0.3; hi = hi + (mx - hi) * 0.3
            lock.lock(); range[sid] = (lo, hi); lock.unlock()
            let span = max(hi - lo, 1e-4)
            // A la mitad de tamaño alcanza (el relieve es suave)
            let ow = w / 2, oh = h / 2
            var px = [UInt8](repeating: 0, count: ow * oh)
            for y in 0..<oh { for x in 0..<ow {
                let v = (vals[(y * 2) * w + x * 2] - lo) / span
                px[y * ow + x] = UInt8(max(0, min(255, v * 255)))
            } }
            if sid==0 && direct?.acceptDepth(px,ow,oh)==true { return }
            let n = px.count
            let dst = UnsafeMutablePointer<UInt8>.allocate(capacity: n + 64)
            defer { dst.deallocate() }
            let sz = px.withUnsafeBufferPointer { compression_encode_buffer(dst, n + 64, $0.baseAddress!, n, nil, COMPRESSION_ZLIB) }
            guard sz > 0 else { return }
            var p = Data([9, sid == 0 ? 0 : 1])
            if sid != 0 { var b = sid.bigEndian; p.append(Data(bytes: &b, count: 4)) }
            var bw = UInt16(ow).bigEndian, bh = UInt16(oh).bigEndian, raw = UInt32(n).bigEndian
            p.append(Data(bytes: &bw, count: 2)); p.append(Data(bytes: &bh, count: 2)); p.append(Data(bytes: &raw, count: 4))
            p.append(dst, count: sz)
            send(p)
        }
    }

    /// VRmin OS: la profundidad de una foto (para su 3D en la app Fotos): un PNG gris, blanco = cerca.
    /// La primera vez baja y prepara la IA (puede tardar un poco).
    func depthImage(_ img: CGImage, done: @escaping (Data?) -> Void, tries: Int = 0) {
        lock.lock(); let m = model; lock.unlock()
        guard let m = m else {
            prepare()
            if tries > 60 { done(nil); return }
            DispatchQueue.global().asyncAfter(deadline: .now() + 2) { self.depthImage(img, done: done, tries: tries + 1) }
            return
        }
        q.async { [self] in
            var pb: CVPixelBuffer?
            CVPixelBufferCreate(nil, inW, inH, kCVPixelFormatType_32BGRA, [kCVPixelBufferIOSurfacePropertiesKey as String: [:]] as CFDictionary, &pb)
            guard let input = pb else { done(nil); return }
            let ciImg = CIImage(cgImage: img)
            ci.render(ciImg.transformed(by: CGAffineTransform(scaleX: CGFloat(inW) / ciImg.extent.width, y: CGFloat(inH) / ciImg.extent.height)), to: input)
            guard let out = try? m.prediction(from: MLDictionaryFeatureProvider(dictionary: [inName: MLFeatureValue(pixelBuffer: input)])),
                  let fv = out.featureValue(for: outName) else { done(nil); return }
            var vals: [Float] = []; var w = 0, h = 0
            if let a = fv.multiArrayValue {
                let sh = a.shape.map { $0.intValue }
                guard sh.count >= 2 else { done(nil); return }
                h = sh[sh.count - 2]; w = sh[sh.count - 1]
                vals = (0..<(w * h)).map { a[$0].floatValue }
            } else if let ob = fv.imageBufferValue { (vals, w, h) = Self.read(ob) }
            guard w > 0, h > 0, vals.count == w * h, let mn = vals.min(), let mx = vals.max() else { done(nil); return }
            let span = max(mx - mn, 1e-4)
            var px = vals.map { UInt8(max(0, min(255, ($0 - mn) / span * 255))) }
            let cg: CGImage? = px.withUnsafeMutableBytes { b in
                CGContext(data: b.baseAddress, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w,
                          space: CGColorSpaceCreateDeviceGray(), bitmapInfo: CGImageAlphaInfo.none.rawValue)?.makeImage()
            }
            done(cg.flatMap { MacPhotos.encode($0, type: UTType.png, quality: 1) })
        }
    }

    /// Achica la imagen del escritorio al tamaño que pide la IA
    private func scaled(_ pb: CVPixelBuffer) -> CVPixelBuffer? {
        if inPB == nil {
            CVPixelBufferCreate(nil, inW, inH, kCVPixelFormatType_32BGRA,
                                [kCVPixelBufferIOSurfacePropertiesKey as String: [:]] as CFDictionary, &inPB)
        }
        guard let out = inPB else { return nil }
        let img = CIImage(cvPixelBuffer: pb)
        let sx = CGFloat(inW) / img.extent.width, sy = CGFloat(inH) / img.extent.height
        ci.render(img.transformed(by: CGAffineTransform(scaleX: sx, y: sy)), to: out)
        return out
    }

    private static func half(_ b: UInt16) -> Float {
        let s: UInt32 = UInt32(b & 0x8000) << 16
        let e = Int((b >> 10) & 0x1f), m = UInt32(b & 0x3ff)
        if e == 0 { return (s != 0 ? -1 : 1) * Float(m) / 1024 / 16384 }
        if e == 31 { return 0 }
        return Float(bitPattern: s | UInt32(e - 15 + 127) << 23 | m << 13)
    }

    private static func read(_ pb: CVPixelBuffer) -> ([Float], Int, Int) {
        CVPixelBufferLockBaseAddress(pb, .readOnly)
        defer { CVPixelBufferUnlockBaseAddress(pb, .readOnly) }
        let w = CVPixelBufferGetWidth(pb), h = CVPixelBufferGetHeight(pb), row = CVPixelBufferGetBytesPerRow(pb)
        guard let base = CVPixelBufferGetBaseAddress(pb) else { return ([], 0, 0) }
        var out = [Float](repeating: 0, count: w * h)
        switch CVPixelBufferGetPixelFormatType(pb) {
        case kCVPixelFormatType_OneComponent16Half:
            for y in 0..<h { let r = (base + y * row).assumingMemoryBound(to: UInt16.self); for x in 0..<w { out[y * w + x] = half(r[x]) } }
        case kCVPixelFormatType_OneComponent32Float:
            for y in 0..<h { let r = (base + y * row).assumingMemoryBound(to: Float.self); for x in 0..<w { out[y * w + x] = r[x] } }
        case kCVPixelFormatType_OneComponent8:
            for y in 0..<h { let r = (base + y * row).assumingMemoryBound(to: UInt8.self); for x in 0..<w { out[y * w + x] = Float(r[x]) } }
        default:
            return ([], 0, 0)
        }
        return (out, w, h)
    }
}

struct MacWindow { let id: UInt32; let app: String; let title: String; let pid: pid_t; let frame: CGRect }

final class Lobby {
    struct GameEntry { let id: String; let name: String; var vr = true; var dir = ""; var icon = "" }   // vr: false = juego plano (se abre en una ventana)
    private let device: MTLDevice
    private let shared: Shared
    private let lock = NSLock()
    private var games: [GameEntry] = []
    /// Para la ventana del Modo Centinela (lista de juegos para abrir desde la Mac)
    func gameList() -> [GameEntry] { games }
    private var lastScan: UInt64 = 0
    private var status = ""
    private var launchingQ: (id: String, name: String, t: Int)?   // juego que se está abriendo desde el visor (para la pantalla de carga)
    private var lastGameActive = Date.distantPast
    private var preparingVR=false // guarded with launchingQ
    private var videoSession=false
    private var busy = false
    private var hover = -1
    private var drawnKey = ""
    private let TW = 1024, TH = 1280
    private let ctx: CGContext
    private var listTex: [MTLTexture] = []
    private var listIdx = 0
    private var anchorSet = false
    private var aPos = SIMD3<Float>(0, 0, 0), aFwd = SIMD3<Float>(0, 0, -1), aRight = SIMD3<Float>(1, 0, 0)
    private var prevTrig: [Float] = [0, 0]
    private var prevB: [Bool] = [false, false]
    private var lasers: [(SIMD3<Float>, SIMD3<Float>, Float)] = []
    private var hands: [simd_float4x4] = []
    private var cursor: SIMD3<Float>?
    private var desktopOn = false
    /// Qué pantalla de la Mac se ve en la pantalla principal del Quest (0 = la principal de la Mac)
    private var deskDisplay: CGDirectDisplayID = 0
    /// Ventanas de pantalla que muestran otra pantalla (botón «Cambiar de monitor»): ventana → pantalla
    private var dispRemap: [UInt32: CGDirectDisplayID] = [:]
    private var capture: AnyObject?
    private var texCache: CVMetalTextureCache?
    private var deskTex: MTLTexture?
    private var deskCV: [CVMetalTexture] = []
    private var deskAspect: Float = 16.0 / 9.0
    private var mouseDown = false
    private var lastMouse = CGPoint(x: -1, y: -1)
    private let scriptDir = URL(fileURLWithPath: CommandLine.arguments[0]).deletingLastPathComponent()
    private let dataDir = env["QVB_DATA"] ?? ""
    private let listW: Float = 0.8, listH: Float = 1.0
    private var listC = SIMD3<Float>(0, 1.4, -1.6)
    private var deskC = SIMD3<Float>(0.6, 1.4, -1.9)
    private let deskW: Float = 1.6

    // App nativa del Quest: los paneles viajan aparte (nítidos) en vez de dibujarse en el video
    var isNative: () -> Bool = { false }
    var networkStats: () -> [String: Int] = { [:] }
    var sendNative: (Data) -> Void = { _ in }
    private var resend = true
    private var lastPanels = ""
    private var lastPanelsAt: UInt64 = 0
    private var hiddenSent = false
    private var nativeNow = false
    private let directFX: DirectDeskFX
    private var deskEncoder: DeskEncoder!
    private var depth3D: Depth3D!
    func requestResend() { lock.lock(); resend = true; lock.unlock() }

    // MARK: Ventana 2D del Quest (lista y escritorio en una ventana normal, sin modo inmersivo)
    var mode2D = false
    var uiInHeadset = false   // sala VR con el menú y las ventanas dibujados por el Quest
    private var last2D = ""
    private var last2DAt: UInt64 = 0
    private var liveVR = [String:Bool]()
    private var liveReadAt: UInt64 = 0
    private var tick2DAt: UInt64 = 0
    private var inGame = false   // hay un juego VR abierto: el escritorio no se captura (ahorra Mac y Wi-Fi)
    // Para el indicador de rendimiento del Quest: qué juego está abierto y qué Mac es
    private var gameName = "", gameScanAt: UInt64 = 0
    private lazy var macModel: String = {
        let p = Process(); p.executableURL = URL(fileURLWithPath: "/usr/sbin/system_profiler"); p.arguments = ["SPHardwareDataType"]
        let pipe = Pipe(); p.standardOutput = pipe; p.standardError = FileHandle.nullDevice
        guard (try? p.run()) != nil else { return "Mac" }
        let out = String(decoding: pipe.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
        p.waitUntilExit()
        for l in out.split(separator: "\n") where l.contains("Model Name:") { return l.components(separatedBy: ":").last?.trimmingCharacters(in: .whitespaces) ?? "Mac" }
        return "Mac"
    }()
    /// El chip («Apple M2 Pro»…): el Quest recomienda la calidad según esto
    private lazy var macChip: String = {
        var n = 0
        sysctlbyname("machdep.cpu.brand_string", nil, &n, nil, 0)
        var b = [CChar](repeating: 0, count: max(1, n))
        sysctlbyname("machdep.cpu.brand_string", &b, &n, nil, 0)
        return String(cString: b)
    }()
    private func findGameName() -> String {
        let p = Process(); p.executableURL = URL(fileURLWithPath: "/bin/ps"); p.arguments = ["-axo", "command="]
        let pipe = Pipe(); p.standardOutput = pipe; p.standardError = FileHandle.nullDevice
        guard (try? p.run()) != nil else { return "" }
        let out = String(decoding: pipe.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
        p.waitUntilExit()
        var name = ""
        for l in out.split(separator: "\n") {
            guard let r = l.range(of: "steamapps\\common\\") else { continue }
            let rest = l[r.upperBound...]
            if let e = rest.firstIndex(of: "\\") { name = String(rest[..<e]); break }
        }
        return name
    }
    private var outputLevel = -1
    private var outputReadAt: UInt64 = 0
    func tick2D(gameActive: Bool) {
        // No reabrir ScreenCaptureKit entre dos cuadros lentos del juego.
        // Stop the desktop during startup, without advertising live game video
        // until the driver produces it. Never suspend flat games launched in a window.
        if gameActive { lastGameActive=Date() }
        lock.lock()
        let starting = preparingVR && (launchingQ.map { Int(Date().timeIntervalSince1970)-$0.t < 45 } ?? false)
        lock.unlock()
        // A steam compositor can stop submitting while the next scene loads.
        // Limit the grace period so a stuck driver cannot trap the user.
        let grace: TimeInterval = game.steamVROn ? 8 : 1.5
        videoSession = gameActive || (videoSession && Date().timeIntervalSince(lastGameActive)<grace)
        let suspend = !mode2D && (starting || videoSession)
        if inGame != suspend {
            if suspend { directFX.reset() }
            inGame = suspend
            // Con un juego la Mac vuelve a su pantalla de siempre, también si estaba en ancha o ultra ancha; al salir, como estaba
            if suspend && desktopOn {
                wideBeforeGame = wideAspect
                if wideAspect > 0 { setUltrawide(0) } else { setVrDesk(false) }
                BuiltinDim.shared.dim(false)
            }
            let wideAgain = !suspend && desktopOn && wideBeforeGame > 0
            if !suspend {
                if wideAgain { setUltrawide(wideBeforeGame) }
                deskFirst = false
                wideBeforeGame = 0
            }
            MouseBridge.shared.setActive(desktopOn && !suspend, display: deskDisplay)
            CursorFeed.shared.setActive(desktopOn && isNative() && !suspend)
            NotifWatch.shared.set(desktopOn && !suspend)
            if #available(macOS 13.0, *) {
                if suspend {
                    (capture as? DesktopCapture)?.stop()
                    capture = nil
                    (monCapture as? DesktopCapture)?.stop()
                    monCapture = nil
                    suspendedDisplays.formUnion(dispStreams.keys)
                    for id in Array(dispStreams.keys) { stopDisplay(id) }
                    pendingWins.formUnion(winStreams.keys)
                    for stream in winStreams.values { (stream as? WindowStream)?.stop() }
                    winStreams.removeAll()
                } else {
                    for id in overlays { refreshOverlay(id) }
                    overlays.removeAll()
                    let resume = suspendedDisplays
                    suspendedDisplays.removeAll()
                    for id in resume { startDisplay(id) }
                    winScanAt = 0
                    lastScan = 0
                    if desktopOn { deskEncoder.requestKey() }
                    if desktopOn && !wideAgain { startDeskCapture() }
                    // (la ancha arranca su captura cuando macOS la muestra; si no la mostró, la de siempre)
                    if wideAgain {
                        queue.asyncAfter(deadline: .now() + 6) { [weak self] in
                            guard let self, self.desktopOn, !self.inGame, self.capture == nil else { return }
                            self.startDeskCapture()
                        }
                    }
                    if monitor.displayID != 0 && !monitorPaused { startMonCapture() }
                }
            }
            print("[VR] Captura de escritorio y puente del mouse en pausa: \(suspend)")
        }
        let now = DispatchTime.now().uptimeNanoseconds
        if now - tick2DAt < 200_000_000 { return }
        tick2DAt = now
        if now &- liveReadAt >= 1_000_000_000 {
            liveReadAt = now
            if let data = try? Data(contentsOf: URL(fileURLWithPath:"live-vr.json")),
               let fresh = try? JSONDecoder().decode([String:Bool].self, from:data) { liveVR = fresh }
        }
        if !inGame && now-outputReadAt > 1_000_000_000 {
            outputLevel = macOutputVolume()
            outputReadAt = now
        }
        nativeNow = isNative() && !uiInHeadset
        // Durante la partida se conserva la última lista y se actualiza al volver.
        if !inGame && now - lastScan > (games.isEmpty ? 1_000_000_000 : 5_000_000_000) { lastScan = now; scanGames() }
        if (!inGame || !overlays.isEmpty) && now - winScanAt > (inGame ? 5_000_000_000 : 2_000_000_000) {
            winScanAt = now; scanWindows()
            // Los nombres de las pantallas se leen en el hilo principal (así lo pide macOS)
            DispatchQueue.main.async {
                let l = self.displayList()
                self.queue.async { self.displays = l }
            }
        }
        lock.lock(); var st = status; var b = busy; lock.unlock()
        if !b, let (text, _) = ownProgress(gameActive) { st = text; b = true }
        var err = ""
        if #available(macOS 13.0, *), desktopOn, let c = capture as? DesktopCapture, let f = c.failed { err = f }
        if gameActive && now - gameScanAt > (gameName.isEmpty ? 3_000_000_000 : 30_000_000_000) {   // (ps, aparte: no frena este hilo)
            gameScanAt = now
            DispatchQueue.global(qos: .utility).async { [weak self] in
                guard let self else { return }
                let n = self.findGameName()
                self.queue.async { self.gameName = n }
            }
        }
        if !inGame { gameName = "" }
        let obj: [String: Any] = ["type": "lobby2d", "liveVR": liveVR, "launching": launchingInfo(gameActive) ?? NSNull(), "game": videoSession, "gameName": gameName, "macModel": macModel, "macChip": macChip, "busy": b, "status": st, "desk": desktopOn, "deskErr": err,
                                  "depth3d": depth3D.enabled, "depthStatus": depth3D.statusText,
                                  "cfg": ["eye": GEN_EYE, "fps": GEN_FPS, "mbps": GEN_MBPS, "audioMac": env["VR_AUDIO_MAC"] == "1", "fov": GEN_FOV,   // (los generales)
                                          "codec": env["VR_CODEC"] ?? "hevc", "run": "\(EYE) · \(FPS) Hz · \(BITRATE / 1_000_000) Mbps",
                                          "audio": env["VR_AUDIO"] == "0" ? "mac" : env["VR_AUDIO_MAC"] == "1" ? "both" : "quest",
                                          "deskMaxW": DESK_MAX_W, "deskFps": DESK_FPS, "deskMbps": DESK_MBPS,
                                          "deskAudio": DESK_AUDIO == 1 ? "quest" : DESK_AUDIO == 2 ? "both" : "mac"] as [String: Any],
                                  "games": games.map { g -> [String: Any] in
                                      var o: [String: Any] = ["id": g.id, "name": g.name, "vr": g.vr, "dir": g.dir]
                                      if g.id == "438100", env["VR_VOILE"] == "1", chatMissingSetup() { o["warn"] = chatWarning() }
                                      if !g.icon.isEmpty { o["icon"] = g.icon }   // icono del .exe (juegos de fuera de Steam)
                                      return o
                                  },
                                  "monitor": monitor.displayID != 0, "ultrawide": wideAspect, "ultrawideErr": wideErr, "mouseErr": MouseBridge.shared.problem, "monitorErr": monErr, "displays": displays, "mainDisplay": mainDisplayInfo(), "torn": WindowTear.shared.tornIDs(), "deskDisplay": Self.displayBit | (deskDisplay == 0 ? CGMainDisplayID() : deskDisplay), "monitorId": monitor.displayID != 0 ? Self.displayBit | monitor.displayID : 0,
                                  "outputLevel": outputLevel, "typing": !inGame && Typing.shared.active, "macHz": macHz(), "vigia": Vigia.shared.on, "ll": linkLocalAddrs(), "perf": gameActive ? Perf.shared.snapshot().merging(networkStats()) { _, v in v } : [String: Any](), "adv": GameProfiles.shared.state(),
                                  "virtualMain": vrDesk.displayID != 0 && CGMainDisplayID() == vrDesk.displayID && (deskDisplay == 0 || deskDisplay == vrDesk.displayID),
                                  "windows": macWins.map { ["id": $0.id, "app": $0.app, "title": $0.title,
                                                           "w": Int($0.frame.width), "h": Int($0.frame.height)] as [String: Any] }]
        guard let d = try? JSONSerialization.data(withJSONObject: obj, options: [.sortedKeys]),
              let s = String(data: d, encoding: .utf8) else { return }
        if s != last2D || now - last2DAt > 2_000_000_000 { last2D = s; last2DAt = now; sendText(s) }
    }
    // Ventanas de la Mac (una ventana del Quest por cada una)
    var queue: DispatchQueue = .main
    private var macWins: [MacWindow] = []
    private var scWins: [UInt32: AnyObject] = [:]
    private var winStreams: [UInt32: AnyObject] = [:]
    // Only streams explicitly selected in the game menu may run over a game.
    private var overlays = Set<UInt32>()
    private func captureLimit(_ sid: UInt32) -> Int {
        min(windowRates[sid] ?? 60, inGame ? 30 : 60)
    }
    private func refreshOverlay(_ sid: UInt32) {
        guard #available(macOS 13.0, *) else { return }
        let cap = captureLimit(sid)
        if sid == VirtualMonitor.streamId {
            (monCapture as? DesktopCapture)?.refreshRate(limit: cap)
        } else if let display = dispStreams[sid]?.0 as? DesktopCapture {
            display.refreshRate(limit: cap)
        } else if let st = winStreams[sid] as? WindowStream {
            st.limit = cap
            if let w = scWins[sid] as? SCWindow { st.update(w) }
        }
    }
    private var windowRates: [UInt32: Int] = [:]
    private var winScanAt: UInt64 = 0
    private var focusedWin: UInt32 = 0
    private var pendingWins: Set<UInt32> = []   // pedidas antes de tener la lista de ventanas
    // (también ancho y ultra ancho, como la principal; nunca en espejo; sin la variante Retina: con ella, en ancho y ultra
    //  ancho macOS elegía la mitad —1866 × 800, 1920 × 540— y todo se veía al doble, como estirado)
    private let monitor: VirtualMonitor = { let m = VirtualMonitor(maxW: 5120, maxAspect: 3.6); m.alone = true; m.hiDPI = false; return m }()
    private var monitorPaused = false
    private var suspendedDisplays = Set<UInt32>()
    private var pausedDisplays = Set<UInt32>()
    private var monCapture: AnyObject?
    private var monEncoder: DeskEncoder!
    private var monErr = ""
    private var monAspect = 1.6
    private var lastResize: [UInt32: (Int, Int)] = [:]
    // Otras pantallas de la Mac (monitor físico conectado): cada una en su ventana del Quest
    private static let displayBit: UInt32 = 0x4000_0000
    private var dispStreams: [UInt32: (AnyObject, DeskEncoder)] = [:]
    private static func isDisplay(_ sid: UInt32) -> Bool { sid & displayBit != 0 && sid != VirtualMonitor.streamId }
    private static func displayID(_ sid: UInt32) -> CGDirectDisplayID { sid & ~displayBit }

    private var displays: [[String: Any]] = []
    /// La pantalla principal de la Mac como una pantalla más (para abrirla durante un juego, cuando el escritorio está apagado)
    private func mainDisplayInfo() -> [String: Any] {
        let d = CGMainDisplayID(), b = CGDisplayBounds(d)
        let name = NSScreen.main?.localizedName ?? "Mac"
        return ["id": Self.displayBit | d, "name": name, "w": Int(b.width), "h": Int(b.height)]
    }

    /// Hasta cuántos cuadros por segundo muestra la pantalla que se ve en el visor (Air: 60 · Pro con ProMotion: 120):
    /// el escritorio nunca se manda más rápido que eso (más no se vería)
    private func macHz() -> Int {
        let d = deskDisplay == 0 ? CGMainDisplayID() : deskDisplay
        let scr = NSScreen.screens.first(where: { ($0.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber)?.uint32Value == d }) ?? NSScreen.main
        let hz = scr?.maximumFramesPerSecond ?? 60
        return hz > 0 ? hz : 60
    }

    private func displayList() -> [[String: Any]] {
        var cnt: UInt32 = 0
        var ids = [CGDirectDisplayID](repeating: 0, count: 16)
        guard CGGetActiveDisplayList(16, &ids, &cnt) == .success else { return [] }
        var out: [[String: Any]] = []
        for d in ids.prefix(Int(cnt)) where d != CGMainDisplayID() && d != monitor.displayID && !WindowTear.shared.isTornDisplay(d) {   // (las de las ventanas sacadas, nunca)
            let b = CGDisplayBounds(d)
            let name = NSScreen.screens.first(where: { ($0.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber)?.uint32Value == d })?.localizedName ?? "Monitor"
            out.append(["id": Self.displayBit | d, "name": name, "w": Int(b.width), "h": Int(b.height)])
        }
        return out
    }

    /// (VRmin OS) la pantalla de la Mac que muestra la ventana sid del visor (una ventana sacada: la suya)
    private func dispOf(_ sid: UInt32) -> CGDirectDisplayID { WindowTear.shared.displayOf(sid) ?? dispRemap[sid] ?? Self.displayID(sid) }

    private func startDisplay(_ sid: UInt32) {
        guard #available(macOS 13.0, *) else { return }
        guard !pausedDisplays.contains(sid) else { return }
        if inGame && !overlays.contains(sid) { suspendedDisplays.insert(sid); return }
        if let e = dispStreams[sid] { e.1.requestKey(); return }
        // (VRmin OS: una ventana sacada que todavía traés: su pantalla se crea al soltarla; hasta entonces, nada)
        if WindowTear.shared.isTorn(sid) && !WindowTear.shared.isPlaced(sid) {
            queue.asyncAfter(deadline: .now() + 0.05) { [weak self] in if WindowTear.shared.isTorn(sid) { self?.startDisplay(sid) } }
            return
        }
        let enc = DeskEncoder(send: { [weak self] d in self?.sendNative(d) }, streamId: sid, bitrate: WindowTear.shared.isTorn(sid) ? 9_000_000 : 20_000_000)
        let c = DesktopCapture()
        c.displayID = dispOf(sid)
        let torn = WindowTear.shared.isTorn(sid)
        c.streamId = sid
        // El cursor se compone en el visor. No codificar Finder al ritmo de la principal.
        c.maxFPS = captureLimit(sid)   // Pantallas secundarias y ventanas separadas
        c.cursor = !torn   // (VRmin OS: en las ventanas sacadas, el puntero lo dibuja el visor)
        // (VRmin OS: una ventana sacada, recién cuando la app ya está adentro de su pantalla: antes se veía el escritorio vacío)
        c.needsKey = { enc.needsKey }
        c.onFrame = { pb in if torn && !WindowTear.shared.isPlaced(sid) { return }; enc.encode(pb) }
        c.start()
        dispStreams[sid] = (c, enc)
        print("[monitor] Mostrando en el Quest la pantalla \(dispOf(sid))")
    }

    private func stopDisplay(_ sid: UInt32) {
        guard #available(macOS 13.0, *), let e = dispStreams[sid] else { return }
        (e.0 as? DesktopCapture)?.stop()
        dispStreams[sid] = nil
    }

    // VRmin OS: pantalla principal ultrawide. Es un monitor virtual ancho que pasa a ser la pantalla principal; la de la
    // MacBook queda mostrando lo mismo (en espejo) mientras lo usás. Todo vuelve como estaba al apagarlo o al cerrar
    // VRmin Host (la configuración es «solo por esta sesión»).
    private let wide = VirtualMonitor(name: "VRmin Ultrawide", product: 3, maxW: 5120, maxH: 2160, height: 1440,
                                      maxAspect: 3.6, mm: NSSize(width: 1190, height: 335))
    private var wideAspect = 0.0
    private var wideBeforeGame = 0.0   // (la forma que tenía al entrar al juego)
    private var wideRevision = 0

    private var wideErr = ""   // (VRmin OS: lo que salió mal con la ultrawide; se ve en la app Mac del visor)

    private func setUltrawide(_ aspect: Double) {
        guard #available(macOS 13.0, *) else { wideErr = "Necesita macOS 13 o más nuevo"; return }
        // (el visor la vuelve a pedir cada vez que manda sus ajustes: ya puesta, no se rearman las pantallas de nuevo; cada
        //  rearmado le devolvía la luz a la MacBook y a los monitores)
        if aspect > 0, wide.displayID != 0, abs(aspect - wideAspect) < 0.01, wideErr.isEmpty { return }
        wideRevision &+= 1
        wideErr = ""
        if aspect <= 0 {
            guard wide.displayID != 0 else { return }
            CGRestorePermanentDisplayConfiguration()
            wide.destroy(); wideAspect = 0
            deskDisplay = 0
            if desktopOn {
                restartAfterResize()
                // (las pantallas de verdad vuelven a ser aparte: siguen apagadas y sus ventanas vienen a la que ves)
                BuiltinDim.shared.again()
                DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) {
                    if BuiltinDim.shared.wanted, BuiltinDim.extendedDesktop() { DeskTransfer.enter() }
                }
            }
            print("[ultrawide] Pantalla principal normal otra vez")
            return
        }
        setVrDesk(false)   // (VRmin OS: la ultrawide reemplaza a la pantalla del visor)
        let previousSize = wide.fixedSize
        wide.fixedSize = UltraTextMode.size(aspect)
        if wide.displayID == 0 {
            if let e = wide.create(aspect: aspect) {
                print("[ultrawide] \(e) (Retina); probando sin Retina")
                wide.hiDPI = false
                if let e2 = wide.create(aspect: aspect) { wideFailed(e2); return }
            }
        } else if !wide.apply(aspect: aspect) { wide.fixedSize = previousSize; wideErr = "macOS no aceptó esa forma"; print("[ultrawide] No se pudo cambiar la forma"); return }
        wideAspect = aspect
        waitOnline(tries: 16)
    }

    private func wideFailed(_ why: String) {
        wideErr = why; wideAspect = 0
        print("[ultrawide] \(why)")
        if desktopOn { BuiltinDim.shared.dim(true) }   // (sigue la de siempre: se apagan igual)
    }

    /// macOS tarda un momento en mostrar el monitor nuevo: se espera a que aparezca (hasta 4 s) y recién ahí se acomoda
    private func waitOnline(tries: Int) {
        let revision = wideRevision
        queue.asyncAfter(deadline: .now() + 0.25) { [weak self] in
            guard let self, self.wideRevision == revision, self.wide.displayID != 0 else { return }
            var ids = [CGDirectDisplayID](repeating: 0, count: 16), n: UInt32 = 0
            CGGetOnlineDisplayList(16, &ids, &n)
            let online = Array(ids.prefix(Int(n)))
            if !online.contains(self.wide.displayID) {
                if tries > 0 { self.waitOnline(tries: tries - 1) }
                else { self.wideFailed("macOS no mostró la pantalla ultrawide") }
                return
            }
            // La ultrawide pasa a ser la principal (la que está en 0,0); la de la MacBook, en espejo de ella. Si macOS no
            // acepta el espejo, queda como pantalla aparte (igual está apagada mientras usás el visor).
            let wideW = Int32(CGDisplayPixelsWide(self.wide.displayID)), wideH = Int32(CGDisplayPixelsHigh(self.wide.displayID))
            var r: CGError = .failure
            ExternalWindows.saveNow()   // (antes de juntarlas: después ya no se sabe en qué monitor estaba cada ventana)
            for mirror in [true, false] {
                var cfg: CGDisplayConfigRef?
                guard CGBeginDisplayConfiguration(&cfg) == .success, let cfg else { continue }
                _ = CGConfigureDisplayOrigin(cfg, self.wide.displayID, 0, 0)
                // (todas las de verdad de una vez, también los monitores: antes quedaban para un segundo cambio, y entre los dos
                //  el monitor se veía como espejo)
                for d in online where d != self.wide.displayID && CGDisplayVendorNumber(d) != 0x5156 && (mirror || CGDisplayIsBuiltin(d) != 0) {
                    if mirror { _ = CGConfigureDisplayMirrorOfDisplay(cfg, d, self.wide.displayID) }
                    else { _ = CGConfigureDisplayOrigin(cfg, d, wideW, wideH) }   // (en la esquina: el mouse casi no se va para ahí)
                }
                r = CGCompleteDisplayConfiguration(cfg, .forSession)
                print("[ultrawide] \(mirror ? "Con espejo" : "Sin espejo"): \(r == .success ? "lista" : "macOS no la aceptó (\(r.rawValue))")")
                if r == .success { break }
            }
            if r != .success { self.wideFailed("macOS no aceptó la pantalla ultrawide (\(r.rawValue))"); return }
            print("[ultrawide] Pantalla principal ultrawide (\(String(format: "%.2f", self.wideAspect)):1, \(wideW)×\(wideH))")
            self.deskDisplay = self.wide.displayID   // (se captura la ultrawide, sea o no la principal)
            if self.desktopOn { BuiltinDim.shared.dim(true); BuiltinDim.shared.again() }   // (recién ahora, con las pantallas ya en su lugar)
            self.queue.asyncAfter(deadline: .now() + 0.8) { [weak self] in
                guard let self, self.desktopOn, self.wideRevision == revision, self.deskDisplay == self.wide.displayID else { return }
                if #available(macOS 13.0, *) { self.restartAfterResize() }
            }
        }
    }

    @available(macOS 13.0, *)
    private func restartAfterResize() {
        deskFirst = false
        deskEncoder.requestKey()
        MouseBridge.shared.setActive(!inGame, display: deskDisplay)
        startDeskCapture()
    }

    /// VRmin OS: la Mac acomoda el monitor virtual como está en el visor (al lado de la principal, por el mismo lado y a
    /// la misma altura): así el mouse sale de una pantalla por el mismo borde que ves, cruza el espacio entre las dos en
    /// el visor y entra en la otra; nunca aparece del otro lado
    private var monSide = "r", monOff = 0.0
    private func arrangeMonitor() {
        let id = monitor.displayID
        guard id != 0, CGDisplayIsOnline(id) != 0 else { return }
        let mainB = CGDisplayBounds(deskDisplay == 0 ? CGMainDisplayID() : deskDisplay), mb = CGDisplayBounds(id)
        var x = mainB.maxX, y = mainB.midY + monOff * mainB.height - mb.height / 2
        switch monSide {
        case "l": x = mainB.minX - mb.width
        case "u": y = mainB.minY - mb.height; x = mainB.midX + monOff * mainB.width - mb.width / 2
        case "d": y = mainB.maxY; x = mainB.midX + monOff * mainB.width - mb.width / 2
        default: break
        }
        // (que se toquen aunque esté muy corrido: macOS pide que las pantallas compartan algo de borde)
        if monSide == "l" || monSide == "r" { y = min(max(y, mainB.minY - mb.height + 100), mainB.maxY - 100) }
        else { x = min(max(x, mainB.minX - mb.width + 100), mainB.maxX - 100) }
        if abs(mb.origin.x - x) < 2 && abs(mb.origin.y - y) < 2 { return }
        var cfg: CGDisplayConfigRef?
        guard CGBeginDisplayConfiguration(&cfg) == .success, let cfg else { return }
        _ = CGConfigureDisplayOrigin(cfg, id, Int32(x.rounded()), Int32(y.rounded()))
        if CGCompleteDisplayConfiguration(cfg, .forSession) == .success {
            print("[monitor] Acomodado como en el visor: \(monSide) (\(Int(x)), \(Int(y)))")
        } else { CGCancelDisplayConfiguration(cfg); print("[monitor] macOS no aceptó acomodarlo") }
    }

    private var monStoppedAt: UInt64 = 0
    /// VRmin OS: la resolución del monitor virtual, la misma que la de la pantalla principal en esa forma: ancha y ultra
    /// ancha como la principal ultrawide (1440 de alto), normal la que macOS usa para la pantalla de la Mac (sus puntos:
    /// en una MacBook Air, 1470 × 956). Así todo se ve del mismo tamaño que en la principal (con 2460 × 1600, el texto y
    /// las ventanas quedaban mucho más chicos)
    static func monitorSize(shape: Int) -> (UInt32, UInt32) {
        switch shape {
        case 2: return (5120, 1440)
        case 1: return (3360, 1440)
        default:
            let b = CGDisplayBounds(CGMainDisplayID())
            guard b.width >= 640, b.height >= 400 else { return (1728, 1080) }
            return (UInt32(b.width) & ~1, UInt32(b.height) & ~1)
        }
    }

    private func startMonitor() {
        guard #available(macOS 13.0, *) else { monErr = "Necesita macOS 13 o más nuevo"; return }
        guard !monitorPaused else { return }
        if monitor.displayID != 0 {
            monEncoder.requestKey()
            if monCapture == nil { startMonCapture() }
            return
        }
        // (recién cerrado: macOS todavía lo está sacando; uno nuevo enseguida a veces no aparecía)
        let since = Double(DispatchTime.now().uptimeNanoseconds &- monStoppedAt) / 1e9
        if monStoppedAt != 0 && since < 1.5 {
            queue.asyncAfter(deadline: .now() + (1.5 - since)) { [weak self] in self?.startMonitor() }
            return
        }
        if monitor.fixedSize == nil { monitor.fixedSize = Self.monitorSize(shape: monAspect > 3 ? 2 : monAspect > 2 ? 1 : 0) }
        if let e = monitor.create(aspect: monAspect) { monErr = e; print("[monitor] \(e)"); return }
        monErr = ""
        if monEncoder == nil { monEncoder = DeskEncoder(send: { [weak self] d in self?.sendNative(d) }, streamId: VirtualMonitor.streamId, bitrate: 20_000_000) }
        startMonCapture()
        print("[monitor] Monitor virtual listo (\(CGDisplayPixelsWide(monitor.displayID))×\(CGDisplayPixelsHigh(monitor.displayID)))")
        queue.asyncAfter(deadline: .now() + 1.0) { [weak self] in self?.arrangeMonitor() }
    }

    private func startMonCapture(tries: Int = 0) {
        guard (!inGame || overlays.contains(VirtualMonitor.streamId)), !monitorPaused, monitor.displayID != 0 else { return }
        guard #available(macOS 13.0, *) else { return }
        // (macOS tarda en poner la resolución pedida —un momento tiene otra, por ejemplo 1920 de ancho—: se espera a que
        //  la tenga antes de capturar; si se capturaba antes, la imagen quedaba con otra forma y se veía estirada)
        let want = Int(monitor.pixels.width), id = monitor.displayID
        if want > 0, id != 0, let m = CGDisplayCopyDisplayMode(id), m.pixelWidth != want || m.width != want, tries < 20 {
            if tries == 4 || tries == 12 { monitor.forceMode() }   // (macOS puso otra: se elige la pedida de su lista)
            queue.asyncAfter(deadline: .now() + 0.25) { [weak self] in self?.startMonCapture(tries: tries + 1) }
            return
        }
        if let m = CGDisplayCopyDisplayMode(id) { print("[monitor] Se captura con la resolución que tiene: \(m.width)x\(m.height)\(want > 0 && m.width != want ? " (macOS no puso la pedida)" : "")") }
        (monCapture as? DesktopCapture)?.stop()
        let c = DesktopCapture()
        c.maxFPS = captureLimit(VirtualMonitor.streamId)
        c.displayID = monitor.displayID
        c.streamId = VirtualMonitor.streamId
        c.cursor = !MouseBridge.shared.trusted   // (VRmin OS: el puntero lo dibuja el visor, como en la pantalla principal)
        let enc = monEncoder!
        c.needsKey = { enc.needsKey }
        c.onFrame = { pb in enc.encode(pb) }
        c.start()
        monCapture = c
    }

    func stopMonitor() {
        monitorPaused = false
        guard #available(macOS 13.0, *) else { return }
        (monCapture as? DesktopCapture)?.stop(); monCapture = nil
        if monitor.displayID != 0 { monStoppedAt = DispatchTime.now().uptimeNanoseconds }
        monitor.destroy()
    }

    /// La ventana del Quest cambió de tamaño: adaptar la ventana de la Mac (o el monitor) a esa forma
    private func resizeFor(_ sid: UInt32, qw: Int, qh: Int, shape: Int? = nil) {
        // (VRmin OS: una ventana sacada: su pantalla cambia de tamaño y la captura arranca de nuevo)
        if qw > 100, qh > 100, WindowTear.shared.resize(sid, w: qw, h: qh) {
            queue.asyncAfter(deadline: .now() + 1.0) { [weak self] in
                guard let self, self.dispStreams[sid] != nil else { return }
                self.stopDisplay(sid); self.startDisplay(sid)
            }
            return
        }
        guard qw > 100, qh > 100, !Self.isDisplay(sid) else { return }
        if let l = lastResize[sid], l == (qw, qh) { return }
        lastResize[sid] = (qw, qh)
        let aspect = Double(qw) / Double(qh)
        if sid == VirtualMonitor.streamId {
            monAspect = aspect
            monitor.fixedSize = Self.monitorSize(shape: shape ?? (aspect > 3 ? 2 : aspect > 2 ? 1 : 0))
            if monitor.displayID != 0, monitor.apply(aspect: aspect) {
                // La captura arranca de nuevo con la resolución nueva (después de que macOS la aplique)
                queue.asyncAfter(deadline: .now() + 0.8) { [weak self] in
                    guard let self, self.monitor.displayID != 0 else { return }
                    self.startMonCapture()
                }
            }
            return
        }
        guard let mw = macWins.first(where: { $0.id == sid }), let fr = windowFrame(sid), let el = axWindow(mw, fr) else { return }
        // Tamaño en puntos de la Mac ≈ tamaño de la ventana del Quest, sin pasarse de la pantalla
        let vis = visibleFrameCG()
        var w = CGFloat(qw), h = CGFloat(qh)
        let k = min(1, vis.width / w, vis.height / h)
        w *= k; h *= k
        var size = CGSize(width: w.rounded(), height: h.rounded())
        var pos = CGPoint(x: min(max(fr.minX, vis.minX), vis.maxX - size.width), y: min(max(fr.minY, vis.minY), vis.maxY - size.height))
        if let pv = AXValueCreate(.cgPoint, &pos) { AXUIElementSetAttributeValue(el, kAXPositionAttribute as CFString, pv) }
        if let sv = AXValueCreate(.cgSize, &size) { AXUIElementSetAttributeValue(el, kAXSizeAttribute as CFString, sv) }
        winScanAt = 0   // volver a leer las ventanas pronto
    }

    /// Zona útil de la pantalla principal (sin la barra de menú ni el Dock), en coordenadas de arriba hacia abajo
    private func visibleFrameCG() -> CGRect {
        DispatchQueue.main.sync {
            guard let scr = NSScreen.screens.first else { return CGDisplayBounds(CGMainDisplayID()) }
            let vf = scr.visibleFrame, full = scr.frame
            return CGRect(x: vf.minX, y: full.maxY - vf.maxY, width: vf.width, height: vf.height)
        }
    }
    static let hiddenApps: Set<String> = ["local.questvrbridge.app", "local.questvrbridge.os", "com.apple.dock", "com.apple.WindowManager",
        "com.apple.controlcenter", "com.apple.notificationcenterui", "com.apple.Spotlight", "com.apple.systemuiserver"]

    private func scanWindows() {
        guard #available(macOS 13.0, *) else { return }
        SCShareableContent.getExcludingDesktopWindows(true, onScreenWindowsOnly: true) { [weak self] content, _ in
            guard let self, let content else { return }
            var list: [MacWindow] = []
            var map: [UInt32: AnyObject] = [:]
            for w in content.windows {
                guard w.windowLayer == 0, w.isOnScreen, w.frame.width >= 200, w.frame.height >= 120,
                      let app = w.owningApplication, !Self.hiddenApps.contains(app.bundleIdentifier),
                      !app.applicationName.isEmpty else { continue }
                list.append(MacWindow(id: w.windowID, app: app.applicationName, title: w.title ?? "", pid: app.processID, frame: w.frame))
                map[w.windowID] = w
            }
            list.sort { ($0.app, $0.id) < ($1.app, $1.id) }
            self.queue.async {
                self.macWins = list
                self.scWins = map
                for (id, st) in self.winStreams { if let w = map[id] as? SCWindow { (st as? WindowStream)?.update(w) } }
                let pend = self.pendingWins
                self.pendingWins = []
                for id in pend { self.startWindow(id) }
            }
        }
    }

    func requestWinKey(_ id: UInt32) {
        guard #available(macOS 13.0, *) else { return }
        if id == VirtualMonitor.streamId { monEncoder?.requestKey(); return }
        if Self.isDisplay(id) { dispStreams[id]?.1.requestKey(); return }
        (winStreams[id] as? WindowStream)?.encoder.requestKey()
    }

    func stopWindows() {
        guard #available(macOS 13.0, *) else { return }
        pausedDisplays.removeAll()
        suspendedDisplays.removeAll()
        pendingWins.removeAll()
        for sid in Array(dispStreams.keys) { stopDisplay(sid) }
        for (_, st) in winStreams { (st as? WindowStream)?.stop() }
        winStreams = [:]
        windowRates.removeAll()
        overlays.removeAll()
        depth3D?.clearWindows()
    }

    /// Posición actual de la ventana en la pantalla de la Mac (puede haberse movido)
    private func windowFrame(_ id: UInt32) -> CGRect? {
        if let info = CGWindowListCopyWindowInfo([.optionIncludingWindow], CGWindowID(id)) as? [[String: Any]],
           let b = info.first?[kCGWindowBounds as String] as? [String: Any],
           let r = CGRect(dictionaryRepresentation: b as CFDictionary) { return r }
        return macWins.first(where: { $0.id == id })?.frame
    }

    /// Trae la ventana al frente en la Mac (para que el clic y el teclado vayan a ella)
    private func focusWindow(_ w: MacWindow, _ frame: CGRect) {
        let appEl = AXUIElementCreateApplication(w.pid)
        AXUIElementSetAttributeValue(appEl, kAXFrontmostAttribute as CFString, kCFBooleanTrue)
        NSRunningApplication(processIdentifier: w.pid)?.activate(options: [])
        if let el = axWindow(w, frame) {
            AXUIElementPerformAction(el, kAXRaiseAction as CFString)
            AXUIElementSetAttributeValue(el, kAXMainAttribute as CFString, kCFBooleanTrue)
        }
    }

    /// La misma ventana vista por Accesibilidad (para traerla al frente o cambiarle el tamaño)
    private func axWindow(_ w: MacWindow, _ frame: CGRect) -> AXUIElement? {
        let appEl = AXUIElementCreateApplication(w.pid)
        var value: CFTypeRef?
        guard AXUIElementCopyAttributeValue(appEl, kAXWindowsAttribute as CFString, &value) == .success,
              let wins = value as? [AXUIElement] else { return nil }
        var best: AXUIElement?
        for el in wins {
            var pv: CFTypeRef?, sv: CFTypeRef?
            var pos = CGPoint.zero, size = CGSize.zero
            if AXUIElementCopyAttributeValue(el, kAXPositionAttribute as CFString, &pv) == .success, let pv { AXValueGetValue(pv as! AXValue, .cgPoint, &pos) }
            if AXUIElementCopyAttributeValue(el, kAXSizeAttribute as CFString, &sv) == .success, let sv { AXValueGetValue(sv as! AXValue, .cgSize, &size) }
            if abs(pos.x - frame.minX) < 4 && abs(pos.y - frame.minY) < 4 && abs(size.width - frame.width) < 4 { best = el; break }
            var tv: CFTypeRef?
            if best == nil, AXUIElementCopyAttributeValue(el, kAXTitleAttribute as CFString, &tv) == .success, (tv as? String) == w.title, !w.title.isEmpty { best = el }
        }
        return best
    }

    private func startWindow(_ sid: UInt32) {
        if inGame && !overlays.contains(sid) { pendingWins.insert(sid); return }
        guard #available(macOS 13.0, *), winStreams[sid] == nil, let w = scWins[sid] as? SCWindow else { return }
        let st = WindowStream(id: sid, send: { [weak self] d in self?.sendNative(d) })
        st.limit = captureLimit(sid)
        winStreams[sid] = st
        st.start(w)
        print("[ventanas] Mostrando en el Quest: \(w.owningApplication?.applicationName ?? "?") — \(w.title ?? "")")
    }

    func handle2D(_ m: InMsg) {
        switch m.type {
        case "deskdisp":
            // Botón «Cambiar de monitor» de la pantalla principal: otra pantalla de la Mac (o el monitor virtual)
            let raw = (m.id ?? 0) & ~Self.displayBit
            // (VRmin OS: la pantalla del visor es la principal; una que ya no está, tampoco)
            deskDisplay = (raw == 0 || raw == CGMainDisplayID() || raw == vrDesk.displayID || CGDisplayIsOnline(raw) == 0) ? 0 : raw
            if #available(macOS 13.0, *), desktopOn {
                startDeskCapture()
                MouseBridge.shared.selectScreen(deskDisplay)
                deskEncoder.requestKey()
            }
            print("[escritorio] Pantalla principal del Quest: pantalla \(deskDisplay == 0 ? CGMainDisplayID() : deskDisplay)")
            last2D = ""
        case "vmouse":
            // VRmin OS: el puntero del visor volvió a la pantalla de la Mac: el mouse vuelve a la Mac en ese lugar
            if m.back == true {
                // (si volvió por la ventana del monitor virtual, el mouse va a ese monitor, esté donde esté en la Mac)
                // (VRmin OS: o por una ventana sacada: el mouse entra en ella)
                MouseBridge.shared.back(u: Double(m.u ?? 0.5), v: Double(m.v ?? 0.5), on: m.mon == true ? monitor.displayID : 0, win: m.win ?? 0)
            }
            else if m.mode == "vr" { MouseBridge.shared.enter() }
            // (hay una ventana del visor entre la pantalla de la Mac y el monitor virtual: el mouse pasa primero por ella)
            if let d = m.direct { MouseBridge.shared.direct = d }
        case "bye":
            // VRmin OS: cerraste la app del visor: la Mac vuelve a la normalidad enseguida (sin esperar a que se corte)
            print("[quest] La app del visor se cerró: la Mac vuelve a la normalidad")
            deskOff()
        case "unseen":
            Unseen.shared.set(m.unseen ?? [], away: m.on == false)
        case "tornpos":   // VRmin OS: dónde están las ventanas sacadas respecto de la pantalla de la Mac, en el visor
            var l: [UInt32: MouseBridge.TornPos] = [:]
            for t in m.torn ?? [] { if let c = t.s.first { l[t.id] = MouseBridge.TornPos(side: c, a0: t.a0, a1: t.a1, direct: t.d) } }
            DispatchQueue.main.async {
                if MouseBridge.shared.tornLayout.mapValues({ "\($0.side) \(Int($0.a0 * 100))–\(Int($0.a1 * 100)) \($0.direct)" })
                    != l.mapValues({ "\($0.side) \(Int($0.a0 * 100))–\(Int($0.a1 * 100)) \($0.direct)" }) {
                    print("[ventanas] En el visor: " + l.map { "\($0.key) \($0.value.side) \(String(format: "%.2f–%.2f", $0.value.a0, $0.value.a1))\($0.value.direct ? "" : " (otra en el medio)")" }.joined(separator: ", "))
                }
                MouseBridge.shared.tornLayout = l
            }
        case "monpos":
            monSide = m.side ?? "r"; monOff = m.off ?? 0
            arrangeMonitor()
        case "ultrawide":
            // VRmin OS: la pantalla principal de la Mac pasa a ser ultrawide (21:9 o 32:9), como en visionOS; 0 = normal
            if inGame { wideBeforeGame = m.aspect ?? 0 } else { setUltrawide(m.aspect ?? 0) }   // (en un juego: recién al salir)
            last2D = ""
        case "dispswap":
            // Lo mismo en una ventana de pantalla (por ejemplo, la pantalla principal dentro de un juego)
            if let sid = m.id, Self.isDisplay(sid) {
                let raw = (m.to ?? sid) & ~Self.displayBit
                if raw == 0 || raw == Self.displayID(sid) { dispRemap[sid] = nil } else { dispRemap[sid] = raw }
                if dispStreams[sid] != nil { stopDisplay(sid); startDisplay(sid) }
                print("[monitor] Ventana \(sid): ahora muestra la pantalla \(dispOf(sid))")
            }
        case "deskfx":
            if !inGame, !mode2D, let values=m.xr, directFX.configure(values) {
                redrawDesktop()
            }
        case "macvolume":
            if !inGame, let level=m.u { outputLevel=macOutputVolume(level) }
        case "winfps":
            guard #available(macOS 13.0, *), let sid = m.id, sid != 0, let fps = m.fps,
                  [0,15,30,60].contains(fps),
                  sid == VirtualMonitor.streamId || dispStreams[sid] != nil || winStreams[sid] != nil ||
                  pendingWins.contains(sid) || pausedDisplays.contains(sid) ||
                  suspendedDisplays.contains(sid) || WindowTear.shared.isTorn(sid) else { return }
            windowRates[sid] = fps == 0 ? nil : fps
            refreshOverlay(sid)
        case "deskcfg":
            // Escritorio y ventanas: resolución máxima, cuadros por segundo y calidad
            let mw = min(max(m.maxw ?? DESK_MAX_W, 960), 3840), f = min(max(m.fps ?? DESK_FPS, 15), min(120, macHz())), mb = min(max(m.mbps ?? DESK_MBPS, 4), 80)
            let restart = mw != DESK_MAX_W
            let rateChanged = f != DESK_FPS
            DESK_MAX_W = mw; DESK_FPS = f; DESK_MBPS = mb
            deskEncoder.setBitrate(mb * 1_000_000)
            for (id,e) in dispStreams { e.1.setBitrate((WindowTear.shared.isTorn(id) ? min(9,mb):mb) * 1_000_000) }
            if rateChanged, #available(macOS 13.0, *) {
                if !restart { (capture as? DesktopCapture)?.refreshRate() }
                (monCapture as? DesktopCapture)?.refreshRate()
                for (_,e) in dispStreams { (e.0 as? DesktopCapture)?.refreshRate() }
                for (id,st) in winStreams {
                    if let w=scWins[id] as? SCWindow { (st as? WindowStream)?.update(w) }
                }
            }
            monEncoder?.setBitrate(mb * 1_000_000)
            if restart && desktopOn { toggleDesktop(); toggleDesktop() }   // la captura arranca de nuevo con lo elegido
            print("[escritorio] Ajustes: hasta \(mw) px · \(f) cuadros/s (la pantalla llega a \(macHz()) Hz) · \(mb) Mbps")
            if let a = m.audio { DESK_AUDIO = a == "quest" ? 1 : a == "both" ? 2 : 0 }
            last2D = ""
        case "settings":
            // Juegos VR: se aplican reiniciando el servidor, eso lo hace la app de la Mac
            var o: [String: Any] = ["qvb": "settings"]
            if let v = m.eye { o["eye"] = v }
            if let v = m.fps { o["fps"] = v }
            if let v = m.mbps { o["mbps"] = v }
            if let v = m.audioMac { o["audioMac"] = v }
            if let v = m.audio { o["audio"] = v }
            if let v = m.fov { o["fov"] = v }
            if let v = m.codec { o["codec"] = v }
            if let d = try? JSONSerialization.data(withJSONObject: o) {
                let s = socket(AF_INET, SOCK_DGRAM, 0)
                var a = sockaddr_in()
                a.sin_len = UInt8(MemoryLayout<sockaddr_in>.size); a.sin_family = sa_family_t(AF_INET)
                a.sin_port = UInt16(9102).bigEndian; a.sin_addr.s_addr = inet_addr("127.0.0.1")
                _ = d.withUnsafeBytes { b in withUnsafePointer(to: &a) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { sendto(s, b.baseAddress, d.count, 0, $0, socklen_t(MemoryLayout<sockaddr_in>.size)) } } }
                close(s)
                print("[ajustes] Juegos VR: \(o) (la app de la Mac reinicia el servidor)")
            }
        case "depth3d":
            if m.on == true { depth3D.prepare() }
            if let sid = m.id, sid != 0 {
                // 3D de una sola ventana (o pantalla)
                depth3D.setWindow(sid, m.on == true)
                print("[3D] Ventana \(sid) en 3D: \(m.on == true ? "activado" : "desactivado")")
            } else {
                depth3D.enabled = m.on == true
                print(m.on == true ? "[3D] Escritorio en 3D: activado" : "[3D] Escritorio en 3D: desactivado")
            }
            last2D = ""
        case "monitor":
            if m.on == true { startMonitor() } else { stopMonitor() }
            last2D = ""
        case "wsize":
            if let sid = m.id, let w = m.w, let h = m.h { resizeFor(sid, qw: w, qh: h, shape: m.shape) }
        case "overlayList":
            if inGame {
                scanWindows()
                DispatchQueue.main.async {
                    let list = self.displayList()
                    self.queue.async { self.displays = list }
                }
            }
        case "winpause":
            guard #available(macOS 13.0, *), let sid = m.id else { return }
            overlays.remove(sid)
            // Conservar la pantalla virtual y la posición de la app mientras se juega.
            if sid == VirtualMonitor.streamId {
                monitorPaused = true
                (monCapture as? DesktopCapture)?.stop()
                monCapture = nil
            } else if Self.isDisplay(sid) {
                suspendedDisplays.remove(sid)
                pausedDisplays.insert(sid)
                stopDisplay(sid)
            }
        case "win":
            guard #available(macOS 13.0, *), let sid = m.id else { return }
            if m.overlay == true && m.on == true { overlays.insert(sid) }
            else { overlays.remove(sid) }
            if m.on != true { windowRates[sid] = nil }
            if m.on == true && m.overlay == true { pendingWins.remove(sid) }
            suspendedDisplays.remove(sid)
            pausedDisplays.remove(sid)
            if sid == VirtualMonitor.streamId && m.on == true { monitorPaused = false }
            if sid == VirtualMonitor.streamId { if m.on == true { startMonitor() }; return }
            if Self.isDisplay(sid) {
                if m.on == true { startDisplay(sid) } else { stopDisplay(sid); WindowTear.shared.untear(sid) }   // (VRmin OS: una ventana sacada vuelve a la Mac)
                return
            }
            if m.on == true {
                if let st = winStreams[sid] as? WindowStream { st.encoder.requestKey(); return }
                if scWins[sid] == nil { pendingWins.insert(sid); winScanAt = DispatchTime.now().uptimeNanoseconds; scanWindows(); return }
                startWindow(sid)
            } else {
                pendingWins.remove(sid)
                (winStreams[sid] as? WindowStream)?.stop()
                winStreams[sid] = nil
                depth3D.setWindow(sid, false)
                WindowTear.shared.untear(sid)   // (la sacaste al visor: vuelve a la Mac)
            }
        case "wmouse":
            if m.id == VirtualMonitor.streamId, let u = m.u, let v = m.v, monitor.displayID != 0 {
                focusedWin = 0
                let b = CGDisplayBounds(monitor.displayID)
                postMouse(CGPoint(x: b.minX + CGFloat(min(max(u, 0), 1)) * b.width, y: b.minY + CGFloat(min(max(v, 0), 1)) * b.height),
                          down: m.down, scroll: m.scroll ?? 0)
                return
            }
            if let sid = m.id, Self.isDisplay(sid), let u = m.u, let v = m.v {
                focusedWin = 0
                let b = CGDisplayBounds(dispOf(sid))
                postMouse(CGPoint(x: b.minX + CGFloat(min(max(u, 0), 1)) * b.width, y: b.minY + CGFloat(min(max(v, 0), 1)) * b.height),
                          down: m.down, scroll: m.scroll ?? 0)
                return
            }
            guard let sid = m.id, let u = m.u, let v = m.v, let mw = macWins.first(where: { $0.id == sid }),
                  let fr = windowFrame(sid) else { return }
            if focusedWin != sid || m.down == true { focusedWin = sid; focusWindow(mw, fr) }
            let p = CGPoint(x: fr.minX + CGFloat(min(max(u, 0), 1)) * fr.width, y: fr.minY + CGFloat(min(max(v, 0), 1)) * fr.height)
            postMouse(p, down: m.down, scroll: m.scroll ?? 0)
        case "launch":
            if let id = m.game, let g = games.first(where: { $0.id == id }) { launch(g, force: m.force == true) }
        case "report":     // «Algo anda mal» en el Quest: VRmin Host junta los registros
            print("[reporte] pedido desde el visor")
        case "quitgame":   // desde el menú del juego en el Quest: cerrar solo el juego
            print("[sala] Cerrando el juego desde el visor")
            DispatchQueue.global(qos: .userInitiated).async { [self] in _ = runScript("cerrar_juego.sh", []) }
        case "desk":
            if let on = m.on, on != desktopOn { toggleDesktop() }
            // VRmin OS: al cerrarla, la pantalla vuelve a la normal, también si se está abriendo un juego (si no, la Mac quedaba
            // en ancha todo el juego); el visor la vuelve a pedir cuando reaparece
            if m.on == false { wideBeforeGame = 0; if wide.displayID != 0 { setUltrawide(0) } }
            if m.on == true { deskEncoder.requestKey() }
            last2D = ""
        case "mouse":
            focusedWin = 0
            if let u = m.u, let v = m.v { mouse(min(max(u, 0), 1), min(max(v, 0), 1), down: m.down, scroll: m.scroll ?? 0) }
        default: break
        }
    }
    private func redrawDesktop() {
        if #available(macOS 13.0,*), !inGame, desktopOn {
            (capture as? DesktopCapture)?.refreshFrame()
        }
    }
    func requestDeskKey() {
        deskEncoder.requestKey()
        queue.async { [weak self] in self?.redrawDesktop() }
    }
    /// Cuando hay un juego abierto, la app del Quest esconde los paneles
    func setHidden() {
        if hiddenSent { return }
        hiddenSent = true
        if isNative() { sendText("{\"type\":\"panels\",\"lobby\":false}") }
    }
    private func sendText(_ t: String) { var d = Data([3]); d.append(Data(t.utf8)); sendNative(d) }

    init(device: MTLDevice, shared: Shared) {
        directFX=DirectDeskFX(device:device)
        self.device = device
        self.shared = shared
        ctx = CGContext(data: nil, width: TW, height: TH, bitsPerComponent: 8, bytesPerRow: TW * 4,
                        space: CGColorSpaceCreateDeviceRGB(),
                        bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
        let td = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .rgba8Unorm, width: TW, height: TH, mipmapped: false)
        td.usage = .shaderRead
        for _ in 0..<2 { listTex.append(device.makeTexture(descriptor: td)!) }
        CVMetalTextureCacheCreate(nil, nil, device, nil, &texCache)
        deskEncoder = DeskEncoder(send: { [weak self] d in self?.sendNative(d) }, bitrate: DESK_MBPS * 1_000_000)
        depth3D = Depth3D(dataDir: dataDir, send: { [weak self] d in self?.sendNative(d) })
        depth3D.direct=directFX
        directFX.firstDepth = { [weak self] in
            self?.queue.async { [weak self] in self?.redrawDesktop() }
        }
        DeskEncoder.depthHook = { [weak self] pb, sid in self?.depth3D.submit(pb, sid: sid) }
        ClipSync.shared.send = { [weak self] s in self?.queue.async { self?.sendText(s) } }
        MacNotes.shared.send = { [weak self] s in self?.queue.async { self?.sendText(s) } }
        MacMusic.shared.send = { [weak self] s in self?.queue.async { self?.sendText(s) } }
        WindowTear.shared.send = { [weak self] s in self?.queue.async { self?.sendText(s) } }
        FileShare.shared.send = { [weak self] s in self?.queue.async { self?.sendText(s) } }
        FileShare.shared.start()
        NotifWatch.shared.send = { [weak self] s in self?.queue.async { self?.sendText(s) } }
        MacPhotos.shared.sendText = { [weak self] s in self?.queue.async { self?.sendText(s) } }
        MacPhotos.shared.sendData = { [weak self] d in self?.sendNative(d) }
        MacPhotos.shared.depth = { [weak self] img, done in
            guard let d = self?.depth3D else { done(nil); return }
            d.depthImage(img, done: done)
        }
        ClipSync.shared.start()
    }

    // MARK: Juegos
    /// Las bibliotecas de Steam: la de VRmin y las que se sumaron al instalar (otro disco, por ejemplo), como
    /// steamLibraries en VRmin Host: los juegos instalados ahí también van a la lista del Quest
    private func steamLibraries() -> [URL] {
        let prefix = URL(fileURLWithPath: dataDir).appendingPathComponent("prefijo")
        let main = prefix.appendingPathComponent("drive_c/Program Files (x86)/Steam/steamapps")
        var out = [main]
        guard let s = try? String(contentsOf: main.appendingPathComponent("libraryfolders.vdf"), encoding: .utf8),
              let re = try? NSRegularExpression(pattern: #""path"\s+"([^"]+)""#) else { return out }
        for m in re.matches(in: s, range: NSRange(s.startIndex..., in: s)) {
            guard let r = Range(m.range(at: 1), in: s) else { continue }
            let win = s[r].replacingOccurrences(of: "\\\\", with: "\\")
            guard win.count >= 2, Array(win)[1] == ":" else { continue }
            let root = prefix.appendingPathComponent("dosdevices/\(win.prefix(1).lowercased()):").resolvingSymlinksInPath()
            let sa = win.dropFirst(2).split(separator: "\\").reduce(root) { $0.appendingPathComponent(String($1)) }
                .appendingPathComponent("steamapps")
            if FileManager.default.fileExists(atPath: sa.path),
               !out.contains(where: { $0.resolvingSymlinksInPath().path.lowercased() == sa.resolvingSymlinksInPath().path.lowercased() }) {
                out.append(sa)
            }
        }
        return out
    }

    /// Iconos de los .exe ya calculados: leer el PE y decodificar la imagen es caro, y scanGames() corre cada 5 s
    private static let iconos = NSCache<NSString, NSString>()
    private static func iconoExe(_ ruta: String) -> String {
        let mtime = (try? FileManager.default.attributesOfItem(atPath: ruta))?[.modificationDate] as? Date
        let clave = (ruta + "#" + String(mtime?.timeIntervalSince1970 ?? 0)) as NSString
        if let c = iconos.object(forKey: clave) { return c as String }
        let b64 = (iconoPE(ruta) ?? "") as NSString
        iconos.setObject(b64, forKey: clave)
        return b64 as String
    }

    /// Icono del .exe (recurso RT_ICON del PE), como JPEG 96×96 en base64 para la portada en el Quest.
    /// Sin dependencias externas: el ICO lo arma este código y lo decodifica ImageIO de macOS.
    private static func iconoPE(_ ruta: String) -> String? {
        guard let d = try? Data(contentsOf: URL(fileURLWithPath: ruta)), d.count > 64 else { return nil }
        func u16(_ o: Int) -> Int { o >= 0 && o + 2 <= d.count ? Int(d[o]) | Int(d[o + 1]) << 8 : 0 }
        func u32(_ o: Int) -> Int { o >= 0 && o + 4 <= d.count ? Int(d[o]) | Int(d[o + 1]) << 8 | Int(d[o + 2]) << 16 | Int(d[o + 3]) << 24 : 0 }
        let pe = u32(0x3c)
        guard pe > 0, pe + 26 <= d.count, d[pe] == 0x50, d[pe + 1] == 0x45, d[pe + 2] == 0, d[pe + 3] == 0 else { return nil }
        let nsec = u16(pe + 6), optsz = u16(pe + 20), opt = pe + 24
        let dd = opt + (u16(opt) == 0x20b ? 112 : 96)
        let resRVA = u32(dd + 16)
        var secs: [(Int, Int, Int, Int)] = []
        for i in 0..<min(nsec, 96) {
            let o = opt + optsz + 40 * i
            guard o + 40 <= d.count else { break }
            secs.append((u32(o + 8), u32(o + 12), u32(o + 16), u32(o + 20)))
        }
        func off(_ rva: Int) -> Int? {
            for s in secs where rva >= s.1 && rva < s.1 + max(s.0, s.2) { return s.3 + rva - s.1 }
            return nil
        }
        guard let base = off(resRVA), base + 16 <= d.count else { return nil }
        var blobs: [Data] = []
        func datos(_ at: Int, _ nivel: Int) {
            guard at + 16 <= d.count else { return }
            let n = u16(at + 12) + u16(at + 14)
            for i in 0..<min(n, 256) {
                let e = at + 16 + 8 * i
                guard e + 8 <= d.count else { break }
                let od = u32(e + 4), sub = od & 0x80000000 != 0
                let t = base + (od & 0x7fffffff)
                if nivel == 0 {
                    if u32(e) == 3 && sub { datos(t, 1) }   // RT_ICON
                } else if sub && nivel < 2 {
                    datos(t, 2)
                } else if !sub, t + 16 <= d.count {
                    if let fo = off(u32(t)), fo + u32(t + 4) <= d.count {
                        blobs.append(Data(d[fo..<(fo + u32(t + 4))]))
                    }
                }
            }
        }
        datos(base, 0)
        guard let mayor = blobs.max(by: { $0.count < $1.count }) else { return nil }
        let img: Data
        if mayor.starts(with: [0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]) {
            img = mayor
        } else {
            guard mayor.count >= 40 else { return nil }
            func b32(_ o: Int) -> Int { Int(mayor[o]) | Int(mayor[o + 1]) << 8 | Int(mayor[o + 2]) << 16 | Int(mayor[o + 3]) << 24 }
            let w = b32(4), h = b32(8) / 2
            guard w > 0, h > 0 else { return nil }
            var ico = Data([0, 0, 1, 0, 1, 0])
            ico.append(contentsOf: [UInt8(w >= 256 ? 0 : w), UInt8(h >= 256 ? 0 : h), 0, 0, 1, 0, 32, 0])
            let tam = UInt32(mayor.count), ini = UInt32(22)
            ico.append(contentsOf: withUnsafeBytes(of: tam.littleEndian) { Array($0) })
            ico.append(contentsOf: withUnsafeBytes(of: ini.littleEndian) { Array($0) })
            ico.append(mayor)
            img = ico
        }
        guard let src = NSBitmapImageRep.imageReps(with: img).first as? NSBitmapImageRep else { return nil }
        let lado = 96
        guard let lienzo = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: lado, pixelsHigh: lado,
                                            bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
                                            colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0) else { return nil }
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: lienzo)
        NSColor(calibratedWhite: 0.12, alpha: 1).setFill()
        NSBezierPath(rect: NSRect(x: 0, y: 0, width: lado, height: lado)).fill()
        src.draw(in: NSRect(x: 0, y: 0, width: lado, height: lado))
        NSGraphicsContext.restoreGraphicsState()
        guard let jpg = lienzo.representation(using: .jpeg, properties: [.compressionFactor: 0.78]) else { return nil }
        return jpg.base64EncodedString()
    }

    private func scanGames() {
        guard !dataDir.isEmpty,
              let re = try? NSRegularExpression(pattern: "^\\s*\"(\\w+)\"\\s+\"([^\"]*)\"", options: [.anchorsMatchLines]) else { return }
        let main = URL(fileURLWithPath: dataDir).appendingPathComponent("prefijo/drive_c/Program Files (x86)/Steam/steamapps")
        var out: [GameEntry] = []
        for lib in steamLibraries() {
            guard let files = try? FileManager.default.contentsOfDirectory(atPath: lib.path) else { continue }
            for f in files where f.hasPrefix("appmanifest_") && f.hasSuffix(".acf") {
                guard let txt = try? String(contentsOf: lib.appendingPathComponent(f), encoding: .utf8) else { continue }
                var d: [String: String] = [:]
                for m in re.matches(in: txt, range: NSRange(txt.startIndex..., in: txt)) {
                    guard let k = Range(m.range(at: 1), in: txt), let v = Range(m.range(at: 2), in: txt) else { continue }
                    if d[String(txt[k])] == nil { d[String(txt[k])] = String(txt[v]) }
                }
                guard let id = d["appid"], let dir = d["installdir"], !LOBBY_NOT_GAMES.contains(id), d["LastOwner"] != "0",   // (ver scanLibrary en VRmin Host)
                      FileManager.default.fileExists(atPath: lib.appendingPathComponent("common/\(dir)").path) else { continue }
                // VR o plano: lo decide VRmin Host (vrjuegos.py, con la tienda de Steam) y queda en perfiles/detectado
                var vr = true
                if let dd = try? Data(contentsOf: URL(fileURLWithPath: dataDir + "/perfiles/detectado/\(id).json")),
                   let o = try? JSONSerialization.jsonObject(with: dd) as? [String: Any] {
                    // (igual que es_vr: con un mod de VR instalado es de VR, aunque la tienda diga que no)
                    vr = (o["vr"] as? Bool) == true || !((o["apis"] as? [Any]) ?? [1]).isEmpty
                }
                if !out.contains(where: { $0.id == id }) { out.append(GameEntry(id: id, name: d["name"] ?? dir, vr: vr, dir: dir)) }
            }
        }
        // Los de fuera de Steam (juegos_propios.json, los que todavía existen): no tienen appmanifest
        struct Propios: Decodable { struct J: Decodable { let id: String; let nombre: String?; let exe: String }; let juegos: [J]? }
        if let d = try? Data(contentsOf: URL(fileURLWithPath: dataDir + "/juegos_propios.json")),
           let p = try? JSONDecoder().decode(Propios.self, from: d) {
            for j in p.juegos ?? [] where FileManager.default.fileExists(atPath: j.exe) {
                let dir = URL(fileURLWithPath: j.exe).deletingLastPathComponent().lastPathComponent
                out.append(GameEntry(id: j.id, name: j.nombre ?? dir, vr: true, dir: dir, icon: Self.iconoExe(j.exe)))
            }
        }
        out.sort { $0.name.localizedCaseInsensitiveCompare($1.name) == .orderedAscending }
        // SteamVR primero: abierto solo es como ponerse un Valve Index (su sala y su menú, con la biblioteca de Steam)
        if FileManager.default.fileExists(atPath: main.appendingPathComponent("common/SteamVR/bin/win64/vrstartup.exe").path) {
            out.insert(GameEntry(id: STEAMVR_APPID, name: "SteamVR", vr: true, dir: ""), at: 0)
        }
        games = out
    }

    private func setStatus(_ s: String) { lock.lock(); status = s; lock.unlock() }

    private func steamRunning() -> Bool {
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/usr/bin/pgrep")
        p.arguments = ["-if", "^c:\\\\program files \\(x86\\)\\\\steam\\\\steam\\.exe"]   // (el steam.exe de verdad: ver steam_abierto en entorno.sh)
        p.standardOutput = FileHandle.nullDevice; p.standardError = FileHandle.nullDevice
        guard (try? p.run()) != nil else { return false }
        p.waitUntilExit()
        return p.terminationStatus == 0
    }

    private func runScript(_ name: String, _ args: [String]) -> Bool {
        let path = scriptDir.appendingPathComponent(name).path
        guard FileManager.default.fileExists(atPath: path) else { return false }
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/bin/bash")
        p.arguments = [path] + args
        guard (try? p.run()) != nil else { return false }
        p.waitUntilExit()
        return p.terminationStatus == 0
    }

    /// Los juegos que no abre jugar.sh: VRChat (vrchat.py) y Alyx ARM64 (alyx.py). Mientras abren, dejan escrito en qué paso
    /// van («progress»), que es el estado que ve el visor, y desde cuándo («marker»)
    private typealias OwnGame = (id: String, name: String, progress: String, marker: String, runtime: String)
    private static let ownGames: [OwnGame] = [("438100", "VRChat", "/voile/VRChat/progress", "/voile/VRChat/launching", "steamvr"),
                                              ("546560", "Half-Life: Alyx", "/alyx/progress", "/alyx/opening", "nativo")]
    private func ownProgress(_ gameActive: Bool) -> (String, OwnGame)? {
        guard !dataDir.isEmpty, !gameActive else { return nil }
        for game in Self.ownGames {
            let path = dataDir + game.progress
            guard let at = (try? FileManager.default.attributesOfItem(atPath: path))?[.modificationDate] as? Date, at > lastGameActive,
                  let text = try? String(contentsOfFile: path, encoding: .utf8), !text.isEmpty else { continue }
            let failed = text.hasPrefix("No se pudo") || text.hasPrefix("Couldn't")
            if Date().timeIntervalSince(at) < (failed ? 15 : 300) { return (text, game) }
        }
        return nil
    }

    /// Qué juego se está abriendo (pantalla de carga del visor): el abierto desde el visor, o el que abrió jugar.sh
    /// (desde VRmin Host) hace menos de 90 s y todavía no arrancó
    private func launchingInfo(_ gameActive: Bool) -> [String: Any]? {
        lock.lock()
        if gameActive || (launchingQ.map { Int(Date().timeIntervalSince1970) - $0.t > 240 } ?? false) { launchingQ = nil }
        let q = launchingQ
        lock.unlock()
        if gameActive { return nil }
        // (lanzando.txt lo escribe jugar.sh: el juego, cuándo y con qué runtime)
        if q == nil, let (_, game) = ownProgress(gameActive),
           let created = (try? FileManager.default.attributesOfItem(atPath: dataDir + game.marker))?[.modificationDate] as? Date {
            return ["id": game.id, "name": game.name, "t": Int(created.timeIntervalSince1970), "runtime": game.runtime]
        }
        let path = dataDir + "/lanzando.txt"
        var f: [String] = []
        if !dataDir.isEmpty, let m = (try? FileManager.default.attributesOfItem(atPath: path))?[.modificationDate] as? Date,
           Date().timeIntervalSince(m) < 90, m > lastGameActive, let txt = try? String(contentsOfFile: path, encoding: .utf8) {
            f = txt.trimmingCharacters(in: .whitespacesAndNewlines).components(separatedBy: "\t")
        }
        if let q { return ["id": q.id, "name": q.name, "t": q.t, "runtime": f.count >= 4 && f[0] == q.id ? f[3] : ""] }
        guard f.count >= 3 else { return nil }
        return ["id": f[0], "name": f[1], "t": Int(f[2]) ?? 0, "runtime": f.count >= 4 ? f[3] : ""]
    }

    /// VRChat se abre con un motor aparte y con Steam para Mac: la primera vez hay que prepararlo en la Mac (las ventanas de
    /// bajar, instalar y entrar con la cuenta salen ahí)
    private func chatMissingSetup() -> Bool {
        let steam = NSHomeDirectory() + "/Library/Application Support/Steam/config/loginusers.vdf"
        return !FileManager.default.fileExists(atPath: dataDir + "/voile/VRChat/ready") || !FileManager.default.fileExists(atPath: steam)
    }
    /// Lo que el visor dice antes de abrirlo si falta prepararlo («Abrir igualmente» manda «force»)
    private func chatWarning() -> [String: String] {
        ["title": tr("Primero preparalo en la Mac", "Set it up on the Mac first"),
         "text": tr("VRChat usa un motor aparte y Steam para Mac. En VRmin Host, entrá a VRChat y tocá «Jugar en la Mac»: baja lo que falta y te pide tu cuenta.",
                    "VRChat uses a separate engine and Steam for Mac. In VRmin Host, open VRChat and click “Play on the Mac”: it downloads what's missing and asks for your account.")]
    }

    private func launch(_ g: GameEntry, force: Bool = false) {
        if g.id == "438100", env["VR_VOILE"] == "1" {
            lock.lock()
            guard !busy else { lock.unlock(); return }
            if !force, chatMissingSetup() {   // (una app del visor anterior al aviso: se lo dice la pantalla de carga)
                busy = true
                launchingQ = (g.id, g.name, Int(Date().timeIntervalSince1970))
                status = tr("No se pudo abrir VRChat todavía. ", "Couldn't open VRChat yet. ") + (chatWarning()["text"] ?? "")
                lock.unlock()
                DispatchQueue.global().asyncAfter(deadline: .now() + 12) { [self] in
                    lock.lock(); busy = false; launchingQ = nil; status = ""; lock.unlock()
                }
                return
            }
            lock.unlock()
            // Only show a loading screen once the Host has accepted the request.
            toHost(["qvb": "vrchatVoile"])
            return
        }
        lock.lock()
        if busy { lock.unlock(); return }
        busy = true; status = "Preparando \(g.name)…"
        preparingVR=g.vr
        launchingQ = (g.id, g.name, Int(Date().timeIntervalSince1970))
        lock.unlock()
        print("[sala] Abriendo \(g.name) desde el visor")
        DispatchQueue.global(qos: .userInitiated).async { [self] in
            if !steamRunning() && !g.id.hasPrefix("p-") {   // los juegos propios se abren directo, sin Steam (ver jugar.sh)
                setStatus(tr("Abriendo Steam (≈1 minuto)…", "Opening Steam (≈1 minute)…"))
                if !runScript("abrir_steam.sh", []) && !steamRunning() {
                    setStatus(tr("No pude abrir Steam (usá la app de la Mac)", "Couldn't open Steam (use the Mac app)"))
                }
                var waited = 0
                while !steamRunning() && waited < 150 { sleep(2); waited += 2 }
                if steamRunning() { setStatus(tr("Steam abierto, esperando que termine de cargar…", "Steam is open, waiting for it to finish loading…")); sleep(25) }
            }
            if g.id == STEAMVR_APPID {   // SteamVR solo: queda abierto, y los juegos se abren desde su menú
                setStatus(tr("Abriendo SteamVR…", "Opening SteamVR…"))
                if !runScript("abrir_steamvr.sh", []) {
                    setStatus(tr("No se pudo abrir SteamVR. Mirá el registro en la Mac.", "Couldn't open SteamVR. Check the log on the Mac."))
                }
                sleep(10)
                lock.lock(); busy = false; launchingQ = nil; if status.hasPrefix("Abriendo") || status.hasPrefix("Opening") { status = "" }; lock.unlock()
                return
            }
            setStatus(g.vr ? tr("Abriendo \(g.name)… (si Steam pregunta, elegí VR en la Mac)", "Opening \(g.name)… (if Steam asks, choose VR on the Mac)")
                           : tr("Abriendo \(g.name)… aparece como una ventana de la Mac", "Opening \(g.name)… it shows up as a Mac window"))
            // Si el juego tiene otra calidad que la que corre, la app de la Mac reinicia el servidor con esa y lo abre ella
            let q = GameProfiles.shared.quality(for: g.dir)
            if g.vr && q.differs {
                setStatus(tr("Cambiando la calidad para \(g.name)… (se corta unos segundos)", "Switching quality for \(g.name)… (a few seconds' cut)"))
                toHost(["qvb": "playgame", "id": g.id, "name": g.name, "eye": q.eye, "fps": q.fps, "mbps": q.mbps, "fov": q.fov])
                lock.lock(); busy = false; lock.unlock()   // (launchingQ sigue: la app de la Mac lo abre)
                print("[sala] \(g.name) usa otra calidad (\(q.eye) · \(q.fps) Hz · \(q.mbps) Mbps): la app de la Mac reinicia y lo abre")
                return
            }
            if !runScript("jugar.sh", [g.id]) {   // el runtime y los argumentos de cada juego los decide jugar.sh
                setStatus(tr("No se pudo abrir \(g.name). Mirá el registro en la Mac.", "Couldn't open \(g.name). Check the log on the Mac."))
            }
            sleep(40)
            lock.lock(); busy = false; launchingQ = nil; if status.hasPrefix("Abriendo") || status.hasPrefix("Preparando") { status = "" }; lock.unlock()
        }
    }

    private var spaceObserver: NSObjectProtocol?
    private func trackSpaces(_ on: Bool) {
        let center = NSWorkspace.shared.notificationCenter
        if let token = spaceObserver { center.removeObserver(token); spaceObserver = nil }
        guard on else { return }
        spaceObserver = center.addObserver(forName: NSWorkspace.activeSpaceDidChangeNotification, object:nil, queue:.main) { [weak self] _ in
            guard let self else { return }
            self.queue.async { [weak self] in
                guard let self, self.desktopOn, !self.inGame else { return }
                self.deskEncoder.requestKey()
                self.winScanAt = 0
                self.last2D = ""
                self.queue.asyncAfter(deadline:.now()+0.35) { [weak self] in
                    guard let self, self.desktopOn else { return }
                    self.deskEncoder.requestKey()
                }
            }
        }
    }

    private func toggleDesktop() {
        desktopOn.toggle()
        trackSpaces(desktopOn)
        NotifWatch.shared.set(desktopOn)   // VRmin OS: mientras la ves en el visor, sus notificaciones van al visor
        if #available(macOS 13.0, *) {
            if desktopOn {
                deskFirst = false
                startDeskCapture()
            } else {
                directFX.reset()
                (capture as? DesktopCapture)?.stop(); capture = nil; deskTex = nil; deskCV = []
                setVrDesk(false)
                vrDeskBlocked = false
            }
        }
        // VRmin OS: la pantalla de la MacBook se apaga mientras la ves en el visor; pero recién cuando llega la primera imagen
        // (ver startDeskCapture): si macOS pide un permiso, el cartel tiene que poder verse en la Mac
        if !desktopOn { BuiltinDim.shared.dim(false) }
        CursorFeed.shared.send = { [weak self] s in self?.queue.async { self?.sendText(s) } }
        CursorFeed.shared.setActive(desktopOn && !inGame && isNative())
        // VRmin OS: con la pantalla de la Mac en el visor, el mouse puede salir por un borde y seguir en las ventanas del visor
        MouseBridge.shared.send = { [weak self] s in self?.queue.async { self?.sendText(s) } }
        MouseBridge.shared.virtualDisplay = { [weak self] in self?.monitor.displayID ?? 0 }
        if #available(macOS 13.0, *) { MouseBridge.shared.ready = { [weak self] ok in self?.queue.async { self?.pointer(ok) } } }
        MouseBridge.shared.setActive(desktopOn && !inGame, display: deskDisplay)
    }

    @available(macOS 13.0, *)
    private func startDeskCapture() {
        guard !inGame else { return }
        (capture as? DesktopCapture)?.stop()
        // (VRmin OS: una pantalla que ya no está —la del visor de la vez anterior—: la de siempre. Si no, la captura
        //  esperaba 15 s a que apareciera y el visor decía que faltaba el permiso de grabar la pantalla)
        if deskDisplay != 0 && CGDisplayIsOnline(deskDisplay) == 0 {
            print("[escritorio] La pantalla \(deskDisplay) ya no está: se muestra la principal")
            deskDisplay = 0
        }
        let c = DesktopCapture()
        c.yuv = isNative()
        c.cursor = !isNative() || !MouseBridge.shared.trusted   // (sin el permiso, el visor no sabe dónde está el puntero; ver pointer)
        c.orMain = true
        c.wideDesktop = c.yuv && wide.displayID != 0 && deskDisplay == wide.displayID && !inGame
        if c.wideDesktop { c.maxFPS = 60 }
        if deskDisplay != 0 { c.displayID = deskDisplay } else { c.followMain = true }
        c.needsKey = { [weak self] in self?.deskEncoder.needsKey ?? false }
        var initialFrame = true
        c.onFrame = { [weak self, weak c] pb in
            guard let self, let c, self.capture === c else { return }
            if initialFrame {
                initialFrame = false
                self.queue.async { [weak self, weak c] in
                    guard let self, let c, self.capture === c, self.desktopOn, self.isNative() else { return }
                    MouseBridge.shared.resyncDesktop(self.deskDisplay)
                    print("[escritorio] Video activo \(CVPixelBufferGetWidth(pb))×\(CVPixelBufferGetHeight(pb)), máximo \(min(c.maxFPS,DESK_FPS)) fps")
                }
            }
            if !self.deskFirst {
                self.deskFirst = true
                // (VRmin OS: primero la pantalla del visor y, cuando está lista, se apagan las de verdad —ver vrDeskWait—: un solo
                //  cambio de pantallas. Antes se apagaban primero —los monitores, en espejo de la MacBook— y después iban en
                //  espejo de la del visor: se apagaban, se prendían y se apagaban de nuevo)
                self.queue.async { [weak self] in self?.coverMac() }
            }
            guard self.isNative(), self.mode2D || ((self.uiInHeadset || (self.nativeNow && !self.hiddenSent)) && !self.inGame) else { return }
            self.depth3D.submit(pb)
            if self.mode2D { self.deskEncoder.encode(pb); return }
            guard let (frame,packed)=self.directFX.frame(pb,send:{ [weak self, weak c] data in
                guard let self, let c, self.capture === c, !self.inGame else { return }
                self.sendNative(data)
            }) else { return }
            self.deskEncoder.encode(frame,packed:packed)
        }
        capture = c; c.start()
    }
    private var deskFirst = false   // (ya llegó la primera imagen: el permiso de grabar la pantalla está)
    /// Con la Mac ya en el visor: arma la pantalla del visor y apaga las de verdad. Sin el permiso de Accesibilidad, todavía no
    @available(macOS 13.0, *)
    private func coverMac() {
        guard desktopOn, !inGame, MouseBridge.shared.trusted else { return }
        // (la ultra ancha todavía se está armando: las apaga ella al terminar —waitOnline—)
        if wideAspect > 0, wide.displayID != 0, deskDisplay != wide.displayID { return }
        if !BuiltinDim.extendedDesktop() { ExternalWindows.saveNow() }
        if !setVrDesk(true) { BuiltinDim.shared.dim(true) }
    }
    /// Se sabe si está el permiso (ok), o lo acaban de aceptar: el puntero pasa del video al visor, y recién ahí se apaga la Mac
    @available(macOS 13.0, *)
    private func pointer(_ ok: Bool) {
        guard isNative() else { return }
        (capture as? DesktopCapture)?.showCursor(!ok)
        (monCapture as? DesktopCapture)?.showCursor(!ok)
        // (si lo sacaron con la Mac apagada, se prende para poder aceptarlo de nuevo)
        guard ok else { if BuiltinDim.shared.wanted { BuiltinDim.shared.dim(false) }; return }
        MouseBridge.shared.resyncDesktop(deskDisplay)
        if deskFirst, !BuiltinDim.shared.wanted {
            if vrDesk.displayID != 0 { BuiltinDim.shared.dim(true) } else { coverMac() }
        }
    }

    // VRmin OS: la pantalla del visor. Mientras ves la Mac en el visor, su pantalla principal pasa a ser un monitor virtual
    // del tamaño justo que se manda (macOS no dibuja píxeles de más ni hay que achicar la imagen: el texto, más nítido),
    // a 120 Hz (cada captura espera la mitad: menos demora al escribir), y las pantallas de verdad —la de la MacBook y
    // los monitores— quedan en espejo de ella, en negro: macOS no compone una pantalla aparte para cada una. No se apagan
    // del todo a propósito: si VRmin Host se cerrara de golpe, la Mac podría quedar sin ninguna pantalla; así, al irse
    // el monitor virtual, macOS vuelve solo a la de siempre. Como la ultrawide, todo es «solo por esta sesión».
    private let vrDesk = VirtualMonitor(name: "VRmin", product: 4, maxW: 4096, maxH: 2560, height: 1600,
                                        maxAspect: 3.0, mm: NSSize(width: 600, height: 375))
    private var vrDeskErr = ""
    private var vrDeskTries = 0
    private var vrDeskBlocked = false   // (esta vez no: la pantalla nueva no dio imagen; se vuelve a probar la próxima)

    /// (prendiéndola: true si se está armando —al estar lista apaga las pantallas de verdad—; false si no va)
    @discardableResult
    private func setVrDesk(_ on: Bool) -> Bool {
        if !on {
            guard vrDesk.displayID != 0 else { return false }
            let old = vrDesk.displayID
            CGRestorePermanentDisplayConfiguration()
            vrDesk.destroy()
            if deskDisplay == old { deskDisplay = 0 }
            print("[pantalla del visor] La Mac vuelve a su pantalla de siempre")
            DispatchQueue.main.asyncAfter(deadline: .now() + 2.0) { ExternalWindows.restore() }
            return false
        }
        // (no con la ultrawide —ya es una pantalla virtual—, ni si elegiste otra pantalla para el visor, ni con la sala vieja)
        guard isNative(), !BuiltinDim.extendedDesktop(), !vrDeskBlocked, wideAspect == 0, wide.displayID == 0, deskDisplay == 0, vrDesk.displayID == 0 else { return false }
        // el tamaño que se manda: el de la pantalla de la Mac, con el mismo límite que la captura (ver DesktopCapture)
        let mid = CGMainDisplayID()
        let pts = CGDisplayBounds(mid).size
        guard pts.width > 100, let m = CGDisplayCopyDisplayMode(mid) else { return false }
        let pixW = Double(max(m.pixelWidth, Int(pts.width))), pixH = pixW * Double(pts.height) / Double(pts.width)
        let budget = min(4_800_000.0, Double(DESK_MAX_W) * Double(DESK_MAX_W) * 0.625 * 1.2)
        let scale = min(1.0, 4096 / pixW, (budget / (pixW * pixH)).squareRoot())
        let W = UInt32(pixW * scale) & ~3, H = UInt32(pixH * scale) & ~3   // (múltiplos de 4: en puntos, la mitad, par)
        vrDesk.serial = 0x0004
        vrDesk.fixedSize = (W / 2, H / 2)   // (en puntos: en Retina, el doble de píxeles —justo lo que se manda—)
        vrDesk.refresh = 120
        if let e = vrDesk.create(aspect: Double(W) / Double(H)) {
            print("[pantalla del visor] \(e) a 120 Hz; probando a 60")
            vrDesk.refresh = 60
            if let e2 = vrDesk.create(aspect: Double(W) / Double(H)) {
                vrDeskErr = e2
                // (recién quitada, macOS tarda un poco en soltar la anterior: se prueba de nuevo, hasta 3 veces)
                vrDeskTries += 1
                if vrDeskTries <= 3 {
                    print("[pantalla del visor] \(e2): otra vez en 1,5 s")
                    queue.asyncAfter(deadline: .now() + 1.5) { [weak self] in if let self, self.desktopOn, !self.setVrDesk(true) { BuiltinDim.shared.dim(true) } }
                    return true
                }
                print("[pantalla del visor] \(e2): sigue la pantalla de siempre")
                return false
            }
        }
        vrDeskTries = 0
        vrDeskWait(W: Int(W), H: Int(H), tries: 16)
        return true
    }

    private func vrDeskWait(W: Int, H: Int, tries: Int) {
        queue.asyncAfter(deadline: .now() + 0.25) { [weak self] in
            guard let self, self.vrDesk.displayID != 0, self.desktopOn else { return }
            let id = self.vrDesk.displayID
            var ids = [CGDirectDisplayID](repeating: 0, count: 16), n: UInt32 = 0
            CGGetOnlineDisplayList(16, &ids, &n)
            let online = Array(ids.prefix(Int(n)))
            if !online.contains(id) {
                if tries > 0 { self.vrDeskWait(W: W, H: H, tries: tries - 1) }
                else { print("[pantalla del visor] macOS no la mostró: sigue la pantalla de siempre"); self.vrDesk.destroy(); BuiltinDim.shared.dim(true) }
                return
            }
            self.vrDesk.forceRetina()
            // pasa a ser la principal; las pantallas de verdad (no las virtuales de VRmin), en espejo de ella
            var cfg: CGDisplayConfigRef?
            guard CGBeginDisplayConfiguration(&cfg) == .success, let cfg else { self.vrDesk.destroy(); BuiltinDim.shared.dim(true); return }
            if BuiltinDim.extendedDesktop() {
                CGCancelDisplayConfiguration(cfg)
                self.vrDesk.destroy()
                BuiltinDim.shared.dim(true)
                return
            }
            ExternalWindows.saveNow()
            _ = CGConfigureDisplayOrigin(cfg, id, 0, 0)
            for d in online where d != id && CGDisplayVendorNumber(d) != 0x5156 { _ = CGConfigureDisplayMirrorOfDisplay(cfg, d, id) }
            let r = CGCompleteDisplayConfiguration(cfg, .forSession)
            if r != .success {
                CGCancelDisplayConfiguration(cfg)
                print("[pantalla del visor] macOS no la aceptó (\(r.rawValue)): sigue la pantalla de siempre")
                self.vrDesk.destroy(); BuiltinDim.shared.dim(true); return
            }
            let mode = CGDisplayCopyDisplayMode(id)
            print("[pantalla del visor] Lista: \(mode?.pixelWidth ?? 0)×\(mode?.pixelHeight ?? 0) píxeles (pedidos \(W)×\(H)), " +
                  "\(Int(mode?.refreshRate ?? 0)) Hz")
            self.deskDisplay = id
            BuiltinDim.shared.dim(true)   // (recién ahora, ya en espejo: un solo cambio)
            // la captura pasa a la pantalla nueva (y el mouse sale por sus bordes)
            self.queue.asyncAfter(deadline: .now() + 0.5) { [weak self] in
                guard let self, self.desktopOn, self.deskDisplay == id else { return }
                self.deskFirst = false
                if #available(macOS 13.0, *) { self.startDeskCapture() }
                MouseBridge.shared.setActive(!inGame, display: id)
                self.arrangeMonitor()
                // (si la pantalla nueva no da imagen —por ejemplo, macOS pide un permiso—, vuelve todo a la de siempre y
                //  la pantalla de la MacBook se prende: el cartel se tiene que poder ver)
                self.queue.asyncAfter(deadline: .now() + 4) { [weak self] in
                    guard let self, self.desktopOn, !self.deskFirst, self.deskDisplay == id else { return }
                    print("[pantalla del visor] No llegó imagen: vuelve la pantalla de siempre (¿macOS pidió un permiso en la Mac?)")
                    self.vrDeskBlocked = true
                    self.setVrDesk(false)
                    BuiltinDim.shared.dim(false)
                    MouseBridge.shared.setActive(!self.inGame, display: self.deskDisplay)
                    if #available(macOS 13.0, *) { self.startDeskCapture() }
                }
            }
        }
    }

    /// El visor se desconectó: la pantalla de la Mac deja de mandarse (y la de la MacBook vuelve a prenderse)
    /// (y el monitor virtual se saca: la Mac vuelve a quedar como estaba)
    func deskOff() {
        directFX.reset()
        WindowTear.shared.untearAll()   // (las ventanas que sacaste al visor vuelven a la Mac)
        if desktopOn { toggleDesktop() }
        wideBeforeGame = 0
        if wide.displayID != 0 { setUltrawide(0) }
        if launchingGame() { return }
        if monitor.displayID != 0 { stopMonitor(); print("[monitor] El visor se fue: monitor virtual quitado") }
    }
    /// Se está abriendo un juego desde el visor
    private func launchingGame() -> Bool { lock.lock(); defer { lock.unlock() }; return launchingQ != nil || busy }

    // MARK: Por cuadro
    private func vec(_ a: [Float], _ i: Int) -> SIMD3<Float> { SIMD3<Float>(a[i], a[i + 1], a[i + 2]) }
    private func quat(_ a: [Float], _ i: Int) -> simd_quatf { simd_quatf(ix: a[i], iy: a[i + 1], iz: a[i + 2], r: a[i + 3]) }

    private func hit(_ o: SIMD3<Float>, _ d: SIMD3<Float>, _ c: SIMD3<Float>, _ w: Float, _ h: Float) -> (Float, Float, Float)? {
        let n = -aFwd
        let den = simd_dot(d, n)
        if abs(den) < 1e-4 { return nil }
        let t = simd_dot(c - o, n) / den
        if t <= 0 { return nil }
        let p = o + d * t
        let lx = simd_dot(p - c, aRight), ly = p.y - c.y
        if abs(lx) > w / 2 || abs(ly) > h / 2 { return nil }
        return (t, lx / w + 0.5, 0.5 - ly / h)
    }

    private func rowAt(_ v: Float) -> Int {
        let py = Int(v * Float(TH))
        let i = (py - 170) / 92
        if py < 170 || i < 0 || i > min(games.count, 9) + (nativeNow ? 1 : 0) { return -1 }
        return (py - 170) % 92 < 84 ? i : -1
    }

    func update(pose: Pose) {
        // Sala VR nueva: el menú y las ventanas los dibuja la app del Quest; acá solo queda la habitación
        if uiInHeadset { nativeNow = false; lasers = []; hands = []; cursor = nil; hover = -1; return }
        nativeNow = isNative()
        if hiddenSent { lastPanels = ""; deskEncoder.requestKey() }   // volvió la sala: mostrar los paneles ya
        hiddenSent = false
        let now = DispatchTime.now().uptimeNanoseconds
        if now - lastScan > 5_000_000_000 { lastScan = now; scanGames() }
        guard pose.eyes.count >= 2 else { return }
        let headM = pose.eyes[0].view.inverse
        let head = SIMD3<Float>(headM.columns.3.x, headM.columns.3.y, headM.columns.3.z)
        var f = -SIMD3<Float>(headM.columns.2.x, 0, headM.columns.2.z)
        if simd_length(f) < 1e-3 { f = SIMD3<Float>(0, 0, -1) }
        f = simd_normalize(f)
        let xr = shared.xr
        let hasHands = xr.count >= 23 + 54
        // Re-centrar con B o Y
        var recenter = !anchorSet
        if hasHands {
            for h in 0..<2 {
                let b = xr[23 + 27 * h + 21] > 0.5
                if b && !prevB[h] { recenter = true }
                prevB[h] = b
            }
        }
        if recenter {
            anchorSet = true
            aPos = SIMD3<Float>(head.x, 0, head.z); aFwd = f; aRight = SIMD3<Float>(-f.z, 0, f.x)
        }
        let up = SIMD3<Float>(0, 1, 0)
        let eyeH = max(1.0, head.y) - 0.15
        if desktopOn {
            listC = aPos + aFwd * 1.5 - aRight * 0.95 + up * eyeH
            deskC = aPos + aFwd * 1.9 + aRight * 0.45 + up * eyeH
        } else {
            listC = aPos + aFwd * 1.5 + up * eyeH
        }
        let deskH = deskW / deskAspect

        // Controles: rayo, selección y clics
        lasers = []; hands = []; cursor = nil
        var newHover = -1
        if hasHands {
            for h in 0..<2 {
                let base = 23 + 27 * h
                guard xr[base] > 0.5 else { continue }
                let g = simd_float4x4(quat(xr, base + 4))
                var gm = g; gm.columns.3 = SIMD4<Float>(vec(xr, base + 1), 1)
                hands.append(gm)
                let o = vec(xr, base + 8)
                let d = simd_normalize(quat(xr, base + 11).act(SIMD3<Float>(0, 0, -1)))
                let trig = xr[base + 15]
                let pressed = trig > 0.7 && prevTrig[h] <= 0.7
                let released = trig < 0.3 && prevTrig[h] >= 0.3
                prevTrig[h] = trig
                var best: (Float, Int, Float, Float)? = nil  // t, panel (0 lista, 1 escritorio), u, v
                if let r = hit(o, d, listC, listW, listH) { best = (r.0, 0, r.1, r.2) }
                if desktopOn, let r = hit(o, d, deskC, deskW, deskH), best == nil || r.0 < best!.0 { best = (r.0, 1, r.1, r.2) }
                let len = best?.0 ?? 2.5
                lasers.append((o, d, len))
                guard let b = best else { continue }
                cursor = o + d * b.0
                if b.1 == 0 {
                    let row = rowAt(b.3)
                    if row >= 0 { newHover = row }
                    if pressed && row >= 0 {
                        if row == min(games.count, 9) { toggleDesktop() }
                        else if row < games.count { launch(games[row]) }
                        else if nativeNow && row == min(games.count, 9) + 1 { sendText("{\"type\":\"exitvr\"}") }
                    }
                } else {
                    let dn: Bool? = pressed ? true : ((released && mouseDown) ? false : nil)
                    mouse(b.2, b.3, down: dn, scroll: xr[base + 18])
                }
            }
        }
        hover = newHover
        lock.lock(); let rs = resend; resend = false; lock.unlock()
        if rs { drawnKey = ""; deskEncoder.requestKey(); lastPanels = "" }
        redrawList()
        if nativeNow {
            let pj = panelJSON()
            if pj != lastPanels || now - lastPanelsAt > 1_000_000_000 { lastPanels = pj; lastPanelsAt = now; sendText(pj) }
        }

        // Escritorio: tomar el cuadro más nuevo
        if #available(macOS 13.0, *), desktopOn, let cap = capture as? DesktopCapture, let pb = cap.frame, let cache = texCache {
            var cv: CVMetalTexture?
            let w = CVPixelBufferGetWidth(pb), hh = CVPixelBufferGetHeight(pb)
            CVMetalTextureCacheCreateTextureFromImage(nil, cache, pb, nil, .bgra8Unorm, w, hh, 0, &cv)
            if let cv, let t = CVMetalTextureGetTexture(cv) {
                deskTex = t
                deskAspect = Float(w) / Float(max(hh, 1))
                deskCV.append(cv)
                if deskCV.count > 3 { deskCV.removeFirst() }
            }
        }
    }

    private func mouse(_ u: Float, _ v: Float, down: Bool?, scroll: Float) {
        guard #available(macOS 13.0, *), let cap = capture as? DesktopCapture else { return }
        MouseBridge.shared.askPermission()
        let b = cap.bounds
        postMouse(CGPoint(x: b.minX + CGFloat(u) * b.width, y: b.minY + CGFloat(v) * b.height), down: down, scroll: scroll)
    }

    private func postMouse(_ p: CGPoint, down: Bool?, scroll: Float) {
        MouseBridge.shared.askPermission()
        var type: CGEventType? = nil
        if let down { type = down ? .leftMouseDown : .leftMouseUp; mouseDown = down }
        else if abs(p.x - lastMouse.x) > 1 || abs(p.y - lastMouse.y) > 1 { type = mouseDown ? .leftMouseDragged : .mouseMoved }
        // (con la marca de VRmin: si no, el que escucha el mouse los tomaba como movimientos tuyos —con el mouse en el visor, un
        // clic en una ventana de la pantalla escondida o del monitor virtual hacía saltar el puntero—)
        if let type, let e = CGEvent(mouseEventSource: nil, mouseType: type, mouseCursorPosition: p, mouseButton: .left) {
            e.setIntegerValueField(.eventSourceUserData, value: WindowTear.mark)
            e.post(tap: .cghidEventTap)
            lastMouse = p
        }
        if abs(scroll) > 0.25, let e = CGEvent(scrollWheelEvent2Source: nil, units: .pixel, wheelCount: 1, wheel1: Int32(scroll * 18), wheel2: 0, wheel3: 0) {
            e.setIntegerValueField(.eventSourceUserData, value: WindowTear.mark)
            e.post(tap: .cghidEventTap)
        }
    }

    // MARK: Dibujo
    private func text(_ s: String, _ x: CGFloat, _ y: CGFloat, _ size: CGFloat, _ color: CGColor, bold: Bool = false) {
        let font = CTFontCreateWithName((bold ? "Helvetica-Bold" : "Helvetica") as CFString, size, nil)
        let attrs: [NSAttributedString.Key: Any] = [
            NSAttributedString.Key(kCTFontAttributeName as String): font,
            NSAttributedString.Key(kCTForegroundColorAttributeName as String): color]
        let line = CTLineCreateWithAttributedString(NSAttributedString(string: s, attributes: attrs))
        ctx.textPosition = CGPoint(x: x, y: y)
        CTLineDraw(line, ctx)
    }

    private func panelJSON() -> String {
        let q = simd_quatf(simd_float3x3(columns: (aRight, SIMD3<Float>(0, 1, 0), -aFwd)))
        func pj(_ c: SIMD3<Float>, _ w: Float, _ h: Float) -> String {
            String(format: "{\"pos\":[%.4f,%.4f,%.4f],\"rot\":[%.5f,%.5f,%.5f,%.5f],\"w\":%.4f,\"h\":%.4f}",
                   c.x, c.y, c.z, q.imag.x, q.imag.y, q.imag.z, q.real, w, h)
        }
        var s = "{\"type\":\"panels\",\"lobby\":true,\"list\":" + pj(listC, listW, listH)
        if desktopOn && deskTex != nil { s += ",\"desk\":" + pj(deskC, deskW, deskW / deskAspect) }
        return s + "}"
    }

    /// Manda la imagen de la lista (RGBA comprimida con deflate) a la app del Quest
    private func sendListImage() {
        guard let data = ctx.data else { return }
        let n = TW * TH * 4
        let dst = UnsafeMutablePointer<UInt8>.allocate(capacity: n)
        defer { dst.deallocate() }
        let sz = compression_encode_buffer(dst, n, data.assumingMemoryBound(to: UInt8.self), n, nil, COMPRESSION_ZLIB)
        guard sz > 0 else { return }
        var p = Data([6, 0])
        var w = UInt16(TW).bigEndian, h = UInt16(TH).bigEndian, raw = UInt32(n).bigEndian
        p.append(Data(bytes: &w, count: 2)); p.append(Data(bytes: &h, count: 2)); p.append(Data(bytes: &raw, count: 4))
        p.append(dst, count: sz)
        sendNative(p)
    }

    private func redrawList() {
        lock.lock(); let st = status; let isBusy = busy; lock.unlock()
        let key = games.map { $0.name }.joined(separator: "|") + "#\(hover)#\(st)#\(desktopOn)#\(isBusy)#\(nativeNow)"
        if key == drawnKey { return }
        drawnKey = key
        let H = CGFloat(TH), W = CGFloat(TW)
        ctx.setFillColor(CGColor(red: 0.07, green: 0.08, blue: 0.11, alpha: 1))
        ctx.fill(CGRect(x: 0, y: 0, width: W, height: H))
        text("QuestVRBridge", 48, H - 95, 64, CGColor(red: 1, green: 1, blue: 1, alpha: 1), bold: true)
        text("Apuntá con el control y apretá el gatillo · B/Y: centrar", 50, H - 145, 28, CGColor(red: 0.6, green: 0.65, blue: 0.75, alpha: 1))
        let rows = min(games.count, 9)
        for i in 0...(rows + (nativeNow ? 1 : 0)) {
            let top = CGFloat(170 + i * 92)
            let r = CGRect(x: 36, y: H - top - 84, width: W - 72, height: 84)
            let isToggle = i == rows
            let isExit = i == rows + 1
            let hov = i == hover
            if isExit {
                ctx.setFillColor(CGColor(red: hov ? 0.45 : 0.30, green: hov ? 0.25 : 0.16, blue: hov ? 0.55 : 0.38, alpha: 1))
            } else if isToggle {
                ctx.setFillColor(CGColor(red: hov ? 0.25 : 0.14, green: hov ? 0.38 : 0.22, blue: hov ? 0.62 : 0.38, alpha: 1))
            } else {
                ctx.setFillColor(CGColor(red: hov ? 0.28 : 0.14, green: hov ? 0.30 : 0.15, blue: hov ? 0.40 : 0.21, alpha: 1))
            }
            ctx.addPath(CGPath(roundedRect: r, cornerWidth: 16, cornerHeight: 16, transform: nil))
            ctx.fillPath()
            var label = isExit ? "Salir del modo VR"
                : isToggle ? (desktopOn ? "Ocultar el escritorio de la Mac" : "Ver el escritorio de la Mac") : games[i].name
            if label.count > 34 { label = String(label.prefix(33)) + "…" }
            text(label, 64, r.minY + 28, 38, CGColor(red: 0.95, green: 0.95, blue: 1, alpha: 1), bold: hov)
        }
        if games.isEmpty {
            text("No hay juegos instalados en el Steam de QuestVRBridge", 48, H - 170 - 92 * CGFloat(nativeNow ? 2 : 1) - 50, 28, CGColor(red: 0.8, green: 0.8, blue: 0.85, alpha: 1))
        }
        if !st.isEmpty {
            text(st, 48, 48, 30, CGColor(red: 1, green: 0.85, blue: 0.3, alpha: 1))
        }
        listIdx = (listIdx + 1) % listTex.count
        if let data = ctx.data {
            listTex[listIdx].replace(region: MTLRegionMake2D(0, 0, TW, TH), mipmapLevel: 0, withBytes: data, bytesPerRow: TW * 4)
        }
        if nativeNow { sendListImage() }
    }

    private func corners(_ c: SIMD3<Float>, _ w: Float, _ h: Float) -> [SIMD4<Float>] {
        let r = aRight * (w / 2), u = SIMD3<Float>(0, h / 2, 0)
        return [SIMD4<Float>(c - r - u, 1), SIMD4<Float>(c + r - u, 1), SIMD4<Float>(c + r + u, 1), SIMD4<Float>(c - r + u, 1)]
    }

    func quads() -> [LobbyQuad] {
        if nativeNow || uiInHeadset { return [] }   // la app del Quest los muestra ella misma, más nítidos
        var q = [LobbyQuad(corners: corners(listC, listW, listH), texture: listTex[listIdx])]
        if desktopOn, let t = deskTex { q.append(LobbyQuad(corners: corners(deskC, deskW, deskW / deskAspect), texture: t)) }
        return q
    }

    func cubes() -> [Inst] {
        var out: [Inst] = []
        let grid = SIMD4<Float>(0.25, 0.25, 0.35, 1)
        for i in -5...5 {
            out.append(Inst(model: trs(Float(i), 0, 0, 0.015, 0.005, 10), color: grid))
            out.append(Inst(model: trs(0, 0, Float(i), 10, 0.005, 0.015), color: grid))
        }
        for m in hands { out.append(Inst(model: m * trs(0, 0, 0.03, 0.045, 0.045, 0.12), color: SIMD4<Float>(0.85, 0.85, 0.9, 1))) }
        for (o, d, len) in (nativeNow ? [] : lasers) {
            let a = simd_normalize(simd_cross(d, abs(d.y) < 0.9 ? SIMD3<Float>(0, 1, 0) : SIMD3<Float>(1, 0, 0)))
            let b = simd_cross(d, a)
            let mid = o + d * (len / 2)
            let m = simd_float4x4(columns: (SIMD4<Float>(a * 0.004, 0), SIMD4<Float>(b * 0.004, 0),
                                            SIMD4<Float>(d * len, 0), SIMD4<Float>(mid, 1)))
            out.append(Inst(model: m, color: SIMD4<Float>(0.4, 0.7, 1.0, 1)))
        }
        if !nativeNow, let c = cursor { out.append(Inst(model: trs(c.x, c.y, c.z, 0.02, 0.02, 0.02), color: SIMD4<Float>(1, 1, 1, 1))) }
        return out
    }
}

// MARK: - App nativa del Quest (sin navegador)
// La Mac avisa por UDP (puerto 9101) que está disponible; la app del Quest se conecta por TCP (9100).
// Mac -> Quest: [largo u32][1 video | 2 sonido | 3 texto JSON (config)]
// Quest -> Mac: [largo u32][JSON] (pose, key, log), mismo formato que la página web.
// La conexión va cifrada (TLS 1.3, ../../comun/red.h): red_mandar y red_recibir en vez de send y recv.
let NATIVE_PORT: UInt16 = 9100
let BEACON_PORT: UInt16 = 9101
/// La identidad de esta Mac: su clave y su certificado, hechos la primera vez (identidad.pem, en la carpeta de datos). El
/// Quest guarda la huella al emparejarse; sin este archivo no reconoce a la Mac y hay que emparejar de nuevo.
let canEncrypt: Bool = {
    var h = [CChar](repeating: 0, count: Int(RED_HUELLA))
    let f = URL(fileURLWithPath: FileManager.default.currentDirectoryPath).appendingPathComponent("identidad.pem").path
    guard red_identidad(f, &h) == 0 else { print("[quest] No se pudo leer ni crear \(f): el Quest no se va a poder conectar"); return false }
    return true
}()

// MARK: - Emparejar Quest y Mac
// La primera vez que un Quest se conecta, la Mac muestra un código de 6 números que hay que escribir en el Quest.
// Después, el Quest guarda una clave y se conecta solo. Los Quest emparejados quedan en emparejados.json
// (en la carpeta de datos); borrar ese archivo los olvida a todos.
final class Pairing {
    private let lock = NSLock()
    private let file = URL(fileURLWithPath: FileManager.default.currentDirectoryPath).appendingPathComponent("emparejados.json")
    private var code: String?          // código vigente (uno a la vez)
    private var codeFor = ""           // para qué Quest
    private var codeUntil = Date.distantPast
    private var tries = 0
    private var lockedUntil = Date.distantPast   // pausa después de 5 códigos equivocados
    private var lockouts = 0                     // pausas seguidas (cada una dura el doble, hasta 1 hora)
    private var failures: [Date] = []            // códigos equivocados de los últimos 10 minutos, de cualquier Quest

    private func load() -> [String: [String: String]] {
        guard let d = try? Data(contentsOf: file), let o = try? JSONSerialization.jsonObject(with: d) as? [String: [String: String]] else { return [:] }
        // (los que no se conectan hace 90 días se olvidan: cada reinstalación de la app dejaba uno para siempre)
        let f = ISO8601DateFormatter()
        return o.filter { _, q in
            guard let s = q["last"] ?? q["since"], let t = f.date(from: s) else { return true }
            return Date().timeIntervalSince(t) < 90 * 86400
        }
    }
    /// Entró: hoy es la última vez que se usó (se guarda una vez por día, o si cambió la clave)
    private func used(_ all: inout [String: [String: String]], _ id: String, force: Bool) {
        let now = ISO8601DateFormatter().string(from: Date())
        if !force, let l = all[id]?["last"], l.prefix(10) == now.prefix(10) { return }
        all[id]?["last"] = now
        save(all)
    }
    private func save(_ o: [String: [String: String]]) {
        if let d = try? JSONSerialization.data(withJSONObject: o, options: [.prettyPrinted]) {
            try? d.write(to: file, options: .atomic)
            chmod(file.path, 0o600)
        }
    }
    private func random(_ n: Int) -> [UInt8] {
        var b = [UInt8](repeating: 0, count: n)
        if SecRandomCopyBytes(kSecRandomDefault, n, &b) != errSecSuccess { for i in 0..<n { b[i] = UInt8.random(in: 0...255) } }
        return b
    }
    private func eq(_ a: String, _ b: String) -> Bool {   // comparar sin delatar por el tiempo cuánto coincide
        let x = Array(a.utf8), y = Array(b.utf8)
        if x.count != y.count { return false }
        var d: UInt8 = 0
        for i in 0..<x.count { d |= x[i] ^ y[i] }
        return d == 0
    }

    enum Result { case ok(token: String?), needCode(wrong: Bool) }

    /// Revisa el primer mensaje del Quest
    func check(_ msg: [String: Any], ip: String, encrypted: Bool) -> Result {
        lock.lock(); defer { lock.unlock() }
        guard let id = msg["id"] as? String, id.count >= 8, id.count <= 80 else { return .needCode(wrong: false) }
        let name = (msg["device"] as? String) ?? "Quest"
        var all = load()
        // (el que ya se conectó cifrado no vuelve a entrar sin cifrar: nadie puede usar una clave copiada de antes)
        if !encrypted, all[id]?["tls"] != nil {
            print("[emparejar] \(name) (\(ip)) quiso entrar sin cifrar: rechazado (¿una versión anterior de la app?)")
            return .needCode(wrong: false)
        }
        if let tok = msg["token"] as? String, let saved = all[id]?["token"], eq(tok, saved) {
            var fresh: String?
            if encrypted, all[id]?["tls"] == nil {   // (la clave viajó sin cifrar hasta ahora: se cambia por una nueva)
                fresh = random(32).map { String(format: "%02x", $0) }.joined()
                all[id]?["token"] = fresh; all[id]?["tls"] = "1"
                print("[emparejar] \(name): conexión cifrada desde ahora, con una clave nueva")
            }
            used(&all, id, force: fresh != nil)
            return .ok(token: fresh)
        }
        // En pausa: ni se revisan códigos ni se dan nuevos (los Quest ya emparejados entran igual, por su clave)
        if Date() < lockedUntil { return .needCode(wrong: msg["code"] != nil) }
        if let c = msg["code"] as? String, let cur = code, Date() < codeUntil, codeFor == id {
            if eq(c, cur) {
                let tok = random(32).map { String(format: "%02x", $0) }.joined()
                let f = ISO8601DateFormatter()
                all[id] = ["token": tok, "name": name, "since": f.string(from: Date())]
                if encrypted { all[id]?["tls"] = "1" }
                save(all)
                code = nil; lockouts = 0; failures = []
                print("[emparejar] LISTO \(name) (\(ip))")
                return .ok(token: tok)
            }
            tries += 1
            // (cuentan todos los equivocados, no solo los de este código: pidiendo un código para otro Quest, el contador
            //  de este volvía a 0 y se podía seguir probando sin llegar nunca a la pausa)
            let now = Date()
            failures = failures.filter { now.timeIntervalSince($0) < 600 } + [now]
            if tries >= 5 || failures.count >= 5 {
                // Demasiados intentos: pausa antes de dar otro código (si no, se podía probar código tras código
                // desde la red hasta acertar). 1 minuto, 2, 4… hasta 1 hora
                code = nil; lockouts += 1; failures = []
                let s = min(60 << min(lockouts - 1, 6), 3600)
                lockedUntil = Date().addingTimeInterval(TimeInterval(s))
                print("[emparejar] VENCIDO")
                print("[quest] Demasiados códigos equivocados: emparejar en pausa \(s) s")
            }
            return .needCode(wrong: true)
        }
        // Código nuevo (o el mismo, si sigue vigente para este Quest)
        if code == nil || Date() >= codeUntil || codeFor != id {
            let n = random(4).reduce(UInt32(0)) { $0 << 8 | UInt32($1) } % 1_000_000
            code = String(format: "%06u", n)
            codeFor = id; codeUntil = Date().addingTimeInterval(300); tries = 0
            print("[emparejar] CODIGO \(code!) \(name)")
        }
        return .needCode(wrong: msg["code"] != nil)
    }
}
let pairing = Pairing()

/// Direcciones IPv6 «link-local» (fe80::…) de la Mac en las redes cableadas (la del cable USB-C del Quest aparece
/// como una más). El Quest las usa para conectarse directo por el cable.
func linkLocalAddrs() -> [String] {
    var out: [String] = []
    var ifap: UnsafeMutablePointer<ifaddrs>?
    guard getifaddrs(&ifap) == 0 else { return out }
    var p = ifap
    while let cur = p {
        let i = cur.pointee
        p = i.ifa_next
        let name = String(cString: i.ifa_name)
        guard let a = i.ifa_addr, a.pointee.sa_family == sa_family_t(AF_INET6), (i.ifa_flags & UInt32(IFF_UP)) != 0,
              (i.ifa_flags & UInt32(IFF_LOOPBACK)) == 0,
              !["awdl", "llw", "utun", "anpi", "ap", "gif", "stf", "bridge", "lo"].contains(where: { name.hasPrefix($0) }) else { continue }
        var a6 = a.withMemoryRebound(to: sockaddr_in6.self, capacity: 1) { $0.pointee.sin6_addr }
        var buf = [CChar](repeating: 0, count: Int(INET6_ADDRSTRLEN))
        inet_ntop(AF_INET6, &a6, &buf, socklen_t(buf.count))
        var s = String(cString: buf)
        if let pc = s.firstIndex(of: "%") { s = String(s[..<pc]) }
        guard s.hasPrefix("fe80") else { continue }
        // (macOS guarda la interfaz dentro de la dirección: fe80:N::… → fe80::…)
        if s.hasPrefix("fe80:") && !s.hasPrefix("fe80::") {
            var b = a6
            withUnsafeMutableBytes(of: &b) { $0[2] = 0; $0[3] = 0 }
            inet_ntop(AF_INET6, &b, &buf, socklen_t(buf.count))
            s = String(cString: buf)
        }
        if !out.contains(s) { out.append(s) }
    }
    freeifaddrs(ifap)
    return out
}
let CABLE_ONLY = ProcessInfo.processInfo.environment["VR_CABLE_ONLY"] == "1"

// Lab adapter for SpecialOperations/Obelisk's ALVR v20.14.1 sidecar.
// One explicitly selected LAN headset. Never forward lobby, desktop or file traffic.
import Network
enum ALVRWire {
    static func lan(_ ip:String) -> Bool {
        let b=ip.split(separator:".",omittingEmptySubsequences:false).compactMap { UInt8($0) }
        guard b.count==4, b.map({String($0)}).joined(separator:".")==ip else { return false }
        return b[0]==10 || (b[0]==192 && b[1]==168) || (b[0]==172 && (16...31).contains(b[1]))
    }
    static func frame(_ payload:Data) -> Data? {
        guard payload.count>8, payload.count<32*1024*1024 else { return nil }
        let i=payload.startIndex
        var packet=Data(count:4)
        if payload.first==1 {
            packet.append(payload.prefix(6)) // tag, pose ID, IDR flag
            packet.append(payload.dropFirst(8)) // skip the Quest timing field
        } else if payload.first==2 {
            let rate=payload[(i+4)..<(i+8)].reduce(0){($0<<8)|Int($1)}
            guard [44100,48000,96000].contains(rate), (payload.count-8)%4==0 else {return nil}
            packet.append(2)
            packet.append(contentsOf:[0,0,187,128])
            if rate==48000 { packet.append(payload.dropFirst(8)) }
            else {
                let frames=(payload.count-8)/4
                for n in 0..<(frames*48000/rate) {
                    let pos=i+8+(n*rate/48000)*4
                    packet.append(payload[pos..<(pos+4)])
                }
            }
        } else { return nil }
        var count=UInt32(packet.count-4).bigEndian
        withUnsafeBytes(of:&count) { packet.replaceSubrange(0..<4,with:$0) }
        return packet
    }
}

final class LabALVR {
    let queue=DispatchQueue(label:"vrmin.alvr",qos:.userInteractive)
    private var listener:NWListener?, peer:NWConnection?, process:Process?
    private let slots=DispatchSemaphore(value:6)
    private let stateLock=NSLock()
    private var streaming=false
    var active: Bool {
        get { stateLock.lock(); defer {stateLock.unlock()}; return streaming }
        set { stateLock.lock(); streaming=newValue; stateLock.unlock() }
    }
    private var needKey=true
    private let target:String
    private let receivePose:(Data)->Void
    init(_ ip:String, receivePose:@escaping (Data)->Void) {
        target=ip
        self.receivePose=receivePose
    }
    func start() {
        guard ALVRWire.lan(target), !FOVEA.on, EYE%32==0 else {
            print("[ALVR] Check private IPv4, disable foveated encoding and use a multiple of 32 per eye."); return
        }
        let params=NWParameters.tcp
        params.requiredLocalEndpoint = .hostPort(host:"127.0.0.1",port:.any)
        do {
            let l=try NWListener(using:params)
            listener=l
            l.newConnectionHandler = { [weak self] c in
                guard let self, self.peer==nil else { c.cancel(); return }
                self.peer=c; self.listener?.cancel(); c.start(queue:self.queue)
                self.read(c,4,header:true)
            }
            l.stateUpdateHandler = { [weak self,weak l] state in
                if case .ready=state, let port=l?.port { self?.launch(port.rawValue) }
                if case .failed(let error)=state {print("[ALVR] IPC: \(error)")}
            }
            l.start(queue:queue)
        } catch {print("[ALVR] \(error)")}
    }
    private func launch(_ port:UInt16) {
        let child=Process()
        child.executableURL=URL(fileURLWithPath:CommandLine.arguments[0]).deletingLastPathComponent().appendingPathComponent("VRminALVR")
        child.arguments=["--ipc-port",String(port),"--no-auto-trust","--target-ip",target,
                         "--eye-w",String(EYE),"--eye-h",String(EYE),"--fps",String(FPS),
                         "--mbps",String(BITRATE/1000000),"--codec",CODEC_HEVC ? "hevc":"h264"]
        child.terminationHandler = { [weak self] _ in self?.queue.async { [weak self] in self?.stop() } }
        do {try child.run();process=child} catch {print("[ALVR] \(error)");stop()}
    }
    private func stop() {
        active=false; peer?.cancel();peer=nil;listener?.cancel()
        if let child=process,child.isRunning {child.terminate()}
        process=nil
    }
    func suspend() { queue.async { self.stop() } }
    private func read(_ c:NWConnection,_ n:Int,header:Bool) {
        c.receive(minimumIncompleteLength:n,maximumLength:n) { [weak self] data,_,_,_ in
            guard let self else{return}
            guard let data, data.count==n, !native.isConnected else {self.stop();return}
            if header {
                let size=data.reduce(0){($0<<8)|Int($1)}
                guard (2...65536).contains(size) else {self.stop();return}
                self.read(c,size,header:false);return
            }
            let body=Data(data.dropFirst())
            if data.first==17, let msg=try? JSONSerialization.jsonObject(with:body) as? [String:Any] {
                if msg["event"] as? String=="connected" {
                    guard msg["ip"] as? String==self.target else { self.stop();return }
                    self.active=true;self.needKey=true;shared.requestKey()
                    print("[ALVR] Connected · \(msg["fps"] ?? "?") Hz")
                } else if msg["event"] as? String=="disconnected" {self.active=false;print("[ALVR] Disconnected")}
            } else if self.active && data.first==16 && body.first==123 {
                // Existing restricted path accepts only poses and keyframe requests.
                self.receivePose(body)
            }
            self.read(c,4,header:true)
        }
    }
    func send(_ data:Data) {
        guard active, data.first==1 || data.first==2 else {return}
        guard slots.wait(timeout:.now()) == .success else {
            if data.first==1 { queue.async { if self.active && !self.needKey { self.needKey=true;shared.requestKey() } } }
            return
        }
        queue.async {
            guard self.active, let c=self.peer, !native.isConnected, shared.gameActive,
                  let packet=ALVRWire.frame(data) else {self.slots.signal();return}
            if data.first==1 {
                if self.needKey && data[data.startIndex+5]==0 {self.slots.signal();return}
                self.needKey=false
            }
            c.send(content:packet,completion:.contentProcessed { error in
                self.slots.signal()
                if error != nil {self.stop()}
            })
        }
    }
}

final class NativeLink {
    private static var activity: NSObjectProtocol?
    private static let activityLock = NSLock()
    private var fd: Int32 = -1
    private let lock = NSLock()
    private var pending = 0
    private var needKey = true
    private var keyRequestedAt: UInt64 = 0
    private var keyAsked = false   // (ya se pidió el cuadro completo para cuando la cola baje)
    private let sendQueue = DispatchQueue(label: "native-send", qos: .userInteractive)
    private var audioFrames: [(data: Data, size: Int, fd: Int32)] = []
    private var urgent: [(data: Data, size: Int, fd: Int32)] = [], normal: [(data: Data, size: Int, fd: Int32)] = []
    private let shared: Shared
    private var statSent = 0, statDropped = 0, statWaitKey = 0
    private var backlog = GameBacklog()
    func networkStats() -> [String: Int] {
        lock.lock(); defer { lock.unlock() }
        return backlog.snapshot(DispatchTime.now().uptimeNanoseconds)
    }
    private var rate = GameRate(BITRATE)   // protected by the queue lock
    private let adaptive = env["VR_ADAPTIVE_BITRATE"] != "0"
    var onConnect: (() -> Void)?
    var onDeskDrop: ((Data) -> Void)?
    var onDisconnect: (() -> Void)?

    init(shared: Shared) {
        self.shared = shared
        Thread.detachNewThread { [self] in
            let cpu = CpuTop()
            let slow = SlowGame()
            var turn = 0
            while true {
                sleep(5)
                lock.lock(); let c = fd >= 0; let a = statSent, d = statDropped, w = statWaitKey, pe = pending
                statSent = 0; statDropped = 0; statWaitKey = 0; lock.unlock()
                if c { print("[quest] últimos 5 s: \(a) cuadros enviados, \(d) descartados por red, \(w) esperando cuadro completo, \(pe / 1024) KB en cola") }
                turn = c ? turn + 1 : 0
                if turn % 6 == 1, let t = cpu.line() { print(t) }   // (cada 30 s, con el visor conectado)
                // Con un juego abierto: en qué se va el tiempo de cada cuadro (lo mismo que el indicador del visor)
                let perf = Perf.shared.snapshot()
                if c && a > 0, JSONSerialization.isValidJSONObject(perf), let j = try? JSONSerialization.data(withJSONObject: perf, options: [.sortedKeys]),
                   let t = String(data: j, encoding: .utf8) { print("[rendimiento] \(t)") }
                slow.check(fps: a / 5)
            }
        }
    }

    var isConnected: Bool { lock.lock(); defer { lock.unlock() }; return fd >= 0 }

    /// Nunca bloquea al codificador: si el Wi-Fi no da abasto, descarta video y pide un cuadro completo.
    func send(_ p: Data) {
        guard let t = p.first else { return }
        lock.lock()
        guard fd >= 0 else { lock.unlock(); return }
        if t == 1 {
            let stamp = DispatchTime.now().uptimeNanoseconds
            let key = p.count > 5 && p[p.startIndex + 5] == 1
            // (lo que espera, en tiempo: 150 ms de video. Con 4 MB fijos, en un Wi-Fi lento era un segundo entero de atraso.
            //  Al menos 1 MB, para que un cuadro completo siempre entre)
            let overflow = pending > max(1_000_000, rate.target / 8 * 150 / 1000)
            backlog.add(bytes: pending, target: rate.target, now: stamp, discarded: overflow || (needKey && !key))
            if adaptive {
                let old = rate.target
                rate.sample(bytes: pending, now: stamp)
                if old != rate.target { shared.gameRate = rate.target }
            }
            if needKey && !key {
                statWaitKey += 1
                let now = DispatchTime.now().uptimeNanoseconds
                let retry = pending < 1_000_000 && (!keyAsked || now &- keyRequestedAt >= 750_000_000)
                if retry { keyAsked = true; keyRequestedAt = now }
                lock.unlock()
                if retry { shared.requestKey() }
                return
            }
            // (cola llena: se descarta, y el cuadro completo se pide recién cuando la cola baje, abajo. Pedido acá, con
            //  cada cuadro descartado, la Mac hacía solo cuadros completos, los más caros, mientras nadie los recibía:
            //  con el Quest apagado, hasta que se diera por perdida la conexión)
            if overflow { statDropped += 1; needKey = true; keyAsked = false; lock.unlock(); return }
            needKey = false; keyAsked = false
            statSent += 1
        } else if t == 2 && audioFrames.count >= 6 {
            // Bloques de 20 ms. Preferir audio reciente al atraso acumulado del video.
            pending -= audioFrames.removeFirst().size
        } else if (t == 7 || t == 8) && pending > 3_000_000 {
            lock.unlock(); onDeskDrop?(p); return
        }
        let size = p.count + 4
        pending += size
        let f = fd
        // (los mensajes cortos —el mouse, el teclado, los clics, el estado— pasan adelante del video que está esperando:
        //  en fila detrás de hasta 4 MB de video, el mouse en el visor llegaba tarde y de a saltos)
        var framed = Data(count: 4)
        framed.withUnsafeMutableBytes { $0.storeBytes(of: UInt32(p.count).bigEndian, as: UInt32.self) }
        framed.append(p)
        if t == 3 { urgent.append((framed, size, f)) }
        else if t == 2 { audioFrames.append((framed, size, f)) }
        else { normal.append((framed, size, f)) }
        sendQueue.async { [self] in
            // (cada vez se manda uno: el más urgente que esté esperando)
            lock.lock()
            // El reemplazo del visor puede haber vaciado las dos colas.
            guard !urgent.isEmpty || !audioFrames.isEmpty || !normal.isEmpty else { lock.unlock(); return }
            let next = !urgent.isEmpty ? urgent.removeFirst() : !audioFrames.isEmpty ? audioFrames.removeFirst() : normal.removeFirst()
            // La conexión nueva arrancó su propia cuenta de bytes pendientes.
            guard next.fd == fd else { lock.unlock(); return }
            lock.unlock()
            let buf = next.data, size = next.size, f = next.fd
            let ok = buf.withUnsafeBytes { red_mandar(f, $0.baseAddress!, $0.count, -1) == $0.count }
            lock.lock()
            if fd == f { pending = max(0, pending - size) }
            let ask = needKey && !keyAsked && pending < 1_000_000 && fd == f
            if ask { keyAsked = true; keyRequestedAt = DispatchTime.now().uptimeNanoseconds }
            lock.unlock()
            if ask { shared.requestKey() }   // (se descartó video y la cola ya bajó: un cuadro completo para seguir)
            if !ok { Darwin.shutdown(f, SHUT_RDWR) }
        }
        lock.unlock()
    }

    private func readExact(_ fd: Int32, _ n: Int, wait: Int32 = -1) -> Data? {
        var d = Data(count: n)
        var off = 0
        while off < n {
            let r = d.withUnsafeMutableBytes { red_recibir(fd, $0.baseAddress! + off, n - off, wait) }
            if r <= 0 { return nil }
            off += r
        }
        return d
    }

    func start(handler: @escaping (Data) -> Void) {
        // Aviso en la red local para que la app del Quest encuentre la Mac sola
        Thread.detachNewThread { [self] in
            let s = socket(AF_INET, SOCK_DGRAM, 0)
            var one: Int32 = 1
            setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, socklen_t(MemoryLayout<Int32>.size))
            var addr = sockaddr_in()
            addr.sin_len = UInt8(MemoryLayout<sockaddr_in>.size)
            addr.sin_family = sa_family_t(AF_INET)
            addr.sin_port = BEACON_PORT.bigEndian
            addr.sin_addr.s_addr = in_addr_t(0xffffffff)
            let name = (Host.current().localizedName ?? "Mac").replacingOccurrences(of: "\"", with: "")
            let tls = canEncrypt ? "\"tls\":1," : ""
            var msg = Array("{\"qvb\":1,\(tls)\"port\":\(NATIVE_PORT),\"name\": \"\(name)\"}".utf8)
            var warned = false
            var announced = false
            while true {
                if !isConnected {
                    // (con las direcciones de la Mac en el cable, para conectarse por ahí)
                    let ll = linkLocalAddrs().map { "\"\($0)\"" }.joined(separator: ",")
                    msg = Array("{\"qvb\":1,\(tls)\"port\":\(NATIVE_PORT),\"name\": \"\(name)\",\"ll\":[\(ll)]}".utf8)
                    // A la dirección general y a la de cada red de la Mac (Wi-Fi, Ethernet...),
                    // porque la general a veces sale por otra interfaz.
                    var targets: [in_addr_t] = [in_addr_t(0xffffffff)]
                    var ifap: UnsafeMutablePointer<ifaddrs>?
                    if getifaddrs(&ifap) == 0 {
                        var p = ifap
                        while let cur = p {
                            let i = cur.pointee
                            if let a = i.ifa_addr, a.pointee.sa_family == sa_family_t(AF_INET),
                               (i.ifa_flags & UInt32(IFF_BROADCAST)) != 0, (i.ifa_flags & UInt32(IFF_UP)) != 0,
                               (i.ifa_flags & UInt32(IFF_LOOPBACK)) == 0, let b = i.ifa_dstaddr {
                                b.withMemoryRebound(to: sockaddr_in.self, capacity: 1) { targets.append($0.pointee.sin_addr.s_addr) }
                            }
                            p = i.ifa_next
                        }
                        freeifaddrs(ifap)
                    }
                    if !announced {
                        announced = true
                        let names = targets.map { t -> String in let a = in_addr(s_addr: t); return String(cString: inet_ntoa(a)) }
                        print("[quest] Avisando en la red local para la app del Quest: \(names.joined(separator: ", "))")
                    }
                    for t in targets {
                        addr.sin_addr.s_addr = t
                        let r = withUnsafePointer(to: &addr) {
                            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                                sendto(s, msg, msg.count, 0, $0, socklen_t(MemoryLayout<sockaddr_in>.size))
                            }
                        }
                        if r < 0 && !warned { warned = true; print("[quest] No pude avisar en la red local (¿permiso de Red local?): errno \(errno)") }
                    }
                } else { announced = false }
                sleep(1)
            }
        }
        Thread.detachNewThread { [self] in
            // IPv6 y IPv4 en el mismo puerto: por Wi-Fi llega por IPv4; por el cable USB-C, por IPv6 (link-local)
            let ls = socket(AF_INET6, SOCK_STREAM, 0)
            var one: Int32 = 1, zero: Int32 = 0
            setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, socklen_t(MemoryLayout<Int32>.size))
            setsockopt(ls, Int32(IPPROTO_IPV6), IPV6_V6ONLY, &zero, socklen_t(MemoryLayout<Int32>.size))
            var addr = sockaddr_in6()
            addr.sin6_len = UInt8(MemoryLayout<sockaddr_in6>.size)
            addr.sin6_family = sa_family_t(AF_INET6)
            addr.sin6_port = NATIVE_PORT.bigEndian
            addr.sin6_addr = in6addr_any
            let r = withUnsafePointer(to: &addr) {
                $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                    Darwin.bind(ls, $0, socklen_t(MemoryLayout<sockaddr_in6>.size))
                }
            }
            if r != 0 || listen(ls, 4) != 0 { print("[quest] No se pudo abrir el puerto \(NATIVE_PORT) para la app del Quest"); return }
            while true {
                var peer = sockaddr_in6()
                var plen = socklen_t(MemoryLayout<sockaddr_in6>.size)
                let c = withUnsafeMutablePointer(to: &peer) {
                    $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { accept(ls, $0, &plen) }
                }
                if c < 0 { continue }
                setsockopt(c, Int32(IPPROTO_TCP), TCP_NODELAY, &one, socklen_t(MemoryLayout<Int32>.size))
                var big: Int32 = 1 << 20   // (lo que ya tiene macOS no se puede descartar: con 4 MB, el atraso quedaba escondido ahí)
                setsockopt(c, SOL_SOCKET, SO_SNDBUF, &big, socklen_t(MemoryLayout<Int32>.size))
                // VRmin OS: marcado como video interactivo: el Wi-Fi (WMM) lo atiende antes que lo demás de la red
                var svc = Int32(NET_SERVICE_TYPE_VI)
                setsockopt(c, SOL_SOCKET, SO_NET_SERVICE_TYPE, &svc, socklen_t(MemoryLayout<Int32>.size))
                // Quest apagado o fuera de alcance: sin respuesta, macOS seguía reintentando más de medio minuto antes de
                // dar la conexión por perdida. Ahora se corta a los 8 s sin que conteste lo enviado (TCP_RXT_CONNDROPTIME)
                // o, sin nada que enviar, a los ~11 s (keepalive)
                var dropAfter: Int32 = 8
                setsockopt(c, Int32(IPPROTO_TCP), TCP_RXT_CONNDROPTIME, &dropAfter, socklen_t(MemoryLayout<Int32>.size))
                setsockopt(c, SOL_SOCKET, SO_KEEPALIVE, &one, socklen_t(MemoryLayout<Int32>.size))
                var kaIdle: Int32 = 5, kaIntvl: Int32 = 2, kaCnt: Int32 = 3
                setsockopt(c, Int32(IPPROTO_TCP), TCP_KEEPALIVE, &kaIdle, socklen_t(MemoryLayout<Int32>.size))
                setsockopt(c, Int32(IPPROTO_TCP), TCP_KEEPINTVL, &kaIntvl, socklen_t(MemoryLayout<Int32>.size))
                setsockopt(c, Int32(IPPROTO_TCP), TCP_KEEPCNT, &kaCnt, socklen_t(MemoryLayout<Int32>.size))
                var ipBuf = [CChar](repeating: 0, count: Int(INET6_ADDRSTRLEN))
                var a6 = peer.sin6_addr
                inet_ntop(AF_INET6, &a6, &ipBuf, socklen_t(ipBuf.count))
                var ip = String(cString: ipBuf)
                if ip.hasPrefix("::ffff:") { ip = String(ip.dropFirst(7)) }   // IPv4 (Wi-Fi)
                if ip.hasPrefix("fe80") { print("[quest] Conexión por el cable USB-C") }
                else if CABLE_ONLY {
                    print("[quest] Conexión por Wi-Fi rechazada (VRmin Host: «Solo por cable USB-C»)")
                    Darwin.close(c); continue
                }
                // Emparejado: el primer mensaje del Quest trae su clave (o el código que le mostramos)
                _ = canEncrypt
                let secure = red_atender(c, 5000)
                if secure < 0 { print("[quest] Conexión de \(ip) cortada: no llegó a cifrarse"); red_cerrar(c); continue }
                var authOK = false
                var newToken: String?
                if let h = readExact(c, 4, wait: 5000) {
                    let n = Int(h[0]) << 24 | Int(h[1]) << 16 | Int(h[2]) << 8 | Int(h[3])
                    if n > 0, n < 4096, let body = readExact(c, n, wait: 5000),
                       let o = try? JSONSerialization.jsonObject(with: body) as? [String: Any], (o["type"] as? String) == "auth" {
                        switch pairing.check(o, ip: ip, encrypted: secure == 1) {
                        case .ok(let t): authOK = true; newToken = t; QuestModel.name = (o["device"] as? String) ?? ""
                        case .needCode(let wrong):
                            var m = Data([3]); m.append(Data("{\"type\":\"auth\",\"ok\":false,\"need\":\"code\",\"wrong\":\(wrong)}".utf8))
                            var len = UInt32(m.count).bigEndian
                            var out = Data(bytes: &len, count: 4); out.append(m)
                            _ = out.withUnsafeBytes { red_mandar(c, $0.baseAddress!, $0.count, 1000) }
                        }
                    }
                }
                if !authOK { print("[quest] Conexión de \(ip) sin emparejar: se pidió el código"); red_cerrar(c); continue }
                // Una sola app a la vez: la nueva reemplaza a la anterior
                lock.lock()
                if fd >= 0 { Darwin.shutdown(fd, SHUT_RDWR) }
                urgent.removeAll(); audioFrames.removeAll()
                normal.removeAll()
                statSent = 0; statDropped = 0; statWaitKey = 0
                backlog = GameBacklog(); rate = GameRate(BITRATE); shared.gameRate = BITRATE
                fd = c; needKey = true; keyAsked = false; pending = 0
                lock.unlock()
                print("[quest] App del Quest conectada desde \(ip)\(secure == 1 ? " (cifrada)" : " (SIN cifrar: actualizá la app del Quest)")")
                DispatchQueue.main.asyncAfter(deadline: .now() + 2) { WindowTear.rescueOffscreen() }
                FileShare.shared.setQuest(ip, encrypted: secure == 1)   // (los archivos, solo para este Quest)
                // VRmin OS: mientras el visor está conectado, macOS no adormece a VRmin Host (App Nap) ni junta sus
                // tiempos con los de otros procesos: es de tiempo real
                Self.activityLock.lock()
                if Self.activity == nil {
                    Self.activity = ProcessInfo.processInfo.beginActivity(options: [.userInitiatedAllowingIdleSystemSleep, .latencyCritical],
                                                                         reason: "VRmin: mostrando la Mac en el visor")
                }
                Self.activityLock.unlock()
                var okMsg = Data([3])
                okMsg.append(Data((newToken.map { "{\"type\":\"auth\",\"ok\":true,\"token\":\"\($0)\"}" } ?? "{\"type\":\"auth\",\"ok\":true}").utf8))
                send(okMsg)
                var cfg = Data([3])
                cfg.append(Data("{\"type\":\"config\",\"eye\":\(EYE),\"fps\":\(FPS),\"vw\":\(W),\"vh\":\(H),\"fov\":\"\(FOVEA.on ? FOVEA.text : "0")\",\"codec\":\"\(CODEC_HEVC ? "hevc" : "h264")\"}".utf8))
                send(cfg)
                shared.requestKey()
                onConnect?()
                Thread.detachNewThread { [self] in
                    while true {
                        guard let h = readExact(c, 4) else { break }
                        let n = Int(h[0]) << 24 | Int(h[1]) << 16 | Int(h[2]) << 8 | Int(h[3])
                        if n <= 0 || n > 1 << 20 { break }
                        guard let body = readExact(c, n) else { break }
                        handler(body)
                    }
                    lock.lock()
                    let wasCurrent = fd == c
                    if wasCurrent {
                        fd = -1; backlog = GameBacklog()
                        shared.gameRate = BITRATE
                        urgent.removeAll(); audioFrames.removeAll()
                        normal.removeAll()
                        pending = 0
                    }
                    lock.unlock()
                    Darwin.shutdown(c, SHUT_RDWR)
                    sendQueue.sync {}
                    lock.lock(); let gone = wasCurrent && fd == -1; lock.unlock()
                    red_cerrar(c)
                    if gone {
                        onDisconnect?()
                        Self.activityLock.lock()
                        if let a = Self.activity { ProcessInfo.processInfo.endActivity(a); Self.activity = nil }
                        Self.activityLock.unlock()
                    }
                    print("[quest] App del Quest desconectada")
                }
            }
        }
    }
}

// MARK: - Mensajes del Quest
struct InView: Decodable { let P: [Float]; let V: [Float] }
// MARK: - Rendimiento (para el indicador del visor)
/// Junta los tiempos de cada etapa: lo que mide el runtime del juego (espera, dibujo, copia) y lo de acá (copia y video)
final class Perf {
    static let shared = Perf()
    private let lock = NSLock()
    private var runtime: [String: Any] = [:]
    private var sumMac = 0.0, nMac = 0, sumEnc = 0.0, nEnc = 0, dropped = 0, sumMacGpu = 0.0, nMacGpu = 0
    private var encFrames = 0   // frames the encoder delivered since the last snapshot
    private var last: [String: Any] = [:], lastAt: UInt64 = 0
    func beginRuntime() {
        lock.lock(); defer { lock.unlock() }
        runtime = [:]
        last = [:]
        lastAt = 0
        encFrames = 0
    }
    func setRuntime(_ d: Data) {
        guard let o = try? JSONSerialization.jsonObject(with: d) as? [String: Any] else { return }
        lock.lock(); runtime = o; lock.unlock()
    }
    func addMac(_ ms: Double) { lock.lock(); sumMac += ms; nMac += 1; lock.unlock() }
    func addEnc(_ ms: Double) { lock.lock(); sumEnc += ms; nEnc += 1; lock.unlock() }
    func addDrop() { lock.lock(); dropped += 1; lock.unlock() }
    /// Counts one encoded frame delivered by the encoder (the HUD's encoder fps)
    func noteEncoderFrame() { lock.lock(); encFrames += 1; lock.unlock() }
    func addMacGpu(_ ms: Double) { lock.lock(); sumMacGpu += ms; nMacGpu += 1; lock.unlock() }
    /// Las dos apps de la Mac que más memoria usan (sin VRmin ni lo que corre en su Windows): para saber qué cerrar
    private static func biggestApps() -> String {
        var all: [(String, UInt64)] = []
        for app in NSWorkspace.shared.runningApplications where app.activationPolicy == .regular {
            let path = (app.bundleURL?.path ?? "") + (app.executableURL?.path ?? "")
            guard let name = app.localizedName, !name.contains("VRmin"), !path.contains("wine"), !path.contains("wswine") else { continue }
            var info = rusage_info_v2()
            let r = withUnsafeMutablePointer(to: &info) {
                $0.withMemoryRebound(to: rusage_info_t?.self, capacity: 1) { proc_pid_rusage(app.processIdentifier, RUSAGE_INFO_V2, $0) }
            }
            if r == 0, info.ri_phys_footprint > 300_000_000 { all.append((name, info.ri_phys_footprint)) }
        }
        return all.sorted { $0.1 > $1.1 }.prefix(2).map { $0.0 }.joined(separator: ", ")
    }
    /// Promedios del último segundo (se calculan una vez por segundo)
    func snapshot() -> [String: Any] {
        lock.lock(); defer { lock.unlock() }
        let now = DispatchTime.now().uptimeNanoseconds
        if now - lastAt < 1_000_000_000 { return last }
        var o = runtime
        o["mac"] = nMac > 0 ? (sumMac / Double(nMac) * 100).rounded() / 100 : 0
        o["video"] = nEnc > 0 ? (sumEnc / Double(nEnc) * 100).rounded() / 100 : 0
        o["macGpu"] = nMacGpu > 0 ? (sumMacGpu / Double(nMacGpu) * 100).rounded() / 100 : 0   // (de "mac", lo que la GPU estuvo trabajando)
        o["recibidos"] = nMac
        o["saltados"] = dropped
        // (la memoria de la Mac: 1 bien, 2 justa, 4 sin lugar; y cuánta pasó al disco. Cuando se llena, se traba todo)
        var level: Int32 = 0, size = MemoryLayout<Int32>.size
        if sysctlbyname("kern.memorystatus_vm_pressure_level", &level, &size, nil, 0) == 0 {
            o["memoria"] = Int(level)
            if level >= 2 { o["cerrar"] = Self.biggestApps() }
        }
        var swap = xsw_usage(); size = MemoryLayout<xsw_usage>.size
        if sysctlbyname("vm.swapusage", &swap, &size, nil, 0) == 0 { o["discoMB"] = Int(swap.xsu_used / 1_048_576) }
        o["termico"] = ProcessInfo.processInfo.thermalState.rawValue   // (0 normal · 1 tibia · 2 caliente: baja la velocidad · 3 crítica)
        // HUD line: engine, picture size, codec, bitrate and the encoder's real output rate over the last interval
        let secs = lastAt == 0 ? 1.0 : Double(now - lastAt) / 1e9
        // The running DLL reports its backend. SteamVR and pre-GPTK runtimes use DXMT.
        o["backend"] = (runtime["backend"] as? String) == "gptk3" ? "gptk3" : "dxmt"
        o["resolution"] = "\(W)x\(H)"
        o["codec"] = CODEC_HEVC ? "HEVC" : "H.264"
        o["bitrate"] = BITRATE / 1_000_000
        o["encoderFps"] = Int((Double(encFrames) / secs).rounded())
        sumMac = 0; nMac = 0; sumEnc = 0; nEnc = 0; dropped = 0; sumMacGpu = 0; nMacGpu = 0; encFrames = 0
        last = o; lastAt = now
        return o
    }
}

/// Un juego que va lento medio minuto seguido (menos de 40 cuadros por segundo): se anota en qué se le va el tiempo
/// (muestra_juego.sh), para arreglarlo. Hasta tres veces por partida, cada 2 minutos o más, y queda la última: la primera
/// puede ser de mientras carga
final class SlowGame {
    private var low = 0, idle = 0, left = 3, wait = 0
    func check(fps: Int) {
        idle = fps > 0 ? 0 : idle + 1
        if idle > 24 { left = 3 }   // (2 minutos sin juego: es otra partida)
        wait = max(0, wait - 1)
        low = fps > 0 && fps < 40 ? low + 1 : 0
        guard low >= 6, left > 0, wait == 0 else { return }
        left -= 1; wait = 24
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/bin/bash")
        p.arguments = [URL(fileURLWithPath: CommandLine.arguments[0]).deletingLastPathComponent().appendingPathComponent("muestra_juego.sh").path]
        p.standardOutput = FileHandle.nullDevice; p.standardError = FileHandle.nullDevice
        p.terminationHandler = { print($0.terminationStatus == 0 ? "[juego] Va lento: anotado en qué se le va el tiempo (logs/juegos/lento.log)" : "[juego] Va lento, y no se pudo anotar en qué se le va el tiempo") }
        try? p.run()
    }
}

/// Qué programas usan el procesador de la Mac mientras mirás el visor (para saber qué la calienta). Solo queda en el
/// registro. 100 % es un núcleo entero. Lo que macOS no deja mirar (la ventana del sistema, el sonido) va en «macOS y otros»
final class CpuTop {
    private var before: [pid_t: UInt64] = [:], at: UInt64 = 0, idle: Double = 0, total: Double = 0

    /// El nombre de un proceso. Los de Windows se llaman todos «wine»: el suyo está en lo que se le pidió abrir
    private static func name(_ pid: pid_t) -> String {
        var buf = [CChar](repeating: 0, count: 4096)
        guard proc_pidpath(pid, &buf, UInt32(buf.count)) > 0 else { return "?" }
        let path = String(cString: buf), own = (path as NSString).lastPathComponent
        guard path.lowercased().contains("wine") else { return own }
        var mib = [CTL_KERN, KERN_PROCARGS2, pid], size = 0
        guard sysctl(&mib, 3, nil, &size, nil, 0) == 0, size > 4 else { return own }
        var raw = [UInt8](repeating: 0, count: size)
        guard sysctl(&mib, 3, &raw, &size, nil, 0) == 0, size > 4 else { return own }
        for part in raw[4..<size].split(separator: 0).prefix(6) {
            let t = String(decoding: part, as: UTF8.self)
            if let r = t.range(of: ".exe", options: .caseInsensitive) {
                return String(t[..<r.upperBound].split(whereSeparator: { $0 == "\\" || $0 == "/" }).last ?? "")
            }
        }
        return own
    }
    private static func ticks() -> (idle: Double, total: Double)? {
        var info = host_cpu_load_info(), n = mach_msg_type_number_t(MemoryLayout<host_cpu_load_info>.size / MemoryLayout<integer_t>.size)
        let r = withUnsafeMutablePointer(to: &info) {
            $0.withMemoryRebound(to: integer_t.self, capacity: Int(n)) { host_statistics(mach_host_self(), HOST_CPU_LOAD_INFO, $0, &n) }
        }
        guard r == KERN_SUCCESS else { return nil }
        let t = info.cpu_ticks
        return (Double(t.2), Double(t.0) + Double(t.1) + Double(t.2) + Double(t.3))
    }
    /// Lo gastado desde la vez anterior (nil la primera)
    func line() -> String? {
        var tb = mach_timebase_info_data_t(); mach_timebase_info(&tb)
        let ns = Double(tb.numer) / Double(max(1, tb.denom))
        var pids = [pid_t](repeating: 0, count: 4096)
        let n = proc_listallpids(&pids, Int32(pids.count * MemoryLayout<pid_t>.size))
        let now = mach_absolute_time(), secs = Double(now - at) * ns / 1e9
        var used: [pid_t: UInt64] = [:], memory: [pid_t: UInt64] = [:]
        for pid in pids.prefix(Int(max(0, n))) where pid > 0 {
            var info = rusage_info_v2()
            let r = withUnsafeMutablePointer(to: &info) {
                $0.withMemoryRebound(to: rusage_info_t?.self, capacity: 1) { proc_pid_rusage(pid, RUSAGE_INFO_V2, $0) }
            }
            if r == 0 { used[pid] = info.ri_user_time + info.ri_system_time; memory[pid] = info.ri_phys_footprint }
        }
        let t = Self.ticks()
        defer { before = used; at = now; if let t { idle = t.idle; total = t.total } }
        guard at > 0, secs > 1, let t, t.total > total else { return nil }
        var by: [String: Double] = [:], mine = 0.0
        for (pid, u) in used {
            let d = Double(u &- min(u, before[pid] ?? u)) * ns / 1e9 / secs * 100
            mine += d
            if d >= 3 { by[Self.name(pid), default: 0] += d }
        }
        let cores = Double(ProcessInfo.processInfo.processorCount)
        let all = (1 - (t.idle - idle) / (t.total - total)) * cores * 100
        let top = by.sorted { $0.value > $1.value }.prefix(7).map { "\($0.key) \(Int($0.value)) %" }.joined(separator: " · ")
        // (y quién ocupa la memoria: cuando no alcanza, la Mac la comprime y la pasa al disco, y todo tarda más, los juegos también)
        // («×N»: suma de N procesos)
        var mb: [String: Int] = [:], count: [String: Int] = [:]
        for (pid, m) in memory where m >= 30 << 20 { let n = Self.name(pid); mb[n, default: 0] += Int(m >> 20); count[n, default: 0] += 1 }
        let most = mb.sorted { $0.value > $1.value }.prefix(8).map { "\($0.key) \($0.value)" + (count[$0.key, default: 1] > 1 ? " ×\(count[$0.key, default: 1])" : "") }.joined(separator: " · ")
        return "[mac] Procesador, \(Int(secs)) s: \(Int(all)) % de \(Int(cores * 100)) · \(top) · macOS y otros \(Int(max(0, all - mine))) %\n"
            + "[mac] Memoria (MB) de \(ProcessInfo.processInfo.physicalMemory >> 20): \(most) · modo de bajo consumo \(ProcessInfo.processInfo.isLowPowerModeEnabled ? "sí" : "no")"
    }
}

// MARK: - Micrófono del visor
/// Lo que manda el micrófono del Quest (PCM de 16 bits, 48 kHz, mono) sale por «VRmin Mic»: se escribe en su salida
/// oculta y los juegos lo escuchan en su entrada (ver mic/README.md). Solo con VR_MIC=quest.
final class MicOut {
    static let shared = MicOut()
    static let enabled = env["VR_MIC"] == "quest"
    private let lock = NSLock()
    private var ring = [Int16](repeating: 0, count: 48000)   // (1 s)
    private var rd = 0, wr = 0, count = 0, primed = false, started = false, failed = false
    private var cuts = 0, droppedMs = 0, lastStat = Date()
    private var q: AudioQueueRef?
    private let aq = DispatchQueue(label: "mic", qos: .userInteractive)
    func push(_ d: Data) {
        guard MicOut.enabled, !failed else { return }
        let n = d.count / 2
        guard n > 0 else { return }
        lock.lock()
        d.withUnsafeBytes { raw in
            let s = raw.bindMemory(to: Int16.self)
            for i in 0..<n { ring[wr] = s[i]; wr = (wr + 1) % ring.count }
        }
        count += n
        if count > 12000 { droppedMs += (count - 3840) / 48; rd = (rd + count - 3840) % ring.count; count = 3840 }   // (si se atrasa más de 250 ms, se pone al día)
        let first = !started
        started = true
        lock.unlock()
        if first { aq.async { self.open() } }
    }
    private func open() {
        var fmt = AudioStreamBasicDescription(mSampleRate: 48000, mFormatID: kAudioFormatLinearPCM,
                                              mFormatFlags: kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked,
                                              mBytesPerPacket: 2, mFramesPerPacket: 1, mBytesPerFrame: 2, mChannelsPerFrame: 1, mBitsPerChannel: 16, mReserved: 0)
        var queue: AudioQueueRef?
        var st = AudioQueueNewOutputWithDispatchQueue(&queue, &fmt, 0, aq) { [weak self] q, b in self?.fill(q, b) }
        guard st == noErr, let queue else { print("[mic] No se pudo abrir la salida del micrófono (\(st))"); failed = true; return }
        var uid = "VRminMic_2_UID" as CFString
        st = AudioQueueSetProperty(queue, kAudioQueueProperty_CurrentDevice, &uid, UInt32(MemoryLayout<CFString>.size))
        if st != noErr {
            print("[mic] No encontré «VRmin Mic» (\(st)): instalalo en VRmin Host › Ajustes › Micrófono")
            AudioQueueDispose(queue, true); failed = true; return
        }
        for _ in 0..<3 {
            var b: AudioQueueBufferRef?
            if AudioQueueAllocateBuffer(queue, 960, &b) == noErr, let b { fill(queue, b) }   // (10 ms cada uno)
        }
        st = AudioQueueStart(queue, nil)
        if st != noErr { print("[mic] No arrancó la salida del micrófono (\(st))"); AudioQueueDispose(queue, true); failed = true; return }
        q = queue
        print("[mic] Micrófono del visor → VRmin Mic")
    }
    private func fill(_ queue: AudioQueueRef, _ b: AudioQueueBufferRef) {
        let frames = Int(b.pointee.mAudioDataBytesCapacity) / 2
        let p = b.pointee.mAudioData.assumingMemoryBound(to: Int16.self)
        lock.lock()
        if !primed && count >= 2880 { primed = true }   // (60 ms de colchón antes de empezar: el Wi-Fi entrega el audio a tirones)
        var k = 0
        if primed {
            while k < frames && count > 0 { p[k] = ring[rd]; rd = (rd + 1) % ring.count; count -= 1; k += 1 }
            if count == 0 { primed = false; cuts += 1 }
        }
        var stat: String?
        if Date().timeIntervalSince(lastStat) >= 5 {
            if cuts > 0 || droppedMs > 0 { stat = "[mic] últimos 5 s: \(cuts) cortes por falta de audio, \(droppedMs) ms descartados por atraso, colchón \(count / 48) ms" }
            cuts = 0; droppedMs = 0; lastStat = Date()
        }
        lock.unlock()
        if let stat { print(stat) }
        while k < frames { p[k] = 0; k += 1 }
        b.pointee.mAudioDataByteSize = UInt32(frames * 2)
        AudioQueueEnqueueBuffer(queue, b, 0, nil)
    }
}

// MARK: - Teclado del visor
/// Escribe en la Mac lo que se toca en el teclado del Quest, y avisa cuándo hay un campo de texto activo
/// (para abrir el teclado solo). Usa el permiso de Accesibilidad (el mismo del mouse).
final class Typing {
    static let shared = Typing()
    private(set) var active = false
    private let q = DispatchQueue(label: "typing", qos: .utility)
    private init() {
        // Cada medio segundo: ¿lo que tiene el foco es un lugar para escribir?
        let t = DispatchSource.makeTimerSource(queue: q)
        t.schedule(deadline: .now() + 1, repeating: 0.5)
        t.setEventHandler { [weak self] in self?.active = Typing.focusedIsText() }
        t.resume()
        timer = t
    }
    private var timer: DispatchSourceTimer?

    private static func focusedIsText() -> Bool {
        guard AXIsProcessTrusted() else { return false }
        let sys = AXUIElementCreateSystemWide()
        AXUIElementSetMessagingTimeout(sys, 0.25)
        var f: CFTypeRef?
        guard AXUIElementCopyAttributeValue(sys, kAXFocusedUIElementAttribute as CFString, &f) == .success, let fv = f,
              CFGetTypeID(fv) == AXUIElementGetTypeID() else { return false }
        let el = fv as! AXUIElement
        AXUIElementSetMessagingTimeout(el, 0.25)
        var r: CFTypeRef?, sr: CFTypeRef?
        AXUIElementCopyAttributeValue(el, kAXRoleAttribute as CFString, &r)
        AXUIElementCopyAttributeValue(el, kAXSubroleAttribute as CFString, &sr)
        let role = r as? String ?? "", sub = sr as? String ?? ""
        if ["AXTextField", "AXTextArea", "AXComboBox", "AXSearchField"].contains(role) || sub == "AXSearchField" || sub == "AXSecureTextField" { return true }
        // Otros elementos que se pueden editar (por ejemplo, editores web)
        var ed: DarwinBoolean = false
        if role == "AXWebArea", AXUIElementIsAttributeSettable(el, kAXValueAttribute as CFString, &ed) == .success, ed.boolValue { return true }
        return false
    }

    private static let codes: [String: CGKeyCode] = [
        "return": 36, "tab": 48, "space": 49, "delete": 51, "escape": 53, "fdelete": 117,
        "left": 123, "right": 124, "down": 125, "up": 126, "home": 115, "end": 119,
        "a": 0, "s": 1, "d": 2, "f": 3, "h": 4, "g": 5, "z": 6, "x": 7, "c": 8, "v": 9, "b": 11, "q": 12, "w": 13,
        "e": 14, "r": 15, "y": 16, "t": 17, "o": 31, "u": 32, "i": 34, "p": 35, "l": 37, "j": 38, "k": 40, "n": 45, "m": 46]

    static func post(text: String?, key: String?, mods: [String]) {
        var flags: CGEventFlags = []
        for m in mods {
            switch m { case "cmd": flags.insert(.maskCommand); case "shift": flags.insert(.maskShift)
            case "alt": flags.insert(.maskAlternate); case "ctrl": flags.insert(.maskControl); default: break }
        }
        let src = CGEventSource(stateID: .hidSystemState)
        if let key, let code = codes[key] {
            let d = CGEvent(keyboardEventSource: src, virtualKey: code, keyDown: true), u = CGEvent(keyboardEventSource: src, virtualKey: code, keyDown: false)
            d?.flags = flags; u?.flags = flags
            d?.post(tap: .cghidEventTap); u?.post(tap: .cghidEventTap)
        } else if let text, !text.isEmpty {
            // Texto: se manda como caracteres (no depende de la distribución del teclado de la Mac)
            for ch in text {
                let utf16 = Array(String(ch).utf16)
                let d = CGEvent(keyboardEventSource: src, virtualKey: 0, keyDown: true), u = CGEvent(keyboardEventSource: src, virtualKey: 0, keyDown: false)
                d?.keyboardSetUnicodeString(stringLength: utf16.count, unicodeString: utf16)
                u?.keyboardSetUnicodeString(stringLength: utf16.count, unicodeString: utf16)
                d?.flags = flags; u?.flags = flags
                d?.post(tap: .cghidEventTap); u?.post(tap: .cghidEventTap)
            }
        }
    }
}

/// La pantalla de SteamVR para cambiar los controles, en el visor. Su servidor la da solo dentro de la Mac (127.0.0.1:27062):
/// cada conexión que abre la página en el visor pasa por la nuestra, cifrada, en mensajes «svr» (id: cuál; text: lo que va,
/// en base64; sin text, se cerró). Del otro lado está SteamVrPage.java.
final class SteamVRPage {
    static let shared = SteamVRPage()
    private let queue = DispatchQueue(label: "steamvr.pagina")
    private var open: [UInt32: NWConnection] = [:]
    func from(_ id: UInt32, _ text: String?) {
        queue.async { [self] in
            guard let text, let data = Data(base64Encoded: text) else { open.removeValue(forKey: id)?.cancel(); return }
            let c = open[id] ?? start(id)
            c.send(content: data, completion: .contentProcessed { _ in })
        }
    }
    private func start(_ id: UInt32) -> NWConnection {
        let c = NWConnection(host: "127.0.0.1", port: 27062, using: .tcp)
        open[id] = c
        c.stateUpdateHandler = { [weak self] s in if case .failed = s { self?.end(id) } else if case .waiting = s { self?.end(id) } }
        c.start(queue: queue)
        receive(id, c)
        return c
    }
    private func receive(_ id: UInt32, _ c: NWConnection) {
        c.receive(minimumIncompleteLength: 1, maximumLength: 48 << 10) { [weak self] data, _, done, error in
            guard let self, self.open[id] === c else { return }
            if let data, !data.isEmpty { self.tell(id, ",\"text\":\"\(data.base64EncodedString())\"") }
            if done || error != nil { self.end(id) } else { self.receive(id, c) }
        }
    }
    private func end(_ id: UInt32) { if let c = open.removeValue(forKey: id) { c.cancel(); tell(id, "") } }
    private func tell(_ id: UInt32, _ rest: String) { var d = Data([3]); d.append(Data("{\"type\":\"svr\",\"id\":\(id)\(rest)}".utf8)); native.send(d) }
}

/// Un pedido para VRmin Host (la app de la Mac escucha en el puerto 9102)
func toHost(_ o: [String: Any]) {
    guard let d = try? JSONSerialization.data(withJSONObject: o) else { return }
    let s = socket(AF_INET, SOCK_DGRAM, 0)
    var a = sockaddr_in()
    a.sin_len = UInt8(MemoryLayout<sockaddr_in>.size); a.sin_family = sa_family_t(AF_INET)
    a.sin_port = UInt16(9102).bigEndian; a.sin_addr.s_addr = inet_addr("127.0.0.1")
    _ = d.withUnsafeBytes { b in withUnsafePointer(to: &a) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { sendto(s, b.baseAddress, d.count, 0, $0, socklen_t(MemoryLayout<sockaddr_in>.size)) } } }
    close(s)
}

struct InMsg: Decodable {
    let type: String; let id: UInt32?; let views: [InView]?; let msg: String?; let xr: [Float]?
    let force: Bool?   // «Abrir igualmente» (ver chatWarning)
    // Ventana 2D del Quest
    let overlay: Bool?
    let mode: String?; let game: String?; let on: Bool?; let u: Float?; let v: Float?; let down: Bool?; let scroll: Float?
    let w: Int?; let h: Int?
    let eye: Int?; let fps: Int?; let mbps: Int?; let maxw: Int?; let audioMac: Bool?; let audio: String?
    let fov: String?   // foveated encoding: "nivel,centro,cx izq,cx der,cy"
    let codec: String?   // "hevc" o "h264"
    // Ajustes avanzados de los juegos
    let scope: String?; let scale: Double?; let auto: Bool?; let fovk: Double?; let index: Bool?; let vive: Bool?; let reset: Bool?
    // Teclado del visor: texto a escribir, o una tecla especial («return», «delete»…) con modificadores («cmd», «shift»…)
    let text: String?; let k: String?; let mods: [String]?
    /// Cambiar de monitor: a qué pantalla (id con el bit de pantalla, o sin él)
    let to: UInt32?
    /// VRmin OS: forma de la pantalla principal ultrawide (ancho / alto; 0 = normal)
    let aspect: Double?
    /// VRmin OS: el mouse vuelve del visor a la Mac (en u, v de la pantalla)
    let back: Bool?; let mon: Bool?; let win: UInt32?
    struct TornIn: Decodable { let id: UInt32; let s: String; let a0: Double; let a1: Double; let d: Bool }
    let torn: [TornIn]?
    /// VRmin OS: las notas (una nota de la Mac y la del visor)
    let nid: String?; let lid: String?; let noteBase: Int64?; let noteToken: String?
    /// VRmin OS: el mouse puede pasar directo entre la pantalla de la Mac y el monitor virtual (no hay nada en el medio)
    let direct: Bool?
    /// VRmin OS: dónde está el monitor virtual en el visor, al lado de la principal («l», «r», «u», «d»; y corrido)
    let side: String?; let off: Double?
    /// VRmin OS: las pantallas que no estás mirando (0: la principal)
    let unseen: [UInt32]?
    let shape: Int?   // (VRmin OS: la forma del monitor virtual: 0 normal, 1 ancha, 2 ultra ancha)
    /// VRmin OS: la app Fotos del visor (qué pide, qué fotos, desde dónde, y una foto del Quest en base64 para su 3D)
    let op: String?; let pid: String?; let ids: [String]?; let offset: Int?; let count: Int?; let data: String?
    /// VRmin OS: la app Archivos: la clave de un archivo que el visor va a subir, y su nombre
    let tok: String?; let fname: String?
    /// Mensaje armado acá mismo (por ejemplo, apagar el escritorio al conectar la ventana del Quest)
    static func desk(_ on: Bool) -> InMsg {
        try! JSONDecoder().decode(InMsg.self, from: Data("{\"type\":\"desk\",\"on\":\(on)}".utf8))
    }
}

// MARK: - Arranque
let shared = Shared()
let link = Link()
guard let encoder = Encoder(link: link, shared: shared),
      let renderer = Renderer(encoder: encoder, shared: shared) else { exit(1) }
renderer.lobby = Lobby(device: renderer.device, shared: shared)

let game = GameLink(encoder: encoder, shared: shared)
game.start(port: GAME_PORT)

// Sonido: por defecto va solo al Quest. VR_AUDIO=0 lo apaga; VR_AUDIO_MAC=1 lo deja sonar también en la Mac.
var audioTap: AnyObject? = nil
do {
    if #available(macOS 14.2, *) {
        let a = AudioTap(link: link, muteMac: env["VR_AUDIO_MAC"] != "1")
        a.gameEnabled = env["VR_AUDIO"] != "0"
        a.start()
        audioTap = a
        print("Sonido: esperando a que un juego de Wine haga ruido para mandarlo al Quest")
    } else {
        print("Sonido al Quest: necesita macOS 14.2 o más nuevo")
    }
}

// Mensajes del visor (de la página web o de la app nativa)
let renderQueue = DispatchQueue(label: "render", qos: .userInteractive)
let questDecoder = JSONDecoder()
let questLock = NSLock()
/// fromWeb: llegó por server.py (la página web del navegador del Quest, sin emparejar): de ahí solo se aceptan poses y
/// pedidos de cuadro completo (lo único que server.py manda)
func handleQuestMessage(_ line: Data, fromWeb: Bool = false) {
    if line.first == 0x0B { if !fromWeb { MicOut.shared.push(line.dropFirst()) }; return }   // micrófono del visor (PCM)
    questLock.lock(); defer { questLock.unlock() }
    guard let m = try? questDecoder.decode(InMsg.self, from: line) else { return }
    if fromWeb && m.type != "pose" && m.type != "key" { return }
    if m.type == "key" {
        shared.requestKey()
    } else if m.type == "deskkey" {
        renderer.lobby?.requestDeskKey()
    } else if m.type == "log", let t = m.msg {
        print("[visor] " + t)
    } else if m.type == "framegen" {
        game.halfRate = m.on ?? false
    } else if m.type == "hello" {
        let is2D = m.mode == "2d", isRoom = m.mode == "vr2"
        renderQueue.async {
            renderer.lobby?.mode2D = is2D
            renderer.lobby?.uiInHeadset = isRoom
            if is2D || isRoom { renderer.lobby?.handle2D(InMsg.desk(false)) }   // el escritorio arranca oculto
        }
        print(is2D ? "[quest] Ventana del Quest (2D): lista de juegos y escritorio" : isRoom ? "[quest] Sala VR con menú y ventanas" : "[quest] Modo VR")
        game.sendSteamVR()
    } else if m.type == "rejoin" {
        // «Volver al juego»: el runtime del juego rearma su conexión de imágenes y se pide un cuadro completo
        game.sendLine(Data("{\"resetimg\":1}".utf8))
        shared.requestKey()
        print("[quest] Volver al juego: rearmando la imagen del juego")
    } else if m.type == "vigia" {
        if let on = m.on { Vigia.shared.set(on); if on { shared.requestKey() } }
        if let t = m.msg { Vigia.shared.say(t) }
    } else if m.type == "liveVR", let key = m.msg, let on = m.on,
              ["gameSgsr","displayLock","mixedHands","gameCompanion"].contains(key) {
        toHost(["qvb":"liveVR", "key":key, "on":on])
    } else if m.type == "svr", !fromWeb, let c = m.id {   // la pantalla de controles de SteamVR, en el menú del juego
        SteamVRPage.shared.from(c, m.text)
    } else if m.type == "gamecfg" {   // Ajustes › Avanzado (desde el Quest)
        GameProfiles.shared.apply(scope: m.scope ?? "all", scale: m.scale, auto: m.auto, fovk: m.fovk, index: m.index, vive: m.vive, reset: m.reset ?? false,
                                  eye: m.eye, fps: m.fps, mbps: m.mbps, fov: m.fov)
        // Calidad propia del juego abierto (desde su menú): VRmin Host reinicia con esa, sin volver a abrir el juego
        let cur = GameProfiles.shared.current
        if m.scope == "game" && !cur.isEmpty && (m.eye != nil || m.fps != nil || m.mbps != nil || m.fov != nil || m.reset == true) {
            let q = GameProfiles.shared.quality(for: cur)
            if q.differs { toHost(["qvb": "playgame", "name": cur, "eye": q.eye, "fps": q.fps, "mbps": q.mbps, "fov": q.fov]) }
        }
    } else if m.type == "record" {   // ajustes rápidos del visor: VRmin Host empieza o termina la grabación
        print("[grabar] \(m.on == true ? "empezar" : "parar")")
    } else if m.type == "photos" {   // VRmin OS: la app Fotos del visor
        MacPhotos.shared.handle(m)
    } else if m.type == "notes" {   // VRmin OS: las notas de la Mac en el visor
        MacNotes.shared.handle(m)
    } else if m.type == "files" {   // VRmin OS: la app Archivos: el visor va a subir un archivo
        if m.op == "put", let t = m.tok, let n = m.fname { FileShare.shared.expect(tok: t, name: n) }
    } else if m.type == "music" {   // VRmin OS: la música de la Mac (la app Música del visor)
        MacMusic.shared.handle(m)
    } else if !fromWeb, m.type == "openNotif", let token = m.text {
        DispatchQueue.main.async { NotifWatch.shared.open(token) }
    } else if m.type == "clip", let t = m.text {   // VRmin OS: lo que copiaste en el visor
        ClipSync.shared.fromQuest(t)
    } else if m.type == "kb" {
        Typing.post(text: m.text, key: m.k, mods: m.mods ?? [])
    } else if m.type == "winkey", let id = m.id {
        renderQueue.async { renderer.lobby?.requestWinKey(id) }
    } else if ["launch", "report", "quitgame", "desk", "mouse", "win", "overlayList", "winpause", "wmouse", "wsize", "monitor", "depth3d", "macvolume", "deskfx", "deskcfg", "winfps", "settings", "deskdisp", "dispswap", "ultrawide", "vmouse", "monpos", "tornpos", "unseen", "bye"].contains(m.type) {
        renderQueue.async { renderer.lobby?.handle2D(m) }
    } else if m.type == "pose", let id = m.id, let vs = m.views {
        if Vigia.shared.on { Vigia.shared.lastPoseAt = Date() }
        if renderer.lobby?.mode2D == true { renderQueue.async { renderer.lobby?.mode2D = false } }
        game.sendLine(line)
        if let x = m.xr { shared.setXR(x) }
        let eyes = vs.compactMap { v -> EyeView? in
            guard let p = mat4(v.P), let w = mat4(v.V) else { return nil }
            return EyeView(proj: p, view: w)
        }
        if eyes.count >= 2 { shared.setPose(Pose(id: id, eyes: eyes)) }
    }
}

let native = NativeLink(shared: shared)
let alvr = env["VR_ALVR_IP"].flatMap { ip -> LabALVR? in
    guard !ip.isEmpty else {return nil}
    return LabALVR(ip) { handleQuestMessage($0,fromWeb:true) }
}
Link.mirror = { native.send($0); alvr?.send($0) }
HeadCam.shared.send = { var d = Data([3]); d.append(Data($0.utf8)); native.send(d) }
renderer.lobby?.isNative = { native.isConnected }
renderer.lobby?.networkStats = { native.networkStats() }
renderer.lobby?.sendNative = { native.send($0) }
game.sendNative = { native.send($0) }
native.onConnect = { alvr?.suspend(); Unseen.shared.set([]); renderQueue.async { renderer.lobby?.mode2D = false; renderer.lobby?.uiInHeadset = false; renderer.lobby?.stopWindows() }; renderer.lobby?.requestResend() }
renderer.lobby?.queue = renderQueue
if #available(macOS 14.2, *), let a = audioTap as? AudioTap {
    a.gameActive = { shared.gameActive }
    a.deskActive = { native.isConnected && (renderer.lobby?.mode2D == true || renderer.lobby?.uiInHeadset == true) }
}
native.onDisconnect = { renderQueue.async { renderer.lobby?.stopWindows(); renderer.lobby?.stopMonitor(); renderer.lobby?.deskOff() } }
native.onDeskDrop = { p in
    // Se descartó un cuadro del escritorio o de una ventana: pedir uno completo de ese mismo video
    if p.first == 8, p.count >= 5 {
        let i = p.startIndex
        let id = UInt32(p[i + 1]) << 24 | UInt32(p[i + 2]) << 16 | UInt32(p[i + 3]) << 8 | UInt32(p[i + 4])
        renderQueue.async { renderer.lobby?.requestWinKey(id) }
    } else { renderer.lobby?.requestDeskKey() }
}
native.start(handler: { handleQuestMessage($0) })
alvr?.start()

// Micrófono del visor: el Quest graba solo mientras hay un juego abierto (y se le vuelve a avisar si se reconecta)
let micQueue = DispatchQueue(label: "mic.estado")
var micSent: Bool? = nil
native.onConnect = { [prev = native.onConnect] in prev?(); micQueue.async { micSent = nil } }
let micTimer = DispatchSource.makeTimerSource(queue: micQueue)
micTimer.schedule(deadline: .now() + 1, repeating: 1)
micTimer.setEventHandler {
    guard MicOut.enabled else { return }
    let want = native.isConnected && shared.gameActive
    if micSent != want, native.isConnected {
        var d = Data([3]); d.append(Data("{\"type\":\"mic\",\"on\":\(want)}".utf8)); native.send(d)
        micSent = want
        print(want ? "[mic] Pidiendo el micrófono del visor (hay un juego abierto)" : "[mic] Micrófono del visor apagado")
    }
    if !native.isConnected { micSent = nil }
}
micTimer.resume()

// SteamVR abierto solo (abrir_steamvr.sh: sin el vigía de un juego, .vigia_steamvr) y sin el Quest conectado: a los
// 5 minutos se cierra, para que no siga dibujando a 90 cuadros por segundo para nadie. VRMIN_STEAMVR_IDLE: los segundos
let steamVRIdleLimit = Double(env["VRMIN_STEAMVR_IDLE"] ?? "") ?? 300
var steamVRIdleSince: Date?
let steamVRIdleTimer = DispatchSource.makeTimerSource(queue: DispatchQueue(label: "steamvr.solo", qos: .utility))
steamVRIdleTimer.schedule(deadline: .now() + 15, repeating: 15)
steamVRIdleTimer.setEventHandler {
    let data = env["QVB_DATA"] ?? ""
    let p = Process()
    p.executableURL = URL(fileURLWithPath: "/usr/bin/pgrep"); p.arguments = ["-f", "vrserver\\.exe"]
    p.standardOutput = FileHandle.nullDevice; p.standardError = FileHandle.nullDevice
    var open = false
    if (try? p.run()) != nil { p.waitUntilExit(); open = p.terminationStatus == 0 }
    let solo = open && !data.isEmpty && !FileManager.default.fileExists(atPath: data + "/prefijo/drive_c/questvrbridge/.vigia_steamvr")
    if !solo || native.isConnected || alvr?.active == true { steamVRIdleSince = nil; return }
    if steamVRIdleSince == nil {
        steamVRIdleSince = Date()
        print("[steamvr] SteamVR abierto sin el Quest: se cierra en \(Int(steamVRIdleLimit / 60)) minutos si no se conecta")
    }
    if let s = steamVRIdleSince, Date().timeIntervalSince(s) >= steamVRIdleLimit {
        steamVRIdleSince = nil
        print("[steamvr] Sin el Quest conectado: cerrando SteamVR")
        let c = Process()
        c.executableURL = URL(fileURLWithPath: "/bin/bash")
        c.arguments = [URL(fileURLWithPath: CommandLine.arguments[0]).deletingLastPathComponent().appendingPathComponent("abrir_steamvr.sh").path, "--cerrar"]
        if (try? c.run()) != nil { c.waitUntilExit() }
    }
}
steamVRIdleTimer.resume()

let t0 = DispatchTime.now().uptimeNanoseconds
let timer = DispatchSource.makeTimerSource(flags: .strict, queue: renderQueue)
timer.schedule(deadline: .now(), repeating: .nanoseconds(1_000_000_000 / FPS), leeway: .microseconds(500))
timer.setEventHandler {
    guard link.isConnected || native.isConnected else { return }
    // Ventana 2D del Quest: no hay visor que dibujar, solo la lista y el escritorio
    if native.isConnected, let l = renderer.lobby, l.mode2D || l.uiInHeadset {
        l.tick2D(gameActive: shared.gameActive)
        // Ventana 2D, o sala VR (la habitación la dibuja el Quest): no hace falta dibujar ni mandar video de la sala
        if l.mode2D || l.uiInHeadset { if shared.gameActive { l.setHidden() }; return }
    }
    if shared.gameActive { renderer.lobby?.setHidden(); return }
    guard let p = shared.pose, p.eyes.count >= 2 else { return }
    let t = Float(Double(DispatchTime.now().uptimeNanoseconds - t0) / 1e9)
    renderer.render(pose: p, t: t)
}
timer.resume()

// VRmin es de tiempo real: que macOS no agrupe sus temporizadores ni lo trate como trabajo de fondo
let tiempoReal = ProcessInfo.processInfo.beginActivity(options: [.userInitiated, .latencyCritical, .idleSystemSleepDisabled],
                                                       reason: "VRmin: video en vivo para el visor")
Thread.detachNewThread {
    Thread.current.qualityOfService = .userInteractive
    var warned = false
    while true {
        if link.open(port: SERVER_PORT) {
            print("Renderizador conectado al servidor. Esperando poses del Quest…")
            warned = false
            shared.requestKey()
            link.readLines { line in handleQuestMessage(line, fromWeb: true) }
            print("Se cortó la conexión con el servidor; reintentando…")
        } else if !warned {
            print("Esperando a que arranque server.py…")
            warned = true
        }
        sleep(1)
    }
}

// Hilo principal: una app sin ícono en el Dock (para poder mostrar la ventana del Modo Centinela)
Vigia.shared.onExit = { shared.requestKey() }
Vigia.shared.listGames = { (renderer.lobby?.gameList() ?? []).filter { $0.vr } }   // (el Modo Centinela es solo para VR)
Vigia.shared.launchGame = { renderer.lobby?.handle2D($0) }
let nsApp = NSApplication.shared
nsApp.setActivationPolicy(.accessory)
nsApp.run()
