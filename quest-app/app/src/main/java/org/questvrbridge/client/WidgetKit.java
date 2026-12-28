package org.questvrbridge.client;

import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.content.res.ColorStateList;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONObject;

/**
 * Las piezas de los widgets, con el estilo «Humo» de VRmin OS: un tinte translúcido (oscuro o claro) encima del
 * passthrough, bordes finos, esquinas con un redondeo intermedio, etiquetas chicas en letra técnica y el ámbar para
 * lo importante. El widget solo dice qué piezas quiere (column, row, label, text…); el aspecto lo pone VRmin, así todos
 * se ven parejos y cambian juntos de oscuro a claro.
 */
final class WidgetKit {
    /// Tema: oscuro o claro, y cuánto se ve el cuarto a través (0,66 = lo elegido en los bocetos)
    static boolean light = false;
    static float opacity = 0.66f;

    // VRmin OS: el color de todo (lo eligen en Ajustes › Apariencia; ámbar de fábrica). Los mismos 8 que el láser.
    static final int[] ACCENTS = {Color.rgb(242, 182, 90), Color.rgb(238, 238, 242), Color.rgb(94, 186, 255), Color.rgb(96, 222, 140),
            Color.rgb(255, 98, 92), Color.rgb(184, 120, 255), Color.rgb(255, 120, 186), Color.rgb(242, 232, 92)};
    static final String[] ACCENT_NAMES = {"Ámbar", "Blanco", "Celeste", "Verde", "Rojo", "Violeta", "Rosa", "Amarillo"};
    static int ACCENT = ACCENTS[0];
    static int ON_ACCENT = Color.rgb(31, 22, 8);
    static int accentIndex = 0;

    /** Cambia el color de todo (también el de las pantallas de VRmin de antes). Texto oscuro o claro encima, según el color. */
    static void setAccent(int i) {
        // Los valores 0..7 siguen siendo índices. Un ARGB opaco guarda el color exacto.
        accentIndex = (i>>>24)==255 ? -1 : Math.max(0, Math.min(ACCENTS.length - 1, i));
        int c = accentIndex<0 ? i : ACCENTS[accentIndex];
        ACCENT = c;
        ON_ACCENT = Color.luminance(c)>.19 ? Color.rgb(15,14,12) : Color.WHITE;
        Ui.ACCENT = c;
        Ui.ACCENT_TEXT = darkModeInk(c);
        Ui.ACCENT_DARK = ON_ACCENT;
        Ui.ACCENT_SEL = Color.argb(41, Color.red(c), Color.green(c), Color.blue(c));
        Ui.ACCENT_SEG = Color.argb(56, Color.red(c), Color.green(c), Color.blue(c));
    }
    static final Typeface MONO = Typeface.create("monospace", Typeface.NORMAL);
    static final Typeface MEDIUM = Typeface.create("sans-serif-medium", Typeface.NORMAL);
    static final Typeface BOLD = Typeface.create("sans-serif", Typeface.BOLD);

    interface Tap { void tap(int action); }

    static int text() { return light ? Color.rgb(25, 25, 24) : Color.WHITE; }
    static int sub() { return light ? Color.rgb(54, 53, 50) : Color.rgb(231, 230, 227); }
    // Tinta para texto e iconos. Los botones rellenos conservan el acento elegido.
    private static int inkSource, lightInk;
    private static int darkModeInk(int c) {
        while(Color.luminance(c)<.34)
            c=Color.rgb((Color.red(c)*9+255)/10,(Color.green(c)*9+255)/10,(Color.blue(c)*9+255)/10);
        return c;
    }
    static int accentInk() {
        if(!light) return Ui.ACCENT_TEXT;
        if(inkSource==ACCENT) return lightInk;
        int c=ACCENT;
        while(Color.luminance(c)>.115){
            c=Color.rgb(Color.red(c)*9/10,Color.green(c)*9/10,Color.blue(c)*9/10);
        }
        inkSource=ACCENT; lightInk=c;
        return c;
    }
    static int border() { return light ? Color.argb(140, 255, 255, 255) : Color.argb(56, 255, 255, 255); }
    static int track() { return light ? Color.argb(46, 0, 0, 0) : Color.argb(56, 255, 255, 255); }
    static int ring() { return light ? Color.argb(97, 0, 0, 0) : Color.argb(115, 255, 255, 255); }

    /** El fondo de un widget: el tinte translúcido con su borde fino. */
    static GradientDrawable panel(Context c) {
        GradientDrawable g = Theme.glass(new Glass(dp(c, 1f)), -1);   // (el modo y la transparencia lo tiñen en vivo)
        g.setCornerRadius(dp(c, 18));

        return g;
    }

