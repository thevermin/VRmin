// VRmin Host · App de Mac (versión 0.3)
// La parte de la Mac de VRmin: comparte la pantalla, las ventanas y los juegos VR de Steam con el Quest.
// Todo lo necesario viaja dentro de la app (scripts, servidor, renderizador, runtime OpenXR).
// Lo que se descarga o se crea (motor Wine, Windows con Steam, registros) va a la carpeta de datos:
//   ~/Library/Application Support/QuestVRBridge   (o la carpeta del prototipo si ya existe)
//
// Compilar: bash crear_app.sh

import SwiftUI
import AppKit
import ServiceManagement
import CoreAudio
import CoreWLAN
import ApplicationServices
import UniformTypeIdentifiers

// MARK: - Juegos
struct SteamGame: Identifiable, Hashable {
    let id: String          // appid de Steam
    let name: String
    let installdir: String
    let inLibrary: Bool     // está en el Steam de QuestVRBridge
    let inGameHub: Bool     // está descargado en GameHub o en CrossOver (ver origen)
    var lastPlayed: Int = 0 // la última vez que se jugó (segundos desde 1970; 0: nunca)
    var exe: String? = nil  // juego de fuera de Steam: su .exe en la Mac (agregado en la Biblioteca)
    var origen: URL? = nil  // de dónde se puede traer: la carpeta «steamapps» de GameHub o de una botella de CrossOver
    var origenNombre: String { origen?.path.contains("/CrossOver/Bottles/") == true ? "CrossOver" : "GameHub" }
    var library: URL? = nil // su biblioteca de Steam (la carpeta «steamapps»), si no es la de VRmin
}

/// Un juego que se va a instalar: VRmin Host pregunta dónde (InstallWhereSheet)
struct InstallAsk: Identifiable { let id: String; let name: String }

// MARK: - Runtime de VR de cada juego (lo decide recursos/vrjuegos.py; acá solo se muestra y se elige)
struct VRDeteccion: Decodable, Equatable {
    let apis: [String]; let motor: String; let graficos: [String]; let exe: String
    let recomendado: String; let sugerencias: [String]
}
struct VRPerfil: Decodable, Equatable {
    let pedido: String; let runtime: String; let avisos: [String]; let args: [String]
    let argsIncluidos: [String]?; let argsUsuario: [String]?
    let lanzar: String; let exe: String; let diagnostico: Bool; let estado: String; let nota: String
}
struct VRJuego: Decodable, Equatable {
    let id: String; let nombre: String; let deteccion: VRDeteccion; let perfil: VRPerfil; let runtimeNombre: String
    let vr: Bool?   // false: juego plano (según la tienda de Steam)
}
struct VRLista: Decodable { let juegos: [VRJuego]; let steamvr: Bool; let driverSteamvr: Bool; let opencomposite: Bool }

/// Las opciones de runtime, con su explicación corta
let RUNTIME_OPCIONES: [(id: String, nombre: String)] = [
    ("auto", "Automático"),
    ("openxr", "OpenXR (directo a VRmin)"),
    ("openvr", "OpenVR vía OpenComposite · más liviano"),
    ("steamvr", "SteamVR real · más estable (beta)"),
    ("oculus", "Oculus (ReVive) · próximamente"),
    ("plano", "Sin VR (pantalla plana)"),
]
let ESTADOS_JUEGO = ["sin probar", "funciona", "con problemas", "no funciona"]

/// Ajustes de calidad predeterminados de los juegos VR (píxeles por ojo, cuadros por segundo, Mbps). Los mismos en el Quest.
struct QualityPreset { let id: String; let name: String; let forMac: String; let eye: Int; let fps: Int; let mbps: Int; let level: Int }
let QUALITY_PRESETS: [QualityPreset] = [
    QualityPreset(id: "bajo", name: "Bajo", forMac: "MacBook Air con M1, o si el Wi-Fi es lento", eye: 1024, fps: 72, mbps: 40, level: 1),
    QualityPreset(id: "medio", name: "Medio", forMac: "MacBook Air, Mac mini e iMac (M1 a M4)", eye: 1280, fps: 90, mbps: 70, level: 2),
    QualityPreset(id: "alto", name: "Alto", forMac: "MacBook Pro y Mac mini con chip Pro", eye: 1536, fps: 90, mbps: 100, level: 3),
    QualityPreset(id: "ultra", name: "Ultra", forMac: "Chip Max o Ultra (MacBook Pro, Mac Studio)", eye: 2048, fps: 90, mbps: 150, level: 4),
]
/// El ajuste pensado para este chip
func qualityRecommended(_ chip: String) -> String {
    chip.contains("Max") || chip.contains("Ultra") ? "ultra" : chip.contains("Pro") ? "alto" : "medio"
}
/// Cosas de Steam que no son juegos
let NOT_GAMES: Set<String> = ["228980", "250820", "1070560", "1391110", "1628350"]

func parseACF(_ url: URL) -> [String: String] {
    guard let s = try? String(contentsOf: url, encoding: .utf8),
          let re = try? NSRegularExpression(pattern: "^\\s*\"(\\w+)\"\\s+\"([^\"]*)\"", options: [.anchorsMatchLines])
    else { return [:] }
    var d: [String: String] = [:]
    for m in re.matches(in: s, range: NSRange(s.startIndex..., in: s)) {
        guard let k = Range(m.range(at: 1), in: s), let v = Range(m.range(at: 2), in: s) else { continue }
        let key = String(s[k])
        if d[key] == nil { d[key] = String(s[v]) }   // la primera aparición es la del juego
    }
    return d
}

