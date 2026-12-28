"""Las carpetas que llegan de la Mac (FilesApp.folder): dónde va cada archivo, y que ninguna pueda salir de la carpeta."""
from pathlib import Path
import subprocess, tempfile
s = (Path(__file__).resolve().parent.parent/'quest-app/app/src/main/java/org/questvrbridge/client/FilesApp.java').read_text()
def metodo(a): i = s.index(a); return s[i:s.index('\n    }\n', i) + 7]
campos = s[s.index('    private static String lastGroup'):s.index('    /** La carpeta para un archivo que vino')]
with tempfile.TemporaryDirectory() as d:
    d = Path(d)
    (d/'P.java').write_text('import java.io.File;\npublic class P {\n' + campos + metodo('    static File folder(') + metodo('    private static File unique(') + '''
    static void ok(boolean b, String t) { if (!b) throw new RuntimeException(t); }
    public static void main(String[] a) throws Exception {
        File b = new File(a[0]);
        ok(folder(b, "1", "Viaje").equals(new File(b, "Viaje")), "la primera");
        ok(folder(b, "1", "Viaje/Día 1").equals(new File(b, "Viaje/Día 1")) && new File(b, "Viaje/Día 1").isDirectory(), "adentro");
        ok(folder(b, "1", "Viaje").equals(new File(b, "Viaje")), "el mismo arrastre sigue en la misma");
        ok(folder(b, "2", "Viaje/Día 1").equals(new File(b, "Viaje (1)/Día 1")), "otro arrastre no se mezcla");
        for (String x : new String[]{"..", "../x", "Viaje/../..", "/etc", "a//b", ".", ""}) ok(folder(b, "3", x) == null, "pasó " + x);
        System.out.println("carpetas: bien");
    }
}''')
    (d/'b').mkdir()
    subprocess.run(['javac','-encoding','UTF-8','-d',str(d),str(d/'P.java')],check=True)
    subprocess.run(['java','-Dfile.encoding=UTF-8','-Dsun.jnu.encoding=UTF-8','-cp',str(d),'P',str(d/'b')],check=True)
