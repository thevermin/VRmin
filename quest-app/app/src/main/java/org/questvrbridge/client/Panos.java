package org.questvrbridge.client;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;

import java.io.InputStream;
import java.nio.ByteBuffer;
import java.util.HashMap;
import java.util.Map;

/**
 * VRmin OS: los lugares con fotos panorámicas (de Poly Haven, CC0), como los ambientes de visionOS.
 * Cada lugar: su número (el de la parte nativa), su nombre, la foto (en assets/panos) y hacia dónde mira de entrada.
 */
final class Panos {
    static final int ROOM = 3;   // tu cuarto (passthrough)
    // (fotos de 16K de Poly Haven, comprimidas para el procesador gráfico; ids nuevos: las de antes ya no están)
    static final int[] ENVS = {10, 11, 12, 13};
    private static final String[] NAMES = {"Playa", "Amanecer en el mar", "Montañas al alba", "Prado alpino"};
    private static final String[] FILES = {"spiaggia_di_mondello", "umhlanga_sunrise", "kiara_1_dawn", "immenstadter_horn"};
    private static final float[] YAW = {3.14f, 0.63f, 0.31f, 0.75f};   // (qué parte de la foto queda adelante: el mar, el sol, el alba, el valle)

    private static int idx(int env) { for (int i = 0; i < ENVS.length; i++) if (ENVS[i] == env) return i; return -1; }
    static boolean isPano(int env) { return idx(env) >= 0; }
    static String name(int env) {
        if (isSplat(env)) { java.io.File f = splatFile(env); return env == SPLAT_BUILTIN ? I18n.t("Fuente") : f == null ? "?" : niceName(f.getName()); }
        int i = idx(env); return i < 0 ? I18n.t("Tu cuarto") : I18n.t(NAMES[i]);
    }
    /** Un lugar que se puede elegir (foto o escena 3D que todavía está). */
    static boolean isPlace(int env) { return isPano(env) || (isSplat(env) && splatFile(env) != null); }

    // ---------------------------------------------------------------- salas 3D (Gaussian splats)
    // La incluida (20) y las tuyas: los .spz, .ply o .splat que pongas en Android/data/com.vrmin.os/files/Salas (21…39)
    static final int SPLAT_BUILTIN = 20;
    private static Context ctx;
    static void init(Context c) { ctx = c.getApplicationContext(); }
    static boolean isSplat(int env) { return env >= 20 && env <= 39; }
    static java.io.File splatDir() {
        java.io.File d = ctx == null ? null : ctx.getExternalFilesDir("Salas");
        if (d != null) d.mkdirs();
        return d;
    }
    private static java.io.File[] userSplats() {
        java.io.File d = splatDir();
        java.io.File[] fs = d == null ? null : d.listFiles(f -> { String n = f.getName().toLowerCase(java.util.Locale.ROOT);
            return f.isFile() && (n.endsWith(".spz") || n.endsWith(".ply") || n.endsWith(".splat")); });
        if (fs == null) return new java.io.File[0];
        java.util.Arrays.sort(fs, (a, b) -> a.getName().compareToIgnoreCase(b.getName()));
        return fs.length > 19 ? java.util.Arrays.copyOf(fs, 19) : fs;
    }
    private static java.io.File splatFile(int env) {
        if (env == SPLAT_BUILTIN) return ctx == null ? null : new java.io.File(ctx.getFilesDir(), "salas/fuente.spz");
        java.io.File[] fs = userSplats();
        int k = env - 21;
        return k >= 0 && k < fs.length ? fs[k] : null;
    }
    private static String niceName(String n) {
        int dot = n.lastIndexOf('.');
        n = (dot > 0 ? n.substring(0, dot) : n).replace('_', ' ').replace('-', ' ').trim();
        return n.isEmpty() ? "?" : Character.toUpperCase(n.charAt(0)) + n.substring(1);
    }