/// Las bibliotecas de Steam (cada una, su carpeta «steamapps»): la de VRmin primero y las que se sumaron al instalar
/// (steamapps/libraryfolders.vdf, con rutas de Windows: cada letra es lo que dice dosdevices; Z: es toda la Mac).
/// Solo las que existen (un disco externo desconectado no aparece). Igual que bibliotecas() en vrjuegos.py.
func steamLibraries(prefix: URL) -> [URL] {
    let main = prefix.appendingPathComponent("drive_c/Program Files (x86)/Steam/steamapps")
    var out = [main]
    guard let s = try? String(contentsOf: main.appendingPathComponent("libraryfolders.vdf"), encoding: .utf8),
          let re = try? NSRegularExpression(pattern: #""path"\s+"([^"]+)""#) else { return out }
    let fm = FileManager.default
    for m in re.matches(in: s, range: NSRange(s.startIndex..., in: s)) {
        guard let r = Range(m.range(at: 1), in: s) else { continue }
        let win = s[r].replacingOccurrences(of: "\\\\", with: "\\")
        guard win.count >= 2, Array(win)[1] == ":" else { continue }
        let root = prefix.appendingPathComponent("dosdevices/\(win.prefix(1).lowercased()):").resolvingSymlinksInPath()
        let sa = win.dropFirst(2).split(separator: "\\").reduce(root) { $0.appendingPathComponent(String($1)) }
            .appendingPathComponent("steamapps")
        if fm.fileExists(atPath: sa.path),
           !out.contains(where: { $0.resolvingSymlinksInPath().path.lowercased() == sa.resolvingSymlinksInPath().path.lowercased() }) {
            out.append(sa)
        }
    }
    return out
}

func scanLibrary(_ steamapps: URL) -> [String: (name: String, dir: String, last: Int)] {
    var out: [String: (name: String, dir: String, last: Int)] = [:]
    let fm = FileManager.default
    guard let files = try? fm.contentsOfDirectory(atPath: steamapps.path) else { return out }
    for f in files where f.hasPrefix("appmanifest_") && f.hasSuffix(".acf") {
        let d = parseACF(steamapps.appendingPathComponent(f))
        // (LastOwner 0: Steam lo bajó solo como parte de otro juego, por ejemplo Lost Coast con Half-Life 2, y no
        //  aparece en su biblioteca)
        guard let id = d["appid"], let dir = d["installdir"], !NOT_GAMES.contains(id), d["LastOwner"] != "0" else { continue }
        if fm.fileExists(atPath: steamapps.appendingPathComponent("common/\(dir)").path) {
            out[id] = (d["name"] ?? dir, dir, Int(d["LastPlayed"] ?? "") ?? 0)
        }
    }
    return out
}

// MARK: - Arreglos de compatibilidad (en la copia local del jugador, con respaldo)
/// Algunos juegos de SteamVR traen controles con salidas de vibración "none" (un error del juego que
/// SteamVR ignora pero OpenComposite no). Se quitan esas entradas; el original queda como .qvb-original.
func fixSteamVRBindings(gameDir: URL) -> [String] {
    let fm = FileManager.default
    var fixed: [String] = []
    guard let en = fm.enumerator(at: gameDir, includingPropertiesForKeys: [.fileSizeKey]) else { return fixed }
    for case let url as URL in en {
        guard url.pathExtension.lowercased() == "json" else { continue }
        let size = (try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? 0
        guard size > 0, size < 2_000_000, let data = try? Data(contentsOf: url),
              let text = String(data: data, encoding: .utf8), text.contains("\"haptics\""), text.lowercased().contains("\"none\""),
              let root = try? JSONSerialization.jsonObject(with: data) else { continue }
        var changed = false
        func clean(_ v: Any) -> Any {
            if var d = v as? [String: Any] {
                for (k, val) in d {
                    if ["haptics", "poses", "skeleton"].contains(k.lowercased()), let arr = val as? [Any] {
                        let kept = arr.filter { item in
                            guard let e = item as? [String: Any], let out = e["output"] as? String else { return true }
                            return out.lowercased() != "none"
                        }
                        if kept.count != arr.count { changed = true }
                        d[k] = kept.map(clean)
                    } else {
                        d[k] = clean(val)
                    }
                }
                return d
            }
            if let a = v as? [Any] { return a.map(clean) }
            return v
        }
        let out = clean(root)
        guard changed, let newData = try? JSONSerialization.data(withJSONObject: out, options: [.prettyPrinted]) else { continue }
        let backup = url.appendingPathExtension("qvb-original")
        if !fm.fileExists(atPath: backup.path) { try? fm.copyItem(at: url, to: backup) }
        if (try? newData.write(to: url)) != nil {
            fixed.append(url.path.replacingOccurrences(of: gameDir.path + "/", with: ""))
        }
    }
    return fixed
}

// La ruta lógica de Wine y QVB_DATA no cambia, incluso en instalaciones del prototipo.
enum HostStorage {
    enum Mode { case copy, fresh, reuse }
    static let fm = FileManager.default
    static func invalid() -> NSError {
        NSError(domain: "VRmin.Storage", code: 1, userInfo: [NSLocalizedDescriptionKey:
            L("Elegí una carpeta vacía o de VRmin, fuera de la app y de los datos actuales. El disco debe admitir escritura y enlaces simbólicos.")])
    }

    static func linked(_ url: URL) -> Bool {
        (try? fm.destinationOfSymbolicLink(atPath: url.path)) != nil
    }

    static func check(_ folder: URL, anchor: URL) throws -> Bool {
        let target = folder.resolvingSymlinksInPath().standardizedFileURL
        let source = anchor.resolvingSymlinksInPath().standardizedFileURL
        let app = Bundle.main.bundleURL.resolvingSymlinksInPath()
        func inside(_ a: URL, _ b: URL) -> Bool {
            let path = a.path.lowercased() + "/"
            return path.hasPrefix(b.path.lowercased() + "/")
        }
        guard !inside(target, source), !inside(source, target), !inside(target, app),
              !inside(app, target), !inside(anchor, target), !linked(folder),
              fm.isWritableFile(atPath: target.path) else { throw invalid() }
        let items = try fm.contentsOfDirectory(atPath: target.path).filter { $0 != ".DS_Store" }
        let existing = !items.isEmpty
        if existing {
            guard CarpetaDatos.esAlmacen(target) else { throw invalid() }
        }
        let test = target.appendingPathComponent(".vrmin-test-" + UUID().uuidString)
        try fm.createSymbolicLink(atPath: test.path, withDestinationPath: "test")
        guard unlink(test.path) == 0 else { throw invalid() }
        return existing
    }

    // Publicar solo una copia completa. RENAME_SWAP mantiene accesible el origen
    // incluso si el cambio falla o el proceso se interrumpe durante la copia.
    static func allocated(_ root: URL) throws -> Int64 {
        let keys: [URLResourceKey] = [.isRegularFileKey,.isSymbolicLinkKey,.totalFileAllocatedSizeKey,.fileAllocatedSizeKey]
        var failure: Error?
        guard let files=fm.enumerator(at: root, includingPropertiesForKeys: keys, options: [],
            errorHandler: { _,error in failure=error; return false }) else { throw invalid() }
        var bytes:Int64=0
        for case let url as URL in files {
            let v=try url.resourceValues(forKeys:Set(keys))
            if v.isSymbolicLink == true { files.skipDescendants(); continue }
            if v.isRegularFile == true { bytes += Int64(v.totalFileAllocatedSize ?? v.fileAllocatedSize ?? 0) }
        }
        if let failure { throw failure }
        return bytes
    }
    static func available(_ url:URL) -> Int64? {
        (try? fm.attributesOfFileSystem(forPath:url.path)[.systemFreeSize] as? NSNumber)?.int64Value
    }
    static func change(anchor: URL, folder: URL?, mode: Mode) throws -> URL {
        let source = anchor.resolvingSymlinksInPath()
        let wasLink = linked(anchor)
        let parent = anchor.deletingLastPathComponent()
        let backup = parent.appendingPathComponent("VRmin-backup-" + UUID().uuidString)
        guard fm.isReadableFile(atPath: source.path) else { throw invalid() }
        func populate(_ to: URL) throws {
            if mode == .copy {
                if let free=available(to.deletingLastPathComponent()), try allocated(source)>free {
                    throw CocoaError(.fileWriteOutOfSpace)
                }
                try fm.createDirectory(at: to, withIntermediateDirectories: false)
                try CarpetaDatos.copiarYVerificar(origen: source, destino: to)
            } else {
                try fm.createDirectory(at: to, withIntermediateDirectories: false)
            }
            let marker = to.appendingPathComponent(".vrmin-data")
            if !fm.fileExists(atPath: marker.path) { try Data().write(to: marker, options: .withoutOverwriting) }
        }
        if let folder {
            let existing = try check(folder, anchor: anchor)
            guard existing == (mode == .reuse) else { throw invalid() }
            var dest = folder.resolvingSymlinksInPath()
            if !existing {
                let stage = dest.appendingPathComponent(".vrmin-copy-" + UUID().uuidString)
                dest = dest.appendingPathComponent("QuestVRBridge")
                do {
                    try populate(stage)
                    try fm.moveItem(at: stage, to: dest)
                } catch {
                    // Solo el directorio temporal propio. Nunca borrar el destino elegido.
                    try? fm.removeItem(at: stage)
                    throw error
                }
            }
            try fm.createSymbolicLink(at: backup, withDestinationURL: dest)
        } else {
            guard wasLink, mode != .reuse else { throw invalid() }
            do { try populate(backup) }
            catch {
                try? fm.removeItem(at: backup)
                throw error
            }
        }
        guard renameatx_np(AT_FDCWD, anchor.path, AT_FDCWD, backup.path, UInt32(RENAME_SWAP)) == 0 else {
            let error = NSError(domain: NSPOSIXErrorDomain, code: Int(errno))
            if folder != nil { _ = unlink(backup.path) }
            throw error
        }
        if wasLink { _ = unlink(backup.path) } // solo el enlace anterior
        return wasLink ? source : backup
    }
}

// MARK: - Modelo
final class AppModel: ObservableObject {
    let res: URL        // archivos de la app (dentro del .app)
    let data: URL       // datos del usuario

    @Published var log: [String] = []
    @Published var serverRunning = false
    @Published var questURL: String?
    @Published var questConnected = false
    @Published var pairCode: String?          // código para emparejar un Quest nuevo (se muestra grande)
    @Published var pairDevice = ""
    @Published var statsLine = ""
    @Published var desktopAudioSignal=false
    @Published var headsetMicStreaming=false
    @Published var desktopVideoStarted=false
    @Published var audioOK = false
    @Published var busyTask: String?
    /// Cuántas tareas terminaron con error (el registro se abre solo, para que se vea el motivo)
    @Published var taskFailures = 0
    @Published var steamRunning = false
    @Published var openGames = Set<String>() {   // carpetas (en minúsculas) de los juegos abiertos ahora
        didSet {
            for dir in openGames.subtracting(oldValue) { gameOpenedAt[dir] = Date() }
            for dir in oldValue.subtracting(openGames) {
                if let g = games.first(where: { $0.installdir.lowercased() == dir }), vr[g.id]?.perfil.estado == "sin probar" { askWorked = g }
                // (cerrado al minuto de abrirse: puede haberse cerrado solo)
                if let t = gameOpenedAt.removeValue(forKey: dir), Date().timeIntervalSince(t) < 60 {
                    let name = games.first(where: { $0.installdir.lowercased() == dir })?.name ?? dir
                    crashNote = L("%@ se cerró al poco tiempo de abrir. Si se cerró solo, armá un reporte así lo revisamos.", name)
                }
            }
        }
    }
    private(set) var gameOpenedAt: [String: Date] = [:]
    /// Algo se cerró de golpe (el servidor, o un juego al poco tiempo de abrir): ofrece armar el reporte
    @Published var crashNote: String? = nil
    private var stopRequested = false
    /// Modo Centinela: herramientas de Android (adb) para que el visor apoyado no apague la pantalla
    @Published var adbInstalled = false
    @Published var vigiaActive = false   // el Modo Centinela está andando (lo dice el renderizador)
    @Published var adbState = ""   // "device" (listo), "unauthorized" (aceptar en el visor), "" (sin Quest por cable)
    var adbPath: URL { data.appendingPathComponent("herramientas/platform-tools/adb") }
    private var adbChecking = false
    private func checkAdb() {
        put(\.adbInstalled, FileManager.default.isExecutableFile(atPath: adbPath.path))
        guard adbInstalled, !adbChecking else { if !adbInstalled { put(\.adbState, "") }; return }
        adbChecking = true
        let adb = adbPath
        let needVer = questAppVersion == nil
        DispatchQueue.global(qos: .utility).async { [weak self] in
            let p = Process(); let pipe = Pipe()
            p.executableURL = adb; p.arguments = ["devices"]
            p.standardOutput = pipe; p.standardError = FileHandle.nullDevice
            var st = ""
            if (try? p.run()) != nil {
                let out = String(decoding: pipe.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
                p.waitUntilExit()
                for line in out.split(separator: "\n").dropFirst() {
                    let f = line.split(whereSeparator: { $0 == "\t" || $0 == " " })
                    if f.count >= 2 { st = String(f[1]); if st == "device" { break } }
                }
            }
            // Versión de VRmin instalada en el visor (para avisar si hay una nueva)
            var ver: String?
            if st == "device" && needVer {
                let q = Process(); let qp = Pipe()
                q.executableURL = adb; q.arguments = ["shell", "dumpsys", "package", "com.vrmin.app"]
                q.standardOutput = qp; q.standardError = FileHandle.nullDevice
                if (try? q.run()) != nil {
                    let o = String(decoding: qp.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
                    q.waitUntilExit()
                    if let r = o.range(of: "versionName=[^\\s]+", options: .regularExpression) { ver = String(o[r].dropFirst(12)) }
                    else if q.terminationStatus == 0 { ver = "" }   // no está instalada
                }
            }
            DispatchQueue.main.async {
                guard let self else { return }
                self.adbChecking = false
                if self.adbState != st { self.adbState = st }
                if st != "device" { if self.questAppVersion != nil { self.questAppVersion = nil } }
                else if let ver { self.questAppVersion = ver }
            }
        }
    }

    // MARK: Actualizaciones (las versiones publicadas en GitHub: estables y, si se eligió, beta)
    struct Nueva: Equatable { let version: String; let url: URL }
    @Published var newHost: Nueva?              // otra VRmin Host para instalar (más nueva, o la estable si esta es beta)
    @Published var hostBack = false             // newHost es volver a la estable (esta es una beta)
    @Published var latestApk: Nueva?            // la app del Quest del canal elegido
    @Published var betaApks: Set<String> = []   // versiones de la app del Quest que salieron solo como beta
    @Published var questAppVersion: String?     // la del visor (por cable): nil = no se sabe, "" = no está instalada
    /// Recibir también las versiones beta (pre-release en GitHub); apagado = solo las estables
    @Published var beta: Bool = UserDefaults.standard.bool(forKey: "beta") {
        didSet { UserDefaults.standard.set(beta, forKey: "beta"); checkUpdates() } }
    /// "0.40" es más nueva que "0.39" (se compara por partes, como números)
    static func newer(_ a: String, than b: String) -> Bool {
        let x = a.split(separator: ".").map { Int($0) ?? 0 }, y = b.split(separator: ".").map { Int($0) ?? 0 }
        for i in 0..<max(x.count, y.count) {
            let p = i < x.count ? x[i] : 0, q = i < y.count ? y[i] : 0
            if p != q { return p > q }
        }
        return false
    }
    @Published var updateMsg: String?           // resultado de «Buscar actualizaciones»
    func checkUpdates(manual: Bool = false) {
        if manual { updateMsg = L("Buscando…") }
        var req = URLRequest(url: URL(string: "https://api.github.com/repos/thevermin/VRmin/releases?per_page=30")!)
        req.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
        let beta = self.beta
        URLSession.shared.dataTask(with: req) { [weak self] d, _, _ in
            guard let d, let list = try? JSONSerialization.jsonObject(with: d) as? [[String: Any]] else {
                if manual { DispatchQueue.main.async { self?.updateMsg = L("No se pudo buscar. ¿Hay internet?") } }
                return
            }
            struct Rel { let v: String; let pre: Bool; var host: URL?; var apk: Nueva? }
            var rels: [Rel] = []
            for j in list where (j["draft"] as? Bool) != true {
                guard let tag = j["tag_name"] as? String else { continue }
                var r = Rel(v: tag.trimmingCharacters(in: CharacterSet(charactersIn: "vV")), pre: (j["prerelease"] as? Bool) == true)
                for a in (j["assets"] as? [[String: Any]]) ?? [] {
                    guard let n = a["name"] as? String, let s = a["browser_download_url"] as? String, let u = URL(string: s) else { continue }
                    if n.hasSuffix(".zip") && n.contains("Host") { r.host = u }   // «VRmin Host 0.40.zip»
                    if n.hasSuffix(".apk"), let m = n.range(of: "[0-9]+(\\.[0-9]+)+", options: .regularExpression) {   // «VRmin-0.70.apk»
                        r.apk = Nueva(version: String(n[m]), url: u)
                    }
                }
                rels.append(r)
            }
            rels.sort { AppModel.newer($0.v, than: $1.v) }   // la más nueva primero
            let mine = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "0"
            let canal = rels.filter { beta || !$0.pre }
            var host: Nueva?, back = false
            if let r = canal.first(where: { $0.host != nil }), AppModel.newer(r.v, than: mine) { host = Nueva(version: r.v, url: r.host!) }
            else if !beta, rels.contains(where: { $0.pre && $0.v == mine }),   // esta es una beta y se eligió volver a las estables
                    let r = canal.first(where: { $0.host != nil }) { host = Nueva(version: r.v, url: r.host!); back = true }
            let apk = canal.first(where: { $0.apk != nil })?.apk
            let stableApks = Set(rels.filter { !$0.pre }.compactMap { $0.apk?.version })
            let betaApks = Set(rels.filter { $0.pre }.compactMap { $0.apk?.version }).subtracting(stableApks)
            DispatchQueue.main.async {
                self?.newHost = host; self?.hostBack = back
                self?.latestApk = apk; self?.betaApks = betaApks
                if manual { self?.updateMsg = host == nil ? L("Estás al día") : back ? L("Podés volver a la estable: botón arriba") : L("Hay una versión nueva: botón arriba") }
            }
        }.resume()
    }
    /// Baja la VRmin Host nueva (o la estable), revisa su firma y se reemplaza (se cierra y se abre la otra)
    func updateHost() {
        guard let n = newHost else { return }
        run(L("Actualizando VRmin Host"), "actualizar_host.sh",
            [n.url.absoluteString, Bundle.main.bundlePath, String(ProcessInfo.processInfo.processIdentifier)]) {
            NSApp.terminate(nil)
        }
    }
    /// La app del visor: hay otra para instalar (más nueva, la estable si tiene una beta, o no está instalada)
    var questAppAction: Bool {
        guard adbState == "device", let a = latestApk, let v = questAppVersion else { return false }
        return v.isEmpty || AppModel.newer(a.version, than: v) || questAppBack
    }
    var questAppBack: Bool {   // volver a la estable (el visor tiene una beta y ya no se reciben)
        guard !beta, let a = latestApk, let v = questAppVersion, !v.isEmpty else { return false }
        return betaApks.contains(v) && a.version != v
    }
    /// Instala (o actualiza) VRmin en el visor por el cable, con adb
    func installQuestApp() {
        guard let a = latestApk else { return }
        run(questAppVersion == "" ? L("Instalando VRmin en el Quest") : L("Actualizando VRmin en el Quest"),
            "actualizar_app_quest.sh", [adbPath.path, a.url.absoluteString]) { [weak self] in self?.questAppVersion = nil }
    }
    @Published var steamStuck = false          // Steam avisó que se trabó (su bucle principal dejó de responder)
    private var steamLogSeen: UInt64 = 0
    private var steamSince = Date.distantFuture   // desde cuándo está abierto (al arrancar se traba un rato y no cuenta)
    @Published var engineReady = false
    /// GPTK 3 (D3DMetal) installed in motor/gptk/gptk3
    @Published var gptkReady = false
    @Published var gptkIncluded = false
    /// Rosetta 2 de Apple (el motor es de Intel): si falta, «Primera vez» muestra un botón para instalarla
    @Published var rosetta = true
    @Published var openComposite = false
    @Published var steamInstalled = false
    /// SteamVR real (instalado en el Steam de VRmin, y abierto ahora)
    @Published var steamVRInstalled = false
    @Published var steamVRRunning = false
    @Published var games: [SteamGame] = []
    /// Detección y perfil de VR de cada juego (por número de Steam)
    @Published var vr: [String: VRJuego] = [:]
    @Published var steamVRInstalado = false

    // Calidad (se guarda entre usos; se aplica al encender o reiniciar el servidor)
    @Published var voileEvent = ""
    @Published var voileBusy = false
    @Published var gamePortReady = false
    /// VRChat por Voile, sin terminar: solo está si VRmin Host se compiló con probar_lab.sh, que es cuando viene su driver
    var hasVoile: Bool { FileManager.default.fileExists(atPath: res.appendingPathComponent("steamvr/driver_voile.dll").path) }
    private var chatProcess: Process?
    func stopVRChat() { chatProcess?.terminate() }   // (vrchat.py cierra el juego, SteamVR y el motor)
    func vrchat(_ action: String) {
        guard !changingStorage, !voileBusy else { return }
        if action == "play", !gamePortReady {
            if !serverRunning { startServer() }
            voileEvent = L("Esperando al servidor de VRmin…")
            voileBusy = true
            waitForVRChatServer(40)
            return
        }
        let process = makeProcess(["/bin/bash", res.appendingPathComponent("vrchat.sh").path, action], tag: "vrchat")
        voileBusy = true
        voileEvent = L("Preparando VRChat…")
        process.terminationHandler = { [weak self] proc in
            DispatchQueue.main.async {
                guard let self else { return }
                self.voileBusy = false
                self.refresh()
                if proc.terminationStatus != 0 {
                    if !self.voileEvent.hasPrefix("Falló") && !self.voileEvent.hasPrefix("Operation failed") {
                        self.voileEvent = L("No se pudo iniciar. Revisá el registro de VRChat.")
                    }
                    self.append("[VRChat] " + self.voileEvent)
                }
            }
        }
        do { try process.run(); chatProcess = process }
        catch { voileBusy = false; voileEvent = error.localizedDescription }
    }
    /// Half-Life: Alyx de Linux ARM64 (burrow/alyx): el que Valve hizo para Steam Frame, sin Windows en el medio
    var hasAlyx: Bool { FileManager.default.fileExists(atPath: res.appendingPathComponent("alyx/alyx_host").path) }
    @Published var alyxStep: String?   // qué está haciendo, mientras está abierto
    @Published var alyxError: String?
    private var alyxProcess: Process?
    func stopAlyx() { alyxProcess?.terminate() }   // (alyx.py le pide al juego que se cierre, así guarda)
    func playAlyx() {
        guard !changingStorage, alyxStep == nil else { return }
        if !serverRunning { startServer() }
        let process = makeProcess(["/bin/bash", res.appendingPathComponent("alyx.sh").path, "play"], tag: "alyx")
        process.terminationHandler = { [weak self] p in
            DispatchQueue.main.async { self?.alyxError = p.terminationStatus == 0 ? nil : self?.alyxStep; self?.alyxStep = nil; self?.refresh() }
        }
        do { try process.run(); alyxProcess = process; alyxError = nil; alyxStep = L("Abriendo %@", "Half-Life: Alyx") }
        catch { append("[Alyx] " + error.localizedDescription) }
    }
    private func waitForVRChatServer(_ remaining: Int) {
        if gamePortReady && serverRunning { voileBusy = false; vrchat("play"); return }
        guard remaining > 0, serverRunning else {
            voileBusy = false
            voileEvent = L("El servidor de juegos no está listo. Revisá el puerto 9002.")
            append("[VRChat] " + voileEvent)
            return
        }
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.25) { [weak self] in self?.waitForVRChatServer(remaining - 1) }
    }
    @Published var alvrIP = UserDefaults.standard.string(forKey:"alvrIP") ?? "" {
        didSet { UserDefaults.standard.set(alvrIP, forKey:"alvrIP"); pendingRestart = serverRunning && settingsKey != runningWith }
    }
    var hasALVR: Bool { FileManager.default.isExecutableFile(atPath: res.appendingPathComponent("VRminALVR").path) }
    @Published var liveVR = UserDefaults.standard.dictionary(forKey:"liveVR") as? [String:Bool] ?? [:] {
        didSet {
            UserDefaults.standard.set(liveVR, forKey:"liveVR")
            saveLiveVR()
        }
    }
    private func saveLiveVR() {
        do {
            let json = try JSONEncoder().encode(liveVR)
            try json.write(to: data.appendingPathComponent("live-vr.json"), options:.atomic)
        } catch { append("VR settings: " + error.localizedDescription) }
    }
    @Published var fps: Int = UserDefaults.standard.object(forKey: "fps") as? Int ?? 90 {
        didSet { UserDefaults.standard.set(fps, forKey: "fps"); settingsChanged() } }
    @Published var eye: Int = UserDefaults.standard.object(forKey: "eye") as? Int ?? 1024 {
        didSet { UserDefaults.standard.set(eye, forKey: "eye"); settingsChanged() } }
    @Published var mbps: Int = UserDefaults.standard.object(forKey: "mbps") as? Int ?? 70 {
        didSet { UserDefaults.standard.set(mbps, forKey: "mbps"); settingsChanged() } }
    /// Foveated encoding (lo elige el Quest): "nivel,centro,cx izq,cx der,cy"; "0" = apagado
    @Published var fov: String = UserDefaults.standard.string(forKey: "fov") ?? "0" {
        didSet { UserDefaults.standard.set(fov, forKey: "fov"); settingsChanged() } }
    /// Códec de los juegos: HEVC (por defecto) o H.264 (opción temporal, mientras probamos HEVC)
    @Published var codec: String = UserDefaults.standard.string(forKey: "codec") ?? "hevc" {
        didSet { UserDefaults.standard.set(codec, forKey: "codec"); settingsChanged() } }
    /// Graphics engine for the games: "dxmt" (default) or "d3dmetal" (GPTK 3). Also saved in motor_activo
    @Published var backend: String = UserDefaults.standard.string(forKey: "backend") ?? "dxmt" {
        didSet { UserDefaults.standard.set(backend, forKey: "backend"); writeEngineFile(); settingsChanged() } }
    /// Calidad propia del juego que se está por abrir (o abierto); nil = la general
    private var gameQ: (eye: Int, fps: Int, mbps: Int, fov: String)?
    private var runEye: Int { gameQ?.eye ?? eye }
    private var runFps: Int { gameQ?.fps ?? fps }
    private var runMbps: Int { gameQ?.mbps ?? mbps }
    private var runFov: String { gameQ?.fov ?? fov }
    @Published var audioMac: Bool = UserDefaults.standard.bool(forKey: "audioMac") {
        didSet { UserDefaults.standard.set(audioMac, forKey: "audioMac"); settingsChanged() } }
    /// Sonido de los juegos: solo en el visor, solo en la Mac, o en los dos
    @Published var audioOnlyMac: Bool = UserDefaults.standard.bool(forKey: "audioOnlyMac") {
        didSet { UserDefaults.standard.set(audioOnlyMac, forKey: "audioOnlyMac"); settingsChanged() } }
    var audioMode: Int {
        get { audioOnlyMac ? 1 : audioMac ? 2 : 0 }
        set { audioOnlyMac = newValue == 1; audioMac = newValue == 2 }
    }
    /// Idioma de la app (y de los mensajes de los scripts y del renderizador): "en" (por defecto) o "es"
    @Published var lang: String = idioma() {
        didSet { UserDefaults.standard.set(lang, forKey: "lang"); loadVR() } }
    /// Que la Mac no se duerma mientras el servidor está encendido
    @Published var keepAwake: Bool = UserDefaults.standard.object(forKey: "keepAwake") as? Bool ?? true {
        didSet { UserDefaults.standard.set(keepAwake, forKey: "keepAwake"); updateAwake() } }
    /// Abrir VRmin Host al iniciar sesión en la Mac (así el Quest siempre la encuentra)
    @Published var openAtLogin: Bool = SMAppService.mainApp.status == .enabled {
        didSet {
            guard openAtLogin != (SMAppService.mainApp.status == .enabled) else { return }
            do { if openAtLogin { try SMAppService.mainApp.register() } else { try SMAppService.mainApp.unregister() } }
            catch { append(L("No se pudo cambiar el inicio automático: %@", error.localizedDescription)) }
        }
    }
    private var awake: NSObjectProtocol?
    private func updateAwake() {
        if keepAwake && serverRunning {
            if awake == nil { awake = ProcessInfo.processInfo.beginActivity(options: [.idleSystemSleepDisabled, .userInitiated], reason: "VRmin Host: el Quest está usando la Mac") }
        } else if let a = awake { ProcessInfo.processInfo.endActivity(a); awake = nil }
    }
    @Published var pendingRestart = false
    private var restartAfterStop = false
    private var runningWith = ""
    private var settingsKey: String { "\(alvrIP)/\(runFps)/\(runEye)/\(runMbps)/\(audioMac)/\(audioOnlyMac)/\(cableOnly)/\(runFov)/\(codec)/\(backend)/\(micSource == "quest")" }
    /// Micrófono de los juegos: "quest" (el del visor, por «VRmin Mic»), "" (el que use macOS) o el UID de uno de la Mac
    @Published var micSource: String = UserDefaults.standard.string(forKey: "micSource") ?? "" {
        didSet { UserDefaults.standard.set(micSource, forKey: "micSource"); writeMicFile(); settingsChanged() } }
    /// Para Wine (jugar.sh lo aplica al abrir un juego): el UID del micrófono, o vacío
    func writeMicFile() {
        let uid = micSource == "quest" ? "VRminMic_UID" : micSource
        try? uid.write(to: data.appendingPathComponent("microfono"), atomically: true, encoding: .utf8)
    }
    /// Amigos y chat de Steam (también en el visor, con SteamVR). La interfaz de Steam en Wine se dibuja sin la GPU: con
    /// ellos usa casi un núcleo de la CPU todo el tiempo, por eso vienen apagados. abrir_steam.sh lo lee del archivo
    /// «steam_amigos»; vale la próxima vez que se abre Steam (steamFriendsPending: Steam está abierto con lo de antes)
    @Published var steamFriends: Bool = UserDefaults.standard.bool(forKey: "steamFriends") {
        didSet {
            UserDefaults.standard.set(steamFriends, forKey: "steamFriends"); writeSteamFriendsFile()
            if steamRunning { steamFriendsPending.toggle() }
        } }
    @Published var steamFriendsPending = false
    /// Biblioteca de VRmin (Steam abierto de fondo, sin su ventana) o la ventana de Steam de siempre. abrir_steam.sh
    /// lo lee del archivo «steam_ventana»; vale la próxima vez que se abre Steam
    @Published var libraryVRmin: Bool = !UserDefaults.standard.bool(forKey: "steamWindow") {
        didSet { UserDefaults.standard.set(!libraryVRmin, forKey: "steamWindow"); writeSteamWindowFile() } }
    func writeSteamWindowFile() {
        let f = data.appendingPathComponent("steam_ventana")
        if libraryVRmin { try? FileManager.default.removeItem(at: f) } else { try? "1".write(to: f, atomically: true, encoding: .utf8) }
    }
    /// Lo que Steam está bajando ahora (Biblioteca y Tienda)
    @Published var downloads: [SteamDownload] = []
    /// Los que se pidió desinstalar y Steam todavía no terminó (su ventanita de confirmar tarda en aparecer)
    @Published var uninstalling: [String: Date] = [:]
    private var dlPrev: [String: (done: Int64, at: Date)] = [:]
    /// La cuenta de Steam con la sesión guardada (la última que entró), si hay
    @Published var steamAccount: String? = nil {
        didSet {   // (recién entró: con la Biblioteca de VRmin, la ventana principal de Steam se esconde sola)
            if oldValue == nil, steamAccount != nil, libraryVRmin, steamRunning {
                DispatchQueue.main.asyncAfter(deadline: .now() + 8) { [weak self] in self?.hideSteam() }
            }
        }
    }
    /// «Mostrar Steam» deja su ventana a la vista (VRmin no la esconde sola) hasta «Ocultar Steam»
    @Published var steamShown = false
    func showSteam() {
        FileManager.default.createFile(atPath: data.appendingPathComponent(".steam_mostrada").path, contents: nil)
        steamShown = true
        run(L("Mostrando Steam"), "abrir_steam.sh", ["ventana"], exclusive: false)
    }
    func hideSteam() {
        try? FileManager.default.removeItem(at: data.appendingPathComponent(".steam_mostrada"))
        steamShown = false
        run(L("Escondiendo Steam"), "ocultar_steam.sh", exclusive: false)
    }
    func signOutSteam() { run(L("Cerrando la sesión de Steam"), "cerrar_sesion_steam.sh") }
    /// Con SteamVR real, la resolución de los juegos la elige SteamVR (su ajuste de resolución) en vez de VRmin (su
    /// calidad y los ajustes de cada juego). jugar.sh y el renderizador leen el archivo «steamvr_resolucion»; vale la
    /// próxima vez que se abre un juego con SteamVR
    @Published var steamVRResolution: Bool = UserDefaults.standard.bool(forKey: "steamVRResolution") {
        didSet { UserDefaults.standard.set(steamVRResolution, forKey: "steamVRResolution"); writeSteamVRResolutionFile() } }
    func writeSteamVRResolutionFile() {
        let f = data.appendingPathComponent("steamvr_resolucion")
        if steamVRResolution { try? "1".write(to: f, atomically: true, encoding: .utf8) } else { try? FileManager.default.removeItem(at: f) }
    }
    func writeSteamFriendsFile() {
        let f = data.appendingPathComponent("steam_amigos")
        if steamFriends { try? "1".write(to: f, atomically: true, encoding: .utf8) } else { try? FileManager.default.removeItem(at: f) }
    }
    var micDriverInstalled: Bool { FileManager.default.fileExists(atPath: "/Library/Audio/Plug-Ins/HAL/VRminMic.driver") }
    /// Instala (o quita) «VRmin Mic»: macOS pide la contraseña de administrador
    func installMic(remove: Bool = false) {
        let script = res.appendingPathComponent("instalar_mic.sh").path, drv = res.appendingPathComponent("VRminMic.driver").path
        let cmd = remove ? "bash '\(script)' --quitar" : "bash '\(script)' '\(drv)'"
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/usr/bin/osascript")
        p.arguments = ["-e", "do shell script \"\(cmd.replacingOccurrences(of: "\"", with: "\\\""))\" with administrator privileges"]
        p.terminationHandler = { pr in
            DispatchQueue.main.async {
                self.append(pr.terminationStatus == 0 ? (remove ? L("Micrófono VRmin Mic quitado") : L("Micrófono VRmin Mic instalado"))
                            : L("No se instaló el micrófono (¿se canceló la contraseña?)"))
                self.objectWillChange.send()
            }
        }
        try? p.run()
    }
    /// Los micrófonos de la Mac (nombre y UID), sin «VRmin Mic»
    func macMics() -> [(uid: String, name: String)] {
        var addr = AudioObjectPropertyAddress(mSelector: kAudioHardwarePropertyDevices, mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain)
        var size: UInt32 = 0
        guard AudioObjectGetPropertyDataSize(AudioObjectID(kAudioObjectSystemObject), &addr, 0, nil, &size) == noErr else { return [] }
        var ids = [AudioObjectID](repeating: 0, count: Int(size) / MemoryLayout<AudioObjectID>.size)
        guard AudioObjectGetPropertyData(AudioObjectID(kAudioObjectSystemObject), &addr, 0, nil, &size, &ids) == noErr else { return [] }
        var out: [(String, String)] = []
        for id in ids {
            var a = AudioObjectPropertyAddress(mSelector: kAudioDevicePropertyStreams, mScope: kAudioObjectPropertyScopeInput, mElement: kAudioObjectPropertyElementMain)
            var n: UInt32 = 0
            guard AudioObjectGetPropertyDataSize(id, &a, 0, nil, &n) == noErr, n > 0 else { continue }
            func str(_ sel: AudioObjectPropertySelector) -> String? {
                var pa = AudioObjectPropertyAddress(mSelector: sel, mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain)
                var v: Unmanaged<CFString>?; var sz = UInt32(MemoryLayout<Unmanaged<CFString>?>.size)
                guard AudioObjectGetPropertyData(id, &pa, 0, nil, &sz, &v) == noErr, let v else { return nil }
                return v.takeRetainedValue() as String
            }
            guard let uid = str(kAudioDevicePropertyDeviceUID), let name = str(kAudioObjectPropertyName), !uid.hasPrefix("VRminMic") else { continue }
            out.append((uid, name))
        }
        return out
    }
    /// Conexión con el Quest solo por el cable USB-C (rechaza la conexión por Wi-Fi de la sala VR)
    @Published var cableOnly: Bool = UserDefaults.standard.bool(forKey: "cableOnly") {
        didSet {
            UserDefaults.standard.set(cableOnly, forKey: "cableOnly")
            // se aplica ya: el servidor se reinicia y el Quest se vuelve a conectar solo
            if serverRunning && cableOnly != oldValue { restartServer() } else { settingsChanged() }
        } }
    private func settingsChanged() { gameQ = nil; pendingRestart = serverRunning && settingsKey != runningWith }
    /// Switches the games' engine: with the server running and no game open it restarts now; otherwise it stays pending
    func setBackend(_ value: String) {
        guard value != backend else { return }
        backend = value
        if serverRunning && openGames.isEmpty { restartServer() }
    }
    /// The renderer reads the engine from here at startup (gptk3 or dxmt)
    func writeEngineFile() {
        try? (backend == "d3dmetal" ? "gptk3" : "dxmt").write(to: data.appendingPathComponent("motor_activo"), atomically: true, encoding: .utf8)
    }
    func resetQuality() { applyPreset(recommendedPreset); audioMac = false; audioOnlyMac = false }

    /// El chip de la Mac («Apple M2», «Apple M4 Max»…), para recomendar un ajuste de calidad
    lazy var chip: String = {
        var n = 0
        sysctlbyname("machdep.cpu.brand_string", nil, &n, nil, 0)
        var b = [CChar](repeating: 0, count: max(1, n))
        sysctlbyname("machdep.cpu.brand_string", &b, &n, nil, 0)
        let s = String(cString: b)
        return s.isEmpty ? "Apple" : s
    }()
    /// Ajustes de calidad predeterminados (los mismos que en el Quest)
    var recommendedPreset: String { qualityRecommended(chip) }
    var currentPreset: String { QUALITY_PRESETS.first { $0.eye == eye && $0.fps == fps && $0.mbps == mbps }?.id ?? "custom" }
    func applyPreset(_ id: String) {
        guard let p = QUALITY_PRESETS.first(where: { $0.id == id }) else { return }
        eye = p.eye; fps = p.fps; mbps = p.mbps
    }
    /// Si se terminó de probar un juego nuevo: «¿Funcionó?» (una vez, al cerrarlo)
    @Published var askWorked: SteamGame? = nil
    /// Con un juego abierto, la Mac sin memoria libre (macOS pasa memoria al disco y el juego se traba): qué conviene
    /// cerrar. Una vez por partida
    @Published var memoryWarning: String? = nil
    private var lowMemoryChecks = 0, memoryWarned = false

    /// Nivel de presión de memoria de macOS: 1 normal, 2 aviso, 4 crítico
    private func memoryPressureLevel() -> Int32 {
        var level: Int32 = 0
        var size = MemoryLayout<Int32>.size
        return sysctlbyname("kern.memorystatus_vm_pressure_level", &level, &size, nil, 0) == 0 ? level : 0
    }
    /// Las apps abiertas que más memoria usan (sin VRmin ni lo que corre en su Windows), de mayor a menor
    private func biggestApps(_ n: Int) -> [(name: String, bytes: UInt64)] {
        var out: [(name: String, bytes: UInt64)] = []
        for app in NSWorkspace.shared.runningApplications where app.activationPolicy == .regular {
            guard app.processIdentifier != ProcessInfo.processInfo.processIdentifier, let name = app.localizedName,
                  !(app.bundleURL?.path.contains("wswine") ?? false), !(app.executableURL?.path.contains("wine") ?? false) else { continue }
            var info = rusage_info_v2()
            let r = withUnsafeMutablePointer(to: &info) {
                $0.withMemoryRebound(to: rusage_info_t?.self, capacity: 1) { proc_pid_rusage(app.processIdentifier, RUSAGE_INFO_V2, $0) }
            }
            if r == 0 { out.append((name, info.ri_phys_footprint)) }
        }
        return Array(out.sorted { $0.bytes > $1.bytes }.prefix(n))
    }
    private func checkMemory() {
        let playing = !openGames.isEmpty || steamVRRunning
        if !playing { lowMemoryChecks = 0; memoryWarned = false; if memoryWarning != nil { memoryWarning = nil }; return }
        lowMemoryChecks = memoryPressureLevel() >= 2 ? lowMemoryChecks + 1 : 0
        guard lowMemoryChecks >= 5, !memoryWarned else { return }   // (unos 15 segundos seguidos)
        memoryWarned = true
        let apps = biggestApps(3).filter { $0.bytes > 300_000_000 }
            .map { "\($0.name) (\(ByteCountFormatter.string(fromByteCount: Int64($0.bytes), countStyle: .memory)))" }
        memoryWarning = apps.isEmpty
            ? L("Tu Mac se quedó sin memoria libre y está usando el disco: el juego puede trabarse, sobre todo al girar.")
            : L("Tu Mac se quedó sin memoria libre y está usando el disco: el juego puede trabarse, sobre todo al girar. Cerrá lo que no uses mientras jugás: %@.", apps.joined(separator: ", "))
        append(memoryWarning ?? "")
    }

    private var server: Process?
    private var checkedGames: Set<String> = []
    private var timer: Timer?
    private var partial: [String: String] = [:]

    var steamapps: URL { data.appendingPathComponent("prefijo/drive_c/Program Files (x86)/Steam/steamapps") }
    /// Todas las bibliotecas de Steam de VRmin (la de VRmin primero)
    var libraries: [URL] { steamLibraries(prefix: data.appendingPathComponent("prefijo")) }
    /// El juego que se va a instalar: se pregunta dónde
    @Published var installAsk: InstallAsk? = nil
    var runtimeLog: URL { data.appendingPathComponent("prefijo/drive_c/questvrbridge/questvrbridge_log.txt") }

    init() {
        let fm = FileManager.default
        res = (Bundle.main.resourceURL ?? Bundle.main.bundleURL).appendingPathComponent("qvb")
        // Carpeta de datos: la elegida antes, o el prototipo existente, o Application Support
        let home = fm.homeDirectoryForCurrentUser
        let proto = home.appendingPathComponent("Documents/QuestVRBridge/prototipo")
        if let saved = UserDefaults.standard.string(forKey: "dataDir") {
            data = URL(fileURLWithPath: saved)
        } else if fm.fileExists(atPath: proto.appendingPathComponent("motor").path) {
            data = proto
        } else {
            data = home.appendingPathComponent("Library/Application Support/QuestVRBridge")
        }
        while (HostStorage.linked(data) || UserDefaults.standard.string(forKey: "storageDir") != nil)
                && !fm.isWritableFile(atPath: data.path) {
            let alert = NSAlert()
            alert.messageText = L("Conectá el disco de datos de VRmin")
            alert.informativeText = UserDefaults.standard.string(forKey: "storageDir") ?? data.path
            alert.addButton(withTitle: L("Reintentar"))
            alert.addButton(withTitle: L("Salir"))
            if HostStorage.linked(data) { alert.addButton(withTitle:L("Usar otra copia…")) }
            let answer=alert.runModal()
            if answer == .alertThirdButtonReturn {
                let panel=NSOpenPanel()
                panel.canChooseDirectories=true; panel.canChooseFiles=false; panel.canCreateDirectories=false
                guard panel.runModal() == .OK, let url=panel.url else { continue }
                do {
                    guard try HostStorage.check(url,anchor:data) else { throw HostStorage.invalid() }
                    let confirm=NSAlert()
                    confirm.messageText=L("Usar estos datos")
                    confirm.informativeText=url.path+"\n"+L("Usá solo datos de confianza. VRmin ejecutará el motor de esa carpeta.")
                    confirm.addButton(withTitle:L("Cancelar")); confirm.addButton(withTitle:L("Usar estos datos"))
                    guard confirm.runModal() == .alertSecondButtonReturn else { continue }
                    let tmp=data.deletingLastPathComponent().appendingPathComponent(".vrmin-"+UUID().uuidString)
                    try fm.createSymbolicLink(at:tmp,withDestinationURL:url)
                    guard HostStorage.linked(data), rename(tmp.path,data.path)==0 else {
                        _=unlink(tmp.path); throw HostStorage.invalid()
                    }
                    UserDefaults.standard.set(url.path,forKey:"storageDir")
                } catch { NSAlert(error:error).runModal() }
            } else if answer != .alertFirstButtonReturn { _exit(0) }
        }
        try? fm.createDirectory(at: data, withIntermediateDirectories: true)
        UserDefaults.standard.set(data.path, forKey: "dataDir")
        writeSteamFriendsFile()
        writeSteamWindowFile()
        writeSteamVRResolutionFile()
        if !fm.fileExists(atPath: res.appendingPathComponent("servidor.sh").path) {
            append(L("ATENCIÓN: faltan archivos dentro de la app (%@). Volvé a crearla con crear_app.sh", res.path))
        }
        append(L("Datos en: %@", data.path))
        refresh()
        timer = Timer.scheduledTimer(withTimeInterval: 3, repeats: true) { [weak self] _ in self?.refresh() }
        checkUpdates()
        _ = Timer.scheduledTimer(withTimeInterval: 6 * 3600, repeats: true) { [weak self] _ in self?.checkUpdates() }
        startRemoteStart()
    }

    /// La versión del motor que espera esta app (MARCA_MOTOR en recursos/entorno.sh)
    lazy var marcaMotor: String = {
        let s = (try? String(contentsOf: res.appendingPathComponent("entorno.sh"), encoding: .utf8)) ?? ""
        guard let r = s.range(of: "MARCA_MOTOR=\"[^\"]*\"", options: .regularExpression) else { return "" }
        return String(s[r]).replacingOccurrences(of: "MARCA_MOTOR=", with: "").replacingOccurrences(of: "\"", with: "")
    }()

    // MARK: Estado
    /// Asigna solo si cambió: un @Published avisa también con el mismo valor, y cada 3 s se rehacía la ventana entera
    private func put<T: Equatable>(_ k: ReferenceWritableKeyPath<AppModel, T>, _ v: T) { if self[keyPath: k] != v { self[keyPath: k] = v } }

    func refresh() {
        guard !changingStorage else { return }
        checkMemory()
        let fm = FileManager.default
        let marca = (try? String(contentsOf: data.appendingPathComponent("prefijo/.wine_usado"), encoding: .utf8)) ?? ""
        #if arch(arm64)
        put(\.rosetta, fm.fileExists(atPath: "/Library/Apple/usr/share/rosetta/rosetta") || fm.fileExists(atPath: "/Library/Apple/usr/libexec/oah/libRosettaRuntime"))
        #endif
        put(\.engineReady, fm.isExecutableFile(atPath: data.appendingPathComponent("motor/wswine.bundle/bin/wine").path)
            && !marcaMotor.isEmpty && marca.trimmingCharacters(in: .whitespacesAndNewlines) == marcaMotor)   // (otra versión del motor: hay que actualizarla)
        let gptk = data.appendingPathComponent("motor/gptk/gptk3")
        let installed = ["wswine.bundle/bin/wine", "wswine.bundle/bin/wineserver"].allSatisfy {
            fm.isExecutableFile(atPath: gptk.appendingPathComponent($0).path)
        } && ["external/libd3dshared.dylib", "external/D3DMetal.framework/D3DMetal"].allSatisfy {
            fm.fileExists(atPath: gptk.appendingPathComponent($0).path)
        }
        let runtime = ["gptk/questvrbridge_openxr.dll", "gptk/questvrbridge_openxr.json", "arreglo_gptk3.dylib", "arreglo_errores.dylib", "wine.sh"].allSatisfy {
            fm.fileExists(atPath: res.appendingPathComponent($0).path)
        }
        let overlay = ["", ".sha256"].allSatisfy {
            fm.fileExists(atPath: res.appendingPathComponent("gptk/wine-gptk3-11.8.tar.gz" + $0).path)
        }
        put(\.gptkReady, runtime && installed)
        put(\.gptkIncluded, runtime && (installed || overlay))
        put(\.openComposite, fm.fileExists(atPath: data.appendingPathComponent("prefijo/drive_c/questvrbridge/opencomposite/bin/vrclient_x64.dll").path))
        put(\.steamInstalled, fm.fileExists(atPath: data.appendingPathComponent("prefijo/drive_c/Program Files (x86)/Steam/steam.exe").path))
        put(\.steamVRInstalled, fm.fileExists(atPath: steamapps.appendingPathComponent("common/SteamVR/bin/win64/vrstartup.exe").path))

        // (en todas las bibliotecas de Steam: la de VRmin y las que se sumaron al instalar)
        let libs = libraries
        var mine: [String: (name: String, dir: String, last: Int)] = [:], libOf: [String: URL] = [:]
        for lib in libs { for (id, info) in scanLibrary(lib) where mine[id] == nil { mine[id] = info; libOf[id] = lib } }
        // (lo que se puede traer sin volver a bajarlo: GameHub y el Steam de cada botella de CrossOver)
        let home = fm.homeDirectoryForCurrentUser
        let bottles = home.appendingPathComponent("Library/Application Support/CrossOver/Bottles")
        var gh: [String: (name: String, dir: String, last: Int)] = [:], ghOf: [String: URL] = [:]
        for lib in [home.appendingPathComponent("GameHub/steamapps")]
            + ((try? fm.contentsOfDirectory(atPath: bottles.path)) ?? []).sorted().flatMap({ steamLibraries(prefix: bottles.appendingPathComponent($0)) }) {
            for (id, info) in scanLibrary(lib) where gh[id] == nil { gh[id] = info; ghOf[id] = lib }
        }
        var list: [SteamGame] = []
        for id in Set(mine.keys).union(gh.keys) {
            let info = mine[id] ?? gh[id]!
            list.append(SteamGame(id: id, name: info.name, installdir: info.dir,
                                  inLibrary: mine[id] != nil, inGameHub: gh[id] != nil, lastPlayed: info.last, origen: ghOf[id], library: libOf[id]))
        }
        // Los de fuera de Steam (juegos_propios.json, los que todavía existen)
        struct Propios: Decodable { struct J: Decodable { let id: String; let nombre: String?; let exe: String }; let juegos: [J]? }
        if let d = try? Data(contentsOf: data.appendingPathComponent("juegos_propios.json")),
           let p = try? JSONDecoder().decode(Propios.self, from: d) {
            for j in p.juegos ?? [] where fm.fileExists(atPath: j.exe) {
                let dir = URL(fileURLWithPath: j.exe).deletingLastPathComponent().lastPathComponent
                list.append(SteamGame(id: j.id, name: j.nombre ?? dir, installdir: dir, inLibrary: true, inGameHub: false, exe: j.exe))
            }
        }
        list.sort { $0.name.localizedCaseInsensitiveCompare($1.name) == .orderedAscending }
        if list != games { games = list; loadVR() }
        // (ya se desinstaló, o pasó un rato: se dijo que no en la ventanita de Steam)
        let ahora = Date()
        let quedan = uninstalling.filter { e in mine[e.key] != nil && ahora.timeIntervalSince(e.value) < 120 }
        if quedan != uninstalling { uninstalling = quedan }
        put(\.steamAccount, steamSavedAccount(steamapps.deletingLastPathComponent().appendingPathComponent("config/loginusers.vdf"),
                                         signedIn: steamRunning && steamSignedInNow(data.appendingPathComponent("prefijo/user.reg"))))
        DispatchQueue.global(qos: .utility).async { [weak self] in   // (lee el tamaño de las carpetas: no en el hilo de la ventana)
            var dl = libs.flatMap { scanDownloads($0) }
            DispatchQueue.main.async {
                guard let self else { return }
                let now = Date()
                for i in dl.indices {
                    let before = self.downloads.first { $0.id == dl[i].id }?.speed ?? 0
                    if let p = self.dlPrev[dl[i].id], now.timeIntervalSince(p.at) > 0.5 {
                        let sp = max(0, Double(dl[i].done - p.done) / now.timeIntervalSince(p.at))
                        dl[i].speed = before > 0 ? before * 0.6 + sp * 0.4 : sp   // (suavizada)
                    } else { dl[i].speed = before }
                    self.dlPrev[dl[i].id] = (dl[i].done, now)
                }
                if dl != self.downloads { withAnimation(.easeOut(duration: 0.4)) { self.downloads = dl } }
            }
        }
        // Arreglos de compatibilidad apenas un juego aparece en la biblioteca
        // (así también sirven si el juego se abre directo desde Steam)
        for g in list where g.id != "438100" && g.inLibrary && !checkedGames.contains(g.id) {
            checkedGames.insert(g.id)
            let dir = (g.library ?? steamapps).appendingPathComponent("common/\(g.installdir)")
            DispatchQueue.global(qos: .utility).async { [weak self] in
                let fixed = fixSteamVRBindings(gameDir: dir)
                DispatchQueue.main.async {
                    for f in fixed { self?.append(L("Arreglo de compatibilidad en %@: %@ (original guardado como .qvb-original)", g.name, f)) }
                }
            }
        }

        checkAdb()
        DispatchQueue.global(qos: .utility).async { [weak self] in
            let p = Process()
            p.executableURL = URL(fileURLWithPath: "/usr/bin/pgrep")
            p.arguments = ["-if", "^c:\\\\program files \\(x86\\)\\\\steam\\\\steam\\.exe"]   // (el steam.exe de verdad: ver steam_abierto en entorno.sh)
            p.standardOutput = FileHandle.nullDevice
            p.standardError = FileHandle.nullDevice
            var running = false
            if (try? p.run()) != nil { p.waitUntilExit(); running = p.terminationStatus == 0 }
            // Juegos abiertos ahora (por la carpeta steamapps\common\<carpeta>\ en la línea de comandos)
            var open = Set<String>()
            var steamVR = false
            if running {
                let ps = Process(); let pipe = Pipe()
                ps.executableURL = URL(fileURLWithPath: "/bin/ps"); ps.arguments = ["-axo", "command="]
                ps.standardOutput = pipe; ps.standardError = FileHandle.nullDevice
                if (try? ps.run()) != nil {
                    let out = String(decoding: pipe.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
                    ps.waitUntilExit()
                    for line in out.split(separator: "\n") {
                        if line.contains("vrserver.exe") { steamVR = true }
                        // (por Steam: ruta de Windows con «\»; abierto directo: ruta de la Mac con «/»)
                        for sep: Character in ["\\", "/"] {
                            guard let r = line.range(of: "steamapps\(sep)common\(sep)", options: .caseInsensitive) else { continue }
                            let rest = line[r.upperBound...]
                            if let e = rest.firstIndex(of: sep) { open.insert(String(rest[..<e]).lowercased()) }
                        }
                    }
                }
            }
            DispatchQueue.main.async {
                if self?.openGames != open { self?.openGames = open }
                if self?.steamVRRunning != steamVR { self?.steamVRRunning = steamVR }
            }
            // ¿Steam se trabó? Lo avisa él mismo en su registro («BMainLoop appears to have stalled»)
            var stuck = false
            let logURL = self?.data.appendingPathComponent("logs/steam.log")
            if running, let logURL, let h = try? FileHandle(forReadingFrom: logURL) {
                let size = (try? h.seekToEnd()) ?? 0
                let seen = DispatchQueue.main.sync { self?.steamLogSeen ?? 0 }
                let from = size < seen ? 0 : seen
                if size > from {
                    try? h.seek(toOffset: max(from, size > 65536 ? size - 65536 : 0))
                    if let d = try? h.readToEnd(), String(decoding: d, as: UTF8.self).contains("appears to have stalled") { stuck = true }
                }
                try? h.close()
                DispatchQueue.main.async { self?.steamLogSeen = size }
            }
            DispatchQueue.main.async {
                guard let self else { return }
                if running && !self.steamRunning { self.steamSince = Date() }
                self.put(\.steamRunning, running)
                // («Mostrar Steam» sigue valiendo mientras Steam esté abierto; al cerrarse, vuelve a esconderse solo)
                let mostrada = self.data.appendingPathComponent(".steam_mostrada")
                if !running { try? FileManager.default.removeItem(at: mostrada) }
                self.put(\.steamShown, running && FileManager.default.fileExists(atPath: mostrada.path))
                if !running { self.put(\.steamStuck, false); self.steamSince = .distantFuture; self.put(\.steamFriendsPending, false) }
                else if stuck && !self.steamStuck && Date().timeIntervalSince(self.steamSince) > 120 {
                    self.steamStuck = true
                    self.append(L("⚠︎ Steam se trabó. Tocá «Reiniciar Steam» (cierra Steam y el juego, y lo vuelve a abrir)."))
                }
            }
        }
    }

    // MARK: Registro
    /// Las líneas nuevas se juntan y se muestran de a tandas, 4 veces por segundo como mucho: instalando un juego llegan
    /// cientos por segundo y la lista se rehacía con cada una; en macOS 15, con el mouse encima, eso cerraba la app (#44)
    private var logPending: [String] = []
    func append(_ line: String) {
        guard Thread.isMainThread else { DispatchQueue.main.async { [weak self] in self?.append(line) }; return }
        logPending.append(idioma() == "es" ? line : LogEn.translate(line))
        if logPending.count > 1 { return }   // (ya hay una tanda esperando)
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.25) { [weak self] in
            guard let self else { return }
            var l = self.log
            l.append(contentsOf: self.logPending)
            self.logPending.removeAll()
            if l.count > 800 { l.removeFirst(l.count - 800) }
            self.log = l
        }
    }

    private func ingest(_ s: String, tag: String) {
        let buf = ((partial[tag] ?? "") + s).replacingOccurrences(of: "\r", with: "\n")
        var lines = buf.components(separatedBy: "\n")
        partial[tag] = lines.removeLast()
        for l in lines {
            let t = l.trimmingCharacters(in: .whitespaces)
            if t.isEmpty { continue }
            if t.allSatisfy({ "#=-.% 0123456789".contains($0) }) { continue }   // barras de progreso
            handleLine(t, tag: tag)
        }
    }

    private func handleLine(_ l: String, tag: String) {
        if tag == "srv", l == "[VRmin] GAME_PORT_READY" { gamePortReady = true }
        if tag == "vrchat", l.hasPrefix("[VRChat] ") { voileEvent = String(l.dropFirst(9)) }
        if tag == "alyx", l.hasPrefix("[Alyx] ") { alyxStep = String(l.dropFirst(7)) }
        if tag == "srv", l.hasPrefix("[Voile] ") {
            if l == "[Voile] VRS1" { voileEvent = L("Memoria compartida validada") }
            if l == "[Voile] TCP" { voileEvent = L("Se usará TCP. Revisá el registro de VRChat.") }
            if l.hasPrefix("[Voile] FRAME ") { voileEvent = L("Primer cuadro por ojo") + " · " + l.dropFirst(14) }
        }
        if tag == "srv", let r = l.range(of: "[emparejar] ") {
            let rest = l[r.upperBound...].split(separator: " ", maxSplits: 2).map(String.init)
            if rest.first == "CODIGO", rest.count >= 2 {
                pairCode = rest[1]; pairDevice = rest.count > 2 ? rest[2] : "Quest"
                append(L("🔑 Un Quest quiere conectarse: escribí el código %@ en el Quest", rest[1]))
            } else if rest.first == "LISTO" {
                pairCode = nil
                append(L("✓ Quest emparejado: ya se puede conectar solo"))
            } else if rest.first == "VENCIDO" {
                pairCode = nil
            }
            return
        }
        if tag == "srv" {
            if let r = l.range(of: "https://") {
                questURL = String(l[r.lowerBound...]).trimmingCharacters(in: .whitespaces)
            }
            if l.contains("[+] Quest conectado") || l.contains("[quest] App del Quest conectada") { questConnected = true }
            if l.contains("[vigía] Modo Centinela: el juego se ve en la Mac") { vigiaActive = true }
            if l.contains("[reporte] pedido desde el visor") { report() }
            // El juego abierto mandó imagen: si estaba «sin probar», queda «funciona» (no hace falta marcarlo a mano)
            if l.contains("[juego] Primer cuadro recibido") {
                for g in games where g.inLibrary && openGames.contains(g.installdir.lowercased()) {
                    if (vr[g.id]?.perfil.estado ?? "sin probar") == "sin probar" { setVR(g.id, "estado", "funciona") }
                    let id = g.id   // el runtime con el que se abrió anduvo (el modo automático lo sigue usando)
                    DispatchQueue.global(qos: .utility).async { [weak self] in _ = self?.python(["exito", id]) }
                }
            }
            if l.contains("[vigía] Modo Centinela terminado") { vigiaActive = false }
            // Grabar desde el visor (ajustes rápidos del Quest)
            if l.contains("[grabar] empezar") && !recording { toggleRecording() }
            if l.contains("[grabar] parar") && recording { toggleRecording() }
            if l.contains("[-] Quest desconectado") || l.contains("[quest] App del Quest desconectada") { questConnected = false }
            if l.contains("[mic] Micrófono del visor → VRmin Mic") { headsetMicStreaming=true }
            if l.contains("[mic] Micrófono del visor apagado") || l.contains("[mic] No ") { headsetMicStreaming=false }
            if l.contains("[escritorio] Video activo ") { desktopVideoStarted=true }
            if l.contains("[escritorio] No arrancó") || l.contains("[escritorio] Error") { desktopVideoStarted=false }
            if !questConnected && (headsetMicStreaming || desktopVideoStarted || audioOK) {
                headsetMicStreaming=false; desktopVideoStarted=false; audioOK=false
            }
            if l.contains("[audio] Señal de audio del escritorio") { desktopAudioSignal=true }
            if desktopAudioSignal && (l.contains("[audio] Escritorio sin señal") || l.contains("[audio] Capturando el escritorio") ||
                l.contains("[audio] Fin del audio del escritorio") || !questConnected) { desktopAudioSignal=false }
            if l.contains("App nativa: visor") { audioOK=l.contains("sonido OK") }
            if l.hasPrefix("Quest ") && l.contains("poses/s") {   // estadísticas de cada segundo: no van al registro
                statsLine = l
                audioOK = l.contains("sonido OK")
                return
            }
        }
        append(l)
    }

    private func makeProcess(_ argv: [String], tag: String, extraEnv: [String: String] = [:]) -> Process {
        let p = Process()
        p.executableURL = URL(fileURLWithPath: argv[0])
        p.arguments = Array(argv.dropFirst())
        p.currentDirectoryURL = data
        var env = ProcessInfo.processInfo.environment
        env["PATH"] = "/usr/bin:/bin:/usr/sbin:/sbin:/usr/local/bin:/opt/homebrew/bin"
        env["VRMIN_LANG"] = idioma()
        if env["USER"] == nil { env["USER"] = NSUserName() }
        env["QVB_DATA"] = data.path
        env["VRMIN_BACKEND"] = backend
        for (k, v) in extraEnv { env[k] = v }
        p.environment = env
        let pipe = Pipe()
        p.standardOutput = pipe
        p.standardError = pipe
        pipe.fileHandleForReading.readabilityHandler = { [weak self] h in
            let d = h.availableData
            if d.isEmpty { h.readabilityHandler = nil; return }
            let s = String(decoding: d, as: UTF8.self)
            DispatchQueue.main.async { self?.ingest(s, tag: tag) }
        }
        return p
    }

    /// Corre un comando y espera hasta `timeout` segundos (si se pasa, lo corta: al cerrar la app, un adb trabado
    /// con el visor dormido dejaba a VRmin Host a medio cerrar)
    private func shell(_ cmd: String, timeout: TimeInterval = 10) {
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/bin/bash")
        p.arguments = ["-c", cmd]
        p.standardOutput = FileHandle.nullDevice
        p.standardError = FileHandle.nullDevice
        guard (try? p.run()) != nil else { return }
        let end = Date().addingTimeInterval(timeout)
        while p.isRunning && Date() < end { Thread.sleep(forTimeInterval: 0.05) }
        if p.isRunning { p.terminate() }
    }

    /// Al cerrar la app: nada de lo que vive dentro de ella queda corriendo (renderizador, servidor, grabación)
    func killAllHelpers() {
        let b = Bundle.main.bundlePath.replacingOccurrences(of: "'", with: "'\\''")
        let a = adbPath.path.replacingOccurrences(of: "'", with: "'\\''")
        let h = data.path.replacingOccurrences(of: "'", with: "'\\''")
        // (adb deja su servidor corriendo para siempre, y como lo lanzó esta app macOS la sigue mostrando abierta)
        shell("'\(a)' kill-server; pkill -f '\(h)/herramienta[s]/'", timeout: 2)
        // (hasta 3,5 s: el renderizador devuelve las ventanas a su monitor antes de terminar)
        // («Resource[s]»: así el propio comando no coincide consigo mismo)
        shell("pkill -f '\(b)/Contents/Resource[s]/'; pkill -f 'qvb/server[.]py'; pkill -f 'qvb/QuestRendere[r]'; for i in $(seq 35); do pgrep -f '\(b)/Contents/Resource[s]/' >/dev/null || break; sleep 0.1; done; pkill -9 -f '\(b)/Contents/Resource[s]/'", timeout: 5)
    }

    /// Al salir de VRmin Host, Steam y lo que corre en el Windows de VRmin también se cierran. cerrar.sh tarda unos
    /// segundos: sigue solo después de que la app se cierra (no se espera)
    func closeSteamOnQuit() { try? steamShutdown().run() }

    private func steamShutdown() -> Process {
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/bin/bash")
        p.arguments = [res.appendingPathComponent("cerrar.sh").path]
        var env = ProcessInfo.processInfo.environment
        env["QVB_DATA"] = data.path
        p.environment = env
        p.standardOutput = FileHandle.nullDevice
        p.standardError = FileHandle.nullDevice
        return p
    }

    private func killLeftovers() {
        shell("pkill -f 'qvb/server.py'; pkill -f 'qvb/QuestRenderer'; pkill -f 'QuestVRBridge/server.py'; pkill -f 'renderer/QuestRenderer'; sleep 0.3")
    }

    // MARK: Encendido a distancia (desde la app del Quest)
    /// Con el servidor apagado, la app se anuncia en la red como "lista" y espera el pedido del Quest (UDP 9102)
    /// para encender el servidor sola. Así alcanza con tener la app abierta.
    private func startRemoteStart() {
        let name = (Host.current().localizedName ?? "Mac").replacingOccurrences(of: "\"", with: "")
        Thread.detachNewThread { [weak self] in
            let s = socket(AF_INET, SOCK_DGRAM, 0)
            var one: Int32 = 1
            setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, socklen_t(MemoryLayout<Int32>.size))
            let msg = Array("{\"qvb\":1,\"tls\":1,\"port\":9100,\"idle\":true,\"name\": \"\(name)\"}".utf8)
            while true {
                guard let self else { return }
                let running = DispatchQueue.main.sync { self.serverRunning }
                if !running {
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
                    var addr = sockaddr_in()
                    addr.sin_len = UInt8(MemoryLayout<sockaddr_in>.size)
                    addr.sin_family = sa_family_t(AF_INET)
                    addr.sin_port = UInt16(9101).bigEndian
                    for t in targets {
                        addr.sin_addr.s_addr = t
                        _ = withUnsafePointer(to: &addr) {
                            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { sendto(s, msg, msg.count, 0, $0, socklen_t(MemoryLayout<sockaddr_in>.size)) }
                        }
                    }
                }
                sleep(1)
            }
        }
        // Cable USB-C: el Quest pregunta «¿quién está?» a todos (IPv6 ff02::1, puerto 9103) y la app contesta
        // con el nombre de la Mac y si el servidor está encendido (así se encuentra y se enciende por el cable)
        Thread.detachNewThread { [weak self] in
            let s = socket(AF_INET6, SOCK_DGRAM, 0)
            var one: Int32 = 1
            setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, socklen_t(MemoryLayout<Int32>.size))
            var addr = sockaddr_in6()
            addr.sin6_len = UInt8(MemoryLayout<sockaddr_in6>.size)
            addr.sin6_family = sa_family_t(AF_INET6)
            addr.sin6_port = UInt16(9103).bigEndian
            addr.sin6_addr = in6addr_any
            let r = withUnsafePointer(to: &addr) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { bind(s, $0, socklen_t(MemoryLayout<sockaddr_in6>.size)) } }
            if r != 0 {
                DispatchQueue.main.async { self?.append(L("⚠︎ No se pudo abrir el puerto 9103 para el cable USB-C (errno %ld): el Quest se conecta por las direcciones del cable", Int(errno))) }
                return
            }
            var buf = [UInt8](repeating: 0, count: 256)
            while true {
                var from = sockaddr_in6()
                var fl = socklen_t(MemoryLayout<sockaddr_in6>.size)
                let n = withUnsafeMutablePointer(to: &from) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { recvfrom(s, &buf, buf.count, 0, $0, &fl) } }
                guard n > 0, String(decoding: buf.prefix(n), as: UTF8.self).contains("probe") else { continue }
                guard let self else { return }
                let running = DispatchQueue.main.sync { self.serverRunning }
                let reply = Array("{\"qvb\":1,\"tls\":1,\"port\":9100,\"idle\":\(running ? "false" : "true"),\"usb\":true,\"name\": \"\(name)\"}".utf8)
                _ = withUnsafePointer(to: &from) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { sendto(s, reply, reply.count, 0, $0, fl) } }
            }
        }
        Thread.detachNewThread { [weak self] in
            // (IPv6 y IPv4: los pedidos llegan por Wi-Fi o por el cable USB-C)
            let s = socket(AF_INET6, SOCK_DGRAM, 0)
            var one: Int32 = 1, zero: Int32 = 0
            setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, socklen_t(MemoryLayout<Int32>.size))
            setsockopt(s, Int32(IPPROTO_IPV6), IPV6_V6ONLY, &zero, socklen_t(MemoryLayout<Int32>.size))
            var addr = sockaddr_in6()
            addr.sin6_len = UInt8(MemoryLayout<sockaddr_in6>.size)
            addr.sin6_family = sa_family_t(AF_INET6)
            addr.sin6_port = UInt16(9102).bigEndian
            addr.sin6_addr = in6addr_any
            let r = withUnsafePointer(to: &addr) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { bind(s, $0, socklen_t(MemoryLayout<sockaddr_in6>.size)) } }
            if r != 0 { DispatchQueue.main.async { self?.append(L("Aviso: no pude escuchar los pedidos del Quest (puerto 9102)")) }; return }
            var buf = [UInt8](repeating: 0, count: 256)
            while true {
                var from = sockaddr_in6()
                var fl = socklen_t(MemoryLayout<sockaddr_in6>.size)
                let n = withUnsafeMutablePointer(to: &from) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { recvfrom(s, &buf, buf.count, 0, $0, &fl) } }
                guard n > 0 else { continue }
                let txt = String(decoding: buf.prefix(n), as: UTF8.self)
                // Ajustes y «playgame» los manda el renderizador desde esta Mac (127.0.0.1): de la red solo se acepta
                // «start» (el Quest enciende el servidor). Si no, cualquiera en la red podía cambiar ajustes o abrir juegos
                let a = withUnsafeBytes(of: from.sin6_addr) { Array($0) }
                let local = a == [UInt8](repeating: 0, count: 15) + [1]   // ::1
                    || (a.prefix(10).allSatisfy { $0 == 0 } && a[10] == 0xff && a[11] == 0xff && a[12] == 127)   // ::ffff:127.x.x.x
                if local, txt.contains("\"vrchatVoile\""), let msg = try? JSONSerialization.jsonObject(with: Data(txt.utf8)) as? [String: Any],
                   msg["qvb"] as? String == "vrchatVoile" {
                    DispatchQueue.main.async { [weak self] in
                        guard let self, self.serverRunning, self.hasVoile else { return }
                        self.vrchat("play")
                    }
                    continue
                }
                // Ajustes de juegos VR elegidos en el Quest: guardarlos y reiniciar el servidor para aplicarlos
                if local, txt.contains("\"liveVR\""), let msg = try? JSONSerialization.jsonObject(with: Data(txt.utf8)) as? [String:Any],
                   msg["qvb"] as? String == "liveVR", let key = msg["key"] as? String,
                   ["gameSgsr","displayLock","mixedHands","gameCompanion"].contains(key), let value = msg["on"] as? Bool {
                    DispatchQueue.main.async { [weak self] in self?.liveVR[key] = value }
                    continue
                }
                if txt.contains("\"settings\""), local, let o = try? JSONSerialization.jsonObject(with: Data(txt.utf8)) as? [String: Any] {
                    DispatchQueue.main.async {
                        guard let self else { return }
                        if let v = o["eye"] as? Int, (512...2560).contains(v) { self.eye = v }
                        if let v = o["fps"] as? Int, [72, 80, 90, 120].contains(v) { self.fps = v }
                        if let v = o["mbps"] as? Int, (10...300).contains(v) { self.mbps = v }
                        if let v = o["codec"] as? String, ["hevc", "h264"].contains(v) { self.codec = v }
                        if let v = o["audioMac"] as? Bool { self.audioMac = v }
                        if let v = o["audio"] as? String { self.audioMode = v == "mac" ? 1 : v == "both" ? 2 : 0 }
                        if let v = o["fov"] as? String, v.count < 80, v.allSatisfy({ "0123456789.,".contains($0) }) { self.fov = v }
                        self.append(L("⚙︎ Ajustes desde el Quest: %ld×%ld por ojo · %ld Hz · %ld Mbps", self.eye, self.eye, self.fps, self.mbps))
                        if self.serverRunning { self.restartServer() }
                    }
                    continue
                }
                // Un juego con calidad propia (o que vuelve a la general): reiniciar con esa y después abrirlo
                if txt.contains("\"playgame\""), local, let o = try? JSONSerialization.jsonObject(with: Data(txt.utf8)) as? [String: Any],
                   let e = o["eye"] as? Int, let f = o["fps"] as? Int, let mb = o["mbps"] as? Int, let fv = o["fov"] as? String {
                    // VRmin: aceptar también los id propios «p-…» (juegos_propios.json).
                    // Antes sólo se admitían dígitos (Steam): al cambiar la calidad de un
                    // juego propio se reiniciaba el servidor y «guard let id» devolvía
                    // nil, así que el juego nunca se abría desde el menú.
                    let id = (o["id"] as? String).flatMap { !$0.isEmpty ? $0 : nil }   // sin id: el juego ya está abierto
                    DispatchQueue.main.async { self?.playWith(id: id, name: o["name"] as? String ?? "", eye: e, fps: f, mbps: mb, fov: fv) }
                    continue
                }
                guard txt.contains("\"start\"") else { continue }
                DispatchQueue.main.async {
                    guard let self, !self.serverRunning else { return }
                    self.append(L("▶︎ El Quest pidió conectarse: encendiendo el servidor"))
                    self.startServer()
                }
            }
        }
    }

    // MARK: Servidor
    func startServer() {
        saveLiveVR()
        guard !changingStorage, server == nil else { return }
        gamePortReady = false
        killLeftovers()   // por si quedó algo abierto de una vez anterior (ocupando los puertos)
        writeMicFile()
        writeEngineFile()
        append(L("▶︎ Encendiendo el servidor · %ld×%ld por ojo · %ld Hz · %ld Mbps", runEye, runEye, runFps, runMbps) + (audioMac ? L(" · sonido también en la Mac") : ""))
        let p = makeProcess(["/bin/bash", res.appendingPathComponent("servidor.sh").path], tag: "srv",
                            extraEnv: ["VR_ALVR_IP": hasALVR ? alvrIP : "", "VR_VOILE": hasVoile ? "1" : "", "VR_FPS": "\(runFps)", "VR_EYE": "\(runEye)", "VR_MBPS": "\(runMbps)",
                                       "VR_AUDIO_MAC": audioMac ? "1" : "0", "VR_AUDIO": audioOnlyMac ? "0" : "1",
                                       "VR_CABLE_ONLY": cableOnly ? "1" : "0", "VR_FOV": runFov, "VR_CODEC": codec,
                                       "VR_MIC": micSource == "quest" ? "quest" : "",
                                       "VR_GEN_EYE": "\(eye)", "VR_GEN_FPS": "\(fps)", "VR_GEN_MBPS": "\(mbps)", "VR_GEN_FOV": fov])
        stopRequested = false
        p.terminationHandler = { [weak self] pr in
            DispatchQueue.main.async {
                guard let self else { return }
                if pr.terminationStatus != 0 && !self.stopRequested {
                    self.crashNote = L("El servidor de VRmin se cerró de golpe. Armá un reporte así lo revisamos.")
                }
                self.gamePortReady = false; self.server = nil; self.serverRunning = false; self.questConnected = false; self.vigiaActive = false
                self.questURL = nil; self.statsLine = ""; self.audioOK = false; self.desktopAudioSignal=false; self.headsetMicStreaming=false; self.desktopVideoStarted=false; self.pendingRestart = false
                self.append(L("■ Servidor detenido"))
                self.updateAwake()
                if self.restartAfterStop { self.restartAfterStop = false; self.startServer() }
            }
        }
        do { try p.run(); server = p; serverRunning = true; runningWith = settingsKey; pendingRestart = false; updateAwake() }
        catch { append(L("No se pudo encender el servidor: %@", error.localizedDescription)) }
    }

    // MARK: Grabar (por ejemplo, para un trailer): la pantalla de la Mac y, por el cable, lo que se ve en el visor
    @Published var recording = false
    @Published var recSince = Date()
    /// Ajustes avanzados de cada juego (los mismos que en el Quest): perfiles_juegos.json en la carpeta de datos.
    /// "" = todos los juegos; si no, la carpeta de Steam del juego. El renderizador lo vuelve a leer cuando cambia.
    struct AdvP: Codable, Equatable { var scale: Double?; var auto: Bool?; var fovk: Double?; var index: Bool?; var vive: Bool?
                                      var eye: Int?; var fps: Int?; var mbps: Int?; var fov: String? }   // (calidad propia, se elige en el Quest)
    @Published var adv: [String: AdvP] = [:]
    private var advFile: URL { data.appendingPathComponent("perfiles_juegos.json") }
    func loadAdv() { adv = (try? JSONDecoder().decode([String: AdvP].self, from: Data(contentsOf: advFile))) ?? [:] }
    func setAdv(_ key: String, _ change: (inout AdvP) -> Void) {
        loadAdv()
        var p = adv[key] ?? AdvP(); change(&p); adv[key] = p
        if let d = try? JSONEncoder().encode(adv) { try? d.write(to: advFile) }
    }
    func resetAdv(_ key: String) {
        loadAdv(); adv[key] = nil
        if let d = try? JSONEncoder().encode(adv) { try? d.write(to: advFile) }
    }

    /// Grabar también el visor (por el cable); si no, solo el escritorio de la Mac
    @Published var recQuest = UserDefaults.standard.object(forKey: "recQuest") as? Bool ?? true {
        didSet { UserDefaults.standard.set(recQuest, forKey: "recQuest") }
    }
    var recDir: URL { FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Movies/VRmin") }
    private var recStop: URL { data.appendingPathComponent("grabar.parar") }
    func toggleRecording() {
        if recording {   // grabar.sh termina al ver este archivo (y guarda todo)
            FileManager.default.createFile(atPath: recStop.path, contents: nil)
            append(L("Terminando la grabación…"))
            return
        }
        try? FileManager.default.removeItem(at: recStop)
        let adb = (recQuest && adbInstalled && adbState == "device") ? adbPath.path : ""
        let p = makeProcess(["/bin/bash", res.appendingPathComponent("grabar.sh").path, adb, recDir.path, recStop.path], tag: "task")
        p.terminationHandler = { [weak self] _ in
            DispatchQueue.main.async { self?.recording = false; self?.append(L("Grabación guardada en Películas › VRmin")) }
        }
        do { try p.run(); recording = true; recSince = Date() }
        catch { append(L("No se pudo ejecutar %@: %@", "grabar.sh", error.localizedDescription)) }
    }
    func openRecordings() {
        try? FileManager.default.createDirectory(at: recDir, withIntermediateDirectories: true)
        NSWorkspace.shared.open(recDir)
    }

    /// «Solo Modo Centinela»: enciende el servidor y abre VRmin en el visor (por el cable) directo en el Modo Centinela
    func startVigiaOnly() {
        if !serverRunning { startServer() }
        let name = (Host.current().localizedName ?? "Mac").replacingOccurrences(of: "\"", with: "")
        run(L("Modo Centinela"), "vigia_quest.sh", [name], exclusive: false)
    }

    func restartServer() {
        guard server != nil else { startServer(); return }
        restartAfterStop = true
        stopServer()
    }

    func stopServer(wait: Bool = false) {
        guard let p = server else { return }
        stopRequested = true
        p.terminate()   // servidor.sh cierra servidor y renderizador al recibir esta señal
        // (por si quedó el Modo Centinela: el sensor de proximidad del visor vuelve a la normalidad)
        if adbState == "device" {
            let a = adbPath.path.replacingOccurrences(of: "'", with: "'\\''")
            let cmd = "'\(a)' shell am broadcast -a com.oculus.vrpowermanager.automation_disable"
            if wait { shell(cmd, timeout: 2) } else { DispatchQueue.global(qos: .utility).async { [weak self] in self?.shell(cmd) } }
        }
        if wait {
            for _ in 0..<30 where p.isRunning { Thread.sleep(forTimeInterval: 0.1) }
            killLeftovers()
        }
    }

    // MARK: Tareas (un script a la vez)
    func run(_ title: String, _ script: String, _ args: [String] = [], exclusive: Bool = true, then: (() -> Void)? = nil) {
        guard !changingStorage else { return }
        if script=="instalar_motor.sh" || script=="instalar_steam.sh" {
            if let free=HostStorage.available(storage), free<2_000_000_000 {
                let warning=NSAlert()
                warning.messageText=L("Queda poco espacio para instalar")
                warning.informativeText=ByteCountFormatter.string(fromByteCount:free,countStyle:.file)+" · "+storage.path
                warning.addButton(withTitle:L("Cancelar")); warning.addButton(withTitle:L("Continuar"))
                if warning.runModal() != .alertSecondButtonReturn { return }
            }
        }
        if exclusive {
            guard busyTask == nil else { return }
            busyTask = title
        }
        append("▶︎ \(title)")
        let p = makeProcess(["/bin/bash", res.appendingPathComponent(script).path] + args, tag: "task")
        p.terminationHandler = { [weak self] pr in
            DispatchQueue.main.async {
                guard let self else { return }
                self.append(pr.terminationStatus == 0 ? L("✓ %@: listo", title) : L("✗ %@: terminó con un error (código %ld)", title, Int(pr.terminationStatus)))
                if pr.terminationStatus != 0 { self.taskFailures += 1 }
                if exclusive { self.busyTask = nil }
                self.refresh()
                if pr.terminationStatus == 0 { then?() }
            }
        }
        do { try p.run() }
        catch { append(L("No se pudo ejecutar %@: %@", script, error.localizedDescription)); if exclusive { busyTask = nil } }
    }

    // MARK: Runtime de VR por juego
    private func python(_ args: [String]) -> Data? {
        let p = Process()
        // (el Python que viene en la app: el de /usr/bin pide instalar las herramientas de Apple)
        let propio = res.appendingPathComponent("python/bin/python3")
        p.executableURL = FileManager.default.isExecutableFile(atPath: propio.path) ? propio : URL(fileURLWithPath: "/usr/bin/python3")
        p.arguments = [res.appendingPathComponent("vrjuegos.py").path] + args
        var env = ProcessInfo.processInfo.environment
        env["QVB_DATA"] = data.path
        env["VRMIN_LANG"] = idioma()
        if env["SSL_CERT_FILE"] == nil { env["SSL_CERT_FILE"] = "/etc/ssl/cert.pem" }   // (su Python no trae certificados)
        p.environment = env
        let out = Pipe()
        p.standardOutput = out
        p.standardError = FileHandle.nullDevice
        guard (try? p.run()) != nil else { return nil }
        let d = out.fileHandleForReading.readDataToEndOfFile()
        p.waitUntilExit()
        return p.terminationStatus == 0 ? d : nil
    }

    /// Lee (en segundo plano) qué API de VR usa cada juego y qué runtime le toca
    func loadVR() {
        DispatchQueue.global(qos: .utility).async { [weak self] in
            guard let self, let d = self.python(["listar"]), let l = try? JSONDecoder().decode(VRLista.self, from: d) else { return }
            var map: [String: VRJuego] = [:]
            for j in l.juegos { map[j.id] = j }
            DispatchQueue.main.async { if map != self.vr { self.vr = map }; self.steamVRInstalado = l.steamvr }
        }
    }

    /// Guarda una elección para un juego (runtime, lanzar, estado, diagnostico…) y vuelve a leer
    func setVR(_ id: String, _ key: String, _ value: String) {
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            guard let self else { return }
            _ = self.python(["poner", id, key, value])
            DispatchQueue.main.async { self.loadVR() }
        }
    }

    func redetect(_ id: String) {
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            _ = self?.python(["detectar", id])
            DispatchQueue.main.async { self?.loadVR() }
        }
    }

    /// «Algo anda mal»: un .zip en el Escritorio con los registros (también se pide desde el Quest)
    /// Revisa el Wi-Fi de la Mac (banda, señal, velocidad) y dice qué conviene cambiar para jugar sin cortes
    @Published var wifiNote: String? = nil
    func checkWiFi() {
        guard let i = CWWiFiClient.shared().interface(), i.powerOn(), let ch = i.wlanChannel() else {
            wifiNote = L("La Mac no está usando Wi-Fi. Si está conectada por cable al router, es lo mejor para jugar.")
            return
        }
        let banda = ch.channelBand.rawValue == 1 ? L("2,4 GHz") : ch.channelBand.rawValue == 3 ? "6 GHz" : "5 GHz"
        let rssi = i.rssiValue(), mbps = Int(i.transmitRate())
        var r = [L("Wi-Fi de la Mac: %@, señal %d dBm, %d Mbps.", banda, rssi, mbps)]
        if ch.channelBand.rawValue == 1 { r.append(L("2,4 GHz es lento y con interferencias: conectá la Mac y el Quest a la red de 5 GHz de tu router.")) }
        if rssi < -67 { r.append(L("La señal es débil: acercá la Mac al router, o conectala por cable.")) }
        else if mbps > 0 && mbps < 300 { r.append(L("La velocidad es baja: acercá la Mac al router, o conectala por cable.")) }
        if r.count == 1 { r.append(L("Está bien para jugar. El Quest también tiene que estar en el mismo router, en 5 GHz.")) }
        r.append(L("Lo mejor: la Mac por cable al router y el Quest por Wi-Fi 5 GHz, en la misma habitación que el router."))
        wifiNote = r.joined(separator: "\n")
    }

    func report() {
        let f = data.appendingPathComponent("logs/vrmin_host.log")
        try? (log.joined(separator: "\n") + "\n").write(to: f, atomically: true, encoding: .utf8)
        run(L("Juntando un reporte"), "reporte.sh", [f.path], exclusive: false)
    }

    /// Agrega un juego de fuera de Steam (su .exe) a la Biblioteca
    func addLocalGame(_ exe: URL) {
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            guard let self else { return }
            let ok = self.python(["agregar", exe.path, ""]) != nil
            DispatchQueue.main.async {
                self.append(ok ? L("Juego agregado: %@", exe.lastPathComponent) : L("No se pudo agregar %@ (tiene que ser un .exe o un .bat de Windows)", exe.lastPathComponent))
                self.refresh()
            }
        }
    }
    /// Lo saca de la Biblioteca (el juego no se borra)
    func removeLocalGame(_ g: SteamGame) {
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            _ = self?.python(["quitar", g.id])
            DispatchQueue.main.async { self?.refresh() }
        }
    }
    /// Le pide a Steam que lo desinstale (Steam pregunta antes)
    func uninstallGame(_ g: SteamGame) {
        uninstalling[g.id] = Date()
        run(L("Desinstalando %@", g.name), "instalar_juego.sh", [g.id, g.name, "desinstalar"], exclusive: false)
    }
    /// Steam revisa los archivos del juego y baja solo los que faltan o están dañados
    func verifyGame(_ g: SteamGame) {
        run(L("Verificando %@", g.name), "instalar_juego.sh", [g.id, g.name, "validate"], exclusive: false)
    }
    /// Esta vez sin VR, en una ventana de la Mac (sin el Quest)
    func playOnMac(_ g: SteamGame) {
        if !steamRunning && g.exe == nil { append(L("Primero abrí Steam y esperá a ver tu biblioteca.")); return }
        run(L("Abriendo %@ en la Mac", g.name), "jugar.sh", [g.id, "--en-la-mac"], exclusive: false)
    }
    func gameLogs(_ g: SteamGame) { run(L("Juntando registros de %@", g.name), "registros_juego.sh", [g.id], exclusive: false) }

    /// Abre un juego con su calidad (la propia o la general): si no es la que corre, reinicia el servidor antes
    private func playWith(id: String?, name: String, eye e: Int, fps f: Int, mbps mb: Int, fov fv: String) {
        let general = e == eye && f == fps && mb == mbps && fv == fov
        gameQ = general ? nil : (e, f, mb, fv)
        append(L("⚙︎ Calidad para %@: %ld×%ld por ojo · %ld Hz · %ld Mbps (reiniciando el servidor)", name, runEye, runEye, runFps, runMbps))
        restartServer()
        guard let id else { return }
        DispatchQueue.main.asyncAfter(deadline: .now() + 6) { [weak self] in
            if id == "438100", self?.hasVoile == true { self?.vrchat("play"); return }
            self?.run(L("Abriendo %@", name), "jugar.sh", [id], exclusive: false)
        }
    }

    func play(_ g: SteamGame) {
        if g.id == "438100", hasVoile { vrchat("play"); return }
        if !serverRunning {   // se enciende solo y el juego se abre cuando está listo
            startServer()
            DispatchQueue.main.asyncAfter(deadline: .now() + 4) { [weak self] in if self?.serverRunning == true { self?.play(g) } }
            return
        }
        if !steamRunning && g.exe == nil { append(L("Primero abrí Steam y esperá a ver tu biblioteca.")); return }
        // ¿Este juego quiere otra calidad que la que corre ahora?
        loadAdv()
        let q = adv[g.installdir]
        let e = q?.eye ?? eye, f = q?.fps ?? fps, mb = q?.mbps ?? mbps, fv = q?.fov ?? fov
        if e != runEye || f != runFps || mb != runMbps || fv != runFov {
            playWith(id: g.id, name: g.name, eye: e, fps: f, mbps: mb, fov: fv); return
        }
        let dir = g.exe.map { URL(fileURLWithPath: $0).deletingLastPathComponent() } ?? (g.library ?? steamapps).appendingPathComponent("common/\(g.installdir)")
        let args = [g.id]   // el runtime y los argumentos los decide jugar.sh (perfil del juego)
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let fixed = g.id == "438100" ? [] : fixSteamVRBindings(gameDir: dir)
            DispatchQueue.main.async {
                guard let self else { return }
                for f in fixed { self.append(L("Arreglo de compatibilidad aplicado: %@ (original guardado como .qvb-original)", f)) }
                self.run(L("Abriendo %@", g.name), "jugar.sh", args, exclusive: false)
            }
        }
    }

    /// SteamVR real en el visor, sin juego (como al ponerse un Valve Index): su sala y su menú, con la biblioteca de Steam
    func openSteamVR() {
        if !serverRunning {   // (la imagen de SteamVR llega al visor por el servidor: se enciende y después se abre)
            startServer()
            DispatchQueue.main.asyncAfter(deadline: .now() + 4) { [weak self] in if self?.serverRunning == true { self?.openSteamVR() } }
            return
        }
        run(L("Abriendo SteamVR"), "abrir_steamvr.sh", exclusive: false)   // (si Steam está cerrado, lo abre primero)
    }
    func closeSteamVR() { run(L("Cerrando SteamVR"), "abrir_steamvr.sh", ["--cerrar"], exclusive: false) }
    /// Le pide al Steam de VRmin que instale SteamVR (si Steam está cerrado, lo abre primero)
    func installSteamVR() { run(L("Instalando SteamVR"), "instalar_steamvr.sh", exclusive: false) }
    /// Instalar un juego (desde la Tienda): primero se pregunta dónde (InstallWhereSheet)
    func installGame(_ id: String, _ name: String) {
        // (con el motor a medias, Steam no termina de bajar el juego: queda como «instalación fallida» y hay que
        //  verificarlo. Primero se completa el motor y después se pregunta dónde instalarlo)
        if !engineReady {
            append(L("Antes de instalar %@ hay que completar el motor: se completa y después se instala", name))
            run(L("Instalando el motor"), "instalar_motor.sh") { [weak self] in
                guard let self, self.engineReady else { return }
                self.installAsk = InstallAsk(id: id, name: name)
            }
            return
        }
        installAsk = InstallAsk(id: id, name: name)
    }
    /// Le pide al Steam de VRmin que lo instale en esa carpeta (una biblioteca de Steam, o una nueva que se suma)
    func installGame(_ id: String, _ name: String, into folder: URL) {
        // (un disco de Time Machine, por ejemplo, se ve pero no deja escribir)
        guard FileManager.default.isWritableFile(atPath: folder.path) else {
            let w = NSAlert()
            w.messageText = L("No se puede instalar en «%@»", folder.lastPathComponent)
            w.informativeText = L("macOS no deja escribir ahí. Si es el disco de Time Machine, agregale un volumen para los juegos con Utilidad de Discos (Edición › Agregar volumen APFS; no borra nada). Si no, fijate que VRmin Host tenga permiso en Ajustes del Sistema › Privacidad y seguridad › Archivos y carpetas.")
            w.runModal()
            return
        }
        run(L("Instalando %@", name), "instalar_juego.sh", [id, name, "install", folder.path], exclusive: false)
    }
    /// Pausar, seguir o cancelar una descarga de Steam (Steam se reinicia de fondo: ver descarga.sh)
    func pauseDownload(_ d: SteamDownload) {
        run(d.paused ? L("Siguiendo la descarga de %@", d.name) : L("Pausando la descarga de %@", d.name), "descarga.sh", [d.id, d.paused ? "seguir" : "pausar"], exclusive: false)
    }
    func cancelDownload(_ d: SteamDownload) { run(L("Cancelando la descarga de %@", d.name), "descarga.sh", [d.id, "cancelar"], exclusive: false) }

    /// Cierra ese juego a la fuerza (si no responde): primero le pide que se cierre y, si no, lo termina
    func forceClose(_ g: SteamGame) {
        run(L("Cerrando %@", g.name), "cerrar_juego.sh", [g.installdir], exclusive: false)
    }

    func importGame(_ g: SteamGame) {
        run(L("Importando %@ desde %@", g.name, g.origenNombre), "importar_gamehub.sh", [g.id] + (g.origen.map { [$0.path] } ?? []))
    }

    func closeAll(then: (() -> Void)? = nil) {
        append(L("▶︎ Cerrando Steam y los juegos"))
        DispatchQueue.global().async { [weak self] in
            guard let self else { return }
            self.shell("QVB_DATA='\(self.data.path)' bash '\(self.res.appendingPathComponent("cerrar.sh").path)'")
            DispatchQueue.main.async { self.steamStuck = false; self.append(L("■ Steam y juegos cerrados")); self.refresh(); then?() }
        }
    }

    /// Steam trabado: cerrarlo a la fuerza y volver a abrirlo
    func restartSteam() {
        closeAll { [weak self] in self?.run(L("Abriendo Steam"), "abrir_steam.sh") }
    }

    func openLogs() {
        let logs = data.appendingPathComponent("logs")
        try? FileManager.default.createDirectory(at: logs, withIntermediateDirectories: true)
        NSWorkspace.shared.open(logs)
    }
    var storage: URL { data.resolvingSymlinksInPath() }
    private(set) var changingStorage = false
    func openData() { NSWorkspace.shared.open(storage) }

    func chooseStorage(reset: Bool = false) {
        guard busyTask == nil, !changingStorage else { return }
        var folder: URL?
        var existing = false
        if !reset {
            let panel = NSOpenPanel()
            panel.canChooseFiles = false
            panel.canChooseDirectories = true
            panel.canCreateDirectories = true
            panel.message = L("Elegí una carpeta vacía para crear QuestVRBridge o una carpeta de VRmin que ya tenga datos.")
            guard panel.runModal() == .OK, let selected = panel.url else { return }
            folder = selected
            do { existing = try HostStorage.check(selected, anchor: data) }
            catch { NSAlert(error: error).runModal(); return }
        }
        let alert = NSAlert()
        alert.messageText = L("Cambiar carpeta de datos")
        let path = folder.map { existing ? $0.path : $0.appendingPathComponent("QuestVRBridge").path } ?? data.path
        alert.informativeText = path + "\n\n" + L("Se cerrarán el servidor, Steam y los juegos. Se conservará la carpeta anterior. La copia puede tardar varios minutos.") + (existing ? "\n" + L("Usá solo datos de confianza. VRmin ejecutará el motor de esa carpeta.") : "")
        alert.addButton(withTitle: L("Cancelar"))
        alert.addButton(withTitle: existing ? L("Usar estos datos") : L("Copiar datos"))
        if !existing { alert.addButton(withTitle: L("Empezar de nuevo")) }
        let response = alert.runModal()
        guard response == .alertSecondButtonReturn || response == .alertThirdButtonReturn, busyTask == nil else { return }
        let mode: HostStorage.Mode = existing ? .reuse : response == .alertSecondButtonReturn ? .copy : .fresh
        changingStorage = true
        timer?.invalidate()
        let progress = NSAlert()
        progress.messageText = L("Cambiando carpeta de datos…")
        progress.informativeText = path
        let spinner = NSProgressIndicator(frame: NSRect(x: 0, y: 0, width: 260, height: 16))
        spinner.isIndeterminate = true
        spinner.startAnimation(nil)
        progress.accessoryView = spinner
        progress.addButton(withTitle: L("Esperá…")).isEnabled = false
        progress.window.standardWindowButton(.closeButton)?.isEnabled = false
        let anchor = data, target = folder
        var result: Result<URL, Error>?
        DispatchQueue.main.async { [self] in
            stopServer(wait: true)
            killAllHelpers()
            let shutdown = steamShutdown()
            DispatchQueue.global(qos: .userInitiated).async {
                let outcome = Result {
                    try shutdown.run()
                    shutdown.waitUntilExit()
                    guard shutdown.terminationStatus == 0 else { throw HostStorage.invalid() }
                    return try HostStorage.change(anchor: anchor, folder: target, mode: mode)
                }
                DispatchQueue.main.async {
                    result = outcome
                    NSApp.abortModal()
                }
            }
        }
        while result == nil { progress.runModal() }
        let done = NSAlert()
        guard let result else { return }
        switch result {
        case .success(let previous):
            UserDefaults.standard.set(storage.path, forKey: "storageDir")
            // Al terminar con _exit no se ejecuta el cierre normal de AppKit.
            UserDefaults.standard.synchronize()
            done.messageText = L("Carpeta actualizada")
            done.informativeText = storage.path + "\n\n" + L("Datos anteriores en %@. Verificá la copia antes de borrarlos.", previous.path)
        case .failure(let error):
            done.messageText = L("Se mantiene la carpeta anterior")
            done.informativeText = error.localizedDescription
        }
        done.addButton(withTitle: L("Volver a abrir VRmin Host"))
        done.addButton(withTitle: L("Salir"))
        if done.runModal() == .alertFirstButtonReturn {
            let process = Process()
            process.executableURL = URL(fileURLWithPath: "/usr/bin/open")
            process.arguments = ["-n", Bundle.main.bundlePath]
            do { try process.run() } catch { NSAlert(error: error).runModal() }
        }
        _exit(0)
    }

    func openRuntimeLog() {
        if FileManager.default.fileExists(atPath: runtimeLog.path) { NSWorkspace.shared.open(runtimeLog) }
        else { append(L("Todavía no hay registro del runtime (se crea al abrir un juego VR).")) }
    }
}


