package org.questvrbridge.client;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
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

import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Las pantallas de VRmin OS (Juegos, Mac, Ajustes), hechas como ventanas de visionOS con el estilo del boceto:
 * una lámina de vidrio muy redondeada, sin barra de título (el nombre flota arriba), pocas opciones.
 * Qué hace cada botón lo decide VrActivity (Actions).
 */
final class OsScreens {
    interface Actions {
        void play(String gameId);
        void backToGame();
        void quitGame();
        void connect(Link.Mac m);
        void disconnect();
        void showMacScreen();
        void openMac();
        void setRealHands(boolean on);
        void forget();
        void setDeskQuality(int maxW, int fps);
        void setEnvironment(int env);
        void setOpacity(float a);
        void setUltrawide(double aspect);
        /** Una pantalla más de la Mac en el visor (otro monitor conectado, o uno virtual) */
        void addDisplay();
        /** Por dónde sale el sonido de la Mac: "quest" (el visor) o "mac" */
        void setDeskAudio(String where);
    }

    // ---------------------------------------------------------------- Juegos
    static View games(Context c, JSONObject st, Actions a) {
        LinearLayout body = new LinearLayout(c);
        body.setOrientation(LinearLayout.VERTICAL);
        if (st == null) {
            body.addView(note(c, I18n.t("Conectate a tu Mac para ver tus juegos.")));
            body.addView(button(c, I18n.t("Conectar"), true, v -> a.openMac()), wrap(c, 16));
            return window(c, I18n.t("Juegos"), body, false);
        }
        boolean busy = st.optBoolean("busy");
        if (st.optBoolean("game")) {
            LinearLayout r = row(c);
            String gn = st.optString("gameName");
            r.addView(text(c, gn.isEmpty() ? I18n.t("Hay un juego abierto") : gn, 18, true), new LinearLayout.LayoutParams(0, -2, 1f));
            r.addView(button(c, I18n.t("Volver al juego"), true, v -> a.backToGame()));
            View q = button(c, I18n.t("Cerrar"), false, v -> a.quitGame());
            LinearLayout.LayoutParams ql = new LinearLayout.LayoutParams(-2, -2);
            ql.leftMargin = dp(c, 8);
            r.addView(q, ql);
            body.addView(r, new LinearLayout.LayoutParams(-1, -2));
        } else if (busy) body.addView(note(c, I18n.t("Abriendo un juego… esperá un momento.")));
        JSONArray gs = st.optJSONArray("games");
        int n = gs == null ? 0 : gs.length();
        if (n == 0) { body.addView(note(c, I18n.t("No hay juegos instalados en el Steam de VRmin Host."))); return window(c, I18n.t("Juegos"), body, true); }
        LinearLayout grid = new LinearLayout(c);
        grid.setOrientation(LinearLayout.VERTICAL);
        LinearLayout rowL = null;
        int k = 0;
        for (int i = 0; i < n; i++) {
            JSONObject g = gs.optJSONObject(i);
            if (g == null) continue;
            if (k % 4 == 0) {
                rowL = new LinearLayout(c);
                rowL.setOrientation(LinearLayout.HORIZONTAL);
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
                lp.topMargin = dp(c, 14);
                grid.addView(rowL, lp);
            }
            final String id = g.optString("id");
            LinearLayout tile = new LinearLayout(c);
            tile.setOrientation(LinearLayout.VERTICAL);
            tile.setClickable(!busy);
            tile.setAlpha(busy ? 0.5f : 1f);
            if (!busy) tile.setOnClickListener(v -> a.play(id));
            ImageView img = new ImageView(c);
            img.setScaleType(ImageView.ScaleType.CENTER_CROP);
            img.setClipToOutline(true);
            GradientDrawable ph = new GradientDrawable();
            ph.setColor(Color.argb(40, 255, 255, 255));
            ph.setCornerRadius(dp(c, 18));
            img.setBackground(ph);
            img.setForeground(hoverGlow(c, 18));
            cover(id, g.optString("icon", ""), img);
            tile.addView(img, new LinearLayout.LayoutParams(-1, dp(c, 96)));
            TextView l = text(c, g.optString("name"), 14, true);
            l.setSingleLine(true);
            l.setEllipsize(android.text.TextUtils.TruncateAt.END);
            l.setPadding(dp(c, 4), dp(c, 8), dp(c, 4), 0);
            tile.addView(l);
            LinearLayout.LayoutParams tp = new LinearLayout.LayoutParams(0, -2, 1f);
            if (k % 4 > 0) tp.leftMargin = dp(c, 14);
            rowL.addView(tile, tp);
            k++;
        }
        for (int i = k % 4; rowL != null && i != 0 && i < 4; i++) {
            LinearLayout.LayoutParams tp = new LinearLayout.LayoutParams(0, 1, 1f);
            tp.leftMargin = dp(c, 14);
            rowL.addView(new View(c), tp);
        }
        body.addView(grid);
        return window(c, I18n.t("Juegos"), body, true);
    }