    /** Todos los lugares, en orden: tu cuarto, las fotos y las escenas 3D. */
    static int[] all() {
        int nu = userSplats().length;
        int[] a = new int[ENVS.length + 2 + nu];
        a[0] = ROOM; System.arraycopy(ENVS, 0, a, 1, ENVS.length);
        a[ENVS.length + 1] = SPLAT_BUILTIN;
        for (int k = 0; k < nu; k++) a[ENVS.length + 2 + k] = 21 + k;
        return a;
    }

    /** Una escena 3D: se carga en la parte nativa (en su hilo) y done se llama cuando ya se puede ver (o si no se pudo). */
    private static void loadSplat(Context c, int env, Runnable done) {
        final android.os.Handler ui = new android.os.Handler(android.os.Looper.getMainLooper());
        new Thread(() -> {
            java.io.File f = splatFile(env);
            if (env == SPLAT_BUILTIN && f != null) {
                // (la incluida viene adentro de la app: se copia una vez a una carpeta para leerla de ahí)
                try (InputStream in = c.getAssets().open("salas/fuente.spz")) {
                    long size = c.getAssets().openFd("salas/fuente.spz").getLength();
                    if (!f.isFile() || f.length() != size) {
                        f.getParentFile().mkdirs();
                        try (java.io.OutputStream out = new java.io.FileOutputStream(f)) {
                            byte[] b = new byte[1 << 16]; int n;
                            while ((n = in.read(b)) > 0) out.write(b, 0, n);
                        }
                    }
                } catch (Exception e) { OsLog.i("Sala 3D: no se pudo preparar la incluida: " + e); f = null; }
            }
            if (f == null || !f.isFile()) { ui.post(() -> { if (done != null) done.run(); }); return; }
            OsLog.i("Sala 3D: cargando " + f.getName() + " (" + (f.length() >> 20) + " MB)");
            VrActivity.nativeLoadSplats(f.getAbsolutePath(), env);
            for (int t = 0; t < 900 && !VrActivity.nativeSplatsReady(env); t++) {   // (hasta 3 minutos)
                try { Thread.sleep(200); } catch (InterruptedException ignored) { }
            }
            OsLog.i("Sala 3D: " + f.getName() + (VrActivity.nativeSplatsReady(env) ? " lista" : " no se pudo cargar"));
            ui.post(() -> { if (done != null) done.run(); });
        }, "sala-3d").start();
    }

    private static int loaded = -1, loading = -1;

