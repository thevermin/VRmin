package org.questvrbridge.client;

import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

/**
 * VRmin OS: registro de cada paso de los flujos (emparejar, abrir, cerrar…), para verificar en el visor sin mirar.
 * Se lee con: adb logcat -d -s VRminOS
 */
final class OsLog {
    static volatile java.util.function.Consumer<String> oyente;   // (el guion para grabar: ver Guion)
    static void i(String msg) {
        android.util.Log.i("VRminOS", msg);
        java.util.function.Consumer<String> o = oyente;
        if (o != null) o.accept(msg);
    }

    private static final Map<String, Integer> seen = new ConcurrentHashMap<>();
    /** Un error con el que se puede seguir: queda anotado dónde fue (acá y en el registro de VRmin Host), hasta 3 veces por
     *  lugar. Solo el tipo y la línea: el mensaje puede traer algo tuyo (una nota, una dirección). */
    static void fallo(Throwable e) {
        String at = "?";
        for (StackTraceElement s : e.getStackTrace())
            if (s.getClassName().startsWith("org.questvrbridge.")) { at = s.getClassName().substring(25) + ":" + s.getLineNumber(); break; }
        String m = at + " · " + e.getClass().getSimpleName();
        if (seen.merge(m, 1, Integer::sum) > 3) return;
        android.util.Log.w("VRminOS", "Error salteado en " + m);
        if (Link.I.isConnected()) Link.I.send("{\"type\":\"log\",\"msg\":\"Error salteado en " + m + "\"}");
    }
    private OsLog() { }
}
