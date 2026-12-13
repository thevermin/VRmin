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
    /** Un botón del inicio: ícono, nombre, sus colores (como los íconos de visionOS) y qué hace. Apagado: todavía no anda. */
    static final class Item {
        final String icon, name; final boolean hot; final Runnable action;
        int c0 = 0, c1 = 0; boolean enabled = true; android.graphics.Bitmap image;
        String[] info;   // (los espacios: de dónde es y de dónde sale la foto; se ve al apuntarle)
        Item(String icon, String name, boolean hot, Runnable action) { this.icon = icon; this.name = name; this.hot = hot; this.action = action; }
        Item colors(int top, int bottom) { c0 = top; c1 = bottom; return this; }
        Item off() { enabled = false; return this; }
        Item image(android.graphics.Bitmap b) { image = b; return this; }
        Item info(String[] i) { info = i; return this; }
        /** VRmin OS: un espacio que no está en el visor: en gris (-1 = está; 0 a 100 = bajándose, se llena de color de abajo
         *  hacia arriba; 101 = todavía no se bajó: gris con el ícono de bajar) */
        int dl = -1;
        Item dl(int v) { dl = v; return this; }
    }

    interface Tabs { void show(int tab); }

    // ---------------------------------------------------------------- inicio
    /**
     * Como el Inicio de visionOS: íconos redondos que flotan sobre tu cuarto (sin panel de fondo), en filas corridas como
     * un panal, y una barrita vertical de secciones a la izquierda. Al apuntarle a un ícono se «levanta»: crece un poco,
     * el dibujo se corre hacia donde apuntás y el brillo se mueve al revés (el efecto 3D de las capas de visionOS).
     */
    static View home(Context c, int tab, Tabs tabs, Item[] items) {
        FrameLayout root = new FrameLayout(c);
        // como en visionOS: al apuntarle a un espacio, abajo aparece una tarjetita de vidrio con de dónde es y de dónde
        // sale la foto
        LinearLayout info = new LinearLayout(c);
        info.setOrientation(LinearLayout.VERTICAL);
        info.setPadding(dp(c, 20), dp(c, 12), dp(c, 20), dp(c, 14));
        GradientDrawable ib = WidgetKit.panel(c);
        ib.setCornerRadius(dp(c, 22));
        info.setBackground(ib);
        TextView iTitle = new TextView(c), iText = new TextView(c);
        iTitle.setTextColor(Color.WHITE); iTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15); iTitle.setTypeface(WidgetKit.MEDIUM);
        iText.setTextColor(Color.argb(190, 255, 255, 255)); iText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        iText.setLineSpacing(0, 1.15f);
        info.addView(iTitle); info.addView(iText);
        info.setAlpha(0f);
        FrameLayout.LayoutParams ilp = new FrameLayout.LayoutParams(dp(c, 520), -2, Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        ilp.leftMargin = dp(c, 60);
        java.util.function.Consumer<String[]> showInfo = in -> {
            if (in != null) { iTitle.setText(in[0]); iText.setText(in[1]); }
            info.animate().cancel();
            info.animate().alpha(in != null ? 1f : 0f).translationY(in != null ? 0f : dp(c, 6)).setDuration(in != null ? 180 : 140).start();
        };
        // barrita de secciones (Apps, Widgets, Lugares), por fuera a la izquierda
        LinearLayout side = new LinearLayout(c);
        side.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(c, 7);
        side.setPadding(pad, pad, pad, pad);
        GradientDrawable sb = WidgetKit.panel(c);
        sb.setCornerRadius(dp(c, 30));
        side.setBackground(sb);
        String[][] t = {{"panel", I18n.t("Apps")}, {"watch", I18n.t("Widgets")}, {"mountain", I18n.t("Espacios")}};
        for (int i = 0; i < t.length; i++) {
            final int k = i;
            View b = round(c, t[i][0], 46, i == tab ? Color.argb(56, 255, 255, 255) : Color.TRANSPARENT, Color.WHITE, false, v -> tabs.show(k));
            b.setContentDescription(t[i][1]);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(dp(c, 46), dp(c, 46));
            if (i > 0) lp.topMargin = dp(c, 6);
            side.addView(b, lp);
        }
        root.addView(side, new FrameLayout.LayoutParams(-2, -2, Gravity.START | Gravity.CENTER_VERTICAL));
        // el panal, como en visionOS: filas de 4, 5 y 4 (las de 4 quedan corridas medio ícono), con aire entre los íconos;
        // si no entran, más páginas que se pasan deslizando hacia el costado (o con el joystick), con sus puntitos abajo
        final int perPage = 13;
        int pages = Math.max(1, (items.length + perPage - 1) / perPage);
        final int pageW = dp(c, 860);
        Pager pager = new Pager(c, pageW, pages);
        LinearLayout strip = new LinearLayout(c);
        strip.setOrientation(LinearLayout.HORIZONTAL);
        for (int pg = 0; pg < pages; pg++) {
            LinearLayout grid = new LinearLayout(c);
            grid.setOrientation(LinearLayout.VERTICAL);
            grid.setGravity(Gravity.CENTER);
            int at = pg * perPage, end = Math.min(items.length, at + perPage), r = 0;
            while (at < end) {
                int n = Math.min(r % 2 == 0 ? 4 : 5, end - at);
                LinearLayout row = new LinearLayout(c);
                row.setOrientation(LinearLayout.HORIZONTAL);
                for (int i = 0; i < n; i++) {
                    Item it = items[at + i];
                    LinearLayout cell = new LinearLayout(c);
                    cell.setOrientation(LinearLayout.VERTICAL);
                    cell.setGravity(Gravity.CENTER_HORIZONTAL);
                    TextView l = new TextView(c);
                    AppIcon ic = new AppIcon(c, it, l, showInfo);
                    cell.addView(ic, new LinearLayout.LayoutParams(dp(c, 100), dp(c, 100)));
                    l.setText(it.name);
                    l.setTextColor(Color.WHITE);
                    l.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
                    l.setTypeface(WidgetKit.MEDIUM);
                    l.setShadowLayer(dp(c, 5), 0, dp(c, 1), Color.argb(170, 0, 0, 0));   // (se lee sobre cualquier fondo)
                    l.setGravity(Gravity.CENTER);
                    l.setSingleLine(true);
                    l.setAlpha(it.enabled ? 1f : 0.55f);
                    cell.addView(l, new LinearLayout.LayoutParams(dp(c, 140), -2));
                    LinearLayout.LayoutParams cl = new LinearLayout.LayoutParams(dp(c, 140), -2);
                    if (i > 0) cl.leftMargin = dp(c, 24);
                    row.addView(cell, cl);
                }
                LinearLayout.LayoutParams rl = new LinearLayout.LayoutParams(-2, -2);
                if (r > 0) rl.topMargin = dp(c, 18);
                grid.addView(row, rl);
                at += n; r++;
            }
            strip.addView(grid, new LinearLayout.LayoutParams(pageW, -1));
        }
        pager.addView(strip, new FrameLayout.LayoutParams(-2, -1));
        LinearLayout col = new LinearLayout(c);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setGravity(Gravity.CENTER_HORIZONTAL);
        col.addView(pager, new LinearLayout.LayoutParams(pageW, 0, 1f));
        if (pages > 1) col.addView(pager.dots(), new LinearLayout.LayoutParams(-2, dp(c, 24)));
        FrameLayout.LayoutParams glp = new FrameLayout.LayoutParams(pageW, -1, Gravity.CENTER);
        glp.leftMargin = dp(c, 60);
        root.addView(col, glp);
        root.addView(info, ilp);
        return root;
    }

    /** Las páginas del Inicio: se pasan arrastrando hacia el costado (se acomodan solas en una página) o con el joystick. */
    static final class Pager extends android.widget.HorizontalScrollView {
        private final int pageW, pages;
        private int page = 0;
        private LinearLayout dots;
        Pager(Context c, int pageW, int pages) {
            super(c);
            this.pageW = pageW; this.pages = pages;
            setHorizontalScrollBarEnabled(false);
            setOverScrollMode(OVER_SCROLL_NEVER);
            setFillViewport(true);
        }
        @Override public boolean onTouchEvent(android.view.MotionEvent e) {
            boolean r = super.onTouchEvent(e);
            int a = e.getActionMasked();
            if (a == android.view.MotionEvent.ACTION_UP || a == android.view.MotionEvent.ACTION_CANCEL) post(() -> go(Math.round(getScrollX() / (float) pageW)));
            return r;
        }
        @Override public void fling(int v) { go(page + (v > 0 ? 1 : v < 0 ? -1 : 0)); }   // (un tirón: la página de al lado)
        @Override public boolean onGenericMotionEvent(android.view.MotionEvent e) {
            if (e.getActionMasked() == android.view.MotionEvent.ACTION_SCROLL) {   // (el joystick: página siguiente o anterior)
                float v = e.getAxisValue(android.view.MotionEvent.AXIS_VSCROLL);
                if (v != 0) { go(page + (v < 0 ? 1 : -1)); return true; }
            }
            return super.onGenericMotionEvent(e);
        }
        void go(int p) {
            page = Math.max(0, Math.min(pages - 1, p));
            smoothScrollTo(page * pageW, 0);
            if (dots != null) for (int i = 0; i < dots.getChildCount(); i++) dots.getChildAt(i).setAlpha(i == page ? 1f : 0.35f);
        }
        View dots() {
            Context c = getContext();
            dots = new LinearLayout(c);
            dots.setOrientation(LinearLayout.HORIZONTAL);
            dots.setGravity(Gravity.CENTER);
            for (int i = 0; i < pages; i++) {
                final int k = i;
                View d = new View(c);
                GradientDrawable g = new GradientDrawable();
                g.setShape(GradientDrawable.OVAL);
                g.setColor(Color.WHITE);
                d.setBackground(g);
                d.setAlpha(i == 0 ? 1f : 0.35f);
                d.setOnClickListener(v -> go(k));
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(dp(c, 8), dp(c, 8));
                lp.leftMargin = lp.rightMargin = dp(c, 5);
                dots.addView(d, lp);
            }
            return dots;
        }
    }

    /** Un ícono del Inicio, redondo y con «capas» (fondo, dibujo y brillo) que se mueven distinto al apuntarle. */
    static final class AppIcon extends View {
        private final Item it;
        private final TextView label;
        private final android.graphics.drawable.Drawable glyph;
        private android.graphics.Paint gray;                   // (VRmin OS: un espacio sin bajar, en gris)
        private android.graphics.drawable.Drawable dlIcon;     // (y su ícono de bajar)
        private final android.graphics.Paint fill = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG),
                shine = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG),
                rim = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG),
                shadow = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG);
        private float tx, ty, tl, x, y, lift;   // hacia dónde apuntás (-1 a 1) y cuánto está «levantado» (0 a 1)
        private int shaderW = -1;

        AppIcon(Context c, Item it, TextView label, java.util.function.Consumer<String[]> info) {
            super(c);
            this.it = it; this.label = label;
            glyph = Icons.of(c, it.icon, 40, it.enabled ? Color.WHITE : Color.argb(200, 255, 255, 255));
            rim.setStyle(android.graphics.Paint.Style.STROKE);
            rim.setStrokeWidth(dp(c, 1));
            shadow.setColor(Color.BLACK);
            setClickable(true);
            setOnClickListener(v -> {
                if (it.enabled) { it.action.run(); return; }
                label.setText(I18n.t("Pronto"));   // (todavía no anda: lo dice un momento)
                label.postDelayed(() -> label.setText(it.name), 1500);
            });
            setOnHoverListener((v, e) -> {
                int a = e.getActionMasked();
                if (it.info != null && (a == android.view.MotionEvent.ACTION_HOVER_ENTER || a == android.view.MotionEvent.ACTION_HOVER_EXIT))
                    info.accept(a == android.view.MotionEvent.ACTION_HOVER_EXIT ? null : it.info);
                if (a == android.view.MotionEvent.ACTION_HOVER_EXIT) { tx = 0; ty = 0; tl = 0; }
                else {
                    tx = Math.max(-1f, Math.min(1f, (e.getX() - getWidth() / 2f) / (getWidth() / 2f)));
                    ty = Math.max(-1f, Math.min(1f, (e.getY() - getHeight() / 2f) / (getHeight() / 2f)));
                    tl = 1;
                }
                postInvalidateOnAnimation();
                return false;
            });
        }

        @Override protected void onDraw(android.graphics.Canvas cv) {
            // (se acerca suave a donde apuntás)
            x += (tx - x) * 0.25f; y += (ty - y) * 0.25f; lift += (tl - lift) * 0.22f;
            boolean moving = Math.abs(tx - x) > 0.01f || Math.abs(ty - y) > 0.01f || Math.abs(tl - lift) > 0.01f;
            float w = getWidth(), h = getHeight(), cx = w / 2, cy = h / 2, rr = Math.min(w, h) / 2 - dp(getContext(), 6);
            float s = 1f + 0.09f * lift;
            cv.save();
            cv.scale(s, s, cx, cy);
            // sombra: el ícono «flota» más alto al apuntarle
            shadow.setAlpha(Math.round(40 + 50 * lift));
            shadow.setMaskFilter(new android.graphics.BlurMaskFilter(dp(getContext(), 4 + 6 * lift), android.graphics.BlurMaskFilter.Blur.NORMAL));
            cv.drawCircle(cx, cy + dp(getContext(), 2 + 4 * lift), rr, shadow);
            // fondo: la foto (lugares) o el degradé de la app
            if (shaderW != (int) w) {
                shaderW = (int) w;
                if (it.image != null) {
                    android.graphics.BitmapShader bs = new android.graphics.BitmapShader(it.image, android.graphics.Shader.TileMode.CLAMP, android.graphics.Shader.TileMode.CLAMP);
                    android.graphics.Matrix m = new android.graphics.Matrix();
                    float k = 2 * rr / Math.min(it.image.getWidth(), it.image.getHeight());
                    m.setScale(k, k);
                    m.postTranslate(cx - it.image.getWidth() * k / 2, cy - it.image.getHeight() * k / 2);
                    bs.setLocalMatrix(m);
                    fill.setShader(bs);
                } else {
                    int c0 = it.c0 != 0 ? it.c0 : Color.argb(Math.round(WidgetKit.opacity * 255), 60, 60, 66);
                    int c1 = it.c1 != 0 ? it.c1 : Color.argb(Math.round(WidgetKit.opacity * 255), 30, 30, 34);
                    fill.setShader(new android.graphics.LinearGradient(0, cy - rr, 0, cy + rr, c0, c1, android.graphics.Shader.TileMode.CLAMP));
                }
                if (!it.enabled) {   // apagada: sin color
                    android.graphics.ColorMatrix cm = new android.graphics.ColorMatrix();
                    cm.setSaturation(0.1f);
                    fill.setColorFilter(new android.graphics.ColorMatrixColorFilter(cm));
                    fill.setAlpha(150);
                }
            }
            if (it.image != null && it.dl >= 0) {
                // VRmin OS: sin bajar, en gris; bajándose, el color sube como un líquido
                if (gray == null) {
                    gray = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG);
                    android.graphics.ColorMatrix cm = new android.graphics.ColorMatrix();
                    cm.setSaturation(0f);
                    gray.setColorFilter(new android.graphics.ColorMatrixColorFilter(cm));
                    gray.setAlpha(190);
                }
                gray.setShader(fill.getShader());
                cv.drawCircle(cx, cy, rr, gray);
                if (it.dl <= 100) {
                    cv.save();
                    cv.clipRect(cx - rr, cy + rr - 2 * rr * it.dl / 100f, cx + rr, cy + rr);
                    cv.drawCircle(cx, cy, rr, fill);
                    cv.restore();
                } else {
                    if (dlIcon == null) dlIcon = Icons.of(getContext(), "down", 24, Color.WHITE);
                    float gs = rr * 0.7f;
                    shadow.setAlpha(70);
                    cv.drawCircle(cx, cy, gs * 0.75f, shadow);
                    dlIcon.setBounds(Math.round(cx - gs / 2), Math.round(cy - gs / 2), Math.round(cx + gs / 2), Math.round(cy + gs / 2));
                    dlIcon.draw(cv);
                }
            } else cv.drawCircle(cx, cy, rr, fill);
            // el dibujo: se corre un poco hacia donde apuntás (está «adelante» del fondo)
            if (it.image == null) {
                float gs = rr * 0.9f, off = dp(getContext(), 5) * lift;
                int gx = Math.round(cx + x * off - gs / 2), gy = Math.round(cy + y * off - gs / 2);
                glyph.setBounds(gx, gy, gx + Math.round(gs), gy + Math.round(gs));
                glyph.draw(cv);
            }
            // el brillo: se mueve al revés (como la luz sobre un vidrio curvo)
            float sx = cx - x * rr * 0.5f, sy = cy - rr * 0.35f - y * rr * 0.4f;
            shine.setShader(new android.graphics.RadialGradient(sx, sy, rr * 1.1f,
                    Color.argb(Math.round(55 + 70 * lift), 255, 255, 255), Color.TRANSPARENT, android.graphics.Shader.TileMode.CLAMP));
            cv.drawCircle(cx, cy, rr, shine);
            rim.setColor(it.hot ? WidgetKit.ACCENT : Color.argb(Math.round(50 + 60 * lift), 255, 255, 255));
            rim.setStrokeWidth(dp(getContext(), it.hot ? 3 : 1));
            cv.drawCircle(cx, cy, rr - rim.getStrokeWidth() / 2, rim);
            cv.restore();
            if (moving) postInvalidateOnAnimation();
        }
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

    /** La píldora de abajo: agarrarla y moverla mueve todas las ventanas juntas (la parte nativa la mueve) */
    static View movePill(Context c) {
        FrameLayout f = new FrameLayout(c);
        FrameLayout pill = new FrameLayout(c);
        GradientDrawable g = Theme.glass(new GradientDrawable(), 255);
        g.setCornerRadius(dp(c, 18));
        g.setStroke(dp(c, 1), Color.argb(70, 255, 255, 255));
        pill.setBackground(g);
        View grip = new View(c);   // (una rayita, como la barrita de una ventana)
        GradientDrawable gg = new GradientDrawable();
        gg.setColor(Color.argb(210, 255, 255, 255));
        gg.setCornerRadius(dp(c, 3));
        grip.setBackground(gg);
        pill.addView(grip, new FrameLayout.LayoutParams(dp(c, 56), dp(c, 6), Gravity.CENTER));
        f.addView(pill, new FrameLayout.LayoutParams(dp(c, 120), dp(c, 36), Gravity.CENTER));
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
        BrowserApp.Media np; Runnable npToggle, npNext, npPrev, npDetach;   // (lo que suena; null = nada)
        String game; android.graphics.Bitmap gameArt; Runnable gameBack, gameQuit;   // (el juego abierto; null = ninguno)
        String envName; android.graphics.Bitmap envImage; boolean envIsRoom; int blend; java.util.function.IntConsumer setBlend; Runnable nextEnv;
        int dim = 100; java.util.function.IntConsumer setDim;   // el brillo del lugar y del cuarto (para ver una película)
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
        if (d.game != null) {   // el juego abierto: volver o cerrarlo (como una app abierta)
            t.addView(new View(c), new LinearLayout.LayoutParams(1, 0, 1f));
            t.addView(gameCard(c, d), new LinearLayout.LayoutParams(-1, -2));
        } else if (d.np != null) {   // «Ahora suena», abajo de la hora (se puede sacar a una ventanita aparte)
            t.addView(new View(c), new LinearLayout.LayoutParams(1, 0, 1f));
            t.addView(nowPlaying(c, d.np, d.npPrev, d.npToggle, d.npNext, d.npDetach), new LinearLayout.LayoutParams(-1, -2));
        }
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
        if (d.rows.length > 0) m.addView(list, ll);
        else m.addView(new View(c), ll);   // (sin lista: el volumen queda abajo, como siempre)
        m.addView(pill(c, "speaker", d.volume, d.volumeMax, d.setVolume), new LinearLayout.LayoutParams(-1, dp(c, 36)));
        LinearLayout.LayoutParams ml = new LinearLayout.LayoutParams(dp(c, CC_CARD_W), dp(c, CC_CARD_H));
        ml.leftMargin = dp(c, CC_GAP);
        cards.addView(m, ml);
        // 3 · el ambiente: su nombre, un botón para cambiarlo y la perilla
        LinearLayout e = card(c);
        if (d.envImage != null) {   // la foto del lugar de fondo, como en visionOS
            android.graphics.drawable.BitmapDrawable bd = new android.graphics.drawable.BitmapDrawable(c.getResources(), d.envImage);
            e.setBackground(bd);
            e.setClipToOutline(true);
            e.setOutlineProvider(new android.view.ViewOutlineProvider() {
                @Override public void getOutline(View v, android.graphics.Outline o) { o.setRoundRect(0, 0, v.getWidth(), v.getHeight(), dp(c, 28)); }
            });
        } else {
            GradientDrawable eg = WidgetKit.panel(c);
            eg.setCornerRadius(dp(c, 28));
            e.setBackground(eg);
        }
        LinearLayout top = new LinearLayout(c);
        top.setOrientation(LinearLayout.HORIZONTAL);
        top.setGravity(Gravity.CENTER_VERTICAL);
        top.addView(new View(c), new LinearLayout.LayoutParams(0, 1, 1f));
        View sw = round(c, "mountain", 34, Color.argb(56, 255, 255, 255), Color.WHITE, false, v -> d.nextEnv.run());
        sw.setContentDescription(I18n.t("Cambiar de espacio"));
        top.addView(sw, new LinearLayout.LayoutParams(dp(c, 34), dp(c, 34)));
        e.addView(top);
        TextView en = text(c, d.envName, 24, true, false);
        LinearLayout.LayoutParams enl = new LinearLayout.LayoutParams(-2, -2);
        enl.topMargin = dp(c, 14);
        e.addView(en, enl);
        e.addView(new View(c), new LinearLayout.LayoutParams(1, 0, 1f));
        if (d.envIsRoom) {
            TextView h = text(c, I18n.t("Tocá la montaña para elegir un espacio."), 13, false, true);
            LinearLayout.LayoutParams hl = new LinearLayout.LayoutParams(-2, -2);
            hl.bottomMargin = dp(c, 8);
            e.addView(h, hl);
        } else {
            TextView h = text(c, I18n.t("Grip izquierdo + joystick: perilla"), 12, false, true);
            LinearLayout.LayoutParams hl = new LinearLayout.LayoutParams(-2, -2);
            hl.bottomMargin = dp(c, 8);
            e.addView(h, hl);
            e.addView(pill(c, "mountain", d.blend, 100, d.setBlend), new LinearLayout.LayoutParams(-1, dp(c, 36)));
        }
        // el brillo del lugar y de tu cuarto, para ver una película (tus manos y las ventanas no cambian; 5 % como mínimo)
        if (d.setDim != null) {
            LinearLayout.LayoutParams dl = new LinearLayout.LayoutParams(-1, dp(c, 36));
            dl.topMargin = dp(c, 8);
            e.addView(pill(c, "sun", Math.max(0, d.dim - 5), 95, v -> d.setDim.accept(v + 5)), dl);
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

    /**
     * La pantalla virtual de la Mac, como en el centro de control de visionOS: una tarjeta encima del centro de
     * control, con «atrás» para volver a él (body: OsScreens.macBody)
     */
    static View macPanel(Context c, View body, Runnable back, Runnable close) {
        LinearLayout outer = new LinearLayout(c);
        outer.setOrientation(LinearLayout.VERTICAL);
        outer.setGravity(Gravity.CENTER_HORIZONTAL);
        LinearLayout card = card(c);
        LinearLayout head = new LinearLayout(c);
        head.setOrientation(LinearLayout.HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        head.addView(round(c, "back", 32, Color.argb(36, 255, 255, 255), Color.WHITE, false, v -> back.run()), new LinearLayout.LayoutParams(dp(c, 32), dp(c, 32)));
        TextView t = text(c, I18n.t("Pantalla virtual de la Mac"), 16, true, false);
        t.setPadding(dp(c, 10), 0, 0, 0);
        head.addView(t, new LinearLayout.LayoutParams(0, -2, 1f));
        card.addView(head, new LinearLayout.LayoutParams(-1, -2));
        android.widget.ScrollView sv = new android.widget.ScrollView(c);
        sv.setVerticalScrollBarEnabled(false);
        sv.addView(body);
        LinearLayout.LayoutParams sl = new LinearLayout.LayoutParams(-1, 0, 1f);
        sl.topMargin = dp(c, 12);
        card.addView(sv, sl);
        outer.addView(card, new LinearLayout.LayoutParams(dp(c, 460), dp(c, CC_CARD_H)));
        // (la X más grande y más marcada que la del centro de control: debajo de la pantalla virtual costaba verla)
        View x = round(c, "close", 48, Color.argb(120, 30, 30, 34), Color.WHITE, false, v -> close.run());
        LinearLayout.LayoutParams xl = new LinearLayout.LayoutParams(dp(c, 48), dp(c, 48));
        xl.topMargin = dp(c, 12);
        outer.addView(x, xl);
        return outer;
    }

    /** Una notificación, como en visionOS: una píldora de vidrio con el ícono, el título y el texto */
    static View notification(Context c, String title, String body, View.OnClickListener tap) {
        LinearLayout l = new LinearLayout(c);
        l.setOrientation(LinearLayout.HORIZONTAL);
        l.setGravity(Gravity.CENTER_VERTICAL);
        GradientDrawable g = WidgetKit.panel(c);
        g.setCornerRadius(dp(c, 30));
        l.setBackground(g);
        l.setPadding(dp(c, 14), dp(c, 10), dp(c, 20), dp(c, 10));
        View ic = round(c, "laptop", 40, Color.argb(60, 255, 255, 255), Color.WHITE, false, null);
        l.addView(ic, new LinearLayout.LayoutParams(dp(c, 40), dp(c, 40)));
        LinearLayout col = new LinearLayout(c);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(dp(c, 12), 0, 0, 0);
        TextView t = text(c, title, 14, true, false);
        t.setSingleLine(true); t.setEllipsize(android.text.TextUtils.TruncateAt.END);
        col.addView(t);
        if (!body.isEmpty()) {
            TextView b = text(c, body, 13, false, true);
            b.setMaxLines(2); b.setEllipsize(android.text.TextUtils.TruncateAt.END);
            col.addView(b);
        }
        l.addView(col, new LinearLayout.LayoutParams(0, -2, 1f));
        l.setOnClickListener(tap);
        FrameLayout f = new FrameLayout(c);
        f.addView(l, new FrameLayout.LayoutParams(-1, -2, Gravity.CENTER));
        return f;
    }

    /** El juego abierto: su arte, su nombre, y Volver · Cerrar */
    private static View gameCard(Context c, Control d) {
        LinearLayout l = new LinearLayout(c);
        l.setOrientation(LinearLayout.VERTICAL);
        l.setGravity(Gravity.CENTER_HORIZONTAL);
        View art = new View(c);
        if (d.gameArt != null) {
            art.setBackground(new android.graphics.drawable.BitmapDrawable(c.getResources(), d.gameArt));
            art.setClipToOutline(true);
            art.setOutlineProvider(new android.view.ViewOutlineProvider() {
                @Override public void getOutline(View v, android.graphics.Outline o) { o.setOval(0, 0, v.getWidth(), v.getHeight()); }
            });
        } else art.setBackground(Icons.of(c, "gamepad", 40, Color.argb(200, 255, 255, 255)));
        l.addView(art, new LinearLayout.LayoutParams(dp(c, 56), dp(c, 56)));
        TextView n = text(c, d.game, 14, true, false);
        n.setSingleLine(true); n.setEllipsize(android.text.TextUtils.TruncateAt.END); n.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams nl = new LinearLayout.LayoutParams(-1, -2);
        nl.topMargin = dp(c, 8);
        l.addView(n, nl);
        LinearLayout bt = new LinearLayout(c);
        bt.setOrientation(LinearLayout.HORIZONTAL);
        bt.setGravity(Gravity.CENTER);
        String[] names = {I18n.t("Volver"), I18n.t("Cerrar")};
        Runnable[] acts = {d.gameBack, d.gameQuit};
        for (int i = 0; i < 2; i++) {
            final Runnable r = acts[i];
            TextView b = text(c, names[i], 13, true, false);
            b.setGravity(Gravity.CENTER);
            b.setTextColor(i == 0 ? WidgetKit.ON_ACCENT : Color.WHITE);
            GradientDrawable g = new GradientDrawable();
            g.setColor(i == 0 ? WidgetKit.ACCENT : Color.argb(46, 255, 255, 255));
            g.setCornerRadius(dp(c, 16));
            b.setBackground(g);
            b.setOnClickListener(v -> { if (r != null) r.run(); });
            LinearLayout.LayoutParams bl = new LinearLayout.LayoutParams(0, dp(c, 32), 1f);
            if (i > 0) bl.leftMargin = dp(c, 8);
            bt.addView(b, bl);
        }
        LinearLayout.LayoutParams btl = new LinearLayout.LayoutParams(-1, -2);
        btl.topMargin = dp(c, 10);
        l.addView(bt, btl);
        return l;
    }

    /** «Ahora suena»: la tapa, el título, quién, y anterior · reproducir/pausar · siguiente. detach: el botón para sacarlo aparte (o null) */
    static View nowPlaying(Context c, BrowserApp.Media m, Runnable prev, Runnable toggle, Runnable next, Runnable detach) {
        LinearLayout np = new LinearLayout(c);
        np.setOrientation(LinearLayout.VERTICAL);
        np.setGravity(Gravity.CENTER_HORIZONTAL);
        FrameLayout top = new FrameLayout(c);
        View art = new View(c);
        if (m.image != null) {
            art.setBackground(new android.graphics.drawable.BitmapDrawable(c.getResources(), m.image));
            art.setClipToOutline(true);
            art.setOutlineProvider(new android.view.ViewOutlineProvider() {
                @Override public void getOutline(View v, android.graphics.Outline o) { o.setRoundRect(0, 0, v.getWidth(), v.getHeight(), dp(c, 10)); }
            });
        } else {
            GradientDrawable ab = new GradientDrawable();
            ab.setColor(Color.argb(40, 255, 255, 255));
            ab.setCornerRadius(dp(c, 10));
            art.setBackground(ab);
            art.setForeground(Icons.of(c, "music", 26, Color.argb(160, 255, 255, 255)));
            art.setForegroundGravity(Gravity.CENTER);
        }
        top.addView(art, new FrameLayout.LayoutParams(dp(c, 64), dp(c, 64), Gravity.CENTER));
        if (detach != null) {
            View dt = round(c, "window", 28, Color.argb(36, 255, 255, 255), Color.WHITE, false, v -> detach.run());
            dt.setContentDescription(I18n.t("Abrir aparte"));
            top.addView(dt, new FrameLayout.LayoutParams(dp(c, 28), dp(c, 28), Gravity.END | Gravity.TOP));
        }
        np.addView(top, new LinearLayout.LayoutParams(-1, dp(c, 64)));
        TextView tt = text(c, m.title, 14, true, false);
        tt.setSingleLine(true); tt.setEllipsize(android.text.TextUtils.TruncateAt.END); tt.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams tl = new LinearLayout.LayoutParams(-1, -2);
        tl.topMargin = dp(c, 8);
        np.addView(tt, tl);
        if (!m.artist.isEmpty()) {
            TextView ta = text(c, m.artist, 12, false, true);
            ta.setSingleLine(true); ta.setEllipsize(android.text.TextUtils.TruncateAt.END); ta.setGravity(Gravity.CENTER);
            np.addView(ta, new LinearLayout.LayoutParams(-1, -2));
        }
        LinearLayout bt = new LinearLayout(c);
        bt.setOrientation(LinearLayout.HORIZONTAL);
        bt.setGravity(Gravity.CENTER);
        String[] ic = {"prev", m.playing ? "playing" : "play", "next"};
        Runnable[] ac = {prev, toggle, next};
        for (int i = 0; i < 3; i++) {
            final Runnable r = ac[i];
            View b = round(c, ic[i], 36, Color.TRANSPARENT, Color.WHITE, false, v -> r.run());
            LinearLayout.LayoutParams bl = new LinearLayout.LayoutParams(dp(c, 36), dp(c, 36));
            if (i > 0) bl.leftMargin = dp(c, 8);
            bt.addView(b, bl);
        }
        LinearLayout.LayoutParams btl = new LinearLayout.LayoutParams(-1, -2);
        btl.topMargin = dp(c, 6);
        np.addView(bt, btl);
        return np;
    }

    /** El reproductor aparte: una ventanita de vidrio con «Ahora suena» (cuando no suena nada, lo dice) */
    static View player(Context c, BrowserApp.Media m, Runnable prev, Runnable toggle, Runnable next) {
        LinearLayout l = card(c);
        l.setGravity(Gravity.CENTER);
        if (m != null) l.addView(nowPlaying(c, m, prev, toggle, next, null), new LinearLayout.LayoutParams(-1, -2));
        else {
            TextView n = text(c, I18n.t("No se está reproduciendo nada"), 14, false, true);
            n.setGravity(Gravity.CENTER);
            l.addView(n);
        }
        return l;
    }

    static int controlW() { return 3 * CC_CARD_W + 2 * CC_GAP; }
    static int controlH() { return CC_CARD_H + 12 + 50; }   // (con lugar para la X de la pantalla virtual, que es más grande)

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
        if (fill == panelColor()) Theme.glass(g, 255);   // (con el vidrio de las ventanas: el modo y la transparencia lo tiñen en vivo)
        if (border) g.setStroke(dp(c, 1), WidgetKit.border());
        GradientDrawable mask = new GradientDrawable();
        mask.setShape(GradientDrawable.OVAL);
        mask.setColor(Color.WHITE);
        android.graphics.drawable.StateListDrawable s = new android.graphics.drawable.StateListDrawable();
        GradientDrawable lit = (GradientDrawable) g.getConstantState().newDrawable().mutate();
        if (fill == panelColor()) Theme.glass(lit, 255);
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