    // ---------------------------------------------------------------- Mac
    static View mac(Context c, Actions a) {
        Link.Mac t = Link.I.target();
        boolean conn = Link.I.isConnected() && t != null;
        return window(c, I18n.t("Mac"), macBody(c, a), conn || !Link.I.macs().isEmpty());   // (conectada, con scroll: si no, lo de abajo —el sonido— quedaba cortado)
    }

    /**
     * Lo de la pantalla virtual de la Mac (como en el centro de control de visionOS): conectada, su nombre, el tamaño
     * (normal, ancha o ultra ancha), verla y desconectarla; si no, las Macs que hay para conectarse.
     */
    static LinearLayout macBody(Context c, Actions a) {
        LinearLayout body = new LinearLayout(c);
        body.setOrientation(LinearLayout.VERTICAL);
        Link.Mac t = Link.I.target();
        boolean conn = Link.I.isConnected();
        if (conn && t != null) {
            // (VRmin OS, como las listas de visionOS: grupos de filas, el nombre a la izquierda y lo que se elige a la derecha)
            JSONObject st = Link.I.state();
            android.content.SharedPreferences pr = c.getSharedPreferences("qvb", Context.MODE_PRIVATE);
            // la Mac: su nombre y desconectar
            LinearLayout r = row(c);
            TextView name = text(c, t.name, 18, true);
            Ui.leadingIcon(name, "laptop", 22, WidgetKit.text());
            name.setCompoundDrawablePadding(dp(c, 10));
            LinearLayout col = new LinearLayout(c);
            col.setOrientation(LinearLayout.VERTICAL);
            col.addView(name);
            TextView s = text(c, I18n.t("Conectada"), 14, false);
            s.setTextColor(WidgetKit.sub());
            s.setPadding(dp(c, 32), 0, 0, 0);
            col.addView(s);
            r.addView(col, new LinearLayout.LayoutParams(0, -2, 1f));
            r.addView(button(c, I18n.t("Ver pantalla"), true, v -> a.showMacScreen()));
            LinearLayout.LayoutParams dl = new LinearLayout.LayoutParams(-2, -2);
            dl.leftMargin = dp(c, 8);
            r.addView(button(c, I18n.t("Desconectar"), false, v -> a.disconnect()), dl);
            body.addView(r, new LinearLayout.LayoutParams(-1, -2));
            // la pantalla
            body.addView(section(c, I18n.t("Pantalla")));
            LinearLayout g1 = group(c);
            double uw = st == null ? 0 : st.optDouble("ultrawide", 0);
            g1.addView(item(c, I18n.t("Tamaño"), chips(c, new String[]{I18n.t("Normal"), I18n.t("Ancha"), I18n.t("Ultra ancha")}, uw <= 0 ? 0 : uw < 3 ? 1 : 2,
                    k -> a.setUltrawide(k == 0 ? 0 : k == 1 ? 21.0 / 9.0 : 32.0 / 9.0))));
            g1.addView(divider(c));
            g1.addView(item(c, I18n.t("Otra pantalla"), button(c, I18n.t("Agregar"), false, v -> a.addDisplay())));
            body.addView(g1, new LinearLayout.LayoutParams(-1, -2));
            // el sonido
            body.addView(section(c, I18n.t("Sonido")));
            LinearLayout g2 = group(c);
            boolean inQuest = "quest".equals(pr.getString("deskAudio", "mac"));
            g2.addView(item(c, I18n.t("Dónde suena la Mac"), chips(c, new String[]{I18n.t("En el visor"), I18n.t("En la Mac")}, inQuest ? 0 : 1,
                    k -> a.setDeskAudio(k == 0 ? "quest" : "mac"))));
            g2.addView(divider(c));
            if (inQuest) {   // (desde su pantalla: solo tiene sentido si suena en el visor)
                g2.addView(item(c, I18n.t("Desde su pantalla"), toggle(c, pr.getBoolean("spatialAudio", true), on -> {
                    pr.edit().putBoolean("spatialAudio", on).apply();
                    VrActivity.nativeSetSpatialAudio(on);
                })));
                g2.addView(divider(c));
            }
            g2.addView(item(c, I18n.t("Clic al tocar botones"), toggle(c, pr.getBoolean("clickSound", true), on -> pr.edit().putBoolean("clickSound", on).apply())));
            body.addView(g2, new LinearLayout.LayoutParams(-1, -2));
            String uwErr = st == null ? "" : st.optString("ultrawideErr");
            if (!uwErr.isEmpty()) { TextView ue = note(c, uwErr); ue.setTextColor(WidgetKit.ACCENT); ue.setPadding(dp(c, 6), dp(c, 8), 0, 0); body.addView(ue); }
            String mErr = st == null ? "" : st.optString("mouseErr");
            if (!mErr.isEmpty()) { TextView me = note(c, mErr); me.setTextColor(WidgetKit.ACCENT); me.setPadding(dp(c, 6), dp(c, 8), 0, 0); body.addView(me); }
            // olvidar, abajo y aparte (como en visionOS: lo que borra, en rojo y lejos de lo demás)
            TextView forget = text(c, I18n.t("Olvidar esta Mac"), 15, true);
            forget.setTextColor(Color.rgb(255, 105, 97));
            forget.setGravity(Gravity.CENTER);
            forget.setPadding(0, dp(c, 22), 0, dp(c, 6));
            forget.setClickable(true);
            forget.setOnClickListener(v -> a.forget());
            body.addView(forget, new LinearLayout.LayoutParams(-1, -2));
            return body;
        }
        java.util.List<Link.Mac> list = Link.I.macs();
        if (list.isEmpty()) {
            body.addView(note(c, I18n.t("Buscando… Abrí VRmin Host en la Mac, en la misma red Wi-Fi.")));
            return body;
        }
        for (Link.Mac m : list) {
            boolean mine = t != null && t.name.equals(m.name);
            LinearLayout r = row(c);
            LinearLayout col = new LinearLayout(c);
            col.setOrientation(LinearLayout.VERTICAL);
            col.addView(text(c, m.name, 17, true));
            TextView s = text(c, mine ? I18n.t("Conectando…") : m.usb ? I18n.t("Por cable USB") : I18n.t("En tu red"), 13, false);
            s.setTextColor(WidgetKit.sub());
            col.addView(s);
            r.addView(col, new LinearLayout.LayoutParams(0, -2, 1f));
            if (!mine) r.addView(button(c, I18n.t("Conectar"), true, v -> a.connect(m)));
            else r.addView(button(c, I18n.t("Cancelar"), false, v -> a.disconnect()));
            LinearLayout.LayoutParams rl = new LinearLayout.LayoutParams(-1, -2);
            rl.bottomMargin = dp(c, 8);
            body.addView(r, rl);
        }
        return body;
    }

