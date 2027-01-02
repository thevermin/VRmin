package org.questvrbridge.client;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;

/**
 * Los espacios: cuáles hay, cómo se llaman, y cuáles están en el visor. Aurora viene siempre. La Cueva, Siroco, la Ciudad, Órbita el
 * Estudio y el Tren se bajan la primera vez que los elegís (en la app de Lab vienen adentro). Los que no usás se pueden eliminar.
 */
final class Panos {
    static final int ROOM = 3;   // tu cuarto (passthrough)
    static final int AURORA = 18, ORBIT = 19, CAVE = 23, SIROCO = 24, CITY = 28, STUDIO = 29, TRAIN = 30;   // (del 25 al 27, los VRtice)
    private static final int[] ALL = {ROOM, AURORA, ORBIT, CAVE, SIROCO, CITY, STUDIO, TRAIN};

    /** Un espacio que se baja: un .zip en la rama «espacios» del repositorio público (tools/espacios/empaquetar.py). */
    private static final class Pack {
        final String name, sha; final int mb;
        Pack(String name, int mb, String sha) { this.name = name; this.mb = mb; this.sha = sha; }
        String url() { return "https://raw.githubusercontent.com/thevermin/VRmin/espacios/" + name + "-" + sha.substring(0, 8) + ".zip"; }
    }
    private static final Pack CAVE_PACK = new Pack("cueva", 25, "288b3fee5fb8f4b6c4b5a5d678d6f8568036b7fb723d75f5b36c40de3ec00f6d"),
            SIROCO_PACK = new Pack("siroco", 14, "ebf1d207c9624b5e315899776edf3a2424417c933779019cb77d3e77131002cd"),
            CITY_PACK = new Pack("ciudad", 25, "cfb881af9ea3e37643605a86236e5f06511af76835ebdde51ee90447bfd99c28"),
            ORBIT_PACK = new Pack("orbita", 26, "40b31177adafe9248aee65a7d0cfa896b7b01ae77af97ea33cdabbfbb24b67a4"),
            STUDIO_PACK = new Pack("estudio", 19, "454f57815c790e552a80e717b766c55a96a1a3b05a6ea5ecd331b7cd35d88c92"),
            TRAIN_PACK = new Pack("tren", 20, "cd2aea03e4bcacef1abed1ab1174ff4c8f8ed07e6f8ee9713130a9b516ad4b40");
    private static Pack pack(int env) { return env == CAVE ? CAVE_PACK : env == SIROCO ? SIROCO_PACK : env == CITY ? CITY_PACK : env == ORBIT ? ORBIT_PACK : env == STUDIO ? STUDIO_PACK : env == TRAIN ? TRAIN_PACK : null; }

    private static File dir(Context c) { return new File(c.getFilesDir(), "panos"); }
    private static File done(Context c, Pack p) { return new File(dir(c), p.name + ".listo"); }   // (dice qué versión se bajó)
    private static boolean bundled(Context c, Pack p) {
        try (InputStream in = c.getAssets().open("panos/" + p.name + (p == SIROCO_PACK ? ".alt" : ".malla"))) { return true; }
        catch (IOException e) { return false; }
    }
    private static boolean downloaded(Context c, Pack p) {
        try { return p.sha.equals(new String(java.nio.file.Files.readAllBytes(done(c, p).toPath()), java.nio.charset.StandardCharsets.UTF_8)); }
        catch (IOException e) { return false; }
    }
    private static Set<String> removed(Context c) { return prefs(c).getStringSet("spacesRemoved", java.util.Collections.emptySet()); }
    private static android.content.SharedPreferences prefs(Context c) { return c.getSharedPreferences("qvb", Context.MODE_PRIVATE); }
    private static void setRemoved(Context c, int env, boolean gone) {
        Set<String> s = new HashSet<>(removed(c));
        if (gone) s.add("" + env); else s.remove("" + env);
        prefs(c).edit().putStringSet("spacesRemoved", s).apply();
    }

    /** ¿Ya está en el visor? Tu cuarto y Aurora, siempre. */
    static boolean available(Context c, int env) {
        if (VRtice.slot(env)) return VRtice.exists(c, env);
        if (removed(c).contains("" + env)) return false;
        Pack p = pack(env);
        return p == null || bundled(c, p) || downloaded(c, p);
    }
    /** Cuántos MB hay que bajar para tenerlo (0: vuelve sin bajar nada). */
    static int sizeMb(Context c, int env) { Pack p = pack(env); return p == null || bundled(c, p) ? 0 : p.mb; }
    static boolean removable(int env) { return VRtice.slot(env) || pack(env) != null; }