// MARK: - Estilo (el mismo de la app del Quest: grafito + ámbar)
// One surface system for the main window, sheets, store and game settings.
struct HostPanel: ViewModifier {
    var radius: CGFloat
    var featured: Bool
    func body(content: Content) -> some View {
        let shape = RoundedRectangle(cornerRadius: radius, style: .continuous)
        content.background {
            shape.fill(LinearGradient(colors: [featured ? Theme.amber.opacity(0.16) : Color.white.opacity(0.085),
                Color.white.opacity(0.042)], startPoint: .topLeading, endPoint: .bottomTrailing))
                .overlay(shape.strokeBorder(LinearGradient(colors: [.white.opacity(0.19), Theme.line],
                    startPoint: .top, endPoint: .bottom), lineWidth: 0.8))
                .shadow(color: .black.opacity(0.13), radius: 5, y: 3)
        }
    }
}
extension View {
    func hostPanel(_ radius: CGFloat = 20, featured: Bool = false) -> some View {
        modifier(HostPanel(radius: radius, featured: featured))
    }
    func hostSelection(_ selected: Bool) -> some View {
        foregroundStyle(selected ? Theme.amberText : Theme.text2)
            .background(Capsule().fill(selected ? Theme.amber.opacity(0.16) : .clear))
            .overlay(Capsule().strokeBorder(selected ? Theme.amber.opacity(0.26) : .clear, lineWidth: 0.8))
            .accessibilityAddTraits(selected ? .isSelected : [])
    }
}
enum Theme {
    static var canvas: LinearGradient {
        LinearGradient(colors: [Color(red: 0.172, green: 0.153, blue: 0.135), bg,
            Color(red: 0.092, green: 0.102, blue: 0.123)], startPoint: .topLeading, endPoint: .bottomTrailing)
    }
    static let bg = Color(red: 20 / 255, green: 20 / 255, blue: 22 / 255)
    static let card = Color.white.opacity(0.06)   // (vidrio, como las ventanas del visor)
    static let line = Color.white.opacity(0.08)
    static let text = Color(red: 243 / 255, green: 243 / 255, blue: 244 / 255)
    static let text2 = Color(red: 243 / 255, green: 243 / 255, blue: 244 / 255).opacity(0.76)
    static let amber = Color(red: 230 / 255, green: 168 / 255, blue: 74 / 255)
    static let amberText = Color(red: 242 / 255, green: 194 / 255, blue: 122 / 255)
    static let amberDark = Color(red: 26 / 255, green: 19 / 255, blue: 8 / 255)
}

