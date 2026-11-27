package org.questvrbridge.client;

import android.content.Context;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.content.res.ColorStateList;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.SeekBar;
import android.widget.TextView;

/**
 * VRmin OS, como visionOS: el inicio (íconos redondos que flotan sobre tu cuarto, sin panel de fondo, y una barrita
 * vertical de secciones a la izquierda) y el centro de control (se abre mirando hacia arriba).
 * Acá solo se arman las vistas; qué hace cada botón lo decide VrActivity.
 */
final class HomeUi {
    /** Un botón del inicio: ícono, nombre y qué hace. */
    static final class Item {
        final String icon, name; final boolean hot; final Runnable action;
        Item(String icon, String name, boolean hot, Runnable action) { this.icon = icon; this.name = name; this.hot = hot; this.action = action; }
    }

    interface Tabs { void show(int tab); }

    // ---------------------------------------------------------------- inicio
    static View home(Context c, int tab, Tabs tabs, Item[][] rows) {
        FrameLayout root = new FrameLayout(c);
        // barrita de secciones (Apps, Widgets, Lugares), por fuera a la izquierda
        LinearLayout side = new LinearLayout(c);
        side.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(c, 7);
        side.setPadding(pad, pad, pad, pad);
        GradientDrawable sb = WidgetKit.panel(c);
        sb.setCornerRadius(dp(c, 30));
        side.setBackground(sb);
        String[][] t = {{"panel", I18n.t("Apps")}, {"watch", I18n.t("Widgets")}, {"room", I18n.t("Lugares")}};
        for (int i = 0; i < t.length; i++) {
            final int k = i;
            View b = round(c, t[i][0], 46, i == tab ? Color.argb(56, 255, 255, 255) : Color.TRANSPARENT, Color.WHITE, false, v -> tabs.show(k));
            b.setContentDescription(t[i][1]);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(dp(c, 46), dp(c, 46));
            if (i > 0) lp.topMargin = dp(c, 6);
            side.addView(b, lp);
        }
        FrameLayout.LayoutParams slp = new FrameLayout.LayoutParams(-2, -2, Gravity.START | Gravity.CENTER_VERTICAL);
        root.addView(side, slp);
        // los íconos, en filas que se corren (como un panal)
        LinearLayout grid = new LinearLayout(c);
        grid.setOrientation(LinearLayout.VERTICAL);
        grid.setGravity(Gravity.CENTER_HORIZONTAL);
        for (int r = 0; r < rows.length; r++) {
            LinearLayout row = new LinearLayout(c);
            row.setOrientation(LinearLayout.HORIZONTAL);
            for (int i = 0; i < rows[r].length; i++) {
                Item it = rows[r][i];
                LinearLayout cell = new LinearLayout(c);
                cell.setOrientation(LinearLayout.VERTICAL);
                cell.setGravity(Gravity.CENTER_HORIZONTAL);
                View ic = round(c, it.icon, 92, it.hot ? WidgetKit.ACCENT : panelColor(), it.hot ? WidgetKit.ON_ACCENT : Color.WHITE, !it.hot, v -> it.action.run());
                ic.setContentDescription(it.name);
                cell.addView(ic, new LinearLayout.LayoutParams(dp(c, 92), dp(c, 92)));
                TextView l = new TextView(c);
                l.setText(it.name);
                l.setTextColor(Color.WHITE);
                l.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
                l.setTypeface(WidgetKit.MEDIUM);
                l.setShadowLayer(dp(c, 5), 0, dp(c, 1), Color.argb(170, 0, 0, 0));   // (se lee sobre cualquier fondo)
                l.setGravity(Gravity.CENTER);
                l.setSingleLine(true);
                LinearLayout.LayoutParams tl = new LinearLayout.LayoutParams(dp(c, 118), -2);
                tl.topMargin = dp(c, 8);
                cell.addView(l, tl);
                LinearLayout.LayoutParams cl = new LinearLayout.LayoutParams(dp(c, 118), -2);
                if (i > 0) cl.leftMargin = dp(c, 14);
                row.addView(cell, cl);
            }
            LinearLayout.LayoutParams rl = new LinearLayout.LayoutParams(-2, -2);
            if (r > 0) rl.topMargin = dp(c, 18);
            grid.addView(row, rl);
        }
        FrameLayout.LayoutParams glp = new FrameLayout.LayoutParams(-2, -2, Gravity.CENTER);
        glp.leftMargin = dp(c, 60);
        root.addView(grid, glp);
        return root;
    }

    // ---------------------------------------------------------------- centro de control
    /** La flechita que aparece arriba cuando mirás hacia arriba (tocala para abrir el centro de control). */
    static View chevron(Context c, Runnable open) {
        FrameLayout f = new FrameLayout(c);
        View b = round(c, "down", 44, panelColor(), Color.WHITE, true, v -> open.run());
        b.setRotation(180);   // (la flecha apunta hacia arriba)
        f.addView(b, new FrameLayout.LayoutParams(dp(c, 44), dp(c, 44), Gravity.CENTER));
        return f;
    }

    static final class Toggle {
        final String icon, name; final boolean on; final Runnable action;
        Toggle(String icon, String name, boolean on, Runnable action) { this.icon = icon; this.name = name; this.on = on; this.action = action; }
    }