    /** Carga la foto de ese lugar (en otro hilo) y la pasa a la parte nativa; después llama a done (en el hilo principal). */
    static void load(Context c, int env, Runnable done) {
        if (isSplat(env)) { loadSplat(c.getApplicationContext(), env, done); return; }
        int i = idx(env);
        if (i < 0 || env == loaded) { if (done != null) done.run(); return; }
        if (env == loading) return;
        loading = env;
        final Context app = c.getApplicationContext();
        final android.os.Handler ui = new android.os.Handler(android.os.Looper.getMainLooper());
        new Thread(() -> {
            // más de 8K (12K): ya comprimida para el procesador gráfico (ASTC), se pasa tal cual
            ByteBuffer astc = null;
            // (directo a la memoria que lee la parte nativa, sin copias de por medio: son 42 MB)
            try (android.content.res.AssetFileDescriptor fd = app.getAssets().openFd("panos/" + FILES[i] + ".astcpack");
                 java.io.FileInputStream fi = fd.createInputStream()) {
                astc = ByteBuffer.allocateDirect((int) fd.getLength());
                java.nio.channels.FileChannel ch = fi.getChannel();
                long at = fd.getStartOffset();   // (el archivo es el APK entero: la foto empieza ahí)
                while (astc.hasRemaining()) { int n = ch.read(astc, at + astc.position()); if (n <= 0) break; }
                astc.rewind();
            } catch (java.io.IOException ignored) { }   // (no tiene: va la foto JPG)
            catch (OutOfMemoryError oom) { OsLog.i("Lugar: no hay memoria para la foto " + FILES[i]); astc = null; }
            if (astc != null) {
                sendFx(app, env, i);
                VrActivity.nativeSetPanoAstc(env, astc, YAW[i]);
                OsLog.i("Lugar: foto " + FILES[i] + " cargada (ASTC, " + (astc.capacity() >> 20) + " MB)");
                ui.post(() -> { loaded = env; if (loading == env) loading = -1; if (done != null) done.run(); });
                return;
            }
            try (InputStream in = app.getAssets().open("panos/" + FILES[i] + ".jpg")) {
                // la foto es de 8K (8192 × 4096): se lee de a franjas directo a la memoria de la textura, así no hay
                // dos copias enteras a la vez (serían 270 MB)
                android.graphics.BitmapRegionDecoder dec = android.graphics.BitmapRegionDecoder.newInstance(in);
                if (dec == null) throw new Exception("no se pudo leer la foto");
                int w = dec.getWidth(), h = dec.getHeight();
                ByteBuffer buf = ByteBuffer.allocateDirect(w * h * 4);   // (RGBA, como la espera la textura)
                BitmapFactory.Options o = new BitmapFactory.Options();
                o.inPreferredConfig = Bitmap.Config.ARGB_8888;
                final int STRIP = 256;
                for (int y = 0; y < h; y += STRIP) {
                    Bitmap b = dec.decodeRegion(new android.graphics.Rect(0, y, w, Math.min(h, y + STRIP)), o);
                    if (b == null) throw new Exception("no se pudo leer la foto (fila " + y + ")");
                    b.copyPixelsToBuffer(buf);
                    o.inBitmap = b.getHeight() == STRIP ? b : null;   // (la misma memoria para la franja siguiente)
                    if (o.inBitmap == null) b.recycle();
                }
                if (o.inBitmap != null) o.inBitmap.recycle();
                dec.recycle();
                buf.rewind();
                sendFx(app, env, i);
                VrActivity.nativeSetPano(env, buf, w, h, YAW[i]);
                OsLog.i("Lugar: foto " + FILES[i] + " cargada (" + w + "×" + h + ")");
                ui.post(() -> { loaded = env; if (loading == env) loading = -1; if (done != null) done.run(); });
            } catch (Throwable t) {
                OsLog.i("Lugar: no se pudo cargar la foto " + FILES[i] + ": " + t);
                ui.post(() -> { if (loading == env) loading = -1; if (done != null) done.run(); });
            }
        }, "foto-lugar").start();
    }

    /** Lo que se le suma a la foto del lugar (si tiene): su profundidad (para que al mover la cabeza las cosas cercanas
     *  se muevan más que las lejanas, como en visionOS) y dónde están las nubes que se mueven. Un PNG: rojo = nubes,
     *  verde y azul = la distancia (16 bits, en escala logarítmica). */
    private static void sendFx(Context app, int env, int i) {
        ByteBuffer sky = null, dep = null; int fw = 0, fh = 0;
        try (InputStream mi = app.getAssets().open("panos/" + FILES[i] + "_fx.png")) {
            BitmapFactory.Options o = new BitmapFactory.Options();
            o.inPremultiplied = false;
            o.inPreferredColorSpace = android.graphics.ColorSpace.get(android.graphics.ColorSpace.Named.SRGB);
            Bitmap m = BitmapFactory.decodeStream(mi, null, o);
            if (m != null) {
                fw = m.getWidth(); fh = m.getHeight();
                int[] px = new int[fw];
                sky = ByteBuffer.allocateDirect(fw * fh);
                dep = ByteBuffer.allocateDirect(fw * fh * 2).order(java.nio.ByteOrder.nativeOrder());
                for (int y = 0; y < fh; y++) {
                    m.getPixels(px, 0, fw, 0, y, fw, 1);
                    for (int p : px) { sky.put((byte) ((p >> 16) & 0xff)); dep.putShort((short) (((p >> 8) & 0xff) << 8 | (p & 0xff))); }
                }
                sky.rewind(); dep.rewind();
                m.recycle();
            }
        } catch (Exception ignored) { }   // (sin efectos: la foto sola)
        // como visionOS: cerca tuyo, el piso en 3D de verdad (su forma, para el pasto) y su textura de detalle
        int[] gs = new int[2], ds = new int[2];
        ByteBuffer ground = sky == null ? null : gray(app, "panos/" + FILES[i] + "_ground.png", gs);
        ByteBuffer detail = ground == null ? null : gray(app, "panos/grass_detail.png", ds);
        VrActivity.nativeSetPanoFx(env, sky, dep, fw, fh, ground, gs[0], gs[1], detail, ds[0], ds[1]);
    }

