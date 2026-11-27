package org.questvrbridge.client;

import android.content.ContentUris;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.Matrix;
import android.graphics.RectF;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.provider.MediaStore;
import android.util.Size;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * La app Fotos de VRmin OS: dos pestañas (las fotos de la Mac y las del Quest), una grilla y la foto en grande.
 * Como en visionOS, una foto se puede ver en 3D: la profundidad la calcula la Mac con su IA.
 */
final class PhotosApp implements Link.PhotoSink {
    interface Host {
        /** Pide permiso para leer las fotos del Quest; ok dice si se dio */
        void askQuestPhotos(java.util.function.Consumer<Boolean> ok);
        /** Prende el 3D de la ventana con esta profundidad (blanco = cerca) sobre ese rectángulo de la ventana, o lo apaga (null) */
        void depth3D(byte[] gray, int w, int h, float[] rect);
    }

    private static final int COLS = 5;
    private final Context c;
    private final Host host;
    private final ExecutorService io = Executors.newSingleThreadExecutor();
    private final Map<String, Bitmap> thumbs = new HashMap<>();
    private final Map<String, ImageView> cells = new HashMap<>();
    private final List<String> macIds = new ArrayList<>();
    private final List<Long> questIds = new ArrayList<>();
    private int tab;                 // 0 Mac · 1 Quest
    private String macNote = "";     // (por qué no se ven las de la Mac)
    private String viewing;          // la foto en grande (null = la grilla)
    private Bitmap big;
    private boolean want3D;
    private boolean destroyed;

    PhotosApp(Context c, Host host) {
        this.c = c;
        this.host = host;
        rootView = new FrameLayout(c);
        Link.photos = this;
        tab = Link.I.isConnected() ? 0 : 1;
        loadTab();
    }

    private final FrameLayout rootView;

    View view() { return rootView; }

    void destroy() {
        destroyed = true;
        if (Link.photos == this) Link.photos = null;
        host.depth3D(null, 0, 0, null);
        io.shutdownNow();
    }

    // ---------------------------------------------------------------- pestañas y grilla
    private void loadTab() {
        viewing = null; big = null; want3D = false;
        host.depth3D(null, 0, 0, null);
        if (tab == 0) {
            if (macIds.isEmpty()) {
                macNote = Link.I.isConnected() ? I18n.t("Buscando las fotos de la Mac…") : I18n.t("Conectá la Mac para ver sus fotos.");
                if (Link.I.isConnected()) send("", "list", null);
            }
            render();
        } else {
            host.askQuestPhotos(ok -> {
                if (destroyed) return;
                if (!ok) { render(); return; }
                io.execute(() -> {
                    List<Long> ids = queryQuest();
                    rootView.post(() -> { questIds.clear(); questIds.addAll(ids); render(); });
                });
            });
            render();
        }
    }

    private void render() {
        if (destroyed) return;
        cells.clear();
        View body = viewing != null ? viewer() : grid();
        rootView.removeAllViews();
        rootView.addView(OsScreens.window(c, I18n.t("Fotos"), body, false), new FrameLayout.LayoutParams(-1, -1));
    }

