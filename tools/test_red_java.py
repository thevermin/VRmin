"""El cifrado del lado Java (Link.secure, el del traspaso de archivos) contra el de VRmin Host (comun/red.c)."""
from pathlib import Path
import re, subprocess, tempfile, glob
R = Path(__file__).resolve().parent.parent
src = (R/'quest-app/app/src/main/java/org/questvrbridge/client/Link.java').read_text()
a = src.index('    static Socket secure('); metodo = src[a:src.index('\n    }\n', a) + 7]
with tempfile.TemporaryDirectory() as d:
    d = Path(d)
    (d/'s.c').write_text(r'''
#include "red.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <netinet/in.h>
#include <sys/socket.h>
int main(int c, char **v) { (void)c; char h[RED_HUELLA]; if (red_identidad(v[1], h)) return 1;
 int l = socket(AF_INET, SOCK_STREAM, 0); struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) }; socklen_t n = sizeof a;
 if (bind(l, (void *)&a, n) || listen(l, 4) || getsockname(l, (void *)&a, &n)) return 2;
 printf("%d %s\n", ntohs(a.sin_port), h); fflush(stdout);
 for (int k = 0; k < 3; k++) { int s = accept(l, 0, 0); if (red_atender(s, 3000) == 1) { static char b[65536]; ssize_t r; long t = 0;
   while (t < 5000000 && (r = red_recibir(s, b, sizeof b, 3000)) > 0) { red_mandar(s, b, r, -1); t += r; } } red_cerrar(s); } return 0; }''')
    (d/'P.java').write_text('import java.net.Socket;\npublic class P {\n' + metodo + r'''
    public static void main(String[] a) throws Exception {
        int port = Integer.parseInt(a[0]); String[] id = {null};
        for (int k = 0; k < 2; k++) {   // la primera vez aprende la huella; la segunda la exige
            Socket s = secure(new Socket("127.0.0.1", port), "127.0.0.1", port, id);
            if (!id[0].equals(a[1])) throw new Exception("huella " + id[0]);
            byte[] b = new byte[5000000]; new java.util.Random(1).nextBytes(b);
            Thread t = new Thread(() -> { try { s.getOutputStream().write(b); s.getOutputStream().flush(); } catch (Exception e) { e.printStackTrace(); } }); t.start();
            if (!java.util.Arrays.equals(b, new java.io.DataInputStream(s.getInputStream()).readNBytes(b.length))) throw new Exception("no vuelve igual");
            t.join(); s.close();
        }
        try { secure(new Socket("127.0.0.1", port), "127.0.0.1", port, new String[]{"00"}); } catch (javax.net.ssl.SSLException e) { System.out.println("java: bien"); return; }
        throw new Exception("aceptó otra identidad");
    }
}''')
    c = R/'comun'
    subprocess.run(['cc','-O2','-w',f'-I{c}',f'-I{c}/mbedtls/include',f'-I{c}/mbedtls/library','-DMBEDTLS_CONFIG_FILE="red_mbedtls.h"',str(d/'s.c'),str(c/'red.c'),*glob.glob(str(c/'mbedtls/library/*.c')),'-lpthread','-o',str(d/'s')],check=True)
    subprocess.run(['javac','-d',str(d),str(d/'P.java')],check=True)
    p = subprocess.Popen([str(d/'s'),str(d/'id.pem')],stdout=subprocess.PIPE,text=True)
    try: subprocess.run(['java','-cp',str(d),'P',*p.stdout.readline().split()],check=True,timeout=60)
    finally: p.kill()