/// El visor del logo (grilla de 26×14: una píldora con el arco de la nariz abajo al medio)
struct VisorShape: Shape {
    func path(in r: CGRect) -> Path {
        let k = min(r.width / 26, r.height / 14)
        func p(_ x: CGFloat, _ y: CGFloat) -> CGPoint { CGPoint(x: r.minX + x * k, y: r.minY + y * k) }
        var path = Path()
        path.move(to: p(7, 0))
        path.addLine(to: p(19, 0))
        path.addArc(center: p(19, 7), radius: 7 * k, startAngle: .degrees(-90), endAngle: .degrees(90), clockwise: false)
        path.addLine(to: p(16.6, 14))
        path.addQuadCurve(to: p(9.4, 14), control: p(13, 7.2))
        path.addLine(to: p(7, 14))
        path.addArc(center: p(7, 7), radius: 7 * k, startAngle: .degrees(90), endAngle: .degrees(270), clockwise: false)
        path.closeSubpath()
        return path
    }
}

/// Logo: «VR» en negrita, «min» fino, el visor ámbar como punto de la «i», y «Host»
struct Logo: View {
    var size: CGFloat = 30
    var body: some View {
        HStack(alignment: .firstTextBaseline, spacing: size * 0.28) {
            HStack(alignment: .firstTextBaseline, spacing: 0) {
                Text("VR").font(.system(size: size, weight: .bold))
                Text("m").font(.system(size: size, weight: .ultraLight))
                Text("\u{0131}").font(.system(size: size, weight: .ultraLight))
                    .overlay(alignment: .top) {
                        VisorShape().fill(Theme.amber)
                            .frame(width: size * 0.53, height: size * 0.285)
                            .offset(y: size * 0.02)
                    }
                Text("n").font(.system(size: size, weight: .ultraLight))
            }
            .kerning(-size * 0.02)
            Text("Host").font(.system(size: size * 0.62, weight: .regular)).foregroundStyle(Theme.text2)
        }
        .foregroundStyle(Theme.text)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel("VRmin Host")
    }
}