    /** Elimina un espacio. Los de VRtice, para siempre; los demás se pueden volver a poner. */
    static boolean remove(Context c, int env) {
        if (VRtice.slot(env)) return VRtice.delete(c, env);
        setRemoved(c, env, true);
        Pack p = pack(env);
        if (p != null) clean(c, p);
        return true;
    }
    private static void clean(Context c, Pack p) {
        done(c, p).delete();
        File[] all = dir(c).listFiles();
        if (all != null) for (File f : all) if (f.getName().startsWith(p.name)) f.delete();
    }
    /** Al abrir: borra lo que dejaron los espacios que ya no existen (las fotos 360) y las bajadas cortadas. */
    static void tidy(Context c) {
        File[] all = dir(c).listFiles();
        if (all == null) return;
        for (File f : all) {
            boolean known = false;
            for (Pack p : new Pack[]{CAVE_PACK, SIROCO_PACK, CITY_PACK, ORBIT_PACK, STUDIO_PACK, TRAIN_PACK}) known |= f.getName().startsWith(p.name) && downloaded(c, p);
            if (!known) f.delete();
        }
    }

    private static final Set<Integer> downloading = java.util.Collections.synchronizedSet(new HashSet<>());
    static boolean downloading(int env) { return downloading.contains(env); }

    /** Trae un espacio: progress con el porcentaje y done con si salió bien (los dos en el hilo principal).
     *  Recién vale cuando están todos los archivos y son los que tienen que ser. */
    static void download(Context context, int env, java.util.function.IntConsumer progress, java.util.function.Consumer<Boolean> done) {
        final Context c = context.getApplicationContext();
        final Pack p = pack(env);
        if (p == null || bundled(c, p)) { setRemoved(c, env, false); done.accept(true); return; }
        if (!downloading.add(env)) return;
        final android.os.Handler ui = new android.os.Handler(android.os.Looper.getMainLooper());
        new Thread(() -> {
            boolean ok = false;
            File zip = new File(dir(c), p.name + ".bajando");
            try {
                dir(c).mkdirs();
                clean(c, p);
                fetch(p, zip, pct -> ui.post(() -> progress.accept(pct)));
                if (!p.sha.equals(unpack(zip, p.name, dir(c)))) throw new IOException("no es el archivo esperado");
                java.nio.file.Files.write(done(c, p).toPath(), p.sha.getBytes(java.nio.charset.StandardCharsets.UTF_8));
                setRemoved(c, env, false);
                ok = true;
                OsLog.i("Espacio bajado: " + p.name);
            } catch (Exception e) {
                clean(c, p);
                OsLog.i("No se pudo bajar el espacio " + p.name + ": " + e);
            }
            zip.delete();
            downloading.remove(env);
            final boolean fin = ok;
            ui.post(() -> done.accept(fin));
        }, "espacio-" + p.name).start();
    }
    private static void fetch(Pack p, File to, java.util.function.IntConsumer progress) throws IOException {
        java.net.HttpURLConnection h = (java.net.HttpURLConnection) new java.net.URL(p.url()).openConnection();
        try {
            h.setConnectTimeout(15000); h.setReadTimeout(30000);
            h.setRequestProperty("Accept-Encoding", "identity");
            if (h.getResponseCode() != 200) throw new IOException("HTTP " + h.getResponseCode());
            final long total = Math.max(1, h.getContentLengthLong() > 0 ? h.getContentLengthLong() : p.mb * 1000000L), most = p.mb * 2000000L;
            try (InputStream in = h.getInputStream(); java.io.FileOutputStream out = new java.io.FileOutputStream(to)) {
                byte[] buf = new byte[1 << 16];
                long got = 0; int last = -3;
                for (int n; (n = in.read(buf)) > 0; ) {
                    if ((got += n) > most) throw new IOException("archivo demasiado grande");
                    out.write(buf, 0, n);
                    int pct = (int) Math.min(99, got * 100 / total);
                    if (pct >= last + 3) progress.accept(last = pct);
                }
            }
        } finally { h.disconnect(); }
    }
    /** Abre el .zip y devuelve la huella de lo que trajo (la misma cuenta que empaquetar.py). */
    static String unpack(File zip, String name, File into) throws IOException {
        java.security.MessageDigest sum;
        try { sum = java.security.MessageDigest.getInstance("SHA-256"); } catch (java.security.NoSuchAlgorithmException e) { throw new IOException(e); }
        try (java.util.zip.ZipFile z = new java.util.zip.ZipFile(zip)) {
            java.util.List<? extends java.util.zip.ZipEntry> list = java.util.Collections.list(z.entries());
            list.sort(java.util.Comparator.comparing(java.util.zip.ZipEntry::getName));
            byte[] buf = new byte[1 << 16];
            long left = 200L << 20;
            for (java.util.zip.ZipEntry e : list) {
                if (!e.getName().matches("[a-z_.]+") || !e.getName().startsWith(name) || e.getSize() < 0 || (left -= e.getSize()) < 0) throw new IOException("contenido raro");
                sum.update((e.getName() + "\n" + e.getSize() + "\n").getBytes(java.nio.charset.StandardCharsets.UTF_8));
                try (InputStream in = z.getInputStream(e); java.io.FileOutputStream out = new java.io.FileOutputStream(new File(into, e.getName()))) {
                    for (int n; (n = in.read(buf)) > 0; ) { sum.update(buf, 0, n); out.write(buf, 0, n); }
                }
            }
        }
        StringBuilder hex = new StringBuilder();
        for (byte b : sum.digest()) hex.append(String.format("%02x", b));
        return hex.toString();
    }

