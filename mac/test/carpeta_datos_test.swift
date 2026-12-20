// Pruebas de la migración de la carpeta de datos, con directorios temporales.
// Las compila y corre .github/workflows/mac-check.yml:
//   xcrun swiftc -parse-as-library -O mac/app/CarpetaDatos.swift mac/test/carpeta_datos_test.swift -o <salida>

import Foundation

@main
struct PruebasCarpetaDatos {
    struct Falla: Error { let motivo: String }

    static func main() throws {
        let raiz = URL(fileURLWithPath: NSTemporaryDirectory())
            .appendingPathComponent("vrmin-carpeta-datos-\(UUID().uuidString)")
        let fm = FileManager.default
        try fm.createDirectory(at: raiz, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: raiz) }

        try pruebaAlmacen(raiz: raiz)
        try pruebaSolapamiento(raiz: raiz)
        try pruebaReset(raiz: raiz)
        try pruebaResetFalla(raiz: raiz)
        print("OK: identificación, solapamiento, reset y conservación del enlace")
    }

    static func pruebaAlmacen(raiz: URL) throws {
        let fm = FileManager.default
        let dir = raiz.appendingPathComponent("proyecto")
        try fm.createDirectory(at: dir.appendingPathComponent("logs"), withIntermediateDirectories: true)
        try Data("personal".utf8).write(to: dir.appendingPathComponent("nota.txt"))
        guard !CarpetaDatos.esAlmacen(dir) else { throw Falla(motivo: "se aceptó una carpeta ajena") }
        let marca = dir.appendingPathComponent(".vrmin-data")
        try fm.createSymbolicLink(at: marca, withDestinationURL: dir.appendingPathComponent("nota.txt"))
        guard !CarpetaDatos.esAlmacen(dir) else { throw Falla(motivo: "se aceptó una marca enlazada") }
        try fm.removeItem(at: marca)
        try Data().write(to: marca)
        guard CarpetaDatos.esAlmacen(dir) else { throw Falla(motivo: "marca no reconocida") }
        try fm.removeItem(at: marca)
        try fm.createDirectory(at: dir.appendingPathComponent("prefijo"), withIntermediateDirectories: false)
        try Data().write(to: dir.appendingPathComponent("prefijo/system.reg"))
        guard CarpetaDatos.esAlmacen(dir) else { throw Falla(motivo: "instalación anterior no reconocida") }
    }

    /// Un hijo vacío del almacenamiento actual (y un alias por symlink) se rechazan antes de copiar nada.
    static func pruebaSolapamiento(raiz: URL) throws {
        let fm = FileManager.default
        let origen = raiz.appendingPathComponent("origen")
        let hijo = origen.appendingPathComponent("vacio")
        try fm.createDirectory(at: hijo, withIntermediateDirectories: true)
        let alias = raiz.appendingPathComponent("alias")
        try fm.createSymbolicLink(atPath: alias.path, withDestinationPath: origen.path)
        let otro = raiz.appendingPathComponent("otro")
        try fm.createDirectory(at: otro, withIntermediateDirectories: true)

        guard CarpetaDatos.seSolapan(origen, hijo) else { throw Falla(motivo: "el hijo no se rechazó") }
        guard CarpetaDatos.seSolapan(alias, hijo) else { throw Falla(motivo: "el alias al origen no se rechazó") }
        guard CarpetaDatos.seSolapan(origen, alias) else { throw Falla(motivo: "alias y destino no se consideraron iguales") }
        guard CarpetaDatos.seSolapan(hijo, origen) else { throw Falla(motivo: "la carpeta padre no se rechazó") }
        guard !CarpetaDatos.seSolapan(origen, otro) else { throw Falla(motivo: "se rechazó una carpeta independiente") }
        guard try fm.contentsOfDirectory(atPath: hijo.path).isEmpty else {
            throw Falla(motivo: "se copió algo antes del rechazo")
        }
    }

    /// «Predeterminada» trae los datos del almacenamiento externo a la carpeta por defecto.
    static func pruebaReset(raiz: URL) throws {
        let fm = FileManager.default
        let externa = raiz.appendingPathComponent("externa")
        let anchor = raiz.appendingPathComponent("por-defecto")
        try fm.createDirectory(at: externa.appendingPathComponent("motor"), withIntermediateDirectories: true)
        try fm.createDirectory(at: externa.appendingPathComponent("prefijo"), withIntermediateDirectories: true)
        try fm.createDirectory(at: externa.appendingPathComponent("dosdevices"), withIntermediateDirectories: true)
        try Data("wine".utf8).write(to: externa.appendingPathComponent("motor/wine"))
        let viejoZ = "Z:" + externa.path.replacingOccurrences(of: "/", with: "\\") + "\\motor"
        try viejoZ.write(to: externa.appendingPathComponent("prefijo/system.reg"), atomically: true, encoding: .utf8)
        try fm.createSymbolicLink(atPath: externa.appendingPathComponent("dosdevices/z:").path, withDestinationPath: "/")
        try fm.createSymbolicLink(atPath: anchor.path, withDestinationPath: externa.path)

        let staging = raiz.appendingPathComponent("staging")
        try CarpetaDatos.restaurarPredeterminada(anchor: anchor, almacen: externa, staging: staging)

        guard (try? fm.destinationOfSymbolicLink(atPath: anchor.path)) == nil else {
            throw Falla(motivo: "el anchor sigue siendo un symlink")
        }
        let copia = try String(contentsOf: anchor.appendingPathComponent("motor/wine"), encoding: .utf8)
        guard copia == "wine" else { throw Falla(motivo: "faltan los datos en la carpeta por defecto") }
        let reg = try String(contentsOf: anchor.appendingPathComponent("prefijo/system.reg"), encoding: .utf8)
        guard reg.contains(anchor.path.replacingOccurrences(of: "/", with: "\\")),
              !reg.contains(externa.path.replacingOccurrences(of: "/", with: "\\")) else {
            throw Falla(motivo: "las rutas del registro no se normalizaron al anchor")
        }
        guard (try? fm.destinationOfSymbolicLink(atPath: anchor.appendingPathComponent("dosdevices/z:").path)) == "/" else {
            throw Falla(motivo: "no se conservaron los symlinks del prefijo")
        }
        guard fm.fileExists(atPath: externa.appendingPathComponent("motor/wine").path) else {
            throw Falla(motivo: "se borró el almacenamiento anterior")
        }
    }

    /// Si el staging falla, el enlace que funcionaba sigue intacto y los datos no se tocan.
    static func pruebaResetFalla(raiz: URL) throws {
        let fm = FileManager.default
        let externa = raiz.appendingPathComponent("falla-externa")
        let anchor = raiz.appendingPathComponent("falla-anchor")
        try fm.createDirectory(at: externa.appendingPathComponent("motor"), withIntermediateDirectories: true)
        try Data("wine".utf8).write(to: externa.appendingPathComponent("motor/wine"))
        try fm.createSymbolicLink(atPath: anchor.path, withDestinationPath: externa.path)
        // un archivo en la ruta de staging hace fallar la copia antes de tocar el enlace
        let staging = raiz.appendingPathComponent("staging-ocupado")
        try Data("x".utf8).write(to: staging)

        var lanzo = false
        do {
            try CarpetaDatos.restaurarPredeterminada(anchor: anchor, almacen: externa, staging: staging)
        } catch { lanzo = true }
        guard lanzo else { throw Falla(motivo: "el fallo del staging no se propagó") }
        guard (try? fm.destinationOfSymbolicLink(atPath: anchor.path)) == externa.path else {
            throw Falla(motivo: "se perdió el enlace que funcionaba")
        }
        guard fm.fileExists(atPath: externa.appendingPathComponent("motor/wine").path) else {
            throw Falla(motivo: "se borraron los datos al fallar")
        }
    }
}
