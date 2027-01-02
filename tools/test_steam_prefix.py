"""Run the Lab installer against a fake engine, without touching a user's prefix."""
import os
import shutil
from pathlib import Path
import subprocess
import tempfile

REAL = Path(__file__).resolve().parents[1] / 'mac/app/recursos'
def executable(path, commands):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text('#!/bin/bash\nset -e\n'+commands)
    path.chmod(0o755)

def check(case, success, repairs, setups):
    with tempfile.TemporaryDirectory(prefix='VRmin test ') as tmp:
        root = Path(tmp)
        # (si ni reparado anda, se llama al instalador del motor, que crea el Windows de nuevo: acá, uno de mentira)
        res = root/'app'
        shutil.copytree(REAL, res)
        executable(res/'instalar_motor.sh', 'echo motor >> "$QVB_DATA/calls"\n[ "$CASE" = recreado ] || exit 1\ntouch "$QVB_DATA/repaired"')
        wine = root/'motor/wswine.bundle'
        (root/'motor/Frameworks').mkdir(parents=True)
        (wine/'lib/wine/x86_64-unix').mkdir(parents=True)
        (wine/'lib/wine/x86_64-unix/winemetal.so').touch()
        executable(wine/'bin/wine', r'''
echo "$1" >> calls
fail() { echo 'wine: could not load kernel32.dll, status c0000135' >&2; exit 53; }
case "$1" in
  wineboot) [ "$2" = -u ]; [ "$CASE" != boot_error ] || exit 42; touch repaired ;;
  */system32/cmd.exe) printf 'VRMIN_CMD_OK\r\n' ;;
  */syswow64/cmd.exe)
    case "$CASE" in
      missing32) [ -s "$WINEPREFIX/drive_c/windows/syswow64/kernel32.dll" ] || fail ;;
      boot_error) [ -f repaired ] || fail ;;
      broken) fail ;;
      recreado) [ "$(grep -c motor calls)" = 1 ] || fail ;;
      silent) exit 0 ;;
    esac
    printf 'VRMIN_CMD_OK\r\n' ;;
  SteamSetup.exe)
    case "$CASE" in
      setup_loader) [ -f repaired ] || fail ;;
      persistent) fail ;;
      unrelated) echo 'other installer error'; exit 5 ;;
    esac
    mkdir -p "$WINEPREFIX/drive_c/Program Files (x86)/Steam"
    touch "$WINEPREFIX/drive_c/Program Files (x86)/Steam/steam.exe" ;;
  *) exit 99 ;;
esac
''')
        executable(root/'bin/curl', 'printf MZ > SteamSetup.exe; dd if=/dev/zero bs=1024 count=1000 >> SteamSetup.exe 2>/dev/null')
        executable(root/'bin/stat', 'echo 1024002')
        env=dict(os.environ, QVB_DATA=tmp, CASE=case, PATH=str(root/'bin')+':'+os.environ['PATH'])
        subprocess.run(['bash','-c','source "$1/entorno.sh"; mkdir -p "$WINEPREFIX"; echo "$MARCA_MOTOR" > "$WINEPREFIX/.wine_usado"', '_',str(res)],check=True,env=env)
        for arch,system in [('i386-windows','syswow64'),('x86_64-windows','system32')]:
            src=wine/'lib/wine'/arch
            src.mkdir()
            (src/'kernel32.dll').write_text(arch)
            dst=root/'prefijo/drive_c/windows'/system
            dst.mkdir(parents=True)
            if system=='system32':
                (dst/'kernel32.dll').write_text('preserve')
        save=root/'prefijo/saved-game'
        save.write_text('untouched')
        out=subprocess.run(['bash',str(res/'instalar_steam.sh')],env=env,capture_output=True,timeout=10)
        assert (out.returncode==0)==success,(case,out)
        calls=(root/'calls').read_text().splitlines()
        assert calls[0].endswith('/system32/cmd.exe') and calls[1].endswith('/syswow64/cmd.exe')
        assert calls.count('wineboot')==repairs and calls.count('SteamSetup.exe')==setups,(case,calls)
        assert calls.count('motor')==(case in ('boot_error','broken','silent','recreado')),(case,calls)
        assert save.read_text()=='untouched'
        assert (root/'prefijo/drive_c/windows/system32/kernel32.dll').read_text()=='preserve'
        if case=='missing32':
            assert (root/'prefijo/drive_c/windows/syswow64/kernel32.dll').read_text()=='i386-windows'
        if case=='setup_loader':
            assert 'c0000135' in (root/'logs/steam_instalacion_anterior.log').read_text()

for args in [('ok',True,0,1),('missing32',True,1,1),('boot_error',False,1,0),
             ('broken',False,1,0),('recreado',True,1,1),('silent',False,1,0),('setup_loader',True,1,2),
             ('persistent',False,1,2),('unrelated',False,0,1)]:
    check(*args)
print('Steam installer: 9 prefix/loader scenarios OK')

# Un programa de Windows que se traba no deja la instalación esperando: se corta, y se cierra ese Windows
import time
with tempfile.TemporaryDirectory(prefix='VRmin test ') as tmp:
    (Path(tmp)/'logs').mkdir(); executable(Path(tmp)/'wineserver','echo "$1" >> "$P/cerrado"'); start=time.time()
    out=subprocess.run(['bash','-c','set -e; source "$1/comprobar_windows.sh"; r=0; con_limite 2 sleep 60 || r=$?; echo $r; r=0; con_limite 5 bash -c "exit 7" || r=$?; echo $r; x=$(A=si con_limite 5 bash -c "echo \\$A"); echo $x','_',str(REAL)],env=dict(os.environ,P=tmp,WINESERVER=tmp+'/wineserver'),capture_output=True,text=True,timeout=20)
    assert out.stdout.split()==['124','7','si'] and time.time()-start<9,out
    assert (Path(tmp)/'cerrado').read_text()=='-k\n' and 'sin terminar a los 2 s' in (Path(tmp)/'logs/windows_check.log').read_text()
print('Límite de espera OK')