/// Tarjeta de vidrio oscuro con título
struct Card<Content: View>: View {
    let title: String
    var icon: String? = nil
    @ViewBuilder var content: Content
    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack(spacing: 8) {
                if let icon { Image(systemName: icon).font(.system(size: 13, weight: .medium)).frame(width: 28, height: 28).foregroundStyle(Theme.amberText).background(Circle().fill(Theme.amber.opacity(0.12))) }
                Text(title).font(.system(size: 15, weight: .semibold, design: .rounded)).foregroundStyle(Theme.text)
            }
            content
        }
        .padding(16)
        .frame(maxWidth: .infinity, alignment: .topLeading)
        .hostPanel(20)
    }
}

/// Botón principal (ámbar) y secundario (gris translúcido), tipo píldora
struct Pill: ButtonStyle {
    var primary = false
    @Environment(\.isEnabled) private var enabled
    func makeBody(configuration c: Configuration) -> some View {
        c.label
            .font(.system(size: 13, weight: .semibold))
            .padding(.horizontal, 14).padding(.vertical, 7)
            .foregroundStyle(primary ? Theme.amberDark : Theme.text)
            .background(Capsule(style: .continuous).fill(primary ? Theme.amber.opacity(c.isPressed ? 0.8 : 1) : Color.white.opacity(c.isPressed ? 0.16 : 0.10)))
            .overlay(Capsule().strokeBorder(Color.white.opacity(primary ? 0.24 : 0.13), lineWidth: 0.7))
            .contentShape(Capsule())
            .opacity(enabled ? 1 : 0.4)
    }
}

/// Estado: lleno ámbar = listo, aro ámbar = a medias, gris = apagado
struct Dot: View {
    let on: Bool
    var warn = false
    var body: some View {
        ZStack {
            if on { Circle().fill(Theme.amber) }
            else if warn { Circle().strokeBorder(Theme.amber, lineWidth: 1.6) }
            else { Circle().fill(Color.white.opacity(0.22)) }
        }
        .frame(width: 9, height: 9)
    }
}

// MARK: - Vista
struct ContentView: View {
    @EnvironmentObject var m: AppModel
    @State private var showLog = false
    @State private var askReinstall = false
    @State private var showVigiaHelp = false
    @State private var tut: TutPresent? = nil   // tutorial o Ayuda en pantalla
    @State private var gameAdv: SteamGame? = nil   // ajustes de un juego (desde su menú)
    @State private var tab = "inicio"   // inicio, biblioteca, tienda o ajustes
    @State private var showNews = false   // las notas de cada versión