    /** Una imagen en grises (un byte por punto), o null si no está. */
    private static ByteBuffer gray(Context app, String path, int[] size) {
        try (InputStream in = app.getAssets().open(path)) {
            BitmapFactory.Options o = new BitmapFactory.Options();
            o.inPremultiplied = false;
            Bitmap m = BitmapFactory.decodeStream(in, null, o);
            if (m == null) return null;
            int w = m.getWidth(), h = m.getHeight();
            int[] px = new int[w];
            ByteBuffer b = ByteBuffer.allocateDirect(w * h);
            for (int y = 0; y < h; y++) { m.getPixels(px, 0, w, 0, y, w, 1); for (int p : px) b.put((byte) ((p >> 16) & 0xff)); }
            b.rewind();
            m.recycle();
            size[0] = w; size[1] = h;
            return b;
        } catch (Exception e) { return null; }
    }

    private static final Map<Integer, Bitmap> thumbs = new HashMap<>();

    /** Una versión chiquita de la foto (para el Inicio y el centro de control). Null para tu cuarto. */
    static Bitmap thumb(Context c, int env) { return thumb(c, env, 1f); }

    /** Lo mismo, con otra forma (ancho / alto), por ejemplo la de la tarjeta del centro de control. */
    static Bitmap thumb(Context c, int env, float aspect) {
        int i = idx(env);
        if (i < 0) return null;
        int key = env * 1000 + Math.round(aspect * 100);
        Bitmap t = thumbs.get(key);
        if (t != null) return t;
        // (si tiene una versión chica ya hecha, esa: la grande puede venir comprimida para el procesador gráfico)
        boolean mini = true;
        InputStream src;
        try { src = c.getAssets().open("panos/" + FILES[i] + "_mini.jpg"); }
        catch (Exception e) { mini = false; try { src = c.getAssets().open("panos/" + FILES[i] + ".jpg"); } catch (Exception e2) { return null; } }
        try (InputStream in = src) {
            BitmapFactory.Options o = new BitmapFactory.Options();
            o.inSampleSize = mini ? 1 : 8;   // (8192 → 1024 de ancho)
            Bitmap b = BitmapFactory.decodeStream(in, null, o);
            if (b == null) return null;
            // la parte de adelante (la que se ve al entrar), cuadrada
            int w = b.getWidth(), h = b.getHeight();
            int cx = Math.round(((YAW[i] / (float) (2 * Math.PI)) + 0.5f) * w) % w;
            int th = Math.min(h * 2 / 3, Math.round(w / 4f / Math.max(aspect, 0.2f))), tw = Math.round(th * aspect);
            int x0 = Math.max(0, Math.min(w - tw, cx - tw / 2)), y0 = Math.max(0, h / 2 - th / 2);
            t = Bitmap.createBitmap(b, x0, y0, tw, th);
            thumbs.put(key, t);
            return t;
        } catch (Exception e) { return null; }
    }

    private Panos() { }
}