    /** VRmin OS: un grupo de filas (como las listas de visionOS: una sola lámina, con rayitas entre las filas). */
    static LinearLayout group(Context c) {
        LinearLayout g = new LinearLayout(c);
        g.setOrientation(LinearLayout.VERTICAL);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(Color.argb(22, 255, 255, 255));
        bg.setCornerRadius(dp(c, 20));
        g.setBackground(bg);
        return g;
    }
    /** Una fila: el nombre a la izquierda y el control a la derecha. */
    static View item(Context c, String label, View control) {
        LinearLayout r = new LinearLayout(c);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(dp(c, 16), dp(c, 10), dp(c, 12), dp(c, 10));
        r.setMinimumHeight(dp(c, 56));
        r.addView(text(c, label, 16, false), new LinearLayout.LayoutParams(0, -2, 1f));
        r.addView(control);
        return r;
    }
    static View divider(Context c) {
        View d = new View(c);
        d.setBackgroundColor(Color.argb(28, 255, 255, 255));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, Math.max(1, dp(c, 0.7f)));
        lp.leftMargin = dp(c, 16);
        d.setLayoutParams(lp);
        return d;
    }
    /** Un interruptor como el de visionOS: verde prendido, gris apagado; la bolita se desliza. */
    static View toggle(Context c, boolean on0, java.util.function.Consumer<Boolean> change) {
        FrameLayout f = new FrameLayout(c);
        GradientDrawable track = new GradientDrawable();
        track.setCornerRadius(dp(c, 16));
        View knob = new View(c);
        GradientDrawable kd = new GradientDrawable();
        kd.setShape(GradientDrawable.OVAL);
        kd.setColor(Color.WHITE);
        knob.setBackground(kd);
        f.setBackground(track);
        f.addView(knob, new FrameLayout.LayoutParams(dp(c, 26), dp(c, 26), Gravity.CENTER_VERTICAL));
        final boolean[] on = {on0};
        Runnable paint = () -> {
            track.setColor(on[0] ? WidgetKit.ACCENT : Color.argb(60, 255, 255, 255));   // (prendido, en ámbar: el color de VRmin)
            knob.animate().translationX(on[0] ? dp(c, 22) : 0).setDuration(160).start();
        };
        f.setPadding(dp(c, 3), 0, dp(c, 3), 0);
        f.setLayoutParams(new LinearLayout.LayoutParams(dp(c, 54), dp(c, 32)));
        f.setClickable(true);
        f.setOnClickListener(v -> { on[0] = !on[0]; paint.run(); change.accept(on[0]); });
        paint.run();
        return f;
    }

    /** Título chico de una parte de la pantalla. */
    static TextView section(Context c, String s) {
        TextView t = text(c, s, 14, true);
        t.setTextColor(WidgetKit.sub());
        t.setPadding(dp(c, 6), dp(c, 18), 0, dp(c, 8));
        return t;
    }

    /** Opciones en una fila de píldoras (la elegida, en ámbar). */
    static View chips(Context c, String[] names, int on, java.util.function.IntConsumer pick) {
        LinearLayout r = new LinearLayout(c);
        r.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = 0; i < names.length; i++) {
            final int k = i;
            TextView b = button(c, names[i], i == on, v -> pick.accept(k));
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-2, -2);
            if (i > 0) lp.leftMargin = dp(c, 8);
            r.addView(b, lp);
        }
        return r;
    }

    // ---------------------------------------------------------------- piezas
    /** La ventana, como en visionOS: una lámina de vidrio muy redondeada con el nombre grande arriba, adentro. */
    static View window(Context c, String title, View body, boolean scroll) {
        LinearLayout slab = new LinearLayout(c);
        slab.setOrientation(LinearLayout.VERTICAL);
        GradientDrawable g = WidgetKit.panel(c);
        g.setCornerRadius(dp(c, 36));
        slab.setBackground(g);
        int pad = dp(c, 26);
        slab.setPadding(pad, dp(c, 22), pad, pad);
        TextView t = text(c, title, 26, true);
        t.setPadding(dp(c, 4), 0, 0, dp(c, 10));
        slab.addView(t);
        View content = body;
        if (scroll) {
            ScrollView sv = new ScrollView(c);
            // (VRmin OS: que se note que hay más abajo: abajo se desvanece y la barrita se ve)
            sv.setVerticalScrollBarEnabled(true);
            sv.setScrollbarFadingEnabled(false);
            sv.setVerticalFadingEdgeEnabled(true);
            sv.setFadingEdgeLength(dp(c, 36));
            sv.addView(body);
            content = sv;
        }
        slab.addView(content, new LinearLayout.LayoutParams(-1, 0, 1f));
        return slab;
    }

    static LinearLayout row(Context c) {
        LinearLayout r = new LinearLayout(c);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(dp(c, 16), dp(c, 12), dp(c, 12), dp(c, 12));
        GradientDrawable g = new GradientDrawable();
        g.setColor(Color.argb(22, 255, 255, 255));
        g.setCornerRadius(dp(c, 20));
        r.setBackground(g);
        return r;
    }

    static TextView text(Context c, String s, float sp, boolean medium) {
        TextView t = new TextView(c);
        t.setText(s);
        t.setTextColor(WidgetKit.text());
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        if (medium) t.setTypeface(WidgetKit.MEDIUM);
        return t;
    }

    static TextView note(Context c, String s) {
        TextView t = text(c, s, 16, false);
        t.setTextColor(WidgetKit.sub());
        return t;
    }

    static TextView button(Context c, String s, boolean primary, View.OnClickListener click) {
        TextView b = text(c, s, 15, true);
        b.setTextColor(primary ? WidgetKit.ON_ACCENT : WidgetKit.text());
        b.setGravity(Gravity.CENTER);
        b.setMinHeight(dp(c, 40));
        b.setPadding(dp(c, 18), 0, dp(c, 18), 0);
        GradientDrawable g = new GradientDrawable();
        g.setCornerRadius(dp(c, 20));
        g.setColor(primary ? WidgetKit.ACCENT : Color.argb(36, 255, 255, 255));
        b.setBackground(new RippleDrawable(ColorStateList.valueOf(Color.argb(70, 255, 255, 255)), WidgetKit.hover(c, g, 20), null));
        b.setClickable(true);
        b.setOnClickListener(click);
        return b;
    }

    static LinearLayout.LayoutParams wrap(Context c, int topDp) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-2, -2);
        lp.topMargin = dp(c, topDp);
        return lp;
    }

    private static android.graphics.drawable.Drawable hoverGlow(Context c, float r) {
        android.graphics.drawable.StateListDrawable s = new android.graphics.drawable.StateListDrawable();
        GradientDrawable glow = new GradientDrawable();
        glow.setCornerRadius(dp(c, r));
        glow.setColor(Color.argb(46, 255, 255, 255));
        s.addState(new int[]{android.R.attr.state_hovered}, glow);
        s.setEnterFadeDuration(110);
        s.setExitFadeDuration(170);
        return s;
    }

    // Portadas de Steam (en memoria mientras la app esté abierta)
    private static final Map<String, Bitmap> covers = new ConcurrentHashMap<>();
    private static final ExecutorService loader = Executors.newFixedThreadPool(3);

    private static void cover(String appId, String icon, ImageView into) {
        if (appId.startsWith("p-")) into.setScaleType(ImageView.ScaleType.FIT_CENTER);   // (el ícono del .exe entero, sin recortar)
        Bitmap b = covers.get(appId);
        if (b != null) { into.setImageBitmap(b); return; }
        if (!icon.isEmpty()) {   // (un juego de fuera de Steam: el ícono de su .exe lo manda VRmin Host; de EugeneVM, #43)
            try {
                byte[] raw = android.util.Base64.decode(icon, android.util.Base64.DEFAULT);
                Bitmap bm = BitmapFactory.decodeByteArray(raw, 0, raw.length);
                if (bm != null) { covers.put(appId, bm); into.setImageBitmap(bm); return; }
            } catch (Exception ignored) { }
        }
        if (appId.startsWith("p-")) return;   // (en Steam no hay portada para estos)
        into.setTag(appId);
        loader.execute(() -> {
            try {
                HttpURLConnection h = (HttpURLConnection) new URL("https://cdn.cloudflare.steamstatic.com/steam/apps/" + appId + "/header.jpg").openConnection();
                h.setConnectTimeout(4000);
                h.setReadTimeout(6000);
                try (InputStream in = h.getInputStream()) {
                    Bitmap bm = BitmapFactory.decodeStream(in);
                    if (bm == null) return;
                    covers.put(appId, bm);
                    into.post(() -> { if (appId.equals(into.getTag())) into.setImageBitmap(bm); });
                }
            } catch (Exception ignored) { }
        });
    }

    // el arte vertical de cada juego (para su ícono redondo en el Inicio); si no tiene, el de arriba
    private static final Map<String, Bitmap> art = new ConcurrentHashMap<>();
    private static final java.util.Set<String> artAsked = ConcurrentHashMap.newKeySet();

    /** El arte de un juego para su ícono, si ya está; si no, lo baja y avisa con got (en el hilo principal) */
    static Bitmap gameArt(String appId, Runnable got) {
        Bitmap b = art.get(appId);
        if (b != null || !artAsked.add(appId)) return b;
        final android.os.Handler ui = new android.os.Handler(android.os.Looper.getMainLooper());
        loader.execute(() -> {
            for (String f : new String[]{"library_600x900.jpg", "header.jpg"}) {
                try {
                    HttpURLConnection h = (HttpURLConnection) new URL("https://cdn.cloudflare.steamstatic.com/steam/apps/" + appId + "/" + f).openConnection();
                    h.setConnectTimeout(4000);
                    h.setReadTimeout(6000);
                    if (h.getResponseCode() != 200) continue;
                    try (InputStream in = h.getInputStream()) {
                        Bitmap bm = BitmapFactory.decodeStream(in);
                        if (bm == null) continue;
                        int s2 = Math.min(bm.getWidth(), bm.getHeight());   // (cuadrada, del medio: va en un círculo)
                        Bitmap sq = Bitmap.createBitmap(bm, (bm.getWidth() - s2) / 2, (bm.getHeight() - s2) / 2, s2, s2);
                        art.put(appId, Bitmap.createScaledBitmap(sq, 256, 256, true));
                        ui.post(got);
                        return;
                    }
                } catch (Exception ignored) { }
            }
        });
        return null;
    }

    static int dp(Context c, float v) { return WidgetKit.dp(c, v); }

    private OsScreens() { }
}
