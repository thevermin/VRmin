"""Exercise the real shell selection without starting Wine or modifying the user's prefix."""
import os
import shutil
import subprocess
import tempfile
from pathlib import Path

with tempfile.TemporaryDirectory(prefix="VRmin engines ") as tmp:
    root = Path(tmp)
    res = root / "qvb"
    res.mkdir()
    src = Path(__file__).resolve().parents[1] / "mac/app/recursos"
    for script in ("wine.sh", "entorno.sh"):
        shutil.copy2(src / script, res)
    for file in ("arreglo_errores.dylib", "arreglo_gptk3.dylib", "gptk/questvrbridge_openxr.dll",
                 "gptk/questvrbridge_openxr.json", "../motor/gptk/gptk3/wswine.bundle/bin/wine",
                 "../motor/gptk/gptk3/wswine.bundle/bin/wineserver", "../motor/gptk/gptk3/external/libd3dshared.dylib",
                 "../motor/gptk/gptk3/external/D3DMetal.framework/D3DMetal", "test.exe"):
        path = res / file
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("test")
        path.chmod(0o755)

    def run(runtime, expected, mode="directo", install="", selected="gptk3"):
        (root/"motor_activo").write_text(selected)
        command = '''
set -e
source "$1/entorno.sh"
[ "$GPTK3_ACTIVO" = 0 ]
CARPETA="$RES"
EXE=test.exe
seleccionar_motor_juego
[ "$GPTK3_ACTIVO" = "$2" ]
[ "$RUNTIME" = "$3" ]
if [ "$2" = 1 ]; then
    [ "$WINE_REAL" = "$P/motor/gptk/gptk3/wswine.bundle/bin/wine" ]
    [ "$QVB_ARREGLO" = "$RES/arreglo_errores.dylib:$RES/arreglo_gptk3.dylib" ]
else
    [ "$WINE_REAL" = "$P/motor/wswine.bundle/bin/wine" ]
    [ "$QVB_ARREGLO" = "$RES/arreglo_errores.dylib" ]
fi
'''
        subprocess.run(["bash","-c",command,"_",str(res),str(expected),runtime],check=True,
                       env=dict(os.environ,QVB_DATA=tmp,RUNTIME=runtime,LANZAR=mode,QVB_MOTOR_INSTALL=install))

    run("steamvr",0)
    run("openxr",1)
    run("openvr",1)
    run("plano",0)
    run("openxr",0,mode="steam")
    run("openxr",0,install="1")
    run("openxr",0,selected="dxmt")
    (res/"gptk/questvrbridge_openxr.dll").unlink()
    run("openxr",0)
    (res/"gptk/questvrbridge_openxr.dll").write_text("test")
    path.unlink()
    run("openxr",0)
    path.write_text("test")
    (root/"motor/gptk/gptk3/external/libd3dshared.dylib").unlink()
    run("openxr",0)
    print("Wine selection: 10 scenarios OK")