    var body: some View {
        Group {
            if tab == "ajustes" { SettingsView(onBack: { tab = "inicio" }) }
            else if tab == "biblioteca" { LibraryView(gameAdv: $gameAdv, onBack: { tab = "inicio" }) }
            else { mainView }
        }
        .ignoresSafeArea(.container, edges: .top)   // (sin la franja vacía arriba: el contenido llega hasta el borde)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
        .background(Theme.canvas.ignoresSafeArea())
        .foregroundStyle(Theme.text)
        .tint(Theme.amber)
        .sheet(item: $tut) { p in TutorialSheet(p: p) }
        .sheet(isPresented: $showNews) { WhatsNewSheet().environmentObject(m) }
        .sheet(item: $gameAdv) { g in GameSettingsSheet(game: g).environmentObject(m) }
        .sheet(item: $m.installAsk) { a in InstallWhereSheet(ask: a).environmentObject(m) }
        .onAppear {   // la bienvenida, la primera vez
            if Tutoriales.enabled("bienvenida"), let t = Tutoriales.find("bienvenida") {
                UserDefaults.standard.set(true, forKey: "tutNo_bienvenida")   // (una sola vez; sigue en la Ayuda)
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.6) { tut = TutPresent(tut: t, auto: true) }
            }
        }
        .overlay { pairOverlay }
    }

    private var mainView: some View {
        // Como visionOS: una barra lateral con las secciones a la izquierda y el contenido en tarjetas de vidrio
        HStack(spacing: 0) {
            sidebar
            Rectangle().fill(Theme.line).frame(width: 1)
            VStack(spacing: 0) {
                if m.crashNote != nil || m.memoryWarning != nil || m.askWorked != nil || needsSignIn {
                    notices.padding(.horizontal, 24).padding(.top, 20)
                }
                switch tab {
                case "tienda": StoreView()
                default:
                    // (toda la pestaña se desplaza: así los juegos se ven enteros, sin una lista chica con su propia barra)
                    ScrollView {
                    VStack(alignment: .leading, spacing: 14) {
                        statusCard
                        // (lo que está abierto ahora, primero: para cerrarlo si no responde)
                        if !openNow.isEmpty { playingCard }
                        prepCard
                        if m.gptkIncluded { engineCard }
                        cableCard
                        recordCard
                        logSection
                    }
                    .padding(24).padding(.top, 14)
                    }
                }
            }
            .padding(.top, 14)
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
        }
    }

    @ViewBuilder private var pairOverlay: some View {
            if let code = m.pairCode {
                ZStack {
                    Color.black.opacity(0.55).ignoresSafeArea()
                    VStack(spacing: 14) {
                        Image(systemName: "lock.shield").font(.system(size: 34)).foregroundStyle(Theme.amber)
                        Text(L("Emparejar un Quest")).font(.system(size: 20, weight: .bold))
                        Text(L("Escribí este código en el Quest para permitirle usar esta Mac:"))
                            .font(.callout).foregroundStyle(Theme.text2).multilineTextAlignment(.center)
                        Text(code.map { String($0) }.joined(separator: " "))
                            .font(.system(size: 44, weight: .bold, design: .monospaced)).foregroundStyle(Theme.amberText)
                        Text(L("Vence en 5 minutos. Si no lo pediste vos, cerrá este aviso y no lo compartas."))
                            .font(.caption).foregroundStyle(Theme.text2).multilineTextAlignment(.center)
                        Button(L("Cerrar")) { m.pairCode = nil }.buttonStyle(Pill())
                    }
                    .padding(28).frame(width: 380)
                    .hostPanel(26, featured: true)
                    .background(Theme.bg, in: RoundedRectangle(cornerRadius: 26, style: .continuous))
                    .shadow(color: .black.opacity(0.35), radius: 24, y: 12)
                }
            }
    }

    // La barra lateral: el logo, las secciones y, abajo, lo que se usa poco (actualizar, ayuda, Ko-fi)
    private func navItem(_ id: String, _ title: String, _ icon: String) -> some View {
        Button { tab = id } label: {
            HStack(spacing: 10) {
                Image(systemName: icon).frame(width: 20)
                Text(title).font(.system(size: 14, weight: tab == id ? .semibold : .regular))
                Spacer()
            }
            .padding(.horizontal, 12).padding(.vertical, 8)
            .hostSelection(tab == id)

            .contentShape(Capsule())
        }
        .buttonStyle(.plain)
    }
    private func sideButton(_ title: String, _ icon: String, _ act: @escaping () -> Void) -> some View {
        Button(action: act) {
            HStack(spacing: 10) {
                Image(systemName: icon).frame(width: 20)
                Text(title).font(.system(size: 13))
                Spacer()
            }
            .padding(.horizontal, 12).padding(.vertical, 7)
            .foregroundStyle(Theme.text2)
            .contentShape(Capsule())
        }
        .buttonStyle(.plain)
    }
    private var sidebar: some View {
        VStack(alignment: .leading, spacing: 4) {
            VStack(alignment: .leading, spacing: 2) {
                Logo(size: 24)
                Text("v" + (Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? ""))
                    .font(.caption).foregroundStyle(Theme.text2)
                    .help(L("Versión de VRmin Host"))
            }
            .padding(.horizontal, 12).padding(.top, 34).padding(.bottom, 14)
            navItem("inicio", L("Inicio"), "house")
            navItem("biblioteca", L("Biblioteca"), "gamecontroller")
            navItem("tienda", L("Tienda"), "bag")
            navItem("ajustes", L("Ajustes"), "slider.horizontal.3")
            Spacer()
            if let t = m.busyTask {   // (lo que se está haciendo, se ve en cualquier sección)
                HStack(spacing: 8) {
                    ProgressView().controlSize(.small)
                    Text(t).font(.caption).foregroundStyle(Theme.text2).lineLimit(2)
                }
                .padding(.horizontal, 12).padding(.bottom, 8)
            }
            if let n = m.newHost {
                Button { m.updateHost() } label: {
                    Label(m.hostBack ? L("Volver a la %@ (estable)", n.version) : L("Actualizar a la %@", n.version),
                          systemImage: m.hostBack ? "arrow.uturn.backward.circle.fill" : "arrow.down.circle.fill")
                        .frame(maxWidth: .infinity)
                }
                    .buttonStyle(Pill(primary: true)).disabled(m.busyTask != nil)
                    .help(m.hostBack ? L("Tenés una versión beta y elegiste solo versiones estables: se baja la estable, se cierra esta y se abre la otra.")
                                     : L("Hay una versión nueva de VRmin Host: se baja, se cierra esta y se abre la nueva."))
                    .padding(.bottom, 6)
            }
            sideButton(L("Novedades"), "sparkles") { showNews = true }
            sideButton(L("Ayuda"), "questionmark.circle") { tut = TutPresent(tut: nil) }
            // Apoyar el proyecto (VRmin es gratis)
            sideButton(L("Apoyar en Ko-fi"), "cup.and.saucer") { NSWorkspace.shared.open(URL(string: "https://ko-fi.com/thevermin")!) }
                .help(L("VRmin es gratis. Si te sirve, podés invitarme un café en Ko-fi"))
        }
        .padding(.horizontal, 10).padding(.bottom, 14)
        .frame(width: 200)
        .frame(maxHeight: .infinity, alignment: .top)
        .background(Color.black.opacity(0.15))
    }

    /// Arriba de todo, grande: cómo está todo (el Quest, y si falta algo, el botón para hacerlo)
    private var engineCard: some View {
        Card(title: L("Motor gráfico"), icon: "cube.transparent") {
            HStack(spacing: 10) {
                Picker(L("Motor"), selection: Binding(get: { m.backend }, set: { m.setBackend($0) })) {
                    Text("DXMT").tag("dxmt")
                    Text("D3DMetal (GPTK 3)").tag("d3dmetal")
                }
                .pickerStyle(.segmented).labelsHidden().frame(width: 300)
                Spacer()
                if m.gptkIncluded && m.backend == "d3dmetal" && !m.gptkReady {
                    Button(L("Instalar GPTK 3")) { installEngine() }
                        .buttonStyle(Pill(primary: true)).disabled(m.busyTask != nil)
                }
            }
            Text(m.backend == "d3dmetal"
                 ? (m.gptkReady ? L("D3DMetal para inicio directo. SteamVR y los juegos abiertos desde Steam usan DXMT.") : L("Falta GPTK 3: elegí el DMG cuando lo instales."))
                 : L("DXMT es el motor original de VRmin."))
                .font(.caption).foregroundStyle(Theme.text2).fixedSize(horizontal: false, vertical: true)
            if m.pendingRestart {
                HStack {
                    Text(m.openGames.isEmpty
                         ? L("El cambio se aplica al reiniciar la conexión.")
                         : L("Hay un juego abierto: tocá «Aplicar» para cambiar el motor."))
                        .font(.caption).foregroundStyle(Theme.amberText).fixedSize(horizontal: false, vertical: true)
                    Spacer()
                    Button(L("Aplicar")) { m.restartServer() }.buttonStyle(Pill(primary: true))
                }
            }
        }
    }

    private func chooseGPTK3DMG(_ done: @escaping (URL?) -> Void) {
        let panel = NSOpenPanel()
        panel.title = L("Elegí el DMG de GPTK 3")
        panel.prompt = L("Elegir")
        panel.allowedContentTypes = [.diskImage]
        panel.canChooseFiles = true
        panel.canChooseDirectories = false
        panel.allowsMultipleSelection = false
        panel.begin { result in
            let url = result == .OK ? panel.url : nil
            DispatchQueue.main.async { done(url) }
        }
    }

    private func installEngine(reinstall: Bool = false) {
        guard m.busyTask == nil else { return }
        let title = reinstall ? L("Reinstalando el motor") : L("Instalando el motor")
        if m.gptkIncluded && m.backend == "d3dmetal" {
            chooseGPTK3DMG { url in
                guard let url else { return }
                var args: [String] = []
                if reinstall { args.append("--reinstalar") }
                args.append(url.path)
                m.run(title, "instalar_motor_d3dmetal.sh", args)
            }
        } else {
            m.run(title, "instalar_motor.sh", reinstall ? ["--reinstalar"] : [])
        }
    }

    private var statusCard: some View {
        // «Listo» solo si de verdad está todo: motor, Steam instalado y abierto. Si falta algo, el botón lo hace.
        let faltaGPTK = m.gptkIncluded && m.backend == "d3dmetal" && !m.gptkReady
        let falta = !m.rosetta && !m.engineReady ? L("Falta instalar Rosetta 2") : !m.engineReady ? L("Falta instalar el motor") : faltaGPTK ? L("Falta GPTK 3 (motor/gptk/gptk3)") : !m.steamInstalled ? L("Falta instalar Steam")
            : !m.steamRunning ? L("Falta abrir Steam") : m.steamStuck ? L("Steam se trabó") : nil
        let fix: (() -> Void)? = !m.rosetta && !m.engineReady ? { m.run(L("Instalando Rosetta 2"), "instalar_rosetta.sh") }
            : !m.engineReady || !m.openComposite || faltaGPTK ? { installEngine() }
            : !m.steamInstalled ? { m.run(L("Instalando Steam"), "instalar_steam.sh") }
            : !m.steamRunning ? { m.run(L("Abriendo Steam"), "abrir_steam.sh") }
            : m.steamStuck ? { m.restartSteam() } : nil
        return VStack(alignment: .leading, spacing: 14) {
            HStack(alignment: .center, spacing: 16) {
                ZStack {
                    Circle().fill(m.questConnected ? Theme.amber.opacity(0.22) : Color.white.opacity(0.08))
                    Image(systemName: m.questConnected ? "visionpro" : "wifi")
                        .font(.system(size: 24)).foregroundStyle(m.questConnected ? Theme.amberText : Theme.text2)
                }
                .frame(width: 56, height: 56)
                VStack(alignment: .leading, spacing: 4) {
                    Text(m.questConnected ? L("Quest conectado") : m.serverRunning ? L("Esperando al Quest") : L("Lista"))
                        .font(.system(size: 22, weight: .semibold))
                    Text(m.questConnected ? L("El Quest está usando esta Mac") : L("Abrí VRmin en el Quest y tocá Conectar"))
                        .font(.callout).foregroundStyle(Theme.text2)
                }
                Spacer()
            }
            if let falta {   // (lo que falta, con un solo botón para hacerlo)
                HStack(spacing: 10) {
                    Image(systemName: "exclamationmark.circle.fill").foregroundStyle(Theme.amber)
                    Text(falta).font(.system(size: 14, weight: .semibold))
                    Spacer()
                    if let fix { Button(L("Hacerlo ahora")) { fix() }.buttonStyle(Pill(primary: true)).disabled(m.busyTask != nil) }
                }
                .padding(12)
                .background(RoundedRectangle(cornerRadius: 16, style: .continuous).fill(Theme.amber.opacity(0.1)))
            }
            if m.cableOnly {   // (antes se elegía acá; ahora se elige en el Quest)
                HStack {
                    Label(L("Solo por cable USB-C (activado en esta Mac)"), systemImage: "cable.connector").font(.callout)
                    Spacer()
                    Button(L("Desactivar")) { m.cableOnly = false }.buttonStyle(Pill())
                }
            }
            if m.audioOK || !m.statsLine.isEmpty {
                HStack(spacing: 10) {
                    if m.audioOK {
                        Label(L("Sonido OK"), systemImage: "speaker.wave.2.fill").font(.caption).foregroundStyle(Theme.amberText)
                    }
                    if !m.statsLine.isEmpty {
                        Text(m.statsLine).font(.system(size: 11, design: .monospaced)).foregroundStyle(Theme.text2).lineLimit(2)
                    }
                }
            }
        }
        .padding(22)
        .frame(maxWidth: .infinity, alignment: .leading)
        .hostPanel(26, featured: true)
    }

    private func row<A: View>(_ title: String, _ ok: Bool, _ status: String, warn: Bool = false,
                              @ViewBuilder action: () -> A) -> some View {
        HStack(spacing: 10) {
            Dot(on: ok, warn: warn)
            VStack(alignment: .leading, spacing: 1) {
                Text(title).font(.system(size: 14, weight: .semibold)).lineLimit(1)
                Text(status).font(.caption).foregroundStyle(Theme.text2).lineLimit(3)
            }
            Spacer()
            action()
        }
    }

    /// Lo que hay que instalar una vez (en pasos numerados); cuando está todo, queda solo Steam
    private var setupDone: Bool { m.engineReady && m.openComposite && m.steamInstalled }
    private func step(_ n: Int, _ done: Bool) -> some View {
        ZStack {
            Circle().fill(done ? Theme.amber : Color.white.opacity(0.1)).frame(width: 22, height: 22)
            if done { Image(systemName: "checkmark").font(.system(size: 11, weight: .bold)).foregroundStyle(Theme.bg) }
            else { Text("\(n)").font(.system(size: 12, weight: .bold)) }
        }
    }
    private var prepCard: some View {
        Card(title: setupDone ? L("Steam") : L("Primera vez"), icon: setupDone ? "gamecontroller" : "list.number") {
            if !setupDone {
                let n = [m.engineReady && m.openComposite, m.steamInstalled, m.steamRunning].filter { $0 }.count
                ProgressView(value: Double(n), total: 3).tint(Theme.amber)
                Text(L("Paso %ld de 3 · se hace una sola vez", min(3, n + 1))).font(.caption).foregroundStyle(Theme.text2)
                if !m.rosetta && !m.engineReady {
                    HStack(spacing: 10) {
                        Image(systemName: "exclamationmark.circle.fill").foregroundStyle(Theme.amber).frame(width: 22)
                        VStack(alignment: .leading, spacing: 1) {
                            Text(L("Rosetta 2 de Apple")).font(.system(size: 14, weight: .semibold)).lineLimit(1)
                            Text(L("Falta: la necesita el motor (la Mac te pide tu contraseña)")).font(.caption).foregroundStyle(Theme.text2)
                        }
                        Spacer()
                        Button(L("Instalar")) { m.run(L("Instalando Rosetta 2"), "instalar_rosetta.sh") }
                            .buttonStyle(Pill(primary: true)).disabled(m.busyTask != nil)
                    }
                }
                HStack(spacing: 10) {
                    step(1, m.engineReady && m.openComposite)
                    VStack(alignment: .leading, spacing: 1) {
                        Text(L("Motor de juegos de Windows")).font(.system(size: 14, weight: .semibold)).lineLimit(1)
                        Text(!m.engineReady ? L("Sin instalar (≈270 MB)") : m.gptkIncluded && m.backend == "d3dmetal" && !m.gptkReady ? L("Falta GPTK 3 en motor/gptk/gptk3")
                             : (m.openComposite ? L("Instalado") : L("Falta una parte (OpenComposite)")))
                            .font(.caption).foregroundStyle(Theme.text2)
                    }
                    Spacer()
                    if !(m.engineReady && m.openComposite) || (m.gptkIncluded && m.backend == "d3dmetal" && !m.gptkReady) {
                        Button(m.engineReady ? L("Completar") : L("Instalar")) { installEngine() }
                            .buttonStyle(Pill(primary: true)).disabled(m.busyTask != nil)
                    }
                }
                HStack(spacing: 10) {
                    step(2, m.steamInstalled)
                    VStack(alignment: .leading, spacing: 1) {
                        Text(L("Steam para Windows")).font(.system(size: 14, weight: .semibold)).lineLimit(1)
                        Text(m.steamInstalled ? L("Instalado") : L("Sin instalar")).font(.caption).foregroundStyle(Theme.text2)
                    }
                    Spacer()
                    if !m.steamInstalled {
                        Button(L("Instalar")) { m.run(L("Instalando Steam"), "instalar_steam.sh") }
                            .buttonStyle(Pill(primary: true)).disabled(m.busyTask != nil || !m.engineReady)
                    }
                }
                HStack(spacing: 10) {
                    step(3, m.steamRunning)
                    VStack(alignment: .leading, spacing: 1) {
                        Text(L("Abrí Steam, iniciá sesión y bajá tus juegos")).font(.system(size: 14, weight: .semibold)).lineLimit(2)
                        Text(L("Tarda ~1 minuto en abrir")).font(.caption).foregroundStyle(Theme.text2)
                    }
                    Spacer()
                }
            } else {
                row(L("Steam para Windows"), m.steamRunning,
                    m.steamRunning ? (m.steamStuck ? L("Se trabó · reinicialo") : L("Abierto")) : L("Cerrado · tarda ~1 minuto en abrir"),
                    warn: !m.steamRunning || m.steamStuck) {
                    if !m.steamRunning {
                        Button(L("Abrir")) { m.run(L("Abriendo Steam"), "abrir_steam.sh") }
                            .buttonStyle(Pill(primary: true)).disabled(m.busyTask != nil)
                    } else {
                        if m.steamStuck {
                            Button(L("Reiniciar Steam")) { m.restartSteam() }.buttonStyle(Pill(primary: true)).disabled(m.busyTask != nil)
                        }
                        else if m.steamShown { Button(L("Ocultar")) { m.hideSteam() }.buttonStyle(Pill()) }
                        else { Button(L("Mostrar")) { m.showSteam() }.buttonStyle(Pill()) }
                        Button(L("Cerrar")) { m.closeAll() }.buttonStyle(Pill())
                    }
                }
                Label(L("Motor y Steam instalados"), systemImage: "checkmark.seal.fill").font(.caption).foregroundStyle(Theme.amberText)
            }
        }
    }

    /// Lo que usa el cable USB-C: el Modo Centinela y la app del Quest
    /// Los juegos abiertos ahora (de la Biblioteca)
    private var openNow: [SteamGame] { m.games.filter { $0.inLibrary && m.openGames.contains($0.installdir.lowercased()) } }
    private var playingCard: some View {
        Card(title: L("Jugando ahora"), icon: "gamecontroller") {
            VStack(alignment: .leading, spacing: 10) {
                ForEach(openNow) { g in
                    HStack(spacing: 12) {
                        Group {
                            if g.exe != nil { portadaPropia(g, pad: 2) }
                            else { AsyncImage(url: steamArt(g.id, "capsule_sm_120.jpg")) { i in i.resizable().aspectRatio(contentMode: .fill) } placeholder: { Color.white.opacity(0.08) } }
                        }
                        .frame(width: 64, height: 30).clipShape(RoundedRectangle(cornerRadius: 5))
                        VStack(alignment: .leading, spacing: 2) {
                            Text(g.name).font(.system(size: 14, weight: .semibold)).lineLimit(1)
                            if let at = m.gameOpenedAt[g.installdir.lowercased()] {
                                TimelineView(.periodic(from: .now, by: 30)) { c in
                                    Text(L("Abierto hace %@", openedText(at, c.date))).font(.caption).foregroundStyle(Theme.text2)
                                }
                            }
                        }
                        Spacer()
                        Button { m.forceClose(g) } label: { Label(L("Forzar cierre"), systemImage: "xmark") }
                            .buttonStyle(Pill()).help(L("Cierra el juego aunque no responda (Steam sigue abierto)"))
                    }
                }
            }
        }
    }
    private func openedText(_ at: Date, _ now: Date) -> String {
        let s = Int(now.timeIntervalSince(at))
        return s < 60 ? L("un momento") : s < 3600 ? L("%d min", s / 60) : L("%d h %d min", s / 3600, (s % 3600) / 60)
    }

    private var cableCard: some View {
        Card(title: L("Visor por cable USB-C"), icon: "cable.connector") {
            HStack(alignment: .top, spacing: 20) {
                row(L("Modo Centinela"), m.adbInstalled && m.adbState == "device",
                    L("Jugar con el visor apoyado") + " · " + (!m.adbInstalled ? L("Sin instalar")
                    : m.adbState == "device" ? L("Listo")
                    : m.adbState == "unauthorized" ? L("Tocá «Permitir» en el visor")
                    : L("Conectá el Quest por cable USB-C")),
                    warn: m.adbState != "device") {
                    Button { showVigiaHelp.toggle() } label: { Image(systemName: "questionmark") }
                        .buttonStyle(Pill())
                        .help(L("Cómo activar el modo desarrollador"))
                        .popover(isPresented: $showVigiaHelp, arrowEdge: .bottom) { vigiaHelp }
                    if !m.adbInstalled {
                        Button(L("Instalar")) { m.run(L("Instalando las herramientas del Modo Centinela"), "instalar_adb.sh") }
                            .buttonStyle(Pill(primary: true)).disabled(m.busyTask != nil)
                    } else if m.vigiaActive {
                        Label(L("Funcionando"), systemImage: "checkmark.circle.fill")
                            .font(.system(size: 13, weight: .semibold)).foregroundStyle(Theme.amberText)
                            .help(L("El Modo Centinela está andando: el juego se ve en la ventana «VRmin · Modo Centinela». Para salir, cerrá esa ventana o apretá Esc."))
                    } else if m.adbState == "device" {
                        Button(L("Empezar")) {
                            // primero su tutorial (con «Empezar»); si lo apagaste, empieza directo
                            if Tutoriales.enabled("centinela"), let t = Tutoriales.find("centinela") {
                                tut = TutPresent(tut: t, auto: true, start: (L("Empezar el Modo Centinela"), { m.startVigiaOnly() }))
                            } else { m.startVigiaOnly() }
                        }
                            .buttonStyle(Pill(primary: true))
                            .help(L("Abre VRmin en el visor directo en el Modo Centinela, sin tocarlo. Después abrí un juego con «Jugar»."))
                    }
                }
                row(L("App del Quest"), m.adbState == "device" && !(m.questAppVersion ?? "").isEmpty && !m.questAppAction,
                    questAppStatus, warn: m.questAppAction) {
                    if m.questAppAction {
                        Button(m.questAppVersion == "" ? L("Instalar") : m.questAppBack ? L("Volver a la estable") : L("Actualizar")) { m.installQuestApp() }
                            .buttonStyle(Pill(primary: true)).disabled(m.busyTask != nil)
                            .help(m.questAppBack ? L("Se desinstala la beta del visor y se instala la estable, por el cable USB-C. Los ajustes del visor vuelven a los de fábrica.")
                                  : L("Se instala por el cable USB-C, sin SideQuest. Tus ajustes del visor se conservan."))
                    }
                }
            }
        }
    }

    private var questAppStatus: String {
        guard m.adbInstalled else { return L("Para instalarla desde acá: herramientas del Modo Centinela") }
        if m.adbState == "unauthorized" { return L("Tocá «Permitir» en el visor") }
        guard m.adbState == "device", let v = m.questAppVersion else { return L("Conectá el Quest por cable USB-C para ver su versión") }
        if v.isEmpty { return L("No está instalada en el visor") }
        if m.questAppBack, let a = m.latestApk { return L("Versión %@ (beta) · estable: %@", v, a.version) }
        if let a = m.latestApk, AppModel.newer(a.version, than: v) { return L("Versión %@ · hay una nueva: %@", v, a.version) }
        return L("Versión %@ · al día", v)
    }

    /// Instrucciones: modo desarrollador del Quest (una sola vez) para el Modo Centinela
    private var vigiaHelp: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text(L("Modo Centinela: pantalla del visor siempre encendida")).font(.system(size: 15, weight: .bold))
            Text(L("Con el visor apoyado en el escritorio, el sensor que está entre las lentes cree que te lo sacaste y apaga la pantalla. Con el modo desarrollador y estas herramientas, VRmin lo evita mientras el juego esté abierto (y lo vuelve a la normalidad al cerrarlo). Se hace una sola vez:"))
                .font(.callout).foregroundStyle(Theme.text2).fixedSize(horizontal: false, vertical: true)
            ForEach(Array([
                L("En el celular, abrí la app Meta Horizon › Dispositivos › tu Quest › Ajustes del visor › Modo desarrollador, y activalo. (Si te lo pide, creá una organización de desarrollador gratuita en developers.meta.com: solo hace falta un nombre.)"),
                L("Reiniciá el Quest."),
                L("Tocá «Instalar» acá (baja adb, de Google, ≈15 MB)."),
                L("Conectá el Quest a la Mac con el cable USB-C, ponete el visor y tocá «Permitir» en el aviso de depuración USB (marcá «Permitir siempre desde esta computadora»)."),
                L("Listo: el punto se pone en verde. Ya no hace falta tapar el sensor.")
            ].enumerated()), id: \.offset) { i, t in
                HStack(alignment: .top, spacing: 8) {
                    Text("\(i + 1).").font(.callout.weight(.semibold)).foregroundStyle(Theme.amberText)
                    Text(t).font(.callout).fixedSize(horizontal: false, vertical: true)
                }
            }
            Text(L("Sin modo desarrollador también funciona: tapá el sensor con cinta o un papel doblado."))
                .font(.caption).foregroundStyle(Theme.text2).fixedSize(horizontal: false, vertical: true)
        }
        .padding(18).frame(width: 420)
    }

    /// Grabar un video: la Mac y (por el cable) el visor, en Películas › VRmin
    /// Grabar un video: una sola fila (es una función simple)
    private var recordCard: some View {
        HStack(spacing: 10) {
            Image(systemName: "record.circle").foregroundStyle(Theme.text2)
            Text(L("Grabación")).font(.system(size: 13, weight: .semibold)).foregroundStyle(Theme.text2)
            Button { m.toggleRecording() } label: {
                Label(m.recording ? L("Detener") : L("Grabar"), systemImage: m.recording ? "stop.fill" : "record.circle")
            }
            .buttonStyle(Pill(primary: !m.recording)).controlSize(.small)
            if m.recording {
                TimelineView(.periodic(from: .now, by: 1)) { ctx in
                    let s = Int(ctx.date.timeIntervalSince(m.recSince))
                    HStack(spacing: 5) {
                        Circle().fill(Color.red).frame(width: 7, height: 7)
                        Text(String(format: "%d:%02d", s / 60, s % 60)).font(.system(size: 12, weight: .semibold).monospacedDigit())
                    }
                }
            }
            Toggle(L("También el visor"), isOn: $m.recQuest)
                .toggleStyle(.switch).controlSize(.mini).font(.caption)
                .disabled(m.recording)
                .help(L("Con el visor por cable (adb) se graba también lo que ves en el visor. Apagado: solo el escritorio de la Mac."))
            if m.recQuest {
                Text(m.adbInstalled && m.adbState == "device" ? L("Puede bajar los fps del visor") : L("Solo con el visor por cable"))
                    .font(.caption).foregroundStyle(Theme.text2).lineLimit(1)
                    .help(m.adbInstalled && m.adbState == "device" ? L("Grabar el visor usa su codificador de video: puede bajar los cuadros por segundo en el visor.")
                          : L("El visor se graba solo si está conectado por cable (como en el Modo Centinela). Sin sonido."))
            }
            Spacer()
            Button { m.openRecordings() } label: { Image(systemName: "folder") }
                .buttonStyle(.borderless).help(L("Abrir la carpeta de las grabaciones (Películas › VRmin)"))
        }
        .padding(.horizontal, 14).padding(.vertical, 8)
        .background(RoundedRectangle(cornerRadius: 10, style: .continuous).fill(Color.white.opacity(0.05)))
    }

    /// Steam instalado y sin una sesión guardada (por ejemplo, después de «Cerrar sesión»)
    private var needsSignIn: Bool { m.engineReady && m.steamInstalled && m.steamAccount == nil && m.busyTask == nil }
    /// Avisos (algo se cerró de golpe, la memoria, «¿funcionó?», iniciar sesión): arriba, en todas las pestañas
    @ViewBuilder private var notices: some View {
        VStack(alignment: .leading, spacing: 8) {
            if needsSignIn {
                HStack(alignment: .top, spacing: 10) {
                    Image(systemName: "person.crop.circle.badge.exclamationmark").foregroundStyle(Theme.amber)
                    Text(m.steamRunning ? L("Iniciá sesión en la ventana de Steam para ver y bajar tus juegos.")
                                        : L("Iniciá sesión en Steam para ver y bajar tus juegos."))
                        .font(.callout).fixedSize(horizontal: false, vertical: true)
                    Spacer()
                    Button(!m.steamRunning ? L("Iniciar sesión") : m.steamShown ? L("Ocultar Steam") : L("Mostrar Steam")) {
                        if m.steamRunning && m.steamShown { m.hideSteam() } else { m.showSteam() }
                    }
                    .buttonStyle(Pill(primary: true))
                }
                .padding(10)
                .background(RoundedRectangle(cornerRadius: 14, style: .continuous).fill(Theme.amber.opacity(0.12)))
            }
            if let c = m.crashNote {   // algo se cerró de golpe
                HStack(alignment: .top, spacing: 10) {
                    Image(systemName: "exclamationmark.triangle.fill").foregroundStyle(Theme.amber)
                    Text(c).font(.callout).fixedSize(horizontal: false, vertical: true)
                    Spacer()
                    Button(L("Armar reporte")) { m.crashNote = nil; m.report() }.buttonStyle(Pill(primary: true))
                    Button { m.crashNote = nil } label: { Image(systemName: "xmark") }.buttonStyle(.borderless).help(L("Ahora no"))
                }
                .padding(10)
                .background(RoundedRectangle(cornerRadius: 14, style: .continuous).fill(Theme.amber.opacity(0.12)))
            }
            if let w = m.memoryWarning {   // con un juego abierto, la Mac sin memoria libre
                HStack(alignment: .top, spacing: 10) {
                    Image(systemName: "memorychip").foregroundStyle(Theme.amber)
                    Text(w).font(.callout).fixedSize(horizontal: false, vertical: true)
                    Spacer()
                    Button { m.memoryWarning = nil } label: { Image(systemName: "xmark") }.buttonStyle(.borderless).help(L("Ahora no"))
                }
                .padding(10)
                .background(RoundedRectangle(cornerRadius: 14, style: .continuous).fill(Theme.amber.opacity(0.12)))
            }
            if let g = m.askWorked {   // al cerrar un juego que no se había probado
                HStack(spacing: 10) {
                    Image(systemName: "hand.raised.fill").foregroundStyle(Theme.amber)
                    Text(L("¿Funcionó bien %@?", g.name)).font(.system(size: 13, weight: .semibold)).lineLimit(1)
                    Spacer()
                    Button { m.setVR(g.id, "estado", "funciona"); m.askWorked = nil } label: { Label(L("Sí"), systemImage: "hand.thumbsup.fill") }
                        .buttonStyle(Pill(primary: true))
                    Button { m.setVR(g.id, "estado", "con problemas"); m.askWorked = nil } label: { Label(L("Tuvo problemas"), systemImage: "hand.thumbsdown.fill") }
                        .buttonStyle(Pill())
                    Button { m.askWorked = nil } label: { Image(systemName: "xmark") }.buttonStyle(.borderless).help(L("Ahora no"))
                }
                .padding(10)
                .background(RoundedRectangle(cornerRadius: 14, style: .continuous).fill(Theme.amber.opacity(0.12)))
            }
        }
    }

    // Registro: escondido; se abre si hace falta revisar algo
    private var logSection: some View {
        VStack(alignment: .leading, spacing: 8) {
            Button {
                withAnimation(.easeOut(duration: 0.2)) { showLog.toggle() }
            } label: {
                HStack(spacing: 6) {
                    Image(systemName: showLog ? "chevron.down" : "chevron.right").font(.system(size: 11, weight: .semibold))
                    Text(L("Registro")).font(.system(size: 13, weight: .semibold))
                    if let last = m.log.last, !showLog {
                        Text(last).font(.caption).foregroundStyle(Theme.text2).lineLimit(1)
                    }
                }
                .foregroundStyle(Theme.text2)
            }
            .buttonStyle(.plain)
            HStack(spacing: 10) {
                Button { m.report() } label: { Label(L("Algo anda mal"), systemImage: "exclamationmark.bubble") }
                    .buttonStyle(Pill())
                Text(L("Junta los registros (Mac, visor y juegos) en un .zip en el Escritorio, para mandarlo cuando pidas ayuda. No incluye claves ni datos personales."))
                    .font(.caption).foregroundStyle(Theme.text2).fixedSize(horizontal: false, vertical: true)
            }
            HStack(spacing: 10) {
                Button { askReinstall = true } label: { Label(L("Reinstalar el motor"), systemImage: "arrow.clockwise") }
                    .buttonStyle(Pill()).disabled(m.busyTask != nil)
                Text(L("Si el motor no se instala o anda mal: lo baja e instala de nuevo. Se conservan Steam y los juegos."))
                    .font(.caption).foregroundStyle(Theme.text2).fixedSize(horizontal: false, vertical: true)
            }
            .confirmationDialog(L("¿Reinstalar el motor?"), isPresented: $askReinstall) {
                Button(L("Reinstalar")) { installEngine(reinstall: true) }
            } message: {
                Text(L("Se cierran Steam y los juegos, y se baja el motor de nuevo (≈280 MB). Steam, los juegos y las partidas se conservan."))
            }
            if showLog {
                ScrollViewReader { proxy in
                    ScrollView {
                        LazyVStack(alignment: .leading, spacing: 1) {
                            ForEach(Array(m.log.enumerated()), id: \.offset) { i, line in
                                Text(line).font(.system(size: 11, design: .monospaced))
                                    .foregroundStyle(Theme.text2)
                                    .textSelection(.enabled)
                                    .frame(maxWidth: .infinity, alignment: .leading)
                                    .id(i)
                            }
                        }
                        .padding(10)
                    }
                    .frame(height: 220)
                    .background(RoundedRectangle(cornerRadius: 6, style: .continuous).fill(Color.black.opacity(0.25)))
                    .onChange(of: m.log.count) { _, n in if n > 0 { proxy.scrollTo(n - 1, anchor: .bottom) } }
                    .onAppear { if !m.log.isEmpty { proxy.scrollTo(m.log.count - 1, anchor: .bottom) } }
                }
                HStack {
                    Button(L("Carpeta de registros")) { m.openLogs() }.buttonStyle(Pill())
                    Button(L("Registro del runtime VR")) { m.openRuntimeLog() }.buttonStyle(Pill())
                }
            }
        }
        .onChange(of: m.taskFailures) { _, _ in withAnimation(.easeOut(duration: 0.2)) { showLog = true } }
    }
}