    /** Hora, batería y Mac arriba; botones redondos; el volumen; y la perilla del ambiente (blend < 0: en tu cuarto no va). */
    static View control(Context c, String status, Toggle[] toggles, int volume, int volumeMax, java.util.function.IntConsumer setVolume,
                        int blend, java.util.function.IntConsumer setBlend) {
        LinearLayout col = new LinearLayout(c);
        col.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(c, 18);
        col.setPadding(pad, pad, pad, pad);
        GradientDrawable bg = WidgetKit.panel(c);
        bg.setCornerRadius(dp(c, 30));
        col.setBackground(bg);
        TextView st = new TextView(c);
        st.setText(status);
        st.setTextColor(Color.WHITE);
        st.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        st.setTypeface(WidgetKit.MEDIUM);
        col.addView(st);
        LinearLayout row = null;
        for (int i = 0; i < toggles.length; i++) {
            if (i % 5 == 0) {
                row = new LinearLayout(c);
                row.setOrientation(LinearLayout.HORIZONTAL);
                LinearLayout.LayoutParams rl = new LinearLayout.LayoutParams(-1, -2);
                rl.topMargin = dp(c, 16);
                col.addView(row, rl);
            }
            Toggle t = toggles[i];
            LinearLayout cell = new LinearLayout(c);
            cell.setOrientation(LinearLayout.VERTICAL);
            cell.setGravity(Gravity.CENTER_HORIZONTAL);
            cell.addView(round(c, t.icon, 58, t.on ? WidgetKit.ACCENT : Color.argb(36, 255, 255, 255), t.on ? WidgetKit.ON_ACCENT : Color.WHITE, false, v -> t.action.run()),
                    new LinearLayout.LayoutParams(dp(c, 58), dp(c, 58)));
            TextView l = new TextView(c);
            l.setText(t.name);
            l.setTextColor(Color.WHITE);
            l.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
            l.setGravity(Gravity.CENTER);
            l.setSingleLine(true);
            LinearLayout.LayoutParams tl = new LinearLayout.LayoutParams(-1, -2);
            tl.topMargin = dp(c, 6);
            cell.addView(l, tl);
            row.addView(cell, new LinearLayout.LayoutParams(0, -2, 1f));
        }
        slider(c, col, I18n.t("Volumen"), volume, volumeMax, setVolume);
        if (blend >= 0) slider(c, col, I18n.t("Ambiente"), blend, 100, setBlend);
        return col;
    }

    /** Un control deslizante con su nombre arriba. */
    static void slider(Context c, LinearLayout col, String name, int value, int max, java.util.function.IntConsumer set) {
        TextView vl = new TextView(c);
        vl.setText(name);
        vl.setTextColor(Color.WHITE);
        vl.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        vl.setTypeface(WidgetKit.MEDIUM);
        LinearLayout.LayoutParams vlp = new LinearLayout.LayoutParams(-2, -2);
        vlp.topMargin = dp(c, 18);
        col.addView(vl, vlp);
        SeekBar sk = new SeekBar(c);
        sk.setMax(Math.max(1, max));
        sk.setProgress(value);
        sk.setProgressTintList(ColorStateList.valueOf(Color.WHITE));
        sk.setProgressBackgroundTintList(ColorStateList.valueOf(Color.argb(60, 255, 255, 255)));
        sk.setThumbTintList(ColorStateList.valueOf(Color.WHITE));
        sk.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s, int v, boolean user) { if (user) set.accept(v); }
            @Override public void onStartTrackingTouch(SeekBar s) { }
            @Override public void onStopTrackingTouch(SeekBar s) { }
        });
        col.addView(sk, new LinearLayout.LayoutParams(-1, dp(c, 40)));
    }

    // ---------------------------------------------------------------- piezas
    static int panelColor() { return Color.argb(Math.round(WidgetKit.opacity * 255), 18, 18, 20); }

    /** Botón redondo con ícono (y el brillo sutil al apuntarlo). */
    static View round(Context c, String icon, float sizeDp, int fill, int iconColor, boolean border, View.OnClickListener click) {
        FrameLayout f = new FrameLayout(c);
        GradientDrawable g = new GradientDrawable();
        g.setShape(GradientDrawable.OVAL);
        g.setColor(fill);
        if (border) g.setStroke(dp(c, 1), WidgetKit.border());
        GradientDrawable mask = new GradientDrawable();
        mask.setShape(GradientDrawable.OVAL);
        mask.setColor(Color.WHITE);
        android.graphics.drawable.StateListDrawable s = new android.graphics.drawable.StateListDrawable();
        GradientDrawable lit = (GradientDrawable) g.getConstantState().newDrawable().mutate();
        GradientDrawable glow = new GradientDrawable();
        glow.setShape(GradientDrawable.OVAL);
        glow.setColor(Color.argb(46, 255, 255, 255));
        s.addState(new int[]{android.R.attr.state_hovered}, new android.graphics.drawable.LayerDrawable(new android.graphics.drawable.Drawable[]{lit, glow}));
        s.addState(new int[]{}, g);
        s.setEnterFadeDuration(110);
        s.setExitFadeDuration(170);
        f.setBackground(new RippleDrawable(ColorStateList.valueOf(Color.argb(70, 255, 255, 255)), s, mask));
        f.setForeground(Icons.of(c, icon, sizeDp * 0.4f, iconColor));
        f.setForegroundGravity(Gravity.CENTER);
        f.setClickable(true);
        f.setFocusable(true);
        f.setOnClickListener(click);
        return f;
    }

    static int dp(Context c, float v) { return WidgetKit.dp(c, v); }

    private HomeUi() { }
}