    private View grid() {
        LinearLayout col = new LinearLayout(c);
        col.setOrientation(LinearLayout.VERTICAL);
        LinearLayout top = new LinearLayout(c);
        top.setGravity(Gravity.CENTER);
        top.addView(OsScreens.chips(c, new String[]{"Mac", "Quest"}, tab, k -> { if (k != tab) { tab = k; loadTab(); } }));
        col.addView(top, new LinearLayout.LayoutParams(-1, -2));
        List<String> keys = new ArrayList<>();
        if (tab == 0) keys.addAll(macIds);
        else for (Long id : questIds) keys.add("q:" + id);
        if (keys.isEmpty()) {
            String n = tab == 0 ? macNote : I18n.t("No hay fotos en el Quest (o falta el permiso).");
            TextView t = text(n, 15, true);
            t.setGravity(Gravity.CENTER);
            LinearLayout.LayoutParams tl = new LinearLayout.LayoutParams(-1, 0, 1f);
            col.addView(t, tl);
            return col;
        }
        LinearLayout rows = new LinearLayout(c);
        rows.setOrientation(LinearLayout.VERTICAL);
        int gap = dp(6);
        List<String> need = new ArrayList<>();
        for (int i = 0; i < keys.size(); i += COLS) {
            LinearLayout r = new LinearLayout(c);
            r.setOrientation(LinearLayout.HORIZONTAL);
            for (int k = 0; k < COLS; k++) {
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(150), 1f);
                if (k > 0) lp.leftMargin = gap;
                if (i + k >= keys.size()) { r.addView(new View(c), lp); continue; }
                final String key = keys.get(i + k);
                ImageView iv = new ImageView(c);
                iv.setScaleType(ImageView.ScaleType.CENTER_CROP);
                GradientDrawable g = new GradientDrawable();
                g.setColor(Color.argb(30, 255, 255, 255));
                g.setCornerRadius(dp(14));
                iv.setBackground(g);
                iv.setClipToOutline(true);
                Bitmap b = thumbs.get(key);
                if (b != null) iv.setImageBitmap(b); else need.add(key);
                iv.setOnClickListener(v -> open(key));
                cells.put(key, iv);
                r.addView(iv, lp);
            }
            LinearLayout.LayoutParams rl = new LinearLayout.LayoutParams(-1, -2);
            rl.topMargin = gap;
            rows.addView(r, rl);
        }
        ScrollView sv = new ScrollView(c);
        sv.setVerticalScrollBarEnabled(false);
        sv.addView(rows);
        LinearLayout.LayoutParams sl = new LinearLayout.LayoutParams(-1, 0, 1f);
        sl.topMargin = dp(10);
        col.addView(sv, sl);
        loadThumbs(need);
        return col;
    }

    private void loadThumbs(List<String> keys) {
        List<String> mac = new ArrayList<>();
        for (String k : keys) {
            if (k.startsWith("q:")) {
                final long id = Long.parseLong(k.substring(2));
                io.execute(() -> {
                    try {
                        Bitmap b = c.getContentResolver().loadThumbnail(questUri(id), new Size(360, 360), null);
                        rootView.post(() -> gotThumb(k, b));
                    } catch (Exception ignored) { }
                });
            } else mac.add(k);
        }
        for (int i = 0; i < mac.size(); i += 24) {   // (de a 24: la Mac las manda una por una)
            JSONArray a = new JSONArray();
            for (String k : mac.subList(i, Math.min(mac.size(), i + 24))) a.put(k);
            try { Link.I.send(new JSONObject().put("type", "photos").put("op", "thumbs").put("ids", a).toString()); } catch (Exception ignored) { }
        }
    }

    private void gotThumb(String key, Bitmap b) {
        if (b == null) return;
        thumbs.put(key, b);
        ImageView iv = cells.get(key);
        if (iv != null) iv.setImageBitmap(b);
    }

    // ---------------------------------------------------------------- la foto en grande (y su 3D)
    private void open(String key) {
        viewing = key; big = thumbs.get(key); want3D = false;
        render();
        if (key.startsWith("q:")) {
            final long id = Long.parseLong(key.substring(2));
            io.execute(() -> {
                try {
                    android.graphics.ImageDecoder.Source s = android.graphics.ImageDecoder.createSource(c.getContentResolver(), questUri(id));
                    Bitmap b = android.graphics.ImageDecoder.decodeBitmap(s, (d, info, src) -> {
                        int m = Math.max(info.getSize().getWidth(), info.getSize().getHeight());
                        if (m > 2560) d.setTargetSampleSize((int) Math.ceil(m / 2560.0));
                        d.setAllocator(android.graphics.ImageDecoder.ALLOCATOR_SOFTWARE);
                    });
                    rootView.post(() -> gotBig(key, b));
                } catch (Exception ignored) { }
            });
        } else send(key, "full", null);
    }

    private void gotBig(String key, Bitmap b) {
        if (!key.equals(viewing) || b == null) return;
        big = b;
        render();
    }

    private View viewer() {
        FrameLayout f = new FrameLayout(c);
        ImageView iv = new ImageView(c);
        iv.setScaleType(ImageView.ScaleType.FIT_CENTER);
        if (big != null) iv.setImageBitmap(big);
        f.addView(iv, new FrameLayout.LayoutParams(-1, -1));
        View back = HomeUi.round(c, "back", 40, Color.argb(56, 255, 255, 255), Color.WHITE, false, v -> {
            viewing = null; big = null; want3D = false; host.depth3D(null, 0, 0, null); render();
        });
        back.setContentDescription(I18n.t("Atrás"));
        f.addView(back, new FrameLayout.LayoutParams(dp(40), dp(40), Gravity.START | Gravity.TOP));
        // como el botón de «escena espacial» de visionOS: la foto en 3D
        TextView d3 = text("3D", 15, false);
        d3.setTypeface(WidgetKit.MEDIUM);
        d3.setGravity(Gravity.CENTER);
        d3.setTextColor(want3D ? WidgetKit.ON_ACCENT : Color.WHITE);
        GradientDrawable g = new GradientDrawable();
        g.setColor(want3D ? WidgetKit.ACCENT : Color.argb(56, 255, 255, 255));
        g.setCornerRadius(dp(20));
        d3.setBackground(g);
        d3.setPadding(dp(16), 0, dp(16), 0);
        d3.setOnClickListener(v -> toggle3D(iv));
        f.addView(d3, new FrameLayout.LayoutParams(-2, dp(40), Gravity.END | Gravity.TOP));
        if (want3D && !depthReady) {
            TextView w = text(Link.I.isConnected() ? I18n.t("Preparando el 3D…") : I18n.t("Conectá la Mac para el 3D."), 13, true);
            f.addView(w, new FrameLayout.LayoutParams(-2, -2, Gravity.CENTER_HORIZONTAL | Gravity.BOTTOM));
        }
        if (want3D && depthReady) iv.post(() -> apply3D(iv));
        return f;
    }

    private boolean depthReady;
    private byte[] depthPx; private int depthW, depthH; private String depthOf;

    private void toggle3D(ImageView iv) {
        want3D = !want3D;
        if (!want3D) { host.depth3D(null, 0, 0, null); render(); return; }
        depthReady = depthPx != null && viewing.equals(depthOf);
        render();
        if (depthReady || !Link.I.isConnected()) return;
        if (viewing.startsWith("q:")) {
            Bitmap b = big;
            if (b == null) return;
            final String key = viewing;
            io.execute(() -> {   // (la Mac calcula la profundidad: se le manda la foto achicada)
                float k = Math.min(1f, 1024f / Math.max(b.getWidth(), b.getHeight()));
                Bitmap s = Bitmap.createScaledBitmap(b, Math.max(1, Math.round(b.getWidth() * k)), Math.max(1, Math.round(b.getHeight() * k)), true);
                java.io.ByteArrayOutputStream o = new java.io.ByteArrayOutputStream();
                s.compress(Bitmap.CompressFormat.JPEG, 85, o);
                send(key, "depth", android.util.Base64.encodeToString(o.toByteArray(), android.util.Base64.NO_WRAP));
            });
        } else send(viewing, "depth", null);
    }

    /** El 3D sobre el rectángulo donde se ve la foto (en proporción a la ventana entera) */
    private void apply3D(ImageView iv) {
        if (!want3D || iv.getDrawable() == null || depthPx == null) return;
        View win = iv.getRootView();
        int[] at = new int[2]; iv.getLocationInWindow(at);
        RectF r = new RectF(0, 0, iv.getDrawable().getIntrinsicWidth(), iv.getDrawable().getIntrinsicHeight());
        Matrix m = iv.getImageMatrix(); m.mapRect(r);
        float W = Math.max(1, win.getWidth()), H = Math.max(1, win.getHeight());
        host.depth3D(depthPx, depthW, depthH, new float[]{(at[0] + r.left) / W, (at[1] + r.top) / H, (at[0] + r.right) / W, (at[1] + r.bottom) / H});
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
            if (id.equals(viewing) && want3D) { depthReady = true; render(); }
        }
    }

    @Override public void text(JSONObject o) {
        if (destroyed) return;
        String op = o.optString("op");
        if (op.equals("list")) {
            if (o.has("err")) macNote = I18n.t("La Mac no dio permiso para ver sus fotos: abrí Ajustes del Sistema › Privacidad › Fotos y activá VRmin OS Host.");
            else {
                JSONArray a = o.optJSONArray("items");
                macIds.clear();
                if (a != null) for (int i = 0; i < a.length(); i++) macIds.add(a.optJSONObject(i).optString("id"));
                if (macIds.isEmpty()) macNote = I18n.t("No hay fotos en la app Fotos de la Mac.");
            }
            if (tab == 0 && viewing == null) render();
        } else if (op.equals("depth") && o.has("err") && o.optString("pid").equals(viewing)) {
            want3D = false;
            render();
        }
    }

    // ---------------------------------------------------------------- piezas
    private void send(String pid, String op, String data) {
        try {
            JSONObject o = new JSONObject().put("type", "photos").put("op", op);
            if (op.equals("list")) o.put("offset", 0).put("count", 300);
            else o.put("pid", pid);
            if (data != null) o.put("data", data);
            Link.I.send(o.toString());
        } catch (Exception ignored) { }
    }

    private List<Long> queryQuest() {
        List<Long> out = new ArrayList<>();
        try (android.database.Cursor cu = c.getContentResolver().query(MediaStore.Images.Media.EXTERNAL_CONTENT_URI,
                new String[]{MediaStore.Images.Media._ID}, null, null, MediaStore.Images.Media.DATE_ADDED + " DESC")) {
            while (cu != null && cu.moveToNext() && out.size() < 300) out.add(cu.getLong(0));
        } catch (Exception ignored) { }
        return out;
    }

    private static Uri questUri(long id) { return ContentUris.withAppendedId(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, id); }

    private TextView text(String s, float sp, boolean quiet) {
        TextView t = new TextView(c);
        t.setText(s);
        t.setTextColor(quiet ? WidgetKit.sub() : Color.WHITE);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        return t;
    }

    private int dp(float v) { return WidgetKit.dp(c, v); }
}