// MARK: - Calidad: ajustes predeterminados (Bajo, Medio, Alto, Ultra) o personalizado
/// Cuatro rayitas que se llenan según el nivel (más = más nítido y más trabajo para la Mac)
struct LevelBars: View {
    let level: Int
    var body: some View {
        HStack(alignment: .bottom, spacing: 3) {
            ForEach(1...4, id: \.self) { i in
                RoundedRectangle(cornerRadius: 1.5).fill(i <= level ? Theme.amber : Color.white.opacity(0.15))
                    .frame(width: 5, height: CGFloat(5 + i * 3))
            }
        }
    }
}
/// Una tarjeta por ajuste; la elegida con borde ámbar. extra: otra opción antes (por ejemplo «Como todos los juegos»)
struct PresetPicker: View {
    let selected: String
    let recommended: String
    var extra: (id: String, name: String, hint: String)? = nil
    let pick: (String) -> Void
    private func row(_ id: String, _ name: String, _ icon: String, _ hint: String) -> some View {
        Button { pick(id) } label: {
            HStack(spacing: 10) {
                Image(systemName: icon).foregroundStyle(Theme.amberText)
                Text(name).font(.system(size: 13, weight: .semibold))
                Spacer(minLength: 0)
                if selected == id { Image(systemName: "checkmark.circle.fill").foregroundStyle(Theme.amber) }
            }
            .padding(.horizontal, 14).padding(.vertical, 10)
            .hostSelection(selected == id)
            .background(Capsule().fill(Theme.card))
            .contentShape(Capsule())
        }.buttonStyle(.plain).help(hint)
    }
    var body: some View {
        VStack(spacing: 8) {
            if let e = extra { row(e.id, e.name, "square.on.square", e.hint) }
            LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 8), count: 2), spacing: 8) {
                ForEach(QUALITY_PRESETS, id: \.id) { p in
                    let chosen = selected == p.id
                    Button { pick(p.id) } label: {
                        VStack(alignment: .leading, spacing: 6) {
                            HStack(spacing: 6) {
                                Text(L(p.name)).font(.system(size: 14, weight: .semibold))
                                if chosen { Image(systemName: "checkmark.circle.fill").foregroundStyle(Theme.amber) }
                                Spacer(minLength: 0)
                                LevelBars(level: p.level)
                            }
                            Text(verbatim: "\(p.eye) px · \(p.fps) Hz · \(p.mbps) Mbps")
                                .font(.system(size: 12).monospacedDigit()).lineLimit(1).minimumScaleFactor(0.87)
                            Text(p.id == recommended ? L("Recomendado para tu Mac") : L(p.forMac))
                                .font(.caption).foregroundStyle(p.id == recommended ? Theme.amberText : Theme.text2)
                                .lineLimit(2, reservesSpace: true).multilineTextAlignment(.leading)
                                .fixedSize(horizontal: false, vertical: true)
                        }
                        .padding(12).frame(maxWidth: .infinity, alignment: .leading)
                        .background(RoundedRectangle(cornerRadius: 15, style: .continuous).fill(chosen ? Theme.amber.opacity(0.13) : Theme.card))
                        .overlay(RoundedRectangle(cornerRadius: 15, style: .continuous).strokeBorder(chosen ? Theme.amber : Theme.line))
                        .contentShape(Rectangle())
                    }.buttonStyle(.plain).help(L(p.forMac)).accessibilityAddTraits(chosen ? .isSelected : [])
                }
            }
            row("custom", L("Personalizado"), "slider.horizontal.3", L("Elegí cada ajuste a tu gusto"))
        }
    }
}

/// Escala de render, campo de visión, escala automática y controles emulados: para todos los juegos ("") o uno (su carpeta)
struct AdvancedBlock: View {
    @EnvironmentObject var m: AppModel
    let key: String
    var steamvr = false   // (el juego se abre con SteamVR real: sus controles los maneja SteamVR)
    private func group<C: View>(_ title: String, _ hint: String? = nil, @ViewBuilder _ c: () -> C) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            Text(title).font(.system(size: 13, weight: .semibold)).foregroundStyle(Theme.text)
            c()
            if let hint { Text(hint).font(.caption).foregroundStyle(Theme.text2).fixedSize(horizontal: false, vertical: true) }
        }
    }
    var body: some View {
        let all = m.adv[""] ?? AppModel.AdvP(), own = key.isEmpty ? nil : m.adv[key]
        let scale = own?.scale ?? all.scale ?? 1, fovk = own?.fovk ?? all.fovk ?? 1
        let auto = own?.auto ?? all.auto ?? false, index = own?.index ?? all.index ?? false, vive = own?.vive ?? all.vive ?? false
        VStack(alignment: .leading, spacing: 12) {
            group(L("Escala de render"), L("El juego dibuja menos píxeles y la Mac los agranda con MetalFX: más cuadros por segundo")) {
                Picker(L("Escala de render"), selection: Binding(get: { Int((scale * 100).rounded()) }, set: { v in m.setAdv(key) { $0.scale = Double(v) / 100 } })) {
                    ForEach([50, 60, 70, 80, 90, 100], id: \.self) { Text("\($0) %").tag($0) }
                }.pickerStyle(.segmented).labelsHidden()
            }
            group(L("Campo de visión"), L("Las esquinas casi no se ven por las lentes: si el juego no las dibuja, rinde más")) {
                Picker(L("Campo de visión"), selection: Binding(get: { Int((fovk * 100).rounded()) }, set: { v in m.setAdv(key) { $0.fovk = Double(v) / 100 } })) {
                    ForEach([80, 85, 90, 95, 100], id: \.self) { Text("\($0) %").tag($0) }
                }.pickerStyle(.segmented).labelsHidden()
            }
            Toggle(L("Escala automática"), isOn: Binding(get: { auto }, set: { v in m.setAdv(key) { $0.auto = v } })).toggleStyle(.switch)
            Toggle(L("Emular controles de Valve Index"), isOn: Binding(get: { index && !steamvr }, set: { v in m.setAdv(key) { $0.index = v; if v { $0.vive = false } } })).toggleStyle(.switch)
                .disabled(steamvr)
            // (para juegos hechos para los controles de Vive, como DOOM VFR: el stick hace de trackpad)
            Toggle(L("Emular controles de HTC Vive"), isOn: Binding(get: { vive && !steamvr }, set: { v in m.setAdv(key) { $0.vive = v; if v { $0.index = false } } })).toggleStyle(.switch)
                .help(L("Para juegos hechos para los controles de Vive: el stick hace de trackpad (moverlo es deslizar el dedo, hundirlo es hacer clic)"))
                .disabled(steamvr)
            // (dicho simple: con SteamVR estas dos opciones no hacen nada)
            Text(steamvr ? L("Con SteamVR real los controles los maneja SteamVR (sus perfiles de controles, en su menú).")
                         : L("Emular controles hace que el juego crea que tenés otros controles en la mano. Solo sirve en los juegos que se abren sin SteamVR: con SteamVR no cambia nada (ahí los controles los elige SteamVR)."))
                .font(.caption).foregroundStyle(Theme.text2).fixedSize(horizontal: false, vertical: true)
            Text(L("Hay que volver a abrir el juego para que se aplique.")).font(.caption).foregroundStyle(Theme.text2)
        }
    }
}

/// Ajustes de un solo juego (desde su menú en Juegos): calidad propia o la de todos, y rendimiento
/// ¿Dónde instalar un juego? Las bibliotecas de Steam de VRmin, con lo que queda libre en cada disco, u otra carpeta
/// (por ejemplo en un disco externo), que se suma como biblioteca de Steam
struct InstallWhereSheet: View {
    @EnvironmentObject var m: AppModel
    @Environment(\.dismiss) private var dismiss
    let ask: InstallAsk
    private func free(_ u: URL) -> String {
        guard let b = (try? u.resourceValues(forKeys: [.volumeAvailableCapacityForImportantUsageKey]))?.volumeAvailableCapacityForImportantUsage
        else { return "" }
        return L("%@ libres", ByteCountFormatter.string(fromByteCount: b, countStyle: .file))
    }
    private func choose(_ folder: URL) { m.installGame(ask.id, ask.name, into: folder); dismiss() }
    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text(L("¿Dónde instalar %@?", ask.name)).font(.system(size: 20, weight: .bold)).lineLimit(2)
            Text(L("Si el juego es tuyo, Steam lo baja de fondo, sin mostrar su ventana.")).font(.callout).foregroundStyle(Theme.text2)
            ForEach(Array(m.libraries.enumerated()), id: \.offset) { i, lib in
                let root = lib.deletingLastPathComponent()
                Button { choose(root) } label: {
                    HStack(spacing: 12) {
                        Image(systemName: i == 0 ? "laptopcomputer" : "externaldrive").frame(width: 22)
                        VStack(alignment: .leading, spacing: 2) {
                            Text(i == 0 ? L("En esta Mac (la carpeta de Steam de VRmin)") : root.lastPathComponent).fontWeight(.semibold)
                            Text(i == 0 ? free(lib) : "\(root.path) · \(free(lib))").font(.caption).foregroundStyle(Theme.text2).lineLimit(1)
                        }
                        Spacer()
                    }.contentShape(Rectangle())
                }.buttonStyle(Pill(primary: i == 0))
            }
            Button {
                let p = NSOpenPanel()
                p.title = L("Elegí dónde instalar %@", ask.name)
                p.message = L("Una carpeta de la Mac o de un disco externo. Se suma como carpeta de juegos de Steam.")
                p.prompt = L("Instalar acá")
                p.canChooseDirectories = true; p.canChooseFiles = false; p.canCreateDirectories = true
                p.allowsMultipleSelection = false
                if p.runModal() == .OK, let u = p.url { choose(u) }
            } label: { Label(L("Otra carpeta o disco externo…"), systemImage: "folder.badge.plus") }.buttonStyle(Pill(primary: false))
            HStack { Spacer(); Button(L("Cancelar")) { dismiss() }.keyboardShortcut(.cancelAction) }
        }
        .padding(22).frame(width: 440)
        .background(Theme.canvas).foregroundStyle(Theme.text).tint(Theme.amber)
    }
}

struct GameSettingsSheet: View {
    @EnvironmentObject var m: AppModel
    @Environment(\.dismiss) private var dismiss
    let game: SteamGame
    @State private var custom = false
    var body: some View {
        let key = game.installdir
        let own = m.adv[key]
        let e = own?.eye ?? m.eye, f = own?.fps ?? m.fps, mb = own?.mbps ?? m.mbps
        let sel = own?.eye == nil && own?.fps == nil && own?.mbps == nil && !custom ? "all"
            : (custom ? "custom" : QUALITY_PRESETS.first { $0.eye == e && $0.fps == f && $0.mbps == mb }?.id ?? "custom")
        ScrollView {
            VStack(alignment: .leading, spacing: 16) {
                HStack {
                    Text(L("Ajustes de %@", game.name)).font(.system(size: 20, weight: .bold)).lineLimit(1)
                    Spacer()
                    Button(L("Listo")) { dismiss() }.buttonStyle(Pill(primary: true)).keyboardShortcut(.defaultAction)
                }
                Text(L("Solo para este juego. Se usan la próxima vez que lo abras.")).font(.callout).foregroundStyle(Theme.text2)
                Card(title: L("Calidad"), icon: "dial.medium") {
                    PresetPicker(selected: sel, recommended: m.recommendedPreset,
                                 extra: ("all", L("Como todos los juegos"), L("Usa la calidad general de Ajustes"))) { id in
                        custom = id == "custom"
                        if id == "all" { m.setAdv(key) { $0.eye = nil; $0.fps = nil; $0.mbps = nil } }
                        else if let p = QUALITY_PRESETS.first(where: { $0.id == id }) { m.setAdv(key) { $0.eye = p.eye; $0.fps = p.fps; $0.mbps = p.mbps } }
                        else { m.setAdv(key) { $0.eye = e; $0.fps = f; $0.mbps = mb } }
                    }
                    if sel == "custom" {
                        Picker(L("Nitidez (píxeles por ojo)"), selection: Binding(get: { e }, set: { v in m.setAdv(key) { $0.eye = v; $0.fps = f; $0.mbps = mb } })) {
                            ForEach([1024, 1280, 1536, 1832, 2048, 2304, 2560], id: \.self) { Text("\($0)").tag($0) }
                        }
                        Picker(L("Fluidez (cuadros por segundo)"), selection: Binding(get: { f }, set: { v in m.setAdv(key) { $0.eye = e; $0.fps = v; $0.mbps = mb } })) {
                            ForEach([72, 90, 120], id: \.self) { Text("\($0)").tag($0) }
                        }
                        Picker(L("Calidad de imagen (Mbps)"), selection: Binding(get: { mb }, set: { v in m.setAdv(key) { $0.eye = e; $0.fps = f; $0.mbps = v } })) {
                            ForEach([40, 70, 100, 150, 200], id: \.self) { Text("\($0)").tag($0) }
                        }
                    }
                }
                Card(title: L("Rendimiento"), icon: "speedometer") { AdvancedBlock(key: key, steamvr: m.vr[game.id]?.perfil.runtime == "steamvr") }
                if own != nil {
                    Button(L("Usar los de todos los juegos")) { m.resetAdv(key); custom = false }.buttonStyle(Pill())
                }
            }
            .padding(22)
        }
        .frame(width: 560).frame(maxHeight: 720)
        .background(Theme.canvas).foregroundStyle(Theme.text).tint(Theme.amber).preferredColorScheme(.dark)
        .onAppear { m.loadAdv() }
    }
}

// MARK: - Ajustes (lo justo: calidad de los juegos VR, sonido y la Mac)
struct SettingsView: View {
    @EnvironmentObject var m: AppModel
    @Environment(\.dismiss) private var dismiss
    var onBack: (() -> Void)? = nil   // (VRmin OS: Ajustes ocupa toda la ventana; «Volver» lleva al Inicio)
    @State private var askReinstallAll = false

