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

    /** Una fila de la lista del centro de control: ícono, nombre y qué hace. */
    static final class Row {
        final String icon, name; final boolean on; final Runnable action;
        Row(String icon, String name, boolean on, Runnable action) { this.icon = icon; this.name = name; this.on = on; this.action = action; }
    }

    /** Lo que muestra el centro de control. */
    static final class Control {
        String date, time, status;
        Toggle[] toggles; Row[] rows;
        int volume, volumeMax; java.util.function.IntConsumer setVolume;
        String envName; boolean envIsRoom; int blend; java.util.function.IntConsumer setBlend; Runnable nextEnv;
        Runnable close;
    }

    static final int CC_CARD_W = 220, CC_CARD_H = 360, CC_GAP = 12;

    /**
     * Como el centro de control de visionOS 27: tres tarjetas lado a lado (la hora; los botones, una lista y el volumen;
     * el ambiente con su perilla) y una X chica debajo, en el medio.
     */
    static View control(Context c, Control d) {
        LinearLayout outer = new LinearLayout(c);
        outer.setOrientation(LinearLayout.VERTICAL);
        outer.setGravity(Gravity.CENTER_HORIZONTAL);
        LinearLayout cards = new LinearLayout(c);
        cards.setOrientation(LinearLayout.HORIZONTAL);
        // 1 · la hora
        LinearLayout t = card(c);
        t.setGravity(Gravity.CENTER_HORIZONTAL);
        t.addView(text(c, d.date, 13, false, true));
        TextView big = text(c, d.time, 54, false, false);
        big.setTypeface(android.graphics.Typeface.create("sans-serif-light", android.graphics.Typeface.NORMAL));
        t.addView(big);
        TextView st = text(c, d.status, 13, false, true);
        st.setGravity(Gravity.CENTER);
        t.addView(st);
        cards.addView(t, new LinearLayout.LayoutParams(dp(c, CC_CARD_W), dp(c, CC_CARD_H)));
        // 2 · botones redondos arriba, una lista y el volumen abajo
        LinearLayout m = card(c);
        LinearLayout tr = new LinearLayout(c);
        tr.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = 0; i < d.toggles.length; i++) {
            Toggle tg = d.toggles[i];
            View b = round(c, tg.icon, 38, tg.on ? WidgetKit.ACCENT : Color.argb(36, 255, 255, 255), tg.on ? WidgetKit.ON_ACCENT : Color.WHITE, false, v -> tg.action.run());
            b.setContentDescription(tg.name);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(dp(c, 38), dp(c, 38));
            if (i > 0) lp.leftMargin = dp(c, 9);
            tr.addView(b, lp);
        }
        m.addView(tr);
        LinearLayout list = new LinearLayout(c);
        list.setOrientation(LinearLayout.VERTICAL);
        GradientDrawable lb = new GradientDrawable();
        lb.setColor(Color.argb(28, 255, 255, 255));
        lb.setCornerRadius(dp(c, 16));
        list.setBackground(lb);
        list.setPadding(0, dp(c, 4), 0, dp(c, 4));
        for (Row r : d.rows) {
            LinearLayout row = new LinearLayout(c);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding(dp(c, 12), 0, dp(c, 10), 0);
            row.setMinimumHeight(dp(c, 40));
            View ic = new View(c);
            ic.setBackground(Icons.of(c, r.icon, 18, r.on ? WidgetKit.ACCENT : Color.WHITE));
            row.addView(ic, new LinearLayout.LayoutParams(dp(c, 18), dp(c, 18)));
            TextView n = text(c, r.name, 14, true, false);
            n.setTextColor(r.on ? WidgetKit.ACCENT : Color.WHITE);
            LinearLayout.LayoutParams nl = new LinearLayout.LayoutParams(0, -2, 1f);
            nl.leftMargin = dp(c, 10);
            row.addView(n, nl);
            GradientDrawable hb = new GradientDrawable();
            hb.setCornerRadius(dp(c, 12));
            hb.setColor(Color.TRANSPARENT);
            row.setBackground(WidgetKit.hover(c, hb, 12));
            row.setClickable(true);
            row.setOnClickListener(v -> r.action.run());
            list.addView(row, new LinearLayout.LayoutParams(-1, -2));
        }
        LinearLayout.LayoutParams ll = new LinearLayout.LayoutParams(-1, 0, 1f);
        ll.topMargin = dp(c, 12);
        ll.bottomMargin = dp(c, 12);
        m.addView(list, ll);
        m.addView(pill(c, "speaker", d.volume, d.volumeMax, d.setVolume), new LinearLayout.LayoutParams(-1, dp(c, 36)));
        LinearLayout.LayoutParams ml = new LinearLayout.LayoutParams(dp(c, CC_CARD_W), dp(c, CC_CARD_H));
        ml.leftMargin = dp(c, CC_GAP);
        cards.addView(m, ml);
        // 3 · el ambiente: su nombre, un botón para cambiarlo y la perilla
        LinearLayout e = card(c);
        GradientDrawable eg = d.envIsRoom ? WidgetKit.panel(c) : new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
                new int[]{Color.rgb(48, 60, 98), Color.rgb(150, 120, 128), Color.rgb(34, 40, 56)});   // (los colores del lago)
        eg.setCornerRadius(dp(c, 28));
        e.setBackground(eg);
        LinearLayout top = new LinearLayout(c);
        top.setOrientation(LinearLayout.HORIZONTAL);
        top.setGravity(Gravity.CENTER_VERTICAL);
        top.addView(new View(c), new LinearLayout.LayoutParams(0, 1, 1f));
        View sw = round(c, "mountain", 34, Color.argb(56, 255, 255, 255), Color.WHITE, false, v -> d.nextEnv.run());
        sw.setContentDescription(I18n.t("Cambiar de lugar"));
        top.addView(sw, new LinearLayout.LayoutParams(dp(c, 34), dp(c, 34)));
        e.addView(top);
        TextView en = text(c, d.envName, 24, true, false);
        LinearLayout.LayoutParams enl = new LinearLayout.LayoutParams(-2, -2);
        enl.topMargin = dp(c, 14);
        e.addView(en, enl);
        e.addView(new View(c), new LinearLayout.LayoutParams(1, 0, 1f));
        if (d.envIsRoom) {
            TextView h = text(c, I18n.t("Elegí el lago para mezclarlo con tu cuarto."), 13, false, true);
            e.addView(h);
        } else {
            TextView h = text(c, I18n.t("Grip izquierdo + joystick: perilla"), 12, false, true);
            LinearLayout.LayoutParams hl = new LinearLayout.LayoutParams(-2, -2);
            hl.bottomMargin = dp(c, 8);
            e.addView(h, hl);
            e.addView(pill(c, "mountain", d.blend, 100, d.setBlend), new LinearLayout.LayoutParams(-1, dp(c, 36)));
        }
        LinearLayout.LayoutParams el = new LinearLayout.LayoutParams(dp(c, CC_CARD_W), dp(c, CC_CARD_H));
        el.leftMargin = dp(c, CC_GAP);
        cards.addView(e, el);
        outer.addView(cards);
        // la X para cerrarlo, chica, debajo y al medio
        View x = round(c, "close", 34, panelColor(), Color.WHITE, true, v -> d.close.run());
        x.setContentDescription(I18n.t("Cerrar"));
        LinearLayout.LayoutParams xl = new LinearLayout.LayoutParams(dp(c, 34), dp(c, 34));
        xl.topMargin = dp(c, 12);
        outer.addView(x, xl);
        return outer;
    }

    static int controlW() { return 3 * CC_CARD_W + 2 * CC_GAP; }
    static int controlH() { return CC_CARD_H + 12 + 34; }

    private static LinearLayout card(Context c) {
        LinearLayout l = new LinearLayout(c);
        l.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(c, 16);
        l.setPadding(pad, pad, pad, pad);
        GradientDrawable g = WidgetKit.panel(c);
        g.setCornerRadius(dp(c, 28));
        l.setBackground(g);
        return l;
    }

    private static TextView text(Context c, String s, float sp, boolean medium, boolean quiet) {
        TextView t = new TextView(c);
        t.setText(s);
        t.setTextColor(quiet ? WidgetKit.sub() : Color.WHITE);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        if (medium) t.setTypeface(WidgetKit.MEDIUM);
        return t;
    }

    /** Una barra gruesa redondeada que se arrastra (el volumen y la perilla de visionOS), con su ícono adentro. */
    private static View pill(Context c, String icon, int value, int max, java.util.function.IntConsumer set) {
        FrameLayout f = new FrameLayout(c);
        SeekBar sk = new SeekBar(c);
        sk.setMax(Math.max(1, max));
        sk.setProgress(value);
        sk.setPadding(0, 0, 0, 0);
        sk.setThumb(null);
        sk.setSplitTrack(false);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(Color.argb(56, 255, 255, 255));
        bg.setCornerRadius(dp(c, 18));
        GradientDrawable fg = new GradientDrawable();
        fg.setColor(Color.argb(235, 255, 255, 255));
        fg.setCornerRadius(dp(c, 18));
        android.graphics.drawable.LayerDrawable ld = new android.graphics.drawable.LayerDrawable(new android.graphics.drawable.Drawable[]{
                bg, new android.graphics.drawable.ClipDrawable(fg, Gravity.START, android.graphics.drawable.ClipDrawable.HORIZONTAL)});
        ld.setId(0, android.R.id.background);
        ld.setId(1, android.R.id.progress);
        sk.setProgressDrawable(ld);
        sk.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s, int v, boolean user) { if (user) set.accept(v); }
            @Override public void onStartTrackingTouch(SeekBar s) { }
            @Override public void onStopTrackingTouch(SeekBar s) { }
        });
        f.addView(sk, new FrameLayout.LayoutParams(-1, -1));
        View ic = new View(c);
        ic.setBackground(Icons.of(c, icon, 16, Color.rgb(60, 60, 66)));
        FrameLayout.LayoutParams il = new FrameLayout.LayoutParams(dp(c, 16), dp(c, 16), Gravity.START | Gravity.CENTER_VERTICAL);
        il.leftMargin = dp(c, 12);
        f.addView(ic, il);
        return f;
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
