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
    // (fotos de 8K de Poly Haven, comprimidas para el procesador gráfico; ids nuevos: las de antes ya no están)
    static final int[] ENVS = {10, 11, 13, 14, 15, 16, 17};
    private static final String[] NAMES = {"Playa", "Amanecer en el mar", "Prado alpino", "Abedules en la nieve", "Claustro medieval", "Noche estrellada",
            "Vía Láctea"};
    private static final String[] FILES = {"spiaggia_di_mondello", "umhlanga_sunrise", "alps_field", "birchwood", "bellapais_abbey_cloister", "rogland_clear_night",
            "milky_way"};
    // (qué parte de la foto queda adelante: el mar, el sol, las montañas, los abedules, el jardín entre los arcos, la Vía
    //  Láctea; en el espacio, el centro de la galaxia)
    private static final float[] YAW = {3.14f, 0.63f, 0.30f, 0.13f, 0.75f, -0.19f, 0f};

    // De dónde es cada lugar y de dónde sale la foto (se ve al apuntarle en el Inicio)
    private static final String[][] INFO = {
            {"Playa de Mondello, Palermo (Italia)", "Foto 360 de Andreas Mischok · Poly Haven (CC0)"},
            {"Umhlanga, Durban (Sudáfrica)", "Foto 360 de Greg Zaal · Poly Haven (CC0)"},
            {"Un prado en los Alpes", "Foto 360 de Andreas Mischok · Poly Haven (CC0)"},
            {"Un bosque de abedules en invierno", "Foto 360 de Sergej Majboroda · Poly Haven (CC0)"},
            {"Abadía de Bellapais (Chipre)", "Foto 360 de Dimitrios Savva y Jarod Guest · Poly Haven (CC0)"},
            {"Rogaland (Noruega), de noche", "Foto 360 de Greg Zaal · Poly Haven (CC0)"},
            {"Toda la galaxia, vista desde la Tierra", "Mapa de estrellas de NASA/Goddard (SVS), con datos de Gaia (ESA)"},
    };
    /** De dónde es el lugar y de dónde sale su foto (traducido), o null (tu cuarto). */
    static String[] info(int env) { int i = idx(env); return i < 0 ? null : new String[]{I18n.t(INFO[i][0]), I18n.t(INFO[i][1])}; }

    private static int idx(int env) { for (int i = 0; i < ENVS.length; i++) if (ENVS[i] == env) return i; return -1; }
    static boolean isPano(int env) { return idx(env) >= 0; }
    static String name(int env) { int i = idx(env); return i < 0 ? I18n.t("Tu cuarto") : I18n.t(NAMES[i]); }
    /** Un lugar que se puede elegir (una foto). */
    static boolean isPlace(int env) { return isPano(env); }

    /** Todos los lugares, en orden: tu cuarto y las fotos. */
    static int[] all() { int[] a = new int[ENVS.length + 1]; a[0] = ROOM; System.arraycopy(ENVS, 0, a, 1, ENVS.length); return a; }

    private static volatile int loaded = -1, loading = -1;
    // (de a una foto por vez, y solo la del último lugar elegido: si se eligen varios seguido, las del medio no se cargan
    // y una que termina tarde no le gana a la que se eligió después)
    private static final java.util.concurrent.ExecutorService one = java.util.concurrent.Executors.newSingleThreadExecutor();
    private static volatile int wanted = -1;

    /** Carga la foto de ese lugar (en otro hilo) y la pasa a la parte nativa; después llama a done (en el hilo principal). */
    static void load(Context c, int env, Runnable done) {
        int i = idx(env);
        wanted = env;
        if (i < 0 || env == loaded) { if (done != null) done.run(); return; }
        if (env == loading) return;
        loading = env;
        final Context app = c.getApplicationContext();
        final android.os.Handler ui = new android.os.Handler(android.os.Looper.getMainLooper());
        one.execute(() -> {
            if (wanted != env || loaded == env) { ui.post(() -> { if (loading == env) loading = -1; }); return; }
            // ya comprimida para el procesador gráfico (ETC2 de 8K: 21 MB con todos sus niveles), se pasa tal cual
            ByteBuffer astc = null;
            // (directo a la memoria que lee la parte nativa, sin copias de por medio)
            try (android.content.res.AssetFileDescriptor fd = app.getAssets().openFd("panos/" + FILES[i] + ".pack");
                 java.io.FileInputStream fi = fd.createInputStream()) {
                astc = ByteBuffer.allocateDirect((int) fd.getLength());
                java.nio.channels.FileChannel ch = fi.getChannel();
                long at = fd.getStartOffset();   // (el archivo es el APK entero: la foto empieza ahí)
                while (astc.hasRemaining()) { int n = ch.read(astc, at + astc.position()); if (n <= 0) break; }
                astc.rewind();
            } catch (java.io.IOException ignored) { }   // (no tiene: va la foto JPG)
            catch (OutOfMemoryError oom) { OsLog.i("Lugar: no hay memoria para la foto " + FILES[i]); astc = null; }
            if (astc != null && wanted != env) { ui.post(() -> { if (loading == env) loading = -1; }); return; }
            if (astc != null) {
                sendFx(app, env, i);
                VrActivity.nativeSetPanoAstc(env, astc, YAW[i]);
                OsLog.i("Lugar: foto " + FILES[i] + " cargada (comprimida, " + (astc.capacity() >> 20) + " MB)");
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
        });
    }

    /** Lo que se le suma a la foto del lugar (si tiene): su profundidad (para que al mover la cabeza las cosas cercanas
     *  se muevan más que las lejanas, como en visionOS) y dónde están las nubes que se mueven. Un PNG: rojo = nubes,
     *  verde y azul = la distancia (16 bits, en escala logarítmica). */
    private static void sendFx(Context app, int env, int i) {
        // las capas (si tiene): la distancia de la capa de atrás, antes que lo demás (con capas, la de adelante va entera)
        int[] bs = new int[2];
        ByteBuffer bg = dep16(app, "panos/" + FILES[i] + "_bg.png", bs);
        VrActivity.nativeSetPanoBg(env, bg, bs[0], bs[1]);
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
        // dónde hay plantas y árboles (se mueven apenas) y agua (sus reflejos se mueven)
        int[] ms = new int[2];
        ByteBuffer mask = sky == null ? null : rg(app, "panos/" + FILES[i] + "_fx2.png", ms);
        VrActivity.nativeSetPanoFx(env, sky, dep, fw, fh, ground, gs[0], gs[1], detail, ds[0], ds[1], mask, ms[0], ms[1]);
    }

    /** Una distancia de 16 bits (verde el byte alto, azul el bajo), o null si no está. */
    private static ByteBuffer dep16(Context app, String path, int[] size) {
        try (InputStream in = app.getAssets().open(path)) {
            BitmapFactory.Options o = new BitmapFactory.Options();
            o.inPremultiplied = false;
            o.inPreferredColorSpace = android.graphics.ColorSpace.get(android.graphics.ColorSpace.Named.SRGB);
            Bitmap m = BitmapFactory.decodeStream(in, null, o);
            if (m == null) return null;
            int w = m.getWidth(), h = m.getHeight();
            int[] px = new int[w];
            ByteBuffer b = ByteBuffer.allocateDirect(w * h * 2).order(java.nio.ByteOrder.nativeOrder());
            for (int y = 0; y < h; y++) { m.getPixels(px, 0, w, 0, y, w, 1); for (int p : px) b.putShort((short) (((p >> 8) & 0xff) << 8 | (p & 0xff))); }
            b.rewind();
            m.recycle();
            size[0] = w; size[1] = h;
            return b;
        } catch (Exception e) { return null; }
    }

    /** Rojo y verde de una imagen (dos bytes por punto), o null si no está. */
    private static ByteBuffer rg(Context app, String path, int[] size) {
        try (InputStream in = app.getAssets().open(path)) {
            BitmapFactory.Options o = new BitmapFactory.Options();
            o.inPremultiplied = false;
            Bitmap m = BitmapFactory.decodeStream(in, null, o);
            if (m == null) return null;
            int w = m.getWidth(), h = m.getHeight();
            int[] px = new int[w];
            ByteBuffer b = ByteBuffer.allocateDirect(w * h * 2);
            for (int y = 0; y < h; y++) { m.getPixels(px, 0, w, 0, y, w, 1); for (int p : px) { b.put((byte) ((p >> 16) & 0xff)); b.put((byte) ((p >> 8) & 0xff)); } }
            b.rewind();
            m.recycle();
            size[0] = w; size[1] = h;
            return b;
        } catch (Exception e) { return null; }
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
