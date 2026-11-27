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
        void moreSettings();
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
            cover(id, img);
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
        LinearLayout body = new LinearLayout(c);
        body.setOrientation(LinearLayout.VERTICAL);
        Link.Mac t = Link.I.target();
        boolean conn = Link.I.isConnected();
        if (conn && t != null) {
            LinearLayout r = row(c);
            LinearLayout col = new LinearLayout(c);
            col.setOrientation(LinearLayout.VERTICAL);
            col.addView(text(c, t.name, 18, true));
            TextView s = text(c, I18n.t("Conectada"), 14, false);
            s.setTextColor(WidgetKit.sub());
            col.addView(s);
            r.addView(col, new LinearLayout.LayoutParams(0, -2, 1f));
            r.addView(button(c, I18n.t("Ver pantalla"), true, v -> a.showMacScreen()));
            View d = button(c, I18n.t("Desconectar"), false, v -> a.disconnect());
            LinearLayout.LayoutParams dl = new LinearLayout.LayoutParams(-2, -2);
            dl.leftMargin = dp(c, 8);
            r.addView(d, dl);
            body.addView(r, new LinearLayout.LayoutParams(-1, -2));
            return window(c, I18n.t("Mac"), body, false);
        }
        java.util.List<Link.Mac> list = Link.I.macs();
        if (list.isEmpty()) {
            body.addView(note(c, I18n.t("Buscando… Abrí VRmin Host en la Mac, en la misma red Wi-Fi.")));
            return window(c, I18n.t("Mac"), body, false);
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
            LinearLayout.LayoutParams rl = new LinearLayout.LayoutParams(-1, -2);
            rl.bottomMargin = dp(c, 8);
            body.addView(r, rl);
        }
        return window(c, I18n.t("Mac"), body, false);
    }

    // ---------------------------------------------------------------- Ajustes (lo justo; el resto, en «Más ajustes»)
    static View settings(Context c, boolean hands, Actions a) {
        LinearLayout body = new LinearLayout(c);
        body.setOrientation(LinearLayout.VERTICAL);
        LinearLayout r = row(c);
        r.addView(text(c, I18n.t("Ver tus manos reales"), 17, true), new LinearLayout.LayoutParams(0, -2, 1f));
        r.addView(button(c, hands ? I18n.t("Sí") : I18n.t("No"), hands, v -> a.setRealHands(!hands)));
        LinearLayout.LayoutParams rl = new LinearLayout.LayoutParams(-1, -2);
        rl.bottomMargin = dp(c, 8);
        body.addView(r, rl);
        LinearLayout m = row(c);
        m.addView(text(c, I18n.t("Más ajustes"), 17, true), new LinearLayout.LayoutParams(0, -2, 1f));
        m.addView(button(c, I18n.t("Abrir"), false, v -> a.moreSettings()));
        body.addView(m, new LinearLayout.LayoutParams(-1, -2));
        return window(c, I18n.t("Ajustes"), body, false);
    }

    // ---------------------------------------------------------------- piezas
    /** La ventana: el nombre en una píldora chica arriba y la lámina de vidrio muy redondeada. */
    static View window(Context c, String title, View body, boolean scroll) {
        LinearLayout outer = new LinearLayout(c);
        outer.setOrientation(LinearLayout.VERTICAL);
        outer.setGravity(Gravity.CENTER_HORIZONTAL);
        TextView t = text(c, title, 13, true);
        t.setPadding(dp(c, 12), dp(c, 4), dp(c, 12), dp(c, 4));
        GradientDrawable tb = new GradientDrawable();
        tb.setColor(HomeUi.panelColor());
        tb.setCornerRadius(dp(c, 12));
        t.setBackground(tb);
        outer.addView(t, new LinearLayout.LayoutParams(-2, -2));
        FrameLayout slab = new FrameLayout(c);
        GradientDrawable g = WidgetKit.panel(c);
        g.setCornerRadius(dp(c, 36));
        slab.setBackground(g);
        int pad = dp(c, 24);
        slab.setPadding(pad, pad, pad, pad);
        if (scroll) {
            ScrollView sv = new ScrollView(c);
            sv.setVerticalScrollBarEnabled(false);
            sv.addView(body);
            slab.addView(sv);
        } else slab.addView(body);
        LinearLayout.LayoutParams sl = new LinearLayout.LayoutParams(-1, 0, 1f);
        sl.topMargin = dp(c, 8);
        outer.addView(slab, sl);
        return outer;
    }

    private static LinearLayout row(Context c) {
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

    private static TextView text(Context c, String s, float sp, boolean medium) {
        TextView t = new TextView(c);
        t.setText(s);
        t.setTextColor(WidgetKit.text());
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        if (medium) t.setTypeface(WidgetKit.MEDIUM);
        return t;
    }

    private static TextView note(Context c, String s) {
        TextView t = text(c, s, 16, false);
        t.setTextColor(WidgetKit.sub());
        return t;
    }

    private static TextView button(Context c, String s, boolean primary, View.OnClickListener click) {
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

    private static LinearLayout.LayoutParams wrap(Context c, int topDp) {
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

    private static void cover(String appId, ImageView into) {
        Bitmap b = covers.get(appId);
        if (b != null) { into.setImageBitmap(b); return; }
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

    static int dp(Context c, float v) { return WidgetKit.dp(c, v); }

    private OsScreens() { }
}
