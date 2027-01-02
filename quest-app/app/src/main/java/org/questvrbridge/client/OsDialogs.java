package org.questvrbridge.client;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * VRmin OS: las ventanitas que piden algo (como las alertas de visionOS): un título, un texto corto y dos botones
 * iguales abajo, Cancelar a la izquierda y la acción a la derecha (en ámbar). Cancelar siempre te deja donde estabas.
 */
final class OsDialogs {
    static final int W = 420;   // ancho en dp (el alto depende de cada una)

    /** Una pregunta con dos respuestas. */
    static View alert(Context c, String title, String msg, String cancel, String ok, Runnable onCancel, Runnable onOk) {
        LinearLayout card = card(c);
        card.addView(title(c, title));
        android.widget.ScrollView detail=new android.widget.ScrollView(c);
        OsScreens.scrollCue(detail);
        detail.setFadingEdgeLength(dp(c,10));
        detail.addView(message(c,msg));
        card.addView(detail,new LinearLayout.LayoutParams(-1,0,1f));
        card.addView(buttons(c, cancel, ok, true, onCancel, onOk), top(c, 22));
        return card;
    }
    static int alertH() { return 250; }

    /** El código que muestra la Mac: 6 casillas, un teclado de números, Cancelar y Aceptar (gris hasta los 6). */
    static View pair(Context c, String mac, String digits, boolean wrong, boolean checking, boolean shake,
                     java.util.function.Consumer<String> key, Runnable cancel, Runnable accept) {
        LinearLayout card = card(c);
        TextView device=title(c,I18n.t("Emparejar con ")+mac);
        device.setSingleLine(true);
        device.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
        card.addView(device);
        card.addView(message(c, wrong ? I18n.host("Ese código no es. Fijate el que muestra la Mac y probá de nuevo.")
                : checking ? I18n.t("Comprobando…") : I18n.host("Escribí el código de 6 números que aparece en la Mac.")));
        // las 6 casillas
        LinearLayout boxes = new LinearLayout(c);
        boxes.setOrientation(LinearLayout.HORIZONTAL);
        boxes.setGravity(Gravity.CENTER);
        for (int i = 0; i < 6; i++) {
            TextView b = new TextView(c);
            b.setText(i < digits.length() ? String.valueOf(digits.charAt(i)) : "");
            b.setTextColor(WidgetKit.text());
            b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 26);
            b.setTypeface(WidgetKit.MEDIUM);
            b.setGravity(Gravity.CENTER);
            GradientDrawable g = new GradientDrawable();
            g.setCornerRadius(dp(c, 16));
            g.setColor(i<digits.length()?Ui.ACCENT_SEL:0x20ffffff);
            if (i == digits.length() && !checking) g.setStroke(dp(c, 2), WidgetKit.ACCENT);   // (donde va el próximo)
            if (wrong) g.setStroke(dp(c, 2), Color.rgb(255, 120, 110));
            b.setBackground(g);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(dp(c, 46), dp(c, 58));
            if (i > 0) lp.leftMargin = dp(c, i == 3 ? 18 : 8);
            boxes.addView(b, lp);
        }
        card.addView(boxes, top(c, 18));
        if (shake) {   // (el código mal: las casillas tiemblan de lado a lado)
            android.animation.ObjectAnimator a = android.animation.ObjectAnimator.ofFloat(boxes, "translationX", 0, -18, 16, -12, 9, -5, 0);
            a.setDuration(420);
            a.start();
        }
        // el teclado de números
        String[][] keys = {{"1", "2", "3"}, {"4", "5", "6"}, {"7", "8", "9"}, {"", "0", "⌫"}};
        LinearLayout pad = new LinearLayout(c);
        pad.setOrientation(LinearLayout.VERTICAL);
        pad.setGravity(Gravity.CENTER_HORIZONTAL);
        for (String[] row : keys) {
            LinearLayout r = new LinearLayout(c);
            r.setOrientation(LinearLayout.HORIZONTAL);
            for (int i = 0; i < row.length; i++) {
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(dp(c, 64), dp(c, 64));
                if (i > 0) lp.leftMargin = dp(c, 16);
                if (row[i].isEmpty()) { r.addView(new View(c), lp); continue; }
                final String k = row[i];
                r.addView(key(c, k, checking ? null : v -> key.accept(k)), lp);
            }
            LinearLayout.LayoutParams rl = new LinearLayout.LayoutParams(-2, -2);
            rl.topMargin = dp(c, 10);
            pad.addView(r, rl);
        }
        card.addView(pad, top(c, 8));
        card.addView(buttons(c, I18n.t("Cancelar"), I18n.t("Aceptar"), digits.length() == 6 && !checking, cancel, accept), top(c, 22));
        return card;
    }
    static int pairH() { return 600; }

    // ---------------------------------------------------------------- piezas
    private static LinearLayout card(Context c) {
        LinearLayout l = new LinearLayout(c);
        l.setOrientation(LinearLayout.VERTICAL);
        l.setGravity(Gravity.CENTER_HORIZONTAL);
        int pad = dp(c, 26);
        l.setPadding(pad, pad, pad, pad);
        GradientDrawable g = WidgetKit.panel(c);
        g.setCornerRadius(dp(c, 32));
        l.setBackground(g);
        return l;
    }

    private static TextView title(Context c, String s) {
        TextView t = new TextView(c);
        t.setText(s);
        t.setMaxLines(2);
        t.setEllipsize(android.text.TextUtils.TruncateAt.END);
        t.setTextColor(WidgetKit.text());
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20);
        t.setAccessibilityHeading(true);
        t.setTypeface(WidgetKit.MEDIUM);
        t.setGravity(Gravity.CENTER);
        return t;
    }

    private static TextView message(Context c, String s) {
        TextView t = new TextView(c);
        t.setText(s);
        t.setTextColor(WidgetKit.sub());
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        t.setGravity(Gravity.CENTER);
        t.setLineSpacing(dp(c,2),1f);
        t.setPadding(0, dp(c, 8), 0, 0);
        return t;
    }

    private static View buttons(Context c, String cancel, String ok, boolean okOn, Runnable onCancel, Runnable onOk) {
        LinearLayout r = new LinearLayout(c);
        r.setOrientation(LinearLayout.HORIZONTAL);
        if (cancel != null) r.addView(button(c, cancel, false, true, v -> onCancel.run()), new LinearLayout.LayoutParams(0, dp(c, 46), 1f));   // (null: un aviso, con un solo botón)
        LinearLayout.LayoutParams ol = new LinearLayout.LayoutParams(0, dp(c, 46), 1f);
        if (cancel != null) ol.leftMargin = dp(c, 12);
        r.addView(button(c, ok, true, okOn, okOn ? v -> onOk.run() : null), ol);
        return r;
    }

    private static TextView button(Context c, String s, boolean primary, boolean enabled, View.OnClickListener click) {
        TextView b=OsScreens.button(c,s,primary && enabled,click);
        b.setEnabled(enabled);
        if(!enabled) b.setAlpha(.5f);
        return b;
    }

    private static View key(Context c, String k, View.OnClickListener click) {
        View v = HomeUi.round(c, k.equals("⌫") ? "back" : "plus", 64, Color.argb(36, 255, 255, 255), Color.WHITE, false, click);
        if (k.equals("⌫")) return v;
        // los números van escritos (el ícono queda vacío)
        android.widget.FrameLayout f = (android.widget.FrameLayout) v;
        f.setForeground(null);
        TextView t = new TextView(c);
        t.setText(k);
        t.setTextColor(Color.WHITE);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 24);
        t.setGravity(Gravity.CENTER);
        f.addView(t, new android.widget.FrameLayout.LayoutParams(-1, -1));
        if (click == null) { f.setClickable(false); f.setAlpha(0.45f); }
        return f;
    }

    private static LinearLayout.LayoutParams top(Context c, int dpTop) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.topMargin = dp(c, dpTop);
        return lp;
    }

    static int dp(Context c, float v) { return WidgetKit.dp(c, v); }

    private OsDialogs() { }
}
