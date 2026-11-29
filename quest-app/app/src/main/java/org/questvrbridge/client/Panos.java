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
    static final int[] ENVS = {9, 5, 6, 7, 8};
    private static final String[] NAMES = {"Aurora", "Lago", "Playa", "Noche", "Montaña"};
    private static final String[] FILES = {"dikhololo_night", "lakeside_sunrise", "secluded_beach", "rogland_clear_night", "alps_field"};
    private static final float[] YAW = {0.94f, 0.4f, 0.75f, 0.94f, 0f};   // (qué parte de la foto queda adelante)

    private static int idx(int env) { for (int i = 0; i < ENVS.length; i++) if (ENVS[i] == env) return i; return -1; }
    static boolean isPano(int env) { return idx(env) >= 0; }
    static boolean valid(int env) { return env == ROOM || isPano(env); }
    static String name(int env) { int i = idx(env); return i < 0 ? I18n.t("Tu cuarto") : I18n.t(NAMES[i]); }

    /** Todos los lugares, en orden: tu cuarto y las fotos. */
    static int[] all() { int[] a = new int[ENVS.length + 1]; a[0] = ROOM; System.arraycopy(ENVS, 0, a, 1, ENVS.length); return a; }

    private static int loaded = -1, loading = -1;

    /** Carga la foto de ese lugar (en otro hilo) y la pasa a la parte nativa; después llama a done (en el hilo principal). */
    static void load(Context c, int env, Runnable done) {
        int i = idx(env);
        if (i < 0 || env == loaded) { if (done != null) done.run(); return; }
        if (env == loading) return;
        loading = env;
        final Context app = c.getApplicationContext();
        final android.os.Handler ui = new android.os.Handler(android.os.Looper.getMainLooper());
        new Thread(() -> {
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
                // los efectos (si tiene): una máscara del cielo, donde van la aurora y las estrellas que titilan
                ByteBuffer fx = null; int fw = 0, fh = 0;
                try (InputStream mi = app.getAssets().open("panos/" + FILES[i] + "_cielo.png")) {
                    Bitmap m = BitmapFactory.decodeStream(mi);
                    if (m != null) {
                        fw = m.getWidth(); fh = m.getHeight();
                        int[] px = new int[fw * fh];
                        m.getPixels(px, 0, fw, 0, 0, fw, fh);
                        fx = ByteBuffer.allocateDirect(fw * fh);
                        for (int p : px) fx.put((byte) ((p >> 16) & 0xff));
                        fx.rewind();
                        m.recycle();
                    }
                } catch (Exception ignored) { }   // (sin máscara: la foto sola)
                VrActivity.nativeSetPanoFx(env, fx, fw, fh);
                VrActivity.nativeSetPano(env, buf, w, h, YAW[i]);
                OsLog.i("Lugar: foto " + FILES[i] + " cargada (" + w + "×" + h + ")");
                ui.post(() -> { loaded = env; if (loading == env) loading = -1; if (done != null) done.run(); });
            } catch (Throwable t) {
                OsLog.i("Lugar: no se pudo cargar la foto " + FILES[i] + ": " + t);
                ui.post(() -> { if (loading == env) loading = -1; if (done != null) done.run(); });
            }
        }, "foto-lugar").start();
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
        try (InputStream in = c.getAssets().open("panos/" + FILES[i] + ".jpg")) {
            BitmapFactory.Options o = new BitmapFactory.Options();
            o.inSampleSize = 8;   // (8192 → 1024 de ancho)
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
