// VRmin Host · Lógica de la carpeta de datos, sin interfaz: así se puede probar con directorios
// temporales (ver mac/test/carpeta_datos_test.swift). La app usa estas mismas funciones.

import Foundation

enum CarpetaDatos {
    struct Fallo: Error { let motivo: String }

    // Una carpeta genérica como logs no identifica una instalación.
    static func esAlmacen(_ carpeta: URL) -> Bool {
        let raiz = carpeta.resolvingSymlinksInPath().standardizedFileURL
        return [".vrmin-data", "prefijo/system.reg", "motor/wswine.bundle/bin/wine",
                "juegos_propios.json", "vr_config.json"].contains { nombre in
            let archivo = raiz.appendingPathComponent(nombre)
            guard fisica(archivo) == archivo.path else { return false }
            return (try? archivo.resourceValues(forKeys: [.isRegularFileKey]))?.isRegularFile == true
        }
    }

    /// La ruta física real: sigue los symlinks (un alias y su destino dan el mismo valor).
    static func fisica(_ u: URL) -> String {
        u.resolvingSymlinksInPath().standardizedFileURL.path
    }

    /// true si las dos carpetas son la misma o una está dentro de la otra, incluso a través de symlinks.
    static func seSolapan(_ a: URL, _ b: URL) -> Bool {
        let x = fisica(a), y = fisica(b)
        return x == y || x.hasPrefix(y + "/") || y.hasPrefix(x + "/")
    }

    private static func relativo(_ f: URL, a raiz: URL) -> String {
        let base = raiz.standardizedFileURL.path
        let p = f.standardizedFileURL.path
        return p.hasPrefix(base + "/") ? String(p.dropFirst(base.count + 1)) : f.lastPathComponent
    }

    /// Archivos regulares (ruta relativa → tamaño) y symlinks (ruta relativa → destino) para comprobar una copia.
    private static func contenido(en raiz: URL) throws -> (archivos: [String: UInt64], enlaces: [String: String]) {
        let fm = FileManager.default
        guard let en = fm.enumerator(at: raiz, includingPropertiesForKeys: [.isRegularFileKey, .fileSizeKey, .isSymbolicLinkKey]) else {
            throw Fallo(motivo: "No se pudo recorrer \(raiz.path)")
        }
        var archivos: [String: UInt64] = [:], enlaces: [String: String] = [:]
        for case let f as URL in en {
            if f.lastPathComponent == ".DS_Store" { continue }
            let v = try? f.resourceValues(forKeys: [.isRegularFileKey, .fileSizeKey, .isSymbolicLinkKey])
            if v?.isSymbolicLink == true {
                enlaces[relativo(f, a: raiz)] = (try? fm.destinationOfSymbolicLink(atPath: f.path)) ?? ""
            } else if v?.isRegularFile == true {
                archivos[relativo(f, a: raiz)] = UInt64(v?.fileSize ?? 0)
            }
        }
        return (archivos, enlaces)
    }

    /// Copia el contenido de `origen` en `destino` y comprueba que no falte nada.
    static func copiarYVerificar(origen: URL, destino: URL) throws {
        let fm = FileManager.default
        try fm.createDirectory(at: destino, withIntermediateDirectories: true)
        let items = try fm.contentsOfDirectory(at: origen, includingPropertiesForKeys: nil)
        for it in items where it.lastPathComponent != ".DS_Store" {
            try fm.copyItem(at: it, to: destino.appendingPathComponent(it.lastPathComponent))
        }
        let a = try contenido(en: origen), b = try contenido(en: destino)
        guard a.archivos == b.archivos, a.enlaces == b.enlaces else {
            throw Fallo(motivo: "La copia no coincide con el origen")
        }
    }

    /// Reescribe las rutas absolutas viejas del registro de Wine y los perfiles al anchor estable.
    static func normalizarRutas(en almacen: URL, antiguo: String, nuevo: String) {
        guard antiguo != nuevo, !antiguo.isEmpty else { return }
        let fm = FileManager.default
        let viejoZ = "Z:" + antiguo.replacingOccurrences(of: "/", with: "\\")
        let nuevoZ = "Z:" + nuevo.replacingOccurrences(of: "/", with: "\\")
        var archivos: [URL] = []
        let pref = almacen.appendingPathComponent("prefijo")
        for n in ["system.reg", "user.reg", "userdef.reg"] {
            let u = pref.appendingPathComponent(n)
            if fm.fileExists(atPath: u.path) { archivos.append(u) }
        }
        let perfiles = almacen.appendingPathComponent("perfiles")
        if let items = try? fm.contentsOfDirectory(at: perfiles, includingPropertiesForKeys: nil) {
            archivos.append(contentsOf: items.filter { $0.pathExtension == "json" })
        }
        for f in archivos {
            let s = (try? String(contentsOf: f, encoding: .utf8)) ?? (try? String(contentsOf: f, encoding: .isoLatin1))
            guard let s else { continue }
            var out = s.replacingOccurrences(of: viejoZ, with: nuevoZ)
            out = out.replacingOccurrences(of: antiguo, with: nuevo)
            if out != s { try? out.write(to: f, atomically: true, encoding: .utf8) }
        }
    }

    /// Vuelve a la carpeta por defecto: copia y verifica en `staging` ANTES de tocar el symlink.
    /// Si algo falla, el enlace que funcionaba queda intacto y `staging` se borra.
    static func restaurarPredeterminada(anchor: URL, almacen: URL, staging: URL) throws {
        let fm = FileManager.default
        guard (try? fm.destinationOfSymbolicLink(atPath: anchor.path)) != nil else { return }
        let fisico = fisica(almacen)
        guard !fm.fileExists(atPath: staging.path) else {
            throw Fallo(motivo: "El directorio de staging ya existe")
        }
        do {
            try copiarYVerificar(origen: URL(fileURLWithPath: fisico), destino: staging)
            normalizarRutas(en: staging, antiguo: fisico, nuevo: anchor.path)
            // por si el registro guardó la ruta sin resolver (/var en vez de /private/var)
            normalizarRutas(en: staging, antiguo: almacen.standardizedFileURL.path, nuevo: anchor.path)
            try fm.removeItem(at: anchor)
            do {
                try fm.moveItem(at: staging, to: anchor)
            } catch {
                // el swap falló: reponer el enlace que andaba
                try? fm.createSymbolicLink(atPath: anchor.path, withDestinationPath: fisico)
                throw error
            }
        } catch {
            try? fm.removeItem(at: staging)
            throw error
        }
    }
}