    /** Qué es el lugar (traducido), o null (tu cuarto). */
    static String[] info(int env) {
        if (VRtice.slot(env)) return new String[]{"VRtice", I18n.english() ? "Your scan, in 3D" : "Tu escaneo, en 3D"};
        String what = env == CITY ? "Terraza sobre una avenida del futuro" : env == SIROCO ? "Mar de dunas entre monolitos" : env == CAVE ? "Gruta abierta a un lago de montaña"
                : env == STUDIO ? "Altillo frente a un jardín bajo la lluvia" : env == TRAIN ? "Coche salón que cruza un valle" : env == ORBIT ? "Observatorio orbital" : env == AURORA ? "Mirador sobre un lago de montaña" : null;
        return what == null ? null : new String[]{I18n.t(what), I18n.t("Espacio 3D animado de VRmin")};
    }
    static String name(int env) {
        if (VRtice.slot(env)) return VRtice.title(env);
        return env == SIROCO ? "Siroco" : I18n.t(env == CAVE ? "Cueva del valle" : env == CITY ? "Ciudad de neón" : env == ORBIT ? "Órbita" : env == STUDIO ? "Estudio con lluvia" : env == TRAIN ? "Tren al valle" : env == AURORA ? "Aurora austral" : "Tu cuarto");
    }
    /** Un lugar que se puede elegir (que no es tu cuarto). */
    static boolean isPlace(int env) { return env != ROOM && (VRtice.slot(env) || Arrays.stream(ALL).anyMatch(e -> e == env)); }
    /** Todos los lugares, en orden: tu cuarto y los demás. */
    static int[] all() { return ALL.clone(); }

    private static final java.util.concurrent.ExecutorService one = java.util.concurrent.Executors.newSingleThreadExecutor();
    private static final java.util.concurrent.atomic.AtomicLong requests = new java.util.concurrent.atomic.AtomicLong();
    /** Prepara un lugar y después llama a done (en el hilo principal). Los de VRtice se leen en otro hilo; si se eligen varios
     *  seguido, solo vale el último. */
    static void load(Context c, int env, Runnable done, Runnable failed) {
        long request = requests.incrementAndGet();
        if (!VRtice.slot(env)) { if (done != null) done.run(); return; }
        Context app = c.getApplicationContext();
        one.execute(() -> {
            if (requests.get() != request) return;
            boolean ok = VRtice.load(app, env);
            new android.os.Handler(android.os.Looper.getMainLooper()).post(() -> {
                if (requests.get() != request) return;
                Runnable next = ok ? done : failed;
                if (next != null) next.run();
            });
        });
    }

    private static final Map<Integer, Bitmap> thumbs = new HashMap<>();
    /** Una foto chica del lugar (para el Inicio y el centro de control). Null para tu cuarto. */
    static Bitmap thumb(Context c, int env) { return thumb(c, env, 1f); }
    /** Lo mismo, con otra forma (ancho / alto), por ejemplo la de la tarjeta del centro de control. */
    static Bitmap thumb(Context c, int env, float aspect) {
        if (VRtice.slot(env)) return VRtice.thumb(c, env);
        if (!isPlace(env)) return null;
        int key = env * 1000 + Math.round(aspect * 100);
        Bitmap t = thumbs.get(key);
        if (t != null) return t;
        // (sin el nombre del .zip: estas fotos van siempre en la app, también antes de bajar el espacio)
        String card = env == CITY ? "city" : env == SIROCO ? "siroco" : env == CAVE ? "cave" : env == ORBIT ? "orbit" : env == STUDIO ? "studio" : env == TRAIN ? "train" : "aurora";
        try (InputStream in = c.getAssets().open("panos/" + card + "_mini.jpg")) {
            Bitmap b = BitmapFactory.decodeStream(in);
            if (b == null) return null;
            int w = Math.min(b.getWidth(), Math.round(b.getHeight() * aspect));
            int h = Math.min(b.getHeight(), Math.round(w / aspect));
            t = Bitmap.createBitmap(b, (b.getWidth() - w) / 2, (b.getHeight() - h) / 2, w, h);
            thumbs.put(key, t);
            return t;
        } catch (IOException ignored) { return null; }
    }

    private Panos() { }
}
