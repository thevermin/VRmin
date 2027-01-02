package org.questvrbridge.client;

import android.content.ContentUris;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.provider.MediaStore;
import android.util.Size;
import android.util.TypedValue;
import android.view.GestureDetector;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.ScaleGestureDetector;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONObject;

import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * La app Fotos de VRmin OS, como la de visionOS: las fotos de la Mac y las del Quest en pestañas, agrupadas por mes,
 * con favoritas. En grande: deslizar a la siguiente, zoom (doble toque, pellizcar o la rueda) y moverla, y verla como
 * foto espacial (con relieve de verdad: la profundidad la calcula la Mac).
 */
final class PhotosApp implements Link.PhotoSink {
    interface Host {
        /** Pide permiso para leer las fotos del Quest; ok dice si se dio */
        void askQuestPhotos(java.util.function.Consumer<Boolean> ok);
        /** Muestra la foto espacial (RGBA + profundidad, blanco = cerca) sobre ese rectángulo de la ventana; null la saca */
        void spatial(ByteBuffer rgba, int w, int h, byte[] depth, int dw, int dh, float[] rect);
        /** Hay una foto en grande: deslizar en el trackpad sobre la ventana pasa las fotos en vez de girar las ventanas */
        void swipes(boolean on);
    }

    private static final class Item {
        final String key; final long t; boolean fav;
        Item(String key, long t, boolean fav) { this.key = key; this.t = t; this.fav = fav; }
    }

    private static final int COLS = 5;
    private final Context c;
    private final Host host;
    private final FrameLayout rootView;
    private final ExecutorService io = Executors.newSingleThreadExecutor();
    private final Map<String, Bitmap> thumbs = new HashMap<>();
    private final Map<String, ImageView> cells = new HashMap<>();
    private final List<Item> mac = new ArrayList<>(), quest = new ArrayList<>();
    private int tab;                 // 0 Mac · 1 Quest
    private int filter;              // 0 todas · 1 favoritas (Mac) o capturas (Quest)
    private String macNote = "";     // (por qué no se ven las de la Mac)
    private boolean questLoaded;
    private int viewing = -1;        // la foto en grande (posición en la lista; -1 = la grilla)
    private Bitmap big;
    private boolean spatial;         // viéndola como foto espacial
    private byte[] depthPx; private int depthW, depthH; private String depthOf;
    private View hole;               // (dónde va la foto espacial)
    private boolean destroyed;

    PhotosApp(Context c, Host host) {
        this.c = c;
        this.host = host;
        rootView = new FrameLayout(c);
        Link.photos = this;
        tab = Link.I.isConnected() ? 0 : 1;
        loadTab();
    }

    View view() { return rootView; }

    private int request;
    private Zoom currentPhoto;
    private ScrollView gridScroll;
    void restyle() {
        if(destroyed) return;
        if(viewing>=0 && !spatial && currentPhoto!=null && currentPhoto.getParent() instanceof FrameLayout) {
            FrameLayout page=(FrameLayout)currentPhoto.getParent();
            if(page.getChildCount()>1) page.removeViewAt(1);
            page.addView(topBar(),new FrameLayout.LayoutParams(dp(686),dp(52),Gravity.TOP|Gravity.CENTER_HORIZONTAL));
        } else {
            int y=gridScroll==null?0:gridScroll.getScrollY();
            render();
            ScrollView target=gridScroll;
            if(target!=null && y>0) target.post(()->target.scrollTo(0,y));
        }
    }
    void destroy() {
        destroyed = true;
        if (Link.photos == this) Link.photos = null;
        host.spatial(null, 0, 0, null, 0, 0, null);
        io.shutdownNow();
    }

    private List<Item> items() { return tab == 0 ? mac : quest; }

    // ---------------------------------------------------------------- pestañas, filtros y grilla
    private void loadTab() {
        closeViewer();
        int load=++request;
        if (tab == 0) {
            mac.clear();
            macNote = Link.I.isConnected() ? I18n.host("Buscando las fotos de la Mac…") : I18n.host("Conectá la Mac para ver sus fotos.");
            if (Link.I.isConnected()) {
                try { Link.I.send(new JSONObject().put("type", "photos").put("op", "list").put("offset", 0).put("count", 600).put("mode", filter == 1 ? "fav" : "all").toString()); }
                catch (Exception e) { OsLog.fallo(e); }
            }
            render();
        } else {
            questLoaded = false;
            render();
            host.askQuestPhotos(ok -> {
                if (destroyed) return;
                if (!ok) { questLoaded = true; render(); return; }
                if(load!=request) return;
                final boolean shots = filter == 1, favorites=filter==2;
                io.execute(() -> {
                    List<Item> l = queryQuest(shots,favorites);
                    rootView.post(() -> { if(destroyed || request!=load)return; quest.clear(); quest.addAll(l); questLoaded = true; if (tab == 1 && viewing < 0) render(); });
                });
            });
        }
    }