    private func group<C: View>(_ title: String, _ hint: String? = nil, @ViewBuilder _ c: () -> C) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            Text(title).font(.system(size: 13, weight: .semibold)).foregroundStyle(Theme.text)
            c()
            if let hint { Text(hint).font(.caption).foregroundStyle(Theme.text2).fixedSize(horizontal: false, vertical: true) }
        }
    }

    @State private var showCustom = false
    @State private var mics: [(uid: String, name: String)] = []
    /// Micrófono de los juegos: el del visor (por «VRmin Mic») o uno de la Mac (auriculares con micrófono, por ejemplo)
    private var micCard: some View {
        Card(title: L("Micrófono de los juegos"), icon: "mic") {
            Picker(L("Micrófono"), selection: $m.micSource) {
                Text(L("El del visor (Quest)")).tag("quest")
                Text(L("El que use macOS")).tag("")
                ForEach(mics, id: \.uid) { Text($0.name).tag($0.uid) }
                if !m.micSource.isEmpty && m.micSource != "quest" && !mics.contains(where: { $0.uid == m.micSource }) {
                    Text(L("Uno que no está conectado")).tag(m.micSource)
                }
            }.labelsHidden()
            if m.micSource == "quest" {
                if m.micDriverInstalled {
                    HStack {
                        Label(L("VRmin Mic instalado"), systemImage: "checkmark.circle.fill").font(.caption).foregroundStyle(Theme.amberText)
                        Spacer()
                        Button(L("Quitar")) { m.installMic(remove: true) }.buttonStyle(Pill())
                    }
                    Text(L("El visor graba solo mientras hay un juego abierto. Si tenés auriculares con micrófono conectados al Quest por USB-C, usa esos.")).font(.caption).foregroundStyle(Theme.text2).fixedSize(horizontal: false, vertical: true)
                } else {
                    HStack {
                        Text(L("Falta instalar «VRmin Mic», el micrófono por donde llega tu voz desde el visor. macOS pide tu contraseña una vez.")).font(.caption).foregroundStyle(Theme.text2).fixedSize(horizontal: false, vertical: true)
                        Spacer()
                        Button(L("Instalar")) { m.installMic() }.buttonStyle(Pill(primary: true))
                    }
                }
            } else {
                Text(L("Para auriculares con micrófono conectados a la Mac, elegilos acá. macOS pide permiso la primera vez que un juego usa el micrófono.")).font(.caption).foregroundStyle(Theme.text2).fixedSize(horizontal: false, vertical: true)
            }
        }
        .onAppear { mics = m.macMics() }
    }
    /// Avanzado: para todos los juegos (los de un juego, en su menú de Juegos)
    private var advancedCard: some View {
        Card(title: L("Rendimiento (todos los juegos)"), icon: "speedometer") {
            AdvancedBlock(key: "")
            Text(L("Para un solo juego: el botón de ajustes de su portada, en Juegos.")).font(.caption).foregroundStyle(Theme.text2)
        }
        .onAppear { m.loadAdv() }
    }

    // Como los Ajustes del visor (y de visionOS): las categorías a la izquierda, con «atrás» arriba, y a la derecha lo de
    // la categoría elegida
    @State private var cat = "calidad"
    // (separadas: lo de los juegos y lo de esta Mac)
    private let cats: [(id: String, name: String, icon: String, group: String)] = [
        ("calidad", "Calidad", "dial.medium", "Juegos"), ("rendimiento", "Rendimiento", "speedometer", "Juegos"),
        ("sonido", "Sonido y micrófono", "speaker.wave.2", "Juegos"), ("steam", "Steam", "gamecontroller", "Juegos"),
        ("general", "General", "gearshape", "Esta Mac"), ("acerca", "Acerca de VRmin Host", "info.circle", "Esta Mac")]

    @ViewBuilder private var catContent: some View {
        switch cat {
        case "sonido":
            Card(title: L("Sonido de los juegos"), icon: "speaker.wave.2") {
                group(L("Dónde se escucha")) {
                    Picker(L("Sonido"), selection: Binding(get: { m.audioMode }, set: { m.audioMode = $0 })) {
                        Text(L("Visor")).tag(0); Text("Mac").tag(1); Text(L("Los dos")).tag(2)
                    }.pickerStyle(.segmented).labelsHidden()
                }
            }
            micCard
        case "rendimiento":
            advancedCard
        case "general":
            Card(title: L("Esta Mac"), icon: "laptopcomputer") {
                HStack {
                    Text(m.lang == "es" ? "Idioma" : "Language")
                    Spacer()
                    Picker(m.lang == "es" ? "Idioma" : "Language", selection: $m.lang) {
                        Text("English").tag("en"); Text("Español").tag("es")
                    }.pickerStyle(.segmented).labelsHidden().frame(width: 200)
                }
                Toggle(L("Abrir VRmin Host al iniciar la Mac"), isOn: $m.openAtLogin).toggleStyle(.switch)
                Toggle(L("No dormir mientras el Quest la usa"), isOn: $m.keepAwake).toggleStyle(.switch)
                Toggle(L("Recibir versiones beta"), isOn: $m.beta).toggleStyle(.switch)
                    .help(L("Las betas traen lo nuevo antes, pero pueden fallar. Si lo apagás, VRmin Host te ofrece volver a la versión estable."))
                HStack {
                    Text(L("Conexión para jugar")).font(.callout)
                    Spacer()
                    Button(L("Revisar Wi-Fi")) { m.checkWiFi() }.buttonStyle(Pill())
                }
                if let w = m.wifiNote {
                    Text(w).font(.caption).foregroundStyle(Theme.text2).fixedSize(horizontal: false, vertical: true)
                }
                HostMaintenance(m:m)
                VStack(alignment: .leading, spacing: 6) {
                    Text(L("Carpeta de datos")).font(.callout)
                    Text(m.storage.path).font(.caption).foregroundStyle(Theme.text2).lineLimit(1).truncationMode(.middle).help(m.storage.path)
                    HStack {
                        Button(L("Cambiar…")) { m.chooseStorage() }.buttonStyle(Pill())
                        if HostStorage.linked(m.data) {
                            Button(L("Volver al origen")) { m.chooseStorage(reset: true) }.buttonStyle(Pill())
                        }
                        Spacer()
                        Button(L("Mostrar datos")) { m.openData() }.buttonStyle(Pill())
                    }.disabled(m.busyTask != nil)
                }
                PairedQuests(m: m)
            }
        case "steam":
            Card(title: "Steam", icon: "gamecontroller") {
                Text(L("Biblioteca de juegos")).font(.system(size: 13, weight: .semibold))
                LibraryModePicker()
                Toggle(L("Amigos y chat de Steam"), isOn: $m.steamFriends).toggleStyle(.switch)
                Text(L("También en el visor, con SteamVR. Usan casi un núcleo de la CPU mientras Steam está abierto, así que los juegos pueden andar más lento."))
                    .font(.caption).foregroundStyle(Theme.text2).fixedSize(horizontal: false, vertical: true)
                if m.steamFriendsPending {
                    HStack {
                        Text(L("Se aplica al reiniciar Steam (si hay un juego abierto, también se cierra)."))
                            .font(.caption).foregroundStyle(Theme.amberText).fixedSize(horizontal: false, vertical: true)
                        Spacer()
                        Button(L("Reiniciar Steam")) { m.restartSteam() }.buttonStyle(Pill()).disabled(m.busyTask != nil)
                    }
                }
                Toggle(L("SteamVR elige la resolución"), isOn: $m.steamVRResolution).toggleStyle(.switch)
                Text(L("Con SteamVR real, la resolución de los juegos la elige SteamVR (en su menú: Ajustes › Video) en vez de VRmin. Vale desde el próximo juego."))
                    .font(.caption).foregroundStyle(Theme.text2).fixedSize(horizontal: false, vertical: true)
                HStack {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(L("Reinstalar todo")).font(.callout)
                        Text(L("Si Steam o los juegos quedaron mal: el Windows de VRmin y el motor quedan como nuevos, sin volver a bajar los juegos."))
                            .font(.caption).foregroundStyle(Theme.text2).fixedSize(horizontal: false, vertical: true)
                    }
                    Spacer()
                    Button(L("Reinstalar…")) { askReinstallAll = true }.buttonStyle(Pill()).disabled(m.busyTask != nil)
                }
                .alert(L("¿Reinstalar todo?"), isPresented: $askReinstallAll) {
                    Button(L("Reinstalar"), role: .destructive) { m.run(L("Reinstalando todo"), "reinstalar.sh") }
                    Button(L("Cancelar"), role: .cancel) {}
                } message: {
                    Text(L("Se cierra Steam y se borra el Windows de VRmin con su motor; después se instalan de nuevo (baja varios cientos de MB). Tus juegos, las partidas que guardan en la Mac y los ajustes de VRmin se apartan y vuelven solos. Al final, abrí Steam e iniciá sesión."))
                }
            }
        case "acerca":
            Card(title: L("Acerca de VRmin Host"), icon: "info.circle") {
                HStack {
                    Text(L("VRmin Host %@ · en el Quest: VRmin", Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? ""))
                        .font(.caption).foregroundStyle(Theme.text2)
                    Spacer()
                    if let msg = m.updateMsg { Text(msg).font(.caption).foregroundStyle(Theme.text2) }
                    Button(L("Buscar actualizaciones")) { m.checkUpdates(manual: true) }.buttonStyle(Pill())
                }
                // Crédito del proyecto original (lo exige la licencia también en las versiones modificadas)
                Text("VRmin by thevermin · github.com/thevermin/vrmin · GPL-3.0")
                    .font(.caption).foregroundStyle(Theme.text2)
            }
        default:
            Card(title: L("Calidad de los juegos VR"), icon: "dial.medium") {
                Text(L("Elegí uno según tu Mac. También se cambia desde el Quest, en Ajustes.")).font(.caption).foregroundStyle(Theme.text2)
                PresetPicker(selected: showCustom ? "custom" : m.currentPreset, recommended: m.recommendedPreset) { id in
                    showCustom = id == "custom"
                    if id != "custom" { m.applyPreset(id) }
                }
                Text(L("Tu Mac: %@", m.chip)).font(.caption).foregroundStyle(Theme.text2)
                if showCustom || m.currentPreset == "custom" {
                    group(L("Nitidez (píxeles por ojo)")) {
                        Picker(L("Nitidez"), selection: $m.eye) {
                            Text("1024").tag(1024); Text("1280").tag(1280); Text("1536").tag(1536); Text("1832").tag(1832); Text("2048").tag(2048)
                            Text("2304").tag(2304); Text("2560").tag(2560)
                        }.pickerStyle(.segmented).labelsHidden()
                        Text(L("2304 y 2560 son para Macs con chip Pro, Max o Ultra.")).font(.caption).foregroundStyle(Theme.text2)
                    }
                    group(L("Fluidez (cuadros por segundo)")) {
                        Picker(L("Fluidez"), selection: $m.fps) {
                            Text("72").tag(72); Text("90").tag(90); Text("120").tag(120)
                        }.pickerStyle(.segmented).labelsHidden()
                    }
                    group(L("Calidad de imagen (Mbps)")) {
                        Picker(L("Calidad"), selection: $m.mbps) {
                            Text("40").tag(40); Text("70").tag(70); Text("100").tag(100); Text("150").tag(150); Text("200").tag(200)
                        }.pickerStyle(.segmented).labelsHidden()
                    }
                    group(L("Foveated encoding"), L("El borde de cada ojo va más liviano: menos demora y un centro más nítido. Con 2048 conviene dejarlo encendido.")) {
                        Picker(L("Foveated encoding"), selection: Binding(get: { Int(m.fov.split(separator: ",").first ?? "0") ?? 0 },
                                                                         set: { lv in
                            var parts = m.fov.split(separator: ",").map(String.init)
                            if lv == 0 { m.fov = "0" } else if parts.count >= 2 { parts[0] = "\(lv)"; m.fov = parts.joined(separator: ",") } else { m.fov = "\(lv),1" }
                        })) {
                            Text(L("Apagado")).tag(0); Text(L("Suave")).tag(1); Text(L("Medio")).tag(2); Text(L("Fuerte")).tag(3)
                        }.pickerStyle(.segmented).labelsHidden()
                    }
                    if m.hasALVR {
                        group("ALVR Bridge · Lab", L("IP privada del visor. Dejá vacío para apagar. Usá una red de confianza y desactivá la codificación foveada.")) {
                            TextField("192.168.1.20",text:$m.alvrIP).textFieldStyle(.roundedBorder)
                        }
                    }
                    if m.hasVoile {
                        group("VRChat · Lab", L("Se instala y se abre desde la Biblioteca, como cualquier juego. La primera vez prepara un motor aparte (605 MB) y se conecta con Steam para Mac.")) {
                            Button(L("Abrir VRChat")) { m.vrchat("play") }.disabled(m.voileBusy || m.changingStorage)
                            if !m.voileEvent.isEmpty { Text(m.voileEvent).font(.caption).textSelection(.enabled) }
                            Button(L("Registro de VRChat")) {
                                NSWorkspace.shared.activateFileViewerSelecting([m.data.appendingPathComponent("logs/vrchat.log")])
                            }.buttonStyle(.link)
                        }
                    }
                    group(L("Quest · VR"), L("Se aplica en el visor sin reiniciar el juego.")) {
                        Toggle("Display Lock", isOn: Binding(get:{ m.liveVR["displayLock"] ?? true }, set:{ m.liveVR["displayLock"] = $0 }))
                        Toggle("Snapdragon GSR", isOn: Binding(get:{ m.liveVR["gameSgsr"] ?? false }, set:{ m.liveVR["gameSgsr"] = $0 }))
                        Toggle(L("Manos y controles independientes"), isOn: Binding(get:{ m.liveVR["mixedHands"] ?? false }, set:{ m.liveVR["mixedHands"] = $0 }))
                        Toggle(L("Panel de muñeca"), isOn: Binding(get:{ m.liveVR["gameCompanion"] ?? false }, set:{ m.liveVR["gameCompanion"] = $0 }))
                    }
                    group(L("Códec de video"), L("HEVC da mejor imagen con los mismos Mbps. H.264 queda como opción temporal, por si HEVC anda mal.")) {
                        Picker(L("Códec"), selection: $m.codec) {
                            Text("HEVC").tag("hevc"); Text("H.264").tag("h264")
                        }.pickerStyle(.segmented).labelsHidden()
                    }
                }
                HStack {
                    Button(L("Recomendado")) { showCustom = false; m.resetQuality() }.buttonStyle(Pill())
                    Spacer()
                    if m.pendingRestart && !m.openGames.isEmpty {
                        Button(L("Aplicar")) { m.restartServer() }.buttonStyle(Pill(primary: true))
                    }
                }
                if m.pendingRestart {
                    Text(m.openGames.isEmpty ? L("Se aplica al cerrar los ajustes (la conexión se corta unos segundos).")
                         : L("Hay un juego abierto: tocá «Aplicar» o se aplica la próxima vez. Si cambiaste la nitidez, volvé a abrir el juego."))
                        .font(.caption).foregroundStyle(Theme.amberText).fixedSize(horizontal: false, vertical: true)
                }
            }
        }
    }

    var body: some View {
        HStack(spacing: 0) {
            VStack(alignment: .leading, spacing: 4) {
                Button { if let onBack { onBack() } else { dismiss() } } label: {
                    HStack(spacing: 6) {
                        Image(systemName: "chevron.left").font(.system(size: 13, weight: .semibold))
                        Text(L("Volver")).font(.system(size: 14))
                    }
                    .padding(.horizontal, 12).padding(.vertical, 7)
                    .background(Capsule(style: .continuous).fill(Color.white.opacity(0.08)))
                    .contentShape(Capsule())
                }
                .buttonStyle(.plain).keyboardShortcut(.cancelAction)
                .padding(.top, 34)
                Text(L("Ajustes")).font(.system(size: 22, weight: .semibold, design: .rounded)).padding(.horizontal, 12).padding(.top, 14).padding(.bottom, 10)
                // (cada grupo en su propia caja, con su título: lo de los juegos y lo de esta Mac, bien separados)
                ScrollView(.vertical, showsIndicators: true) {
                VStack(alignment: .leading, spacing: 4) {
                ForEach(["Juegos", "Esta Mac"], id: \.self) { group in
                    Text(L(group == "Juegos" ? "Juegos VR" : group)).font(.system(size: 13, weight: .bold)).foregroundStyle(Theme.text2)
                        .padding(.horizontal, 14).padding(.top, group == "Juegos" ? 0 : 18).padding(.bottom, 4)
                    VStack(spacing: 2) {
                        ForEach(cats.filter { $0.group == group }, id: \.id) { c in
                            Button { cat = c.id } label: {
                                HStack(spacing: 10) {
                                    Image(systemName: c.icon).frame(width: 20)
                                    Text(L(c.id == "acerca" ? "Acerca de" : c.id == "sonido" ? "Sonido" : c.name)).font(.system(size: 14, weight: cat == c.id ? .semibold : .regular)).lineLimit(1)
                                    Spacer()
                                }
                                .padding(.horizontal, 12).padding(.vertical, 8)
                                .hostSelection(cat == c.id)

                                .contentShape(Capsule())
                            }
                            .buttonStyle(.plain)
                        }
                    }
                    .padding(6)
                    .background(RoundedRectangle(cornerRadius: 20, style: .continuous).fill(Color.white.opacity(0.05)))
                    .overlay(RoundedRectangle(cornerRadius: 20, style: .continuous).strokeBorder(Theme.line))
                }
                }
                }
            }
            .padding(.horizontal, 10).padding(.bottom, 14)
            .frame(width: 230)
            .frame(maxHeight: .infinity, alignment: .top)
            .background(Color.black.opacity(0.15))
            Rectangle().fill(Theme.line).frame(width: 1)
            ScrollView {
                VStack(alignment: .leading, spacing: 14) {
                    if cat != "steam" && cat != "acerca", let section = cats.first(where: { $0.id == cat }) {
                        Label(L(section.name), systemImage: section.icon)
                            .font(.system(size: 21, weight: .semibold, design: .rounded)).padding(.top, 10)
                    }
                    catContent.padding(.top, cat == "steam" || cat == "acerca" ? 10 : 0)
                }
                .padding(24)
                .frame(maxWidth: 680, alignment: .leading)
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .onDisappear { if m.pendingRestart && m.openGames.isEmpty { m.restartServer() } }
        .background(Theme.canvas)
        .foregroundStyle(Theme.text)
        .tint(Theme.amber)
        .preferredColorScheme(.dark)
    }
}

// MARK: - Novedades
/// Las notas de cada versión (de la más nueva a la más vieja), hasta la que está instalada
struct WhatsNewSheet: View {
    @EnvironmentObject var m: AppModel
    @Environment(\.dismiss) private var dismiss
    private struct Entry: Decodable, Identifiable { let version: String; let date: String; let beta: Bool; let title: String?; let notes: String; var id: String { version } }

    private static func parts(_ v: String) -> [Int] { v.split(separator: ".").map { Int($0) ?? 0 } }
    private static func atMost(_ a: String, _ b: String) -> Bool {
        let x = parts(a), y = parts(b)
        for i in 0..<max(x.count, y.count) {
            let p = i < x.count ? x[i] : 0, q = i < y.count ? y[i] : 0
            if p != q { return p < q }
        }
        return true
    }
    private var entries: [Entry] {
        let installed = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "0"
        guard let d = try? Data(contentsOf: m.res.appendingPathComponent("novedades.json")),
              let all = try? JSONDecoder().decode([Entry].self, from: d) else { return [] }
        return all.filter { Self.atMost($0.version, installed) }
    }
    /// Una línea de las notas: un título («### …»), un punto («- …») o un párrafo; con negritas y links
    @ViewBuilder private func line(_ l: String) -> some View {
        let t = l.trimmingCharacters(in: .whitespaces)
        let md: (String) -> AttributedString = { (try? AttributedString(markdown: $0)) ?? AttributedString($0) }
        if t.hasPrefix("### ") {
            Text(md(String(t.dropFirst(4)))).font(.system(size: 14, weight: .semibold)).padding(.top, 6)
        } else if t.hasPrefix("- ") || t.hasPrefix("-") && t.count > 1 {
            HStack(alignment: .firstTextBaseline, spacing: 8) {
                Circle().fill(Theme.text2).frame(width: 4, height: 4).offset(y: -2)
                Text(md(String(t.drop { $0 == "-" || $0 == " " }))).font(.callout).fixedSize(horizontal: false, vertical: true)
            }
        } else if !t.isEmpty {
            Text(md(t)).font(.callout).foregroundStyle(Theme.text2).fixedSize(horizontal: false, vertical: true)
        }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack {
                Text(L("Novedades")).font(.system(size: 22, weight: .semibold, design: .rounded))
                Spacer()
                Button(L("Listo")) { dismiss() }.buttonStyle(Pill(primary: true)).keyboardShortcut(.defaultAction)
            }
            .padding(24)
            ScrollView {
                VStack(alignment: .leading, spacing: 14) {
                    ForEach(entries) { e in
                        VStack(alignment: .leading, spacing: 6) {
                            HStack(alignment: .firstTextBaseline, spacing: 8) {
                                Text("VRmin \(e.version)" + (e.title.map { " · \($0)" } ?? "")).font(.system(size: 17, weight: .semibold))
                                if e.beta { Text("Beta").font(.caption.weight(.semibold)).padding(.horizontal, 8).padding(.vertical, 2)
                                    .background(Capsule().fill(Theme.amber.opacity(0.2))).foregroundStyle(Theme.amberText) }
                                Spacer()
                                Text(e.date).font(.caption).foregroundStyle(Theme.text2)
                            }
                            ForEach(Array(e.notes.components(separatedBy: "\n").enumerated()), id: \.offset) { _, l in line(l) }
                        }
                        .padding(20)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .background(RoundedRectangle(cornerRadius: 24, style: .continuous).fill(Theme.card))
                    }
                    if entries.isEmpty { Text(L("No se encontraron las notas.")).font(.callout).foregroundStyle(Theme.text2) }
                }
                .padding(.horizontal, 24).padding(.bottom, 24)
            }
        }
        .frame(width: 620, height: 640)
        .background(Theme.canvas)
        .foregroundStyle(Theme.text)
        .tint(Theme.amber)
        .preferredColorScheme(.dark)
    }
}

// MARK: - App
// MARK: - Diagnóstico y copias de preferencias
private struct HostProfile: Codable {
    var version=1
    var eye:Int, fps:Int, mbps:Int, audio:Int
    var codec:String
    var awake:Bool
    init(_ m:AppModel) {
        eye=m.eye; fps=m.fps; mbps=m.mbps; audio=m.audioMode; codec=m.codec; awake=m.keepAwake
    }
    func apply(_ m:AppModel) throws {
        guard version==1, [1024,1280,1536,1832,2048,2304,2560].contains(eye),
              [72,90,120].contains(fps), [40,70,100,150,200].contains(mbps),
              (0...2).contains(audio), ["hevc","h264"].contains(codec) else { throw CocoaError(.fileReadCorruptFile) }
        m.eye=eye; m.fps=fps; m.mbps=mbps; m.audioMode=audio; m.codec=codec; m.keepAwake=awake
    }
}
/// Los Quest emparejados (emparejados.json, lo escribe el renderizador): cuándo se usó cada uno, y olvidarlos de a uno
private struct PairedQuests: View {
    @ObservedObject var m: AppModel
    @State private var list: [(id: String, name: String, used: Date?)] = []
    @State private var open = false
    private var file: URL { m.data.appendingPathComponent("emparejados.json") }
    private func read() -> [String: [String: String]] {
        guard let d = try? Data(contentsOf: file) else { return [:] }
        return (try? JSONSerialization.jsonObject(with: d) as? [String: [String: String]]) ?? [:]
    }
    private func reload() {
        let f = ISO8601DateFormatter()
        list = read().map { (id: $0.key, name: $0.value["name"] ?? "Quest", used: ($0.value["last"] ?? $0.value["since"]).flatMap(f.date)) }
            .sorted { ($0.used ?? .distantPast) > ($1.used ?? .distantPast) }
    }
    private func forget(_ id: String) {
        var all = read()
        all[id] = nil
        do {
            try JSONSerialization.data(withJSONObject: all, options: [.prettyPrinted]).write(to: file, options: .atomic)
            chmod(file.path, 0o600)
        } catch { m.append(L("No se pudo olvidar ese Quest: %@", error.localizedDescription)) }
        reload()
    }
    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack {
                Text(L("Quest emparejados con esta Mac")).font(.callout)
                Text("\(list.count)").font(.caption).foregroundStyle(Theme.text2)
                Spacer()
                if !list.isEmpty {
                    Button(open ? L("Ocultar") : L("Ver")) { reload(); open.toggle() }.buttonStyle(Pill())
                    Button(L("Olvidar todos")) {
                        try? FileManager.default.removeItem(at: file)
                        m.append(L("Se olvidaron los Quest emparejados: la próxima vez van a pedir el código"))
                        reload(); open = false
                    }.buttonStyle(Pill())
                }
            }
            if open {
                Text(L("Cada reinstalación de la app cuenta como un Quest nuevo. Los que pasan 90 días sin conectarse se olvidan solos."))
                    .font(.caption).foregroundStyle(Theme.text2).fixedSize(horizontal: false, vertical: true)
                ScrollView {
                    VStack(spacing: 4) {
                        ForEach(list, id: \.id) { q in
                            HStack {
                                Text(q.name).font(.callout)
                                Spacer()
                                if let d = q.used { Text(d, style: .date).font(.caption).foregroundStyle(Theme.text2) }
                                Button(L("Olvidar")) { forget(q.id) }.buttonStyle(Pill())
                            }
                        }
                    }
                }.frame(maxHeight: 220)
            }
        }.onAppear { reload() }
    }
}

private struct HostMaintenance:View {
    @ObservedObject var m:AppModel
    @State private var details=""
    @State private var scanning=false
    @State private var permissions=""
    @State private var microphone=""
    @State private var message=""
    @State private var previous:HostProfile?
    private var blocked:Bool { m.busyTask != nil || m.steamRunning || m.serverRunning || m.recording || m.changingStorage }
    private func scan() {
        guard !scanning else { return }
        scanning=true
        if m.micSource=="quest" { microphone=m.micDriverInstalled ? "VRmin Mic ✓":L("Falta instalar VRmin Mic") }
        else {
            let inputs=m.macMics()
            microphone=m.micSource.isEmpty ? L("Predeterminado de la Mac") :
                inputs.first(where:{$0.0==m.micSource})?.1 ?? L("Uno que no está conectado")
        }
        permissions=L("Grabación de pantalla")+" "+(CGPreflightScreenCaptureAccess() ? "✓":L("Revisar"))+" · "+L("Accesibilidad")+" "+(AXIsProcessTrusted() ? "✓":L("Revisar"))
        let root=m.storage
        DispatchQueue.global(qos:.utility).async {
            var lines:[String]=[]
            if let free=HostStorage.available(root) { lines.append(L("Libre")+" "+ByteCountFormatter.string(fromByteCount:free,countStyle:.file)) }
            for (key,path) in [("Motor","motor"),("Windows y juegos","prefijo"),("Registros","logs"),("Herramientas","herramientas")] {
                let url=root.appendingPathComponent(path)
                if !HostStorage.linked(url), FileManager.default.fileExists(atPath:url.path) {
                    let n=try? HostStorage.allocated(url)
                    lines.append(L(key)+" "+(n.map{ByteCountFormatter.string(fromByteCount:$0,countStyle:.file)} ?? "—"))
                }
            }
            let report=lines.joined(separator:" · ")
            DispatchQueue.main.async { details=report; scanning=false }
        }
    }
    private func profile(_ importing:Bool) {
        do {
            if importing {
                let picker=NSOpenPanel(); picker.allowedContentTypes=[.json]
                guard picker.runModal() == .OK, let url=picker.url else { return }
                guard (try url.resourceValues(forKeys:[.fileSizeKey]).fileSize ?? Int.max)<65536 else { throw CocoaError(.fileReadTooLarge) }
                let profile=try JSONDecoder().decode(HostProfile.self,from:Data(contentsOf:url))
                let before=HostProfile(m)
                try profile.apply(m); previous=before; message=L("Perfil aplicado")
            } else {
                let panel=NSSavePanel(); panel.allowedContentTypes=[.json]; panel.nameFieldStringValue="VRmin.json"
                guard panel.runModal() == .OK, let url=panel.url else { return }
                try JSONEncoder().encode(HostProfile(m)).write(to:url,options:.atomic)
                message=L("Perfil guardado")
            }
        } catch { NSAlert(error:error).runModal() }
    }
    private func clean() {
        let fm=FileManager.default
        let urls=["motor.tar.xz","plantilla.tar.xz","dxmt.tar.gz","msync.tar.gz","moltenvk.tar.gz"].map{m.storage.appendingPathComponent($0)}
            .filter{ !HostStorage.linked($0) && (try? $0.resourceValues(forKeys:[.isRegularFileKey]).isRegularFile)==true }
        guard !urls.isEmpty else {message=L("Sin descargas temporales"); return}
        let alert=NSAlert();alert.messageText=L("Mover descargas temporales a la Papelera")
        alert.informativeText=urls.map{$0.lastPathComponent}.joined(separator:"\n")
        alert.addButton(withTitle:L("Cancelar"));alert.addButton(withTitle:L("Continuar"))
        guard alert.runModal() == .alertSecondButtonReturn, !blocked else {return}
        do {
            for url in urls {try fm.trashItem(at:url,resultingItemURL:nil)}
            message=L("Descargas en la Papelera")
        } catch {NSAlert(error:error).runModal()}
    }
    var body:some View {
        DisclosureGroup(L("Estado del sistema")) {
            VStack(alignment:.leading,spacing:10) {
                LazyVGrid(columns: [GridItem(.adaptive(minimum: 132), alignment: .leading)], alignment: .leading, spacing: 8) {
                    ForEach([("Rosetta",m.rosetta), (L("Motor"),m.engineReady),("OpenComposite",m.openComposite),("Steam",m.steamInstalled),("ADB",m.adbInstalled),
                        (L("Visor conectado"),m.questConnected),(L("Audio del escritorio"),m.desktopAudioSignal),
                        (L("Audio recibido"),m.questConnected && m.audioOK),(L("Video de escritorio iniciado"),m.desktopVideoStarted),
                        (L("Micrófono del visor"),m.headsetMicStreaming)], id: \.0) { entry in
                        HStack(spacing: 6) {
                            Dot(on: entry.1)
                            Text(entry.0).foregroundStyle(entry.1 ? Theme.text : Theme.text2)
                        }.accessibilityElement(children: .combine).accessibilityValue(entry.1 ? "✓" : "—")
                    }
                }
                if !microphone.isEmpty {Text(L("Entrada de audio")+" · "+microphone)}
                if m.questConnected && !m.statsLine.isEmpty { Text(m.statsLine).textSelection(.enabled) }
                if !permissions.isEmpty { Text(permissions) }
                if !details.isEmpty {Text(details).textSelection(.enabled)}
                HStack {
                    Button(scanning ? L("Calculando…"):L("Revisar disco y permisos")) {scan()}.disabled(scanning)
                    Button(L("Informe")){m.report()}.disabled(m.busyTask != nil)
                }
                HStack {
                    if !m.rosetta {Button("Rosetta"){m.run("Rosetta","instalar_rosetta.sh")}}
                    else if !m.engineReady || !m.openComposite {Button(L("Completar motor")){m.run(L("Instalando el motor"),"instalar_motor.sh")}}
                    else if !m.steamInstalled {Button(L("Instalar Steam")){m.run(L("Instalando Steam"),"instalar_steam.sh")}}
                    if m.micSource=="quest" && !m.micDriverInstalled {Button(L("Instalar VRmin Mic")){m.installMic()}}
                    if !m.adbInstalled {Button(L("Instalar ADB")){m.run("ADB","instalar_adb.sh")}}
                    Button(L("Limpiar descargas…")){clean()}
                }.disabled(blocked)
                Text(L("El perfil incluye calidad de juego, códec, sonido y reposo de la Mac."))
                HStack {
                    Button(L("Exportar perfil…")){profile(false)}
                    Button(L("Importar perfil…")){profile(true)}
                    if let previous {Button(L("Deshacer importación")){do {try previous.apply(m);self.previous=nil;message=""} catch {NSAlert(error:error).runModal()}}}
                }.disabled(m.busyTask != nil)
                if !message.isEmpty {Text(message)}
            }.font(.caption).foregroundStyle(Theme.text2).buttonStyle(Pill()).padding(.vertical,8)
        }
    }
}

final class AppDelegate: NSObject, NSApplicationDelegate {
    var model: AppModel?
    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        model?.changingStorage == true ? .terminateCancel : .terminateNow
    }
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
    func applicationDidFinishLaunching(_ notification: Notification) {
        // (por si macOS no la cierra sola al cerrar la ventana: cuando no queda ninguna ventana visible, se cierra)
        NotificationCenter.default.addObserver(forName: NSWindow.willCloseNotification, object: nil, queue: .main) { n in
            let w = n.object as? NSWindow
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.3) {
                if !NSApp.windows.contains(where: { $0 !== w && $0.isVisible && $0.canBecomeMain }) { NSApp.terminate(nil) }
            }
        }
    }
    func applicationWillTerminate(_ notification: Notification) {
        // (si algo se traba al apagar, la app igual se cierra del todo a los 10 s: no queda en segundo plano.
        //  _exit y no exit: exit corre los destructores, y alguno puede quedar esperando a otro hilo)
        DispatchQueue.global().asyncAfter(deadline: .now() + 10) { _exit(0) }
        model?.stopServer(wait: true)
        // El renderizador está dentro de esta app: si sigue vivo, macOS muestra VRmin Host «en segundo plano»
        model?.killAllHelpers()
        model?.closeSteamOnQuit()   // (después de killAllHelpers: si no, también terminaría a cerrar.sh, que va dentro de la app)
        _exit(0)
    }
}

@main
struct VRminHostApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) var delegate
    @StateObject private var model = AppModel()

    var body: some Scene {
        // (una sola ventana: con WindowGroup macOS a veces abría dos iguales, al volver a abrir la app o con ⌘N)
        Window("VRmin Host", id: "main") {
            ContentView()
                .environmentObject(model)
                .frame(minWidth: 820, minHeight: 640)
                .preferredColorScheme(.dark)
                .onAppear { delegate.model = model }
                .onDisappear { NSApp.terminate(nil) }   // cerrar la ventana cierra la app (no queda en segundo plano)
        }
        .windowStyle(.hiddenTitleBar)
    }
}
