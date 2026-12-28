// Prueba de Pairing y de las carpetas (FileShare.contents), sacados de mac/renderer/main.swift
import Foundation
func ok(_ c: Bool, _ t: String) { print(c ? "bien  \(t)" : "MAL   \(t)"); if !c { exit(1) } }
let dir = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
try! FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
FileManager.default.changeCurrentDirectoryPath(dir.path)
let file = dir.appendingPathComponent("emparejados.json")
func leer() -> [String: [String: String]] { try! JSONSerialization.jsonObject(with: Data(contentsOf: file)) as! [String: [String: String]] }
func dia(_ n: Double) -> String { ISO8601DateFormatter().string(from: Date().addingTimeInterval(-n * 86400)) }
try! JSONSerialization.data(withJSONObject: [
    "quest-viejo": ["token": "aaa", "name": "Quest 3", "since": dia(200)], "quest-nuevo": ["token": "bbb", "name": "Quest 3", "since": dia(20)],
    "quest-usado": ["token": "ccc", "name": "Quest 3", "since": dia(200), "last": dia(3)]]).write(to: file)
let p = Pairing()
func tok(_ r: Pairing.Result) -> String?? { if case .ok(let t) = r { return .some(t) }; return .none }
ok(tok(p.check(["id": "quest-viejo", "token": "aaa"], ip: "", encrypted: true)) == nil, "200 días sin usarse: se olvidó")
ok(tok(p.check(["id": "quest-usado", "token": "ccc"], ip: "", encrypted: false)) == .some(nil), "usado hace 3 días: entra, también con una app anterior")
let nueva = tok(p.check(["id": "quest-nuevo", "token": "bbb"], ip: "", encrypted: true))
ok(nueva != nil && nueva! != nil && nueva!! != "bbb", "la primera vez cifrada cambia la clave")
ok(tok(p.check(["id": "quest-nuevo", "token": "bbb"], ip: "", encrypted: true)) == nil, "la clave de antes ya no sirve")
ok(tok(p.check(["id": "quest-nuevo", "token": nueva!!], ip: "", encrypted: true)) == .some(nil), "la nueva sí, y no cambia más")
ok(tok(p.check(["id": "quest-nuevo", "token": nueva!!], ip: "", encrypted: false)) == nil, "sin cifrar no vuelve a entrar")
ok(leer()["quest-viejo"] == nil && leer()["quest-nuevo"]?["last"]?.prefix(10) == dia(0).prefix(10)[...], "se guarda cuándo se usó")

let v = dir.appendingPathComponent("Viaje/Día 1"); try! FileManager.default.createDirectory(at: v, withIntermediateDirectories: true)
for f in ["Viaje/a.txt", "Viaje/Día 1/b.txt", "Viaje/.oculto", "suelto.txt"] { try! Data("x".utf8).write(to: dir.appendingPathComponent(f)) }
try! FileManager.default.createSymbolicLink(at: dir.appendingPathComponent("Viaje/enlace"), withDestinationURL: URL(fileURLWithPath: "/etc"))
let c = FileShare.contents([dir.appendingPathComponent("suelto.txt"), dir.appendingPathComponent("Viaje")]).map { $0.1 + "|" + $0.0.lastPathComponent }.sorted()
ok(c == ["Viaje/Día 1|b.txt", "Viaje|a.txt", "|suelto.txt"].sorted(), "carpetas: \(c)")
