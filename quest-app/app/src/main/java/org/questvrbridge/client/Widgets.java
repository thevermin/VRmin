package org.questvrbridge.client;

import android.content.Context;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.util.Log;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/**
 * Motor de widgets de VRmin OS. Cada widget es un script de JavaScript (assets/widgets/*.js) que corre en su propio
 * QuickJS, en un hilo aparte (así un widget lento nunca traba la sala). El widget arma su pantalla con las piezas de
 * VRmin y la parte nativa avisa acá cada vez que cambia; quien dibuja es WidgetKit.
 */
final class Widgets {
    static { System.loadLibrary("qvbclient"); }

    /** Un widget de los que trae VRmin (assets/widgets/index.json). */
    static final class Info {
        int id; String file, name, size; String[] permissions;
    }

    interface Listener {
        void onShow(int id, String tree);   // (en el hilo principal)
        void onLog(int id, String msg);
    }

    /** Los datos del sistema que pueden ver los widgets con permiso (se piden cada cinco segundos, en el hilo principal). */
    interface Data { String json(); }

    static final int BASE_ID = 0x2E000000;      // números de panel de VRmin OS (ver placePanel en main.cpp)
    static final int GROUP_ID = BASE_ID;        // el grupo de widgets de la sala

    private static Listener listener;
    private static Data data;
    private static HandlerThread thread;
    private static Handler engine;
    private static final Handler main = new Handler(Looper.getMainLooper());
    private static final List<Info> running = new ArrayList<>();

    /** Lee la lista de widgets que trae VRmin. */
    static List<Info> builtIn(Context c) {
        List<Info> out = new ArrayList<>();
        try {
            JSONArray a = new JSONArray(read(c, "widgets/index.json"));
            for (int i = 0; i < a.length(); i++) {
                JSONObject o = a.getJSONObject(i);
                Info w = new Info();
                w.id = BASE_ID + 0x10 + i;   // (número del widget en el motor: van todos en el panel del grupo)
                w.file = o.getString("file");
                w.name = o.optString("name", w.file);
                w.size = o.optString("size", "small");
                JSONArray p = o.optJSONArray("permissions");
                w.permissions = new String[p == null ? 0 : p.length()];
                for (int k = 0; k < w.permissions.length; k++) w.permissions[k] = p.getString(k);
                out.add(w);
            }
        } catch (Exception e) { Log.e("VRmin", "Widgets: no pude leer la lista", e); }
        return out;
    }

    /** Arranca el motor y los widgets pedidos. */
    static void start(Context c, List<Info> list, Listener l, Data d) {
        listener = l; data = d;
        if (thread == null) {
            thread = new HandlerThread("vrmin-widgets");
            thread.start();
            engine = new Handler(thread.getLooper());
            engine.post(Widgets::nativeInit);

        }
        // Al quitar un widget de la selección, tampoco debe recibir ticks de los otros.
        for (Info previous:new ArrayList<>(running)) {
            if (list.contains(previous)) continue;
            running.remove(previous);
            engine.post(() -> nativeStop(previous.id));
        }
        Context app = c.getApplicationContext();
        for (Info w : list) {
            boolean started=false;
            for (Info current:running) if(current.id==w.id) { started=true; break; }
            if(started) continue;
            final String src;
            try { src = read(app, "widgets/" + w.file); } catch (Exception e) { Log.e("VRmin", "Widget " + w.file + ": no se pudo leer", e); continue; }
            JSONArray perms = new JSONArray();
            for (String p : w.permissions) perms.put(p);
            running.add(w);
            engine.post(() -> {
                String err = str(nativeStart(w.id, bytes(src), bytes(perms.toString())));
                if (!err.isEmpty()) onLog(w.id, bytes("No arrancó: " + err));
            });
        }
    }

    static void tap(int id, int action) { if (engine != null) engine.post(() -> nativeTap(id, action)); }

    // El hilo conserva el estado de la calculadora al ocultar el grupo. El cambio
    // de actividad queda ordenado con los ticks en el mismo Looper del motor.
    private static boolean active, feeding;
    static void visible(boolean show, boolean needsData) {
        if (engine == null) return;
        if (active != show) {
            active = show;
            engine.post(() -> {
                engine.removeCallbacks(tick);
                if (show) engine.post(tick);
            });
        }
        boolean want = show && needsData;
        if (feeding != want) {
            feeding = want;
            main.removeCallbacks(feed);
            if (want) main.post(feed);
        }
    }

    static void stopAll() {
        visible(false,false);
        listener=null;
        data=null;
        if (engine == null) return;
        for (Info w : running) { int id = w.id; engine.post(() -> nativeStop(id)); }
        running.clear();
    }

    static List<Info> running() { return running; }

    // Cada 250 ms se corre lo que les toca a los widgets (sus every/after)
    private static final Runnable tick = new Runnable() {
        @Override public void run() {
            nativeTick();
            engine.postDelayed(this, 250);
        }
    };
    // Cada cinco segundos, los datos del sistema (batería, rendimiento, Mac)
    private static final Runnable feed = new Runnable() {
        @Override public void run() {
            if (data != null && engine != null) {
                final byte[] j = bytes(data.json());
                engine.post(() -> nativeData(j));
            }
            if (feeding) {
                boolean perf=false;
                for(Info info:running) if("performance.js".equals(info.file)) { perf=true; break; }
                main.postDelayed(this, perf?1000:5000);
            }
        }
    };

    // ---- llamadas desde la parte nativa (en el hilo de los widgets)
    static void onShow(int id, byte[] tree) {
        final String s = str(tree);
        main.post(() -> { if (listener != null) listener.onShow(id, s); });
    }

    static void onLog(int id, byte[] msg) {
        final String s = str(msg);
        Log.i("VRmin", "Widget " + Integer.toHexString(id) + ": " + s);
        main.post(() -> { if (listener != null) listener.onLog(id, s); });
    }

    private static native void nativeInit();
    private static native byte[] nativeStart(int id, byte[] src, byte[] granted);
    private static native void nativeStop(int id);
    private static native byte[] nativeMeta(int id);
    private static native void nativeData(byte[] json);
    private static native void nativeTick();
    private static native void nativeTap(int id, int action);

    private static byte[] bytes(String s) { return s.getBytes(StandardCharsets.UTF_8); }
    private static String str(byte[] b) { return b == null ? "" : new String(b, StandardCharsets.UTF_8); }

    private static String read(Context c, String path) throws Exception {
        try (InputStream in = c.getAssets().open(path)) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            return out.toString("UTF-8");
        }
    }

    private Widgets() { }
}
