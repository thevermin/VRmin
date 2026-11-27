package org.questvrbridge.client;

/**
 * VRmin OS: registro de cada paso de los flujos (emparejar, abrir, cerrar…), para verificar en el visor sin mirar.
 * Se lee con: adb logcat -d -s VRminOS
 */
final class OsLog {
    static void i(String msg) { android.util.Log.i("VRminOS", msg); }
    private OsLog() { }
}
