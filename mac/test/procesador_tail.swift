
// Un proceso que ocupa un núcleo entero y se hace pasar por uno de Wine (su carpeta dice «wine» y abre un .exe de
// Windows): tiene que salir con el nombre del .exe y cerca de 100 %
let dir = CommandLine.arguments[1], exe = dir + "/loader"
try? FileManager.default.removeItem(atPath: exe)
let src = dir + "/loader.c"
try! "int main(void) { volatile unsigned long x = 0; for (;;) x++; }".write(toFile: src, atomically: true, encoding: .utf8)
func run(_ path: String, _ args: [String]) -> Process {
    let p = Process(); p.executableURL = URL(fileURLWithPath: path); p.arguments = args; try! p.run(); return p
}
run("/usr/bin/cc", ["-O0", src, "-o", exe]).waitUntilExit()
let busy = run(exe, ["C:\\juegos\\Mi Juego\\Aircar.exe", "-vr"])
let cpu = CpuTop()
let first = cpu.line()
sleep(6)
let line = cpu.line() ?? ""
busy.terminate()
print(line)
let n = line.components(separatedBy: "Aircar.exe ").dropFirst().first.flatMap { Int($0.prefix { $0.isNumber }) } ?? 0
guard first == nil, n > 60, n < 115 else { print("MAL: se esperaba Aircar.exe cerca de 100 %"); exit(1) }
print("bien")
