"""Exercise the macOS log reader using only synthetic samples."""
from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess, os

def sample(stamp,charge,scene=19,cable=False):
    return (f"Batería: {charge} % {'(cargando)' if cable else ''} · 2.77 A · batería 45.0 °C"
            f" · ritmo OpenXR 72 Hz · reloj ms {stamp} · espacio {scene} · reducción térmica activa")

with TemporaryDirectory() as data:
    folder=Path(data)/'logs'
    folder.mkdir()
    def report(lines):
        (folder/'servidor.log').write_text('\n'.join(lines)+'\n')
        return subprocess.check_output(['bash','mac/bateria_lab.sh'],env=dict(os.environ,QVB_DATA=data),text=True)
    rows=[sample(i*30000,80-i//2) for i in range(1,12)]
    s=report(rows+['Juego VR: entrada 72.0/s · salida 71.0/s · espera IDR 2 · errores de códec 3'])
    assert '5.0 min medidos · 60.0 puntos' in s
    assert 'Órbita · 72 Hz · limitada · 2.77 A (n=11)' in s
    assert '71.0 decodificados/s · 2 omitidos' in s and 'errores de códec 3' in s
    s=report([row+f" · escala fondo {pct}%" for row,pct in zip(rows,[46,52,0])])
    assert 'escala media del fondo 49.0% (n=2)' in s
    s=report([rows[0]+" · lectura sí",rows[1]+" · lectura no",
              rows[2]+" · lectura sí · juego sí",sample(120000,79,cable=True)+" · lectura sí"])
    assert ' · lectura · 2.77 A (n=1)' in s and ' · fuera de lectura · 2.77 A (n=1)' in s
    for gap in [sample(150000,78,cable=True),sample(100,78),sample(999999,78)]:
        s=report(rows[:4]+[gap]+rows[5:])
        assert 'min medidos' not in s
    s=report([sample(30000,80,18),sample(60000,80,cable=True)])
    assert 'Aurora · 72 Hz' in s and 'Órbita' not in s
    assert 'min medidos' not in report(['Batería: 50 % · batería 42.0 °C']*22)
    s=report([sample(30000,80,20),sample(60000,79,21),sample(90000,78,22),sample(120000,77,23)])
    for place in ("Autocine","Refugio alpino","Muelle al alba","Cueva del valle"):
        assert place+" · 72 Hz" in s
    s=report([sample(30000*(i+1),80,20)+" · cine "+("sí" if i==2 else "no")+" · modo teclado "+str(i) for i in range(4)])
    for mode in ("Auto","Escribir","Fijar","Ocultar"):
        assert "teclado "+mode+" · 2.77 A (n=1)" in s
    assert " · cine · teclado Fijar" in s and s.count(" · cine · teclado")==1
    formats=["normal","21x9","32x9"]
    s=report([sample(30000*(i+1),80,20)+" · formato "+mode for i,mode in enumerate(formats)])
    for mode in formats: assert " · "+mode+" · 2.77 A (n=1)" in s
print('Diagnostics: timing, unplugged estimates, interrupted runs and legacy logs passed')
