package org.questvrbridge.client;

import android.media.MediaCodec;
import android.media.MediaFormat;
import android.util.Log;
import android.view.Surface;

import java.nio.ByteBuffer;

/** Decodifica un video H.264 de la Mac (escritorio o una ventana) directo a una superficie de la pantalla. */
final class StreamDecoder {
    private final boolean secondary;
    StreamDecoder() { this(false); }
    StreamDecoder(boolean secondary) { this.secondary=secondary; }
    static final java.util.concurrent.atomic.AtomicLong skipped = new java.util.concurrent.atomic.AtomicLong();
    interface Host { void requestKey(); void onSize(int w, int h); }

    private final Object lock = new Object();
    private MediaCodec codec;
    private int cw, ch;
    private Surface surface;
    private Host host;
    private volatile boolean needKey = true;
    private long pts = 0, lastAsk = 0;
    private volatile int cadence = 30;
    void setCadence(int fps) { cadence = Math.max(15,Math.min(60,fps)); }

    private boolean paused;
    void pauseStream() { synchronized(lock) { paused=true; close(); } }
    void resumeStream() { synchronized(lock) { paused=false; } }

    private boolean sizeOnly;   // lo decodifica el código nativo: acá solo el tamaño

    void attach(Surface s, Host h) { attach(s, h, false); }
    void attach(Surface s, Host h, boolean sizeOnly) { synchronized (lock) { close(); surface = s; host = h; this.sizeOnly = sizeOnly; } }
    void detach() { synchronized (lock) { close(); surface = null; host = null; sizeOnly = false; } }
    void reset() { synchronized (lock) { close(); } }

    private void close() {
        if (codec != null) { try { codec.stop(); } catch (Exception ignored) { } try { codec.release(); } catch (Exception ignored) { } codec = null; }
        cw = ch = 0;
        needKey = true;
    }

    private void askKey() {
        needKey = true;
        long t = System.currentTimeMillis();
        if (t - lastAsk < 300 || host == null) return;
        lastAsk = t;
        host.requestKey();
    }

    void feed(byte[] p, int off, int len, boolean key, int w, int h) {
        if (w < 64 || h < 64) return;
        synchronized (lock) {
            if (paused || (!sizeOnly && surface == null)) return;
            if (sizeOnly) {
                if (w != cw || h != ch) { cw = w; ch = h; if (host != null) host.onSize(w, h); }
                return;
            }
            if (codec == null || w != cw || h != ch) {
                close();
                try {
                    MediaFormat f = MediaFormat.createVideoFormat("video/avc", w, h);
                    f.setInteger("low-latency", 1);
                    f.setInteger("vendor.qti-ext-dec-low-latency.enable", 1);
                    if (secondary) f.setInteger(MediaFormat.KEY_FRAME_RATE, cadence);
                    f.setInteger(MediaFormat.KEY_OPERATING_RATE, secondary ? cadence : 120);
                    f.setInteger(MediaFormat.KEY_PRIORITY, 0);
                    codec = MediaCodec.createDecoderByType("video/avc");
                    codec.configure(f, surface, null, 0);
                    codec.start();
                    cw = w; ch = h;
                    if (host != null) host.onSize(w, h);
                    final MediaCodec c = codec;
                    new Thread(() -> drain(c), "qvb-video").start();
                } catch (Exception e) {
                    Log.e("QVB2D", "Decodificador: " + e);
                    close();
                    return;
                }
                askKey();
            }
            if (needKey && !key) return;
            try {
                int idx = codec.dequeueInputBuffer(5000);
                if (idx < 0) { askKey(); return; }
                ByteBuffer in = codec.getInputBuffer(idx);
                if (in == null || in.capacity() < len) { codec.queueInputBuffer(idx, 0, 0, 0, 0); askKey(); return; }
                in.clear();
                in.put(p, off, len);
                pts = Math.max(pts+1, System.nanoTime()/1000);
                codec.queueInputBuffer(idx, 0, len, pts, 0);
                if (key) needKey = false;
            } catch (Exception e) {
                askKey();
            }
        }
    }

    private void drain(MediaCodec c) {
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        while (true) {
            synchronized (lock) { if (codec != c) return; }
            try {
                int idx = c.dequeueOutputBuffer(info, secondary ? 50000 : 10000);
                if (idx >= 0) {
                    // Drop stale presentation only, preserving all H.264 reference frames.
                    if (secondary) for(int n=0;n<3;n++) {
                        int newer=c.dequeueOutputBuffer(info,0);
                        if(newer<0) break;
                        c.releaseOutputBuffer(idx,false);
                        skipped.incrementAndGet();
                        idx=newer;
                    }
                    c.releaseOutputBuffer(idx,true);
                }
            } catch (Exception e) {
                return;
            }
        }
    }
}
