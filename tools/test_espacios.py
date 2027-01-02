"""Los espacios que se bajan: la versión anotada en Panos.java es la de los archivos, y lo que abre la app es lo que se empaquetó."""
import fnmatch,re,subprocess,sys,tempfile
from pathlib import Path
root=Path(__file__).resolve().parents[1]; sys.path.insert(0,str(root/'tools/espacios'))
import empaquetar as e
java=(root/'quest-app/app/src/main/java/org/questvrbridge/client/Panos.java').read_text()
packs={n:(int(mb),sha) for n,mb,sha in re.findall(r'new Pack\("(\w+)", (\d+), "([0-9a-f]{64})"\)',java)}
assert packs.keys()==e.SPACES.keys()
for name in packs: assert packs[name][1]==e.digest(name),f'{name}: cambió. Corré tools/espacios/empaquetar.py y anotá la versión nueva en Panos.java'
gradle=(root/'quest-app/app/build.gradle').read_text(); rules=re.findall(r"'panos/([^']+)'",gradle); assert rules
def skipped(n): return any(fnmatch.fnmatchcase(n,r) for r in rules)
for card in re.findall(r'"(\w+)"',re.search(r'String card = (.*);',java)[1]): assert (e.ASSETS/f'{card}_mini.jpg').exists() and not skipped(f'{card}_mini.jpg'),card   # (la foto de cada uno, en la app publicada)
for f in e.ASSETS.iterdir(): assert skipped(f.name)==any(f in e.files(s) for s in e.SPACES),f.name
with tempfile.TemporaryDirectory() as t:
    t=Path(t); subprocess.run([sys.executable,str(root/'tools/espacios/empaquetar.py'),str(t/'z')],check=True,stdout=subprocess.DEVNULL)
    i=java.index('    static String unpack('); body=java[i:java.index('\n    }\n',i)+7]
    (t/'T.java').write_text('import java.io.*;\nclass T {\n'+body+'public static void main(String[] a) throws Exception { System.out.print(unpack(new File(a[0]),a[1],new File(a[2]))); }\n}\n')
    for name,(mb,sha) in packs.items():
        z=t/'z'/f'{name}-{sha[:8]}.zip'; out=t/name; out.mkdir()
        assert abs(z.stat().st_size/1e6-mb)<1.5
        assert subprocess.run(['java',str(t/'T.java'),str(z),name,str(out)],check=True,capture_output=True,text=True).stdout==sha
        for f in e.files(name): assert (out/f.name).read_bytes()==f.read_bytes()
print('Espacios que se bajan OK')
