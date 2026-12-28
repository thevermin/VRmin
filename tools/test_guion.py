"""El guion para grabar (Guion.java): los pasos del archivo, y que solo siga con lo que cada uno espera."""
from pathlib import Path
import os, subprocess, tempfile
R = Path(__file__).resolve().parent.parent
sdk = [Path(d) for d in (os.environ.get('ANDROID_HOME'), Path.home()/'Library/Android/sdk', '/home/claude/tools/sdk') if d]
jars = [j for s in sdk for j in sorted(s.glob('platforms/android-*/android.jar'))]
if not jars: print('guion: salteada (sin SDK de Android)'); raise SystemExit
with tempfile.TemporaryDirectory() as d:
    p = Path(d)/'org/questvrbridge/client'; p.mkdir(parents=True)
    (p/'Guion.java').write_text((R/'quest-app/app/src/main/java/org/questvrbridge/client/Guion.java').read_text())
    # (lo de dibujar no se usa acá: alcanza con que compile)
    (p/'Ui.java').write_text('''package org.questvrbridge.client; import android.content.Context;
class Ui { static final int TEXT=0, TEXT2=0; static int dp(Context c,int v){return v;} static android.graphics.drawable.Drawable glass(Context c,int r,int a){return null;}
 static android.widget.TextView label(Context c,String s,int z,int k,boolean b){return null;} }
class WidgetKit { static int ACCENT; } class I18n { static String t(String s){return s;} }''')
    (p/'P.java').write_text(r'''package org.questvrbridge.client;
class P { static void si(boolean b, String q) { if (!b) throw new AssertionError(q); }
 public static void main(String[] a) {
  Guion g = new Guion("# Uno\r\nHola.\r\nChau.\r\n\r\n \nAhora la Mac\n> Conectala\n@ Mac conectada: | Pantalla abierta\n\n# Dos\n\n> Solo hacer\n@ Lugar: \n");
  si(!g.vacio(), "vacío");
  si(!g.paso("Mac conectada: x"), "el primero no espera nada"); g.mover(1);
  si(!g.paso("Mac desconectada"), "otro aviso"); si(g.paso("Pantalla abierta (x)"), "la segunda opción"); si(g.paso("Mac conectada: M4"), "la primera"); g.mover(1);
  si(g.paso("Lugar: Aurora"), "el tercero"); g.mover(1); si(!g.paso("Lugar: Aurora"), "terminado"); g.mover(5); g.mover(-1); si(g.paso("Lugar: A"), "volver");
  g.mover(-9); si(!g.paso("Lugar: A"), "el principio");
  si(new Guion("\n\n# nada\n").vacio(), "sin pasos"); System.out.println("guion: bien");
 } }''')
    subprocess.run(['javac','-nowarn','-cp',str(jars[-1]),'-d',d,*map(str,p.glob('*.java'))],check=True)
    subprocess.run(['java','-cp',f'{d}:{jars[-1]}','org.questvrbridge.client.P'],check=True)