    private void render() {
        if (destroyed) return;
        cells.clear();
        currentPhoto=null;
        gridScroll=null;
        hole = null;
        rootView.removeAllViews();
        host.swipes(viewing >= 0);
        if (viewing >= 0 && spatial) { rootView.addView(spatialView(), new FrameLayout.LayoutParams(-1, -1)); return; }
        View body = viewing >= 0 ? viewer() : grid();
        rootView.addView(OsScreens.window(c, null, body, false), new FrameLayout.LayoutParams(-1, -1));
    }

    private View grid() {
        LinearLayout col = new LinearLayout(c);
        col.setOrientation(LinearLayout.VERTICAL);
        // arriba: Mac · Quest en el medio, y a la derecha el filtro
        FrameLayout top = new FrameLayout(c);
        TextView heading=OsScreens.text(c,I18n.t("Fotos"),24,true);
        heading.setAccessibilityHeading(true);
        heading.setPadding(dp(14),0,0,0);
        top.addView(heading,new FrameLayout.LayoutParams(-2,-2,Gravity.START|Gravity.CENTER_VERTICAL));
        top.addView(OsScreens.chips(c, new String[]{"Mac", "Quest"}, tab, k -> { if (k != tab) { tab = k; filter = 0; loadTab(); } }),
                new FrameLayout.LayoutParams(-2, -2, Gravity.CENTER));
        String[] fs = tab == 0 ? new String[]{I18n.t("Todas"), I18n.t("Favoritas")} : new String[]{I18n.t("Todas"), I18n.t("Capturas"),"♥"};
        top.addView(OsScreens.chips(c, fs, filter, k -> { if (k != filter) { filter = k; loadTab(); } }),
                new FrameLayout.LayoutParams(-2, -2, Gravity.END | Gravity.CENTER_VERTICAL));
        col.addView(top, new LinearLayout.LayoutParams(-1, -2));
        List<Item> list = items();
        if (list.isEmpty()) {
            String n = tab == 0 ? macNote : !questLoaded ? I18n.t("Buscando las fotos del Quest…")
                    : filter==2?I18n.t("Todavía no marcaste ninguna favorita."): filter == 1 ? I18n.t("No hay capturas en el Quest.") : I18n.t("No hay fotos en el Quest (o falta el permiso).");
            TextView t = text(n, 15, true);
            t.setGravity(Gravity.CENTER);
            col.addView(t, new LinearLayout.LayoutParams(-1, 0, 1f));
            return col;
        }
        LinearLayout rows = new LinearLayout(c);
        rows.setOrientation(LinearLayout.VERTICAL);
        int gap = dp(6);
        List<String> need = new ArrayList<>();
        java.text.SimpleDateFormat month = new java.text.SimpleDateFormat("MMMM yyyy", Locale.getDefault());
        String lastMonth = "";
        LinearLayout r = null; int inRow = 0;
        for (int i = 0; i < list.size(); i++) {
            Item it = list.get(i);
            String m = month.format(new java.util.Date(it.t * 1000));
            if (!m.equals(lastMonth)) {   // un título por mes, como en Fotos
                if (r != null) fillRow(r, inRow);
                lastMonth = m; r = null;
                TextView h = text(Character.toUpperCase(m.charAt(0)) + m.substring(1), 17, false);
                h.setTypeface(WidgetKit.MEDIUM);
                h.setPadding(dp(4), dp(rows.getChildCount() == 0 ? 4 : 16), 0, dp(2));
                rows.addView(h);
            }
            if (r == null || inRow == COLS) {
                if (r != null) fillRow(r, inRow);
                r = new LinearLayout(c);
                r.setOrientation(LinearLayout.HORIZONTAL);
                LinearLayout.LayoutParams rl = new LinearLayout.LayoutParams(-1, -2);
                rl.topMargin = gap;
                rows.addView(r, rl);
                inRow = 0;
            }
            final int pos = i;
            FrameLayout cell = new FrameLayout(c);
            ImageView iv = new ImageView(c);
            iv.setScaleType(ImageView.ScaleType.CENTER_CROP);
            GradientDrawable g = new GradientDrawable();
            g.setColor(Color.argb(30, 255, 255, 255));
            g.setCornerRadius(dp(14));
            iv.setBackground(g);
            iv.setClipToOutline(true);
            Bitmap b = thumbs.get(it.key);
            if (b != null) iv.setImageBitmap(b); else need.add(it.key);
            iv.setOnClickListener(v -> open(pos));
            cell.addView(iv, new FrameLayout.LayoutParams(-1, -1));
            if (it.fav) {
                View heart = new View(c);
                heart.setBackground(Icons.of(c, "heartFull", 16, Color.WHITE));
                FrameLayout.LayoutParams hl = new FrameLayout.LayoutParams(dp(16), dp(16), Gravity.START | Gravity.BOTTOM);
                hl.leftMargin = dp(8); hl.bottomMargin = dp(8);
                cell.addView(heart, hl);
            }
            cells.put(it.key, iv);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(150), 1f);
            if (inRow > 0) lp.leftMargin = gap;
            r.addView(cell, lp);
            inRow++;
        }
        if (r != null) fillRow(r, inRow);
        ScrollView sv = new ScrollView(c);
        gridScroll=sv;
        OsScreens.scrollCue(sv);
        sv.addView(rows);
        LinearLayout.LayoutParams sl = new LinearLayout.LayoutParams(-1, 0, 1f);
        sl.topMargin = dp(6);
        col.addView(sv, sl);
        loadThumbs(need);
        return col;
    }

    private void fillRow(LinearLayout r, int n) {   // (la última fila de cada mes, con huecos para que no se estiren)
        for (int k = n; k < COLS; k++) {
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(150), 1f);
            lp.leftMargin = dp(6);
            r.addView(new View(c), lp);
        }
    }

    private void loadThumbs(List<String> keys) {
        List<String> fromMac = new ArrayList<>();
        for (String k : keys) {
            if (k.startsWith("q:")) {
                final long id = Long.parseLong(k.substring(2));
                io.execute(() -> {
                    try {
                        Bitmap b = c.getContentResolver().loadThumbnail(questUri(id), new Size(360, 360), null);
                        rootView.post(() -> gotThumb(k, b));
                    } catch (Exception e) { OsLog.fallo(e); }
                });
            } else fromMac.add(k);
        }
        for (int i = 0; i < fromMac.size(); i += 24) {   // (de a 24: la Mac las manda una por una)
            JSONArray a = new JSONArray();
            for (String k : fromMac.subList(i, Math.min(fromMac.size(), i + 24))) a.put(k);
            try { Link.I.send(new JSONObject().put("type", "photos").put("op", "thumbs").put("ids", a).toString()); } catch (Exception ignored) { }
        }
    }

    private void gotThumb(String key, Bitmap b) {
        if (b == null) return;
        thumbs.put(key, b);
        if(currentPhoto!=null) {
            if(currentPhoto.b==null && key.equals(viewKey())) currentPhoto.b=big=b;
            if(currentPhoto.swipe!=0 || key.equals(viewKey())) currentPhoto.invalidate();
        }
        ImageView iv = cells.get(key);
        if (iv != null) iv.setImageBitmap(b);
    }

    // ---------------------------------------------------------------- la foto en grande
    private void open(int pos) {
        List<Item> l = items();
        if (pos < 0 || pos >= l.size()) return;
        viewing = pos;
        String key = l.get(pos).key;
        big = thumbs.get(key);
        render();
        if (key.startsWith("q:")) {
            final long id = Long.parseLong(key.substring(2));
            io.execute(() -> {
                try {
                    android.graphics.ImageDecoder.Source s = android.graphics.ImageDecoder.createSource(c.getContentResolver(), questUri(id));
                    Bitmap b = android.graphics.ImageDecoder.decodeBitmap(s, (d, info, src) -> {
                        int m = Math.max(info.getSize().getWidth(), info.getSize().getHeight());
                        if (m > 4096) d.setTargetSampleSize((int) Math.ceil(m / 4096.0));
                        d.setAllocator(android.graphics.ImageDecoder.ALLOCATOR_SOFTWARE);
                    });
                    rootView.post(() -> gotBig(key, b));
                } catch (Exception e) { OsLog.fallo(e); }
            });
        } else sendOp("full", key, null);
        if (spatial) askDepth();   // (si estabas viendo fotos espaciales, la siguiente también)
    }

    private String viewKey() { List<Item> l = items(); return viewing >= 0 && viewing < l.size() ? l.get(viewing).key : null; }

    private void gotBig(String key, Bitmap b) {
        if (!key.equals(viewKey()) || b == null) return;
        big = b;
        if(!spatial && currentPhoto!=null) {
            currentPhoto.b=b;
            currentPhoto.clamp();
            currentPhoto.invalidate();
        } else render();
        if (spatial && key.startsWith("q:") && !key.equals(depthOf)) askDepth();   // (la del Quest se manda entera a la Mac)
    }

    /** Dos dedos a los costados en el trackpad: la foto sigue a los dedos y, al parar, pasa a la otra o vuelve a su lugar */
    private float slid;
    private boolean slidDone;
    private final Runnable slideEnd = () -> {
        if (currentPhoto != null && !slidDone) currentPhoto.release();
        slid = 0; slidDone = false;
    };
    void slide(float dx) {
        if (viewing < 0 || destroyed) return;
        rootView.removeCallbacks(slideEnd);
        rootView.postDelayed(slideEnd, 130);   // (sin eventos: soltaste)
        if (slidDone) return;                  // (lo que queda del envión no pasa otra foto)
        if (currentPhoto != null) slidDone = currentPhoto.slide(dx * 1.6f);
        else if (Math.abs(slid += dx) > 90 && items().size() > 1) {   // (espacial: de una foto a la otra)
            slidDone = true;
            open((viewing + (slid < 0 ? 1 : -1) + items().size()) % items().size());
        }
    }

    private void closeViewer() {
        viewing = -1; big = null;
        if (spatial) { spatial = false; host.spatial(null, 0, 0, null, 0, 0, null); }
    }

    private View viewer() {
        FrameLayout f = new FrameLayout(c);
        Zoom z = new Zoom(c,big);
        currentPhoto=z;
        FrameLayout.LayoutParams photo=new FrameLayout.LayoutParams(-1,-1);
        photo.topMargin=dp(60);
        f.addView(z,photo);
        f.addView(topBar(),new FrameLayout.LayoutParams(dp(686),dp(52),Gravity.TOP|Gravity.CENTER_HORIZONTAL));
        return f;
    }

    /** Atrás · la fecha y cuál es · favorita y espacial */
    private View topBar() {
        LinearLayout bar = new LinearLayout(c);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        View back = HomeUi.round(c, "back", 40, Color.argb(70, 30, 30, 34), Color.WHITE, false, v -> { closeViewer(); render(); });
        back.setContentDescription(I18n.t("Atrás"));
        bar.addView(back, new LinearLayout.LayoutParams(dp(40), dp(40)));
        Item it = items().get(viewing);
        String when = new java.text.SimpleDateFormat("d MMM yyyy · HH:mm", Locale.getDefault()).format(new java.util.Date(it.t * 1000));
        TextView t = text(when + "   " + (viewing + 1) + " / " + items().size(), 14, true);
        t.setGravity(Gravity.CENTER);
        bar.addView(t, new LinearLayout.LayoutParams(0, -2, 1f));
        if(items().size()>1 && !spatial) {
            for(int dir:new int[]{-1,1}) {
                View key=HomeUi.round(c,dir<0?"prev":"next",40,WidgetKit.track(),WidgetKit.text(),false,v->{
                    if(currentPhoto!=null) currentPhoto.settle(dir);
                });
                key.setContentDescription(dir<0?I18n.t("Atrás"):(I18n.english()?"Next":"Siguiente"));
                bar.addView(key,dp(40),dp(40));
            }
        }
        {
            View h = HomeUi.round(c, it.fav ? "heartFull" : "heart", 40, Color.argb(70, 30, 30, 34), Color.WHITE, false, v -> {
                it.fav = !it.fav;
                if(tab==1) c.getSharedPreferences("photos.fav",0).edit().putBoolean(it.key,it.fav).apply();
                else try { Link.I.send(new JSONObject().put("type", "photos").put("op", "fav").put("pid", it.key).put("on", it.fav).toString()); } catch (Exception ignored) { }
                render();
            });
            h.setContentDescription(I18n.t("Favorita"));
            LinearLayout.LayoutParams hl = new LinearLayout.LayoutParams(dp(40), dp(40));
            hl.rightMargin = dp(8);
            bar.addView(h, hl);
        }
        // como el botón de foto espacial de visionOS
        TextView sp = text(I18n.t("Espacial"), 14, false);
        sp.setTypeface(WidgetKit.MEDIUM);
        sp.setGravity(Gravity.CENTER);
        sp.setTextColor(spatial ? WidgetKit.ON_ACCENT : Color.WHITE);
        GradientDrawable g = new GradientDrawable();
        g.setColor(spatial ? WidgetKit.ACCENT : Color.argb(70, 30, 30, 34));
        g.setCornerRadius(dp(20));
        sp.setSelected(spatial);
        sp.setBackground(WidgetKit.hover(c,g,20));
        sp.setPadding(dp(16), 0, dp(16), 0);
        sp.setOnClickListener(v -> toggleSpatial());
        bar.addView(sp, new LinearLayout.LayoutParams(-2, dp(40)));
        bar.setBackground(Ui.glass(c,26,245));
        bar.setPadding(dp(6),dp(6),dp(6),dp(6));
        return bar;
    }

    // ---------------------------------------------------------------- foto espacial
    private void toggleSpatial() {
        spatial = !spatial;
        if (!spatial) { host.spatial(null, 0, 0, null, 0, 0, null); render(); return; }
        render();
        askDepth();
    }

    private void askDepth() {
        String key = viewKey();
        if (key == null || !Link.I.isConnected()) return;
        if (depthPx != null && key.equals(depthOf)) return;   // (ya está: render() la muestra)
        host.spatial(null, 0, 0, null, 0, 0, null);           // (la anterior se saca mientras se prepara esta)
        if (key.startsWith("q:")) {
            Bitmap b = big;
            if (b == null) return;
            io.execute(() -> {   // (la Mac calcula la profundidad: se le manda la foto achicada)
                Bitmap s = scaled(b, 1024);
                java.io.ByteArrayOutputStream o = new java.io.ByteArrayOutputStream();
                s.compress(Bitmap.CompressFormat.JPEG, 85, o);
                sendOp("depth", key, android.util.Base64.encodeToString(o.toByteArray(), android.util.Base64.NO_WRAP));
            });
        } else sendOp("depth", key, null);
    }

    /** Sin la ventana de vidrio: la foto queda flotando con su relieve, y arriba los botones */
    private View spatialView() {
        FrameLayout f = new FrameLayout(c);
        View h = new View(c);   // (dónde va la foto: lo transparente de la ventana)
        FrameLayout.LayoutParams hl = new FrameLayout.LayoutParams(-1, -1);
        hl.topMargin = dp(60);
        f.addView(h, hl);
        f.addView(topBar(), new FrameLayout.LayoutParams(dp(560), dp(52), Gravity.TOP | Gravity.CENTER_HORIZONTAL));
        boolean ready = depthPx != null && depthOf != null && depthOf.equals(viewKey()) && big != null;
        if (!ready) {
            TextView w = text(Link.I.isConnected() ? I18n.t("Preparando la foto espacial…") : I18n.host("Conectá la Mac para ver fotos espaciales."), 15, false);
            w.setGravity(Gravity.CENTER);
            GradientDrawable wg = WidgetKit.panel(c);
            wg.setCornerRadius(dp(20));
            w.setBackground(wg);
            w.setPadding(dp(18), dp(10), dp(18), dp(10));
            f.addView(w, new FrameLayout.LayoutParams(-2, -2, Gravity.CENTER));
        } else h.post(() -> showSpatial(h));
        hole = h;
        return f;
    }

    private void showSpatial(View h) {
        if (!spatial || big == null || depthPx == null || h != hole) return;
        View win = h.getRootView();
        int[] at = new int[2]; h.getLocationInWindow(at);
        float W = Math.max(1, win.getWidth()), H = Math.max(1, win.getHeight());
        // la foto entera dentro del hueco, sin deformarse
        float hw = h.getWidth(), hh = h.getHeight(), ar = big.getWidth() / (float) big.getHeight();
        float w = Math.min(hw, hh * ar), ht = w / ar;
        float x0 = at[0] + (hw - w) / 2, y0 = at[1] + (hh - ht) / 2;
        final float[] rect = {x0 / W, y0 / H, (x0 + w) / W, (y0 + ht) / H};
        final Bitmap src = big;
        final byte[] d0 = depthPx; final int dw0 = depthW, dh0 = depthH;
        io.execute(() -> {
            // la profundidad, agrandada siguiendo los bordes de la foto (la de la IA es chica y borrosa)
            int dw = 640, dh = Math.max(2, Math.round(640f * src.getHeight() / src.getWidth()));
            if (dh > 640) { dh = 640; dw = Math.max(2, Math.round(640f * src.getWidth() / src.getHeight())); }
            byte[] hi = refine(d0, dw0, dh0, Bitmap.createScaledBitmap(src, dw, dh, true), dw, dh);
            byte[] d = layers(hi, dw, dh);   // (en otro hilo: tarda un poco)
            Bitmap s = scaled(src, 4096);
            if (s.getConfig() != Bitmap.Config.ARGB_8888) s = s.copy(Bitmap.Config.ARGB_8888, false);
            ByteBuffer buf = ByteBuffer.allocateDirect(s.getWidth() * s.getHeight() * 4);
            s.copyPixelsToBuffer(buf);
            buf.rewind();
            final int sw = s.getWidth(), sh = s.getHeight();
            final int fdw = dw, fdh = dh;
            rootView.post(() -> { if (spatial && h == hole) host.spatial(buf, sw, sh, d, fdw, fdh, rect); });
        });
    }

    /** Suaviza la profundidad (r: cuánto; pasadas: cuántas veces) */
    private static byte[] soften(byte[] px, int w, int h, int r, int passes) {
        byte[] a = px.clone(), b = new byte[px.length];
        for (int pass = 0; pass < passes; pass++) {
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {   // horizontal
                int s = 0, n = 0;
                for (int k = -r; k <= r; k++) { int xx = x + k; if (xx < 0 || xx >= w) continue; s += a[y * w + xx] & 0xff; n++; }
                b[y * w + x] = (byte) (s / n);
            }
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {   // vertical
                int s = 0, n = 0;
                for (int k = -r; k <= r; k++) { int yy = y + k; if (yy < 0 || yy >= h) continue; s += b[yy * w + x] & 0xff; n++; }
                a[y * w + x] = (byte) (s / n);
            }
        }
        return a;
    }

    /**
     * Agranda la profundidad (chica, de la IA) a w × h siguiendo los bordes de la foto: cada punto toma la profundidad de
     * sus vecinos que tienen un color parecido al suyo (así el borde de la profundidad cae justo en el borde del objeto).
     */
    private static byte[] refine(byte[] d, int dw, int dh, Bitmap guide, int w, int h) {
        int[] g = new int[w * h];
        guide.getPixels(g, 0, w, 0, 0, w, h);
        float[] lum = new float[w * h];
        for (int i = 0; i < g.length; i++) { int p = g[i]; lum[i] = 0.3f * ((p >> 16) & 0xff) + 0.59f * ((p >> 8) & 0xff) + 0.11f * (p & 0xff); }
        byte[] out = new byte[w * h];
        final float sigR = 14f, inv = 1f / (2 * sigR * sigR);
        for (int y = 0; y < h; y++) {
            float fy = (y + 0.5f) * dh / h - 0.5f;
            int cy = Math.round(fy);
            for (int x = 0; x < w; x++) {
                float fx = (x + 0.5f) * dw / w - 0.5f;
                int cx = Math.round(fx);
                float me = lum[y * w + x], sum = 0, wsum = 0;
                for (int j = -2; j <= 2; j++) for (int i = -2; i <= 2; i++) {
                    int qx = Math.max(0, Math.min(dw - 1, cx + i)), qy = Math.max(0, Math.min(dh - 1, cy + j));
                    // el color de ese vecino (en la foto grande)
                    int gx = Math.max(0, Math.min(w - 1, Math.round((qx + 0.5f) * w / dw - 0.5f)));
                    int gy = Math.max(0, Math.min(h - 1, Math.round((qy + 0.5f) * h / dh - 0.5f)));
                    float dl = lum[gy * w + gx] - me, sx = qx - fx, sy = qy - fy;
                    float wt = (float) Math.exp(-(sx * sx + sy * sy) * 0.5f - dl * dl * inv);
                    sum += wt * (d[qy * dw + qx] & 0xff); wsum += wt;
                }
                out[y * w + x] = (byte) Math.round(sum / Math.max(1e-6f, wsum));
            }
        }
        return out;
    }

    /**
     * Las dos profundidades de la foto espacial, una tras otra: la de adelante (apenas suavizada) y la del fondo, donde
     * lo lejano se corre por detrás de los bordes de lo cercano (así, al moverte, detrás de un borde aparece fondo).
     */
    private static byte[] layers(byte[] d, int w, int h) {
        // (suavizada también en los bordes, como en los lugares: ahí la foto se estira apenas en vez de verse el borde
        //  dos veces)
        byte[] fg = soften(d, w, h, 4, 2);
        byte[] far = new byte[d.length], tmp = new byte[d.length];
        final int r = 10;
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {   // lo más lejano alrededor (horizontal)
            int m = 255;
            for (int k = -r; k <= r; k++) { int xx = x + k; if (xx < 0 || xx >= w) continue; m = Math.min(m, d[y * w + xx] & 0xff); }
            tmp[y * w + x] = (byte) m;
        }
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {   // (vertical)
            int m = 255;
            for (int k = -r; k <= r; k++) { int yy = y + k; if (yy < 0 || yy >= h) continue; m = Math.min(m, tmp[yy * w + x] & 0xff); }
            far[y * w + x] = (byte) m;
        }
        byte[] bg = soften(far, w, h, 5, 2);
        byte[] out = new byte[d.length * 2];
        System.arraycopy(fg, 0, out, 0, d.length);
        System.arraycopy(bg, 0, out, d.length, d.length);
        return out;
    }

    // ---------------------------------------------------------------- lo que manda la Mac
    @Override public void image(int kind, String id, byte[] img) {
        if (destroyed) return;
        if (kind == 1) { gotThumb(id, BitmapFactory.decodeByteArray(img, 0, img.length)); return; }
        if (kind == 2) { gotBig(id, BitmapFactory.decodeByteArray(img, 0, img.length)); return; }
        if (kind == 3) {
            Bitmap d = BitmapFactory.decodeByteArray(img, 0, img.length);
            if (d == null) return;
            int w = d.getWidth(), h = d.getHeight();
            int[] px = new int[w * h];
            d.getPixels(px, 0, w, 0, 0, w, h);
            byte[] g = new byte[w * h];
            for (int i = 0; i < px.length; i++) g[i] = (byte) ((px[i] >> 16) & 0xff);
            depthPx = g; depthW = w; depthH = h; depthOf = id;
            if (spatial && id.equals(viewKey())) render();
        }
    }

    @Override public void text(JSONObject o) {
        if (destroyed) return;
        String op = o.optString("op");
        if (op.equals("list")) {
            if (o.optBoolean("fav") != (filter == 1) || tab != 0) return;   // (la respuesta de otro filtro)
            mac.clear();
            if (o.has("err")) macNote = Link.I.windowsHost() ? (I18n.english() ? "Could not read the image. Check the Photos folder in Host." : "No se pudo leer la imagen. Revisá la carpeta de fotos en Host.") : I18n.t("La Mac no dio permiso para ver sus fotos: abrí Ajustes del Sistema › Privacidad › Fotos y activá VRmin Host.");
            else {
                JSONArray a = o.optJSONArray("items");
                if (a != null) for (int i = 0; i < a.length(); i++) {
                    JSONObject it = a.optJSONObject(i);
                    mac.add(new Item(it.optString("id"), (long) it.optDouble("t"), it.optBoolean("fav")));
                }
                macNote = filter == 1 ? I18n.t("Todavía no marcaste ninguna favorita.") : (Link.I.windowsHost() ? (I18n.english()?"Add images in Host → Photos folder":"Agregá imágenes en Host → Carpeta de fotos") : I18n.host("No hay fotos en la app Fotos de la Mac."));
            }
            if (viewing < 0) render();
        } else if (op.equals("depth") && o.has("err") && o.optString("pid").equals(viewKey()) && spatial) {
            spatial = false;
            render();
        }
    }

    // ---------------------------------------------------------------- piezas
    private void sendOp(String op, String pid, String data) {
        try {
            JSONObject o = new JSONObject().put("type", "photos").put("op", op).put("pid", pid);
            if (data != null) o.put("data", data);
            Link.I.send(o.toString());
        } catch (Exception e) { OsLog.fallo(e); }
    }

    private List<Item> queryQuest(boolean screenshotsOnly,boolean favorites) {
        List<Item> out = new ArrayList<>();
        String sel = screenshotsOnly ? MediaStore.Images.Media.RELATIVE_PATH + " LIKE ?" : null;
        String[] args = screenshotsOnly ? new String[]{"%Screenshots%"} : null;
        try (android.database.Cursor cu = c.getContentResolver().query(MediaStore.Images.Media.EXTERNAL_CONTENT_URI,
                new String[]{MediaStore.Images.Media._ID, MediaStore.Images.Media.DATE_TAKEN, MediaStore.Images.Media.DATE_ADDED},
                sel, args, MediaStore.Images.Media.DATE_ADDED + " DESC")) {
            while (cu != null && cu.moveToNext() && out.size() < 600) {
                long taken = cu.getLong(1);
                String key="q:"+cu.getLong(0);
                boolean fav=c.getSharedPreferences("photos.fav",0).getBoolean(key,false);
                if(!favorites || fav) out.add(new Item(key,taken>0?taken/1000:cu.getLong(2),fav));
            }
        } catch (Exception e) { OsLog.fallo(e); }
        return out;
    }

    private static Uri questUri(long id) { return ContentUris.withAppendedId(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, id); }

    private static Bitmap scaled(Bitmap b, int max) {
        float k = Math.min(1f, max / (float) Math.max(b.getWidth(), b.getHeight()));
        if (k >= 1f) return b;
        return Bitmap.createScaledBitmap(b, Math.max(1, Math.round(b.getWidth() * k)), Math.max(1, Math.round(b.getHeight() * k)), true);
    }

    private TextView text(String s, float sp, boolean quiet) {
        TextView t = new TextView(c);
        t.setText(s);
        t.setTextColor(quiet ? WidgetKit.sub() : WidgetKit.text());
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        return t;
    }

    private int dp(float v) { return WidgetKit.dp(c, v); }

    /**
     * La foto en grande: deslizar a los costados pasa a la siguiente o la anterior; doble toque, pellizcar o la rueda
     * hacen zoom; con zoom, arrastrar la mueve.
     */
    private final class Zoom extends View {
        private Bitmap b;
        private android.animation.ValueAnimator motion;
        private int adjacent(int dir) {
            int count=items().size();
            return count<2 || viewing<0 ? -1 : (viewing+dir+count)%count;
        }
        private Bitmap neighbor(int dir) {
            int i=adjacent(dir);
            return i<0?null:thumbs.get(items().get(i).key);
        }
        private void settle(int dir) {
            if(motion!=null || getWidth()==0) return;
            final int next=dir==0?-1:adjacent(dir);
            if(next<0 && swipe==0) return;
            float end=next<0?0:-dir*getWidth();
            motion=android.animation.ValueAnimator.ofFloat(swipe,end);
            motion.setDuration(Math.max(110,Math.round(290*Math.abs(end-swipe)/getWidth())));
            motion.setInterpolator(new android.view.animation.PathInterpolator(.2f,0f,.2f,1f));
            motion.addUpdateListener(a->{ swipe=(float)a.getAnimatedValue(); invalidate(); });
            motion.addListener(new android.animation.AnimatorListenerAdapter(){
                @Override public void onAnimationEnd(android.animation.Animator a){
                    if(motion!=a) return;
                    motion=null;
                    if(next>=0 && currentPhoto==Zoom.this && !destroyed && viewing>=0) open(next);
                    else { swipe=0; invalidate(); }
                }
            });
            motion.start();
        }
        @Override protected void onDetachedFromWindow() {
            android.animation.ValueAnimator a=motion;
            motion=null;
            if(a!=null) a.cancel();
            super.onDetachedFromWindow();
        }
        private final Matrix m = new Matrix();
        private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG | Paint.ANTI_ALIAS_FLAG);
        private float scale = 1, tx, ty, swipe;
        private final GestureDetector taps;
        private final ScaleGestureDetector pinch;

        Zoom(Context c, Bitmap b) {
            super(c);
            this.b = b;
            pinch = new ScaleGestureDetector(c, new ScaleGestureDetector.SimpleOnScaleGestureListener() {
                @Override public boolean onScale(ScaleGestureDetector d) { zoomAt(scale * d.getScaleFactor(), d.getFocusX(), d.getFocusY()); invalidate(); return true; }
            });
            taps = new GestureDetector(c, new GestureDetector.SimpleOnGestureListener() {
                @Override public boolean onDown(MotionEvent e) { return true; }
                @Override public boolean onDoubleTap(MotionEvent e) {
                    if (scale > 1.05f) { scale = 1; tx = ty = 0; } else zoomAt(2.5f, e.getX(), e.getY());
                    invalidate();
                    return true;
                }
                @Override public boolean onScroll(MotionEvent a, MotionEvent e, float dx, float dy) {
                    if (pinch.isInProgress()) return true;
                    if (scale > 1.05f) { tx -= dx; ty -= dy; clamp(); } else swipe=Math.max(-getWidth(),Math.min(getWidth(),swipe-dx));
                    invalidate();
                    return true;
                }
            });
        }

        private void zoomAt(float ns, float fx, float fy) {
            ns = Math.max(1f, Math.min(6f, ns));
            float cx = getWidth() / 2f, cy = getHeight() / 2f;
            // el punto bajo el puntero queda en su lugar
            tx = (tx - (fx - cx)) * (ns / scale) + (fx - cx);
            ty = (ty - (fy - cy)) * (ns / scale) + (fy - cy);
            scale = ns;
            if (scale <= 1.001f) { tx = ty = 0; }
            clamp();
        }

        private void clamp() {
            if (b == null) return;
            float fit = Math.min(getWidth() / (float) b.getWidth(), getHeight() / (float) b.getHeight());
            float w = b.getWidth() * fit * scale, h = b.getHeight() * fit * scale;
            float mx = Math.max(0, (w - getWidth()) / 2), my = Math.max(0, (h - getHeight()) / 2);
            tx = Math.max(-mx, Math.min(mx, tx)); ty = Math.max(-my, Math.min(my, ty));
        }

        /** true si ya pasó de foto */
        boolean slide(float dx) {
            if (motion != null) return true;
            if (scale > 1.05f) { tx += dx; clamp(); invalidate(); return false; }
            swipe = Math.max(-getWidth(), Math.min(getWidth(), swipe + dx));
            invalidate();
            if (Math.abs(swipe) < getWidth() * .32f) return false;
            settle(swipe < 0 ? 1 : -1);
            return true;
        }
        void release() {
            if (motion == null && scale <= 1.05f) settle(Math.abs(swipe) > getWidth() * .10f ? (swipe < 0 ? 1 : -1) : 0);
        }

        @Override public boolean onTouchEvent(MotionEvent e) {
            if(motion!=null) return true;
            pinch.onTouchEvent(e);
            taps.onTouchEvent(e);
            if (e.getActionMasked() == MotionEvent.ACTION_UP || e.getActionMasked() == MotionEvent.ACTION_CANCEL) {
                boolean change=e.getActionMasked()==MotionEvent.ACTION_UP && scale<=1.05f &&
                    Math.abs(swipe)>Math.max(40,getWidth()*.10f);
                settle(change?(swipe<0?1:-1):0);
            }
            return true;
        }

        @Override public boolean onGenericMotionEvent(MotionEvent e) {   // la rueda del mouse: zoom
            if (e.getActionMasked() == MotionEvent.ACTION_SCROLL) {
                float v = e.getAxisValue(MotionEvent.AXIS_VSCROLL);
                if (v == 0) return false;
                zoomAt(scale * (v > 0 ? 1.15f : 1 / 1.15f), e.getX(), e.getY());
                invalidate();
                return true;
            }
            return super.onGenericMotionEvent(e);
        }

        @Override protected void onDraw(Canvas cv) {
            if(swipe!=0) {
                int dir=swipe<0?1:-1;
                Bitmap other=neighbor(dir);
                if(other!=null) {
                    float f=Math.min(getWidth()/(float)other.getWidth(),getHeight()/(float)other.getHeight());
                    float x=swipe+dir*getWidth()+(getWidth()-f*other.getWidth())*.5f;
                    float y=(getHeight()-f*other.getHeight())*.5f;
                    cv.drawBitmap(other,null,new android.graphics.RectF(x,y,x+f*other.getWidth(),y+f*other.getHeight()),paint);
                }
            }
            if (b == null) return;
            float fit = Math.min(getWidth() / (float) b.getWidth(), getHeight() / (float) b.getHeight()) * scale;
            m.reset();
            m.postTranslate(-b.getWidth() / 2f, -b.getHeight() / 2f);
            m.postScale(fit, fit);
            m.postTranslate(getWidth() / 2f + tx + swipe, getHeight() / 2f + ty);
            cv.save();
            cv.clipRect(0, 0, getWidth(), getHeight());
            cv.drawBitmap(b, m, paint);
            cv.restore();
        }
    }
}