    /**
     * El vidrio de visionOS: además del tinte, un borde finito más claro que sigue las esquinas; brilla más arriba
     * (como si la luz viniera de arriba) y apenas abajo.
     */
    static final class Glass extends GradientDrawable {
        private final android.graphics.Paint rim = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG);
        private final android.graphics.RectF box = new android.graphics.RectF();
        private final float w;
        private int shaderH = -1, tintKey;

        Glass(float strokePx) {
            w = strokePx;
            rim.setStyle(android.graphics.Paint.Style.STROKE);
            rim.setStrokeWidth(strokePx);
        }

        @Override public void draw(android.graphics.Canvas cv) {
            super.draw(cv);
            android.graphics.Rect b = getBounds();
            if (b.height() != shaderH || tintKey != Theme.reflected(255)) {
                tintKey = Theme.reflected(255);
                shaderH = b.height();
                rim.setShader(new android.graphics.LinearGradient(0, b.top, 0, b.bottom,
                        new int[]{0x98ffffff, Theme.reflected(54), Theme.reflected(24), 0x49ffffff},
                        new float[]{0f, 0.3f, 0.75f, 1f}, android.graphics.Shader.TileMode.CLAMP));
            }
            box.set(b.left + w / 2, b.top + w / 2, b.right - w / 2, b.bottom - w / 2);
            float r = Math.max(0, getCornerRadius() - w / 2);
            cv.drawRoundRect(box, r, r, rim);
        }
    }

    /** Arma la vista de un widget a partir de su árbol (JSON). Un árbol vacío o inválido da un aviso chico. */
    static View build(Context c, String json, Tap tap) {
        FrameLayout box = new FrameLayout(c);
        box.setBackground(panel(c));
        int pad = dp(c, 18);
        box.setPadding(pad, dp(c, 16), pad, dp(c, 16));
        View inner;
        try {
            Object o = json == null || json.equals("null") ? null : new org.json.JSONTokener(json).nextValue();
            inner = o instanceof JSONObject ? node(c, (JSONObject) o, tap, 0) : label(c, "…");
        } catch (Exception e) {
            inner = label(c, "WIDGET ERROR");
        }
        box.addView(inner, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
        return box;
    }

    private static View node(Context c, JSONObject n, Tap tap, int depth) {
        if (depth > 12) return new View(c);   // (árboles demasiado hondos: se cortan)
        String t = n.optString("t");
        switch (t) {
            case "column":
            case "row": {
                LinearLayout l = new LinearLayout(c);
                boolean row = t.equals("row");
                l.setOrientation(row ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);
                l.setGravity(row ? Gravity.CENTER_VERTICAL : Gravity.NO_GRAVITY);
                JSONArray kids = n.optJSONArray("c");
                int gap = dp(c, n.has("gap") ? (float) n.optDouble("gap", 10) : (row ? 10 : 9));
                for (int i = 0; kids != null && i < kids.length() && i < 40; i++) {
                    JSONObject k = kids.optJSONObject(i);
                    if (k == null) continue;
                    View v = node(c, k, tap, depth + 1);
                    LinearLayout.LayoutParams lp;
                    String kt = k.optString("t");
                    if (kt.equals("spacer")) lp = row ? new LinearLayout.LayoutParams(0, 1, 1f) : new LinearLayout.LayoutParams(1, 0, 1f);
                    else if (row && (kt.equals("text") || kt.equals("label") || kt.equals("title")) && i == 0)
                        lp = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);   // (lo primero de una fila ocupa lo que sobra: lo demás queda a la derecha)
                    else if (!row && kt.equals("bar")) lp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(c, 4));
                    else if (row && kt.equals("bar")) lp = new LinearLayout.LayoutParams(0, dp(c, 4), 1f);
                    else lp = new LinearLayout.LayoutParams(row ? LinearLayout.LayoutParams.WRAP_CONTENT : LinearLayout.LayoutParams.MATCH_PARENT,
                            LinearLayout.LayoutParams.WRAP_CONTENT);
                    if (l.getChildCount() > 0) { if (row) lp.leftMargin = gap; else lp.topMargin = gap; }
                    l.addView(v, lp);
                }
                return l;
            }
            case "label": return label(c, n.optString("s"));
            case "text": {
                TextView v = tv(c, n.optString("s"), 16, n.optBoolean("dim") ? sub() : text(), null);
                if (n.optBoolean("strike")) v.setPaintFlags(v.getPaintFlags() | android.graphics.Paint.STRIKE_THRU_TEXT_FLAG);
                v.setMaxLines(3);
                return v;
            }
            case "title": return tv(c, n.optString("s"), 22, text(), BOLD);
            case "number": {
                String size = n.optString("size", "medium");
                float sp = size.equals("big") ? 50 : size.equals("small") ? 17 : 26;
                TextView v = tv(c, n.optString("s"), sp, n.optBoolean("accent") ? ACCENT : text(), MEDIUM);
                if (size.equals("big")) v.setLetterSpacing(-0.02f);
                v.setIncludeFontPadding(false);
                return v;
            }
            case "bar": {
                FrameLayout track = new FrameLayout(c);
                GradientDrawable bg = new GradientDrawable();
                bg.setColor(track());
                bg.setCornerRadius(dp(c, 2));
                track.setBackground(bg);
                final float f = (float) n.optDouble("v", 0);
                View fill = new View(c);
                GradientDrawable fg = new GradientDrawable();
                fg.setColor(ACCENT);
                fg.setCornerRadius(dp(c, 2));
                fill.setBackground(fg);
                track.addView(fill, new FrameLayout.LayoutParams(0, FrameLayout.LayoutParams.MATCH_PARENT));
                track.addOnLayoutChangeListener((v, l, tp, r, b, ol, ot, orr, ob) -> {
                    FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) fill.getLayoutParams();
                    int w = Math.round((r - l) * f);
                    if (lp.width != w) { lp.width = w; fill.setLayoutParams(lp); }
                });
                return track;
            }
            case "button": {
                boolean primary = n.optBoolean("primary");
                TextView b = tv(c, n.optString("s"), 15, primary ? ON_ACCENT : text(), MEDIUM);
                b.setGravity(Gravity.CENTER);
                b.setMinHeight(dp(c, 40));
                b.setPadding(dp(c, 14), 0, dp(c, 14), 0);
                b.setBackground(OsScreens.actionSurface(c,primary));
                final int a = n.optInt("a");
                b.setClickable(true);
                b.setOnClickListener(v -> { if (tap != null && a > 0) tap.tap(a); });
                return b;
            }
            case "spacer": return new View(c);
            default: return new View(c);
        }
    }

    /** La barra de un grupo: una manija chica para agarrarlo y moverlo todo junto; con nombre solo si le pusiste uno. */
    static View groupBar(Context c, String name) {
        if (name == null || name.isEmpty()) {
            View grip = new View(c);
            GradientDrawable g = new GradientDrawable();
            g.setColor(light ? Color.argb(150, 20, 20, 24) : Color.argb(150, 255, 255, 255));
            g.setCornerRadius(dp(c, 3));
            grip.setBackground(g);
            grip.setMinimumWidth(dp(c, 90));
            return grip;
        }
        TextView t = tv(c, name, 12, sub(), MEDIUM);
        t.setGravity(Gravity.CENTER);
        t.setPadding(dp(c, 12), 0, dp(c, 12), 0);
        GradientDrawable g = panel(c);
        g.setCornerRadius(dp(c, 18));
        t.setBackground(g);
        return t;
    }

    /** El brillo sutil al apuntar con el láser o la mano (como en visionOS). */
    static android.graphics.drawable.Drawable hover(Context c, GradientDrawable base, float radiusDp) {
        android.graphics.drawable.StateListDrawable s = new android.graphics.drawable.StateListDrawable();
        GradientDrawable lit = (GradientDrawable) base.getConstantState().newDrawable().mutate();
        GradientDrawable glow = new GradientDrawable();
        glow.setCornerRadius(dp(c, radiusDp));
        glow.setColor(light ? 0x18000000 : 0x24ffffff);
        glow.setStroke(Math.max(1,dp(c,.75f)),light ? 0x30000000 : 0x45ffffff);
        android.graphics.drawable.LayerDrawable l = new android.graphics.drawable.LayerDrawable(new android.graphics.drawable.Drawable[]{lit, glow});
        s.addState(new int[]{android.R.attr.state_pressed}, l);
        s.addState(new int[]{android.R.attr.state_hovered}, l);
        s.addState(new int[]{}, base);
        s.setEnterFadeDuration(110);
        s.setExitFadeDuration(170);
        return s;
    }

    static TextView label(Context c, String s) {
        TextView v = tv(c, s == null ? "" : s.toUpperCase(java.util.Locale.ROOT), 11, sub(), MONO);
        v.setLetterSpacing(0.04f);
        v.setMaxLines(1);
        return v;
    }

    private static TextView tv(Context c, String s, float sp, int color, Typeface tf) {
        TextView v = new TextView(c);
        v.setText(s);
        v.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        v.setTextColor(color);
        if (tf != null) v.setTypeface(tf);
        v.setEllipsize(android.text.TextUtils.TruncateAt.END);
        return v;
    }

    static int dp(Context c, float v) { return (int) (v * c.getResources().getDisplayMetrics().density + 0.5f); }

    private WidgetKit() { }
}
