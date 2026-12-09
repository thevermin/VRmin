package org.questvrbridge.client;

import android.content.Context;
import android.content.SharedPreferences;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.Locale;

import static org.questvrbridge.client.Ui.dp;

/**
 * Ajustes de los juegos en realidad mixta (Pico 4). Se muestran en Ajustes y en el menú flotante del juego,
 * solo cuando el visor mezcla él solo con el cuarto real (Pico).
 */
final class MrUi {
    private MrUi() { }

    private static final int[] PRESETS = {0x00FF00, 0x0000FF, 0xFF00FF, 0xFF0000, 0x000000, 0xFFFFFF};
    private static final String[] PRESET_NAMES = {"Verde", "Azul", "Magenta", "Rojo", "Negro", "Blanco"};

    static void add(Context c, LinearLayout into, SharedPreferences pr, Runnable redraw) { add(c, into, pr, redraw, true); }

    /** withOpacity: el menú del juego no la muestra (cuánto se ve tu cuarto no se cambia jugando). */
    static void add(Context c, LinearLayout into, SharedPreferences pr, Runnable redraw, boolean withOpacity) {
        into.addView(Ui.section(c, I18n.t("Realidad mixta (Pico 4)")));

        final TextView[] hexLabel = {null};
        final View[] swatch = {null};
        final TextView[] presetBtns = new TextView[PRESETS.length];
        final int[] shift = {16, 8, 0};

        Runnable refresh = () -> {
            int rgb = pr.getInt("mrColor", 0x00FF00) & 0xFFFFFF;
            String hex = String.format(Locale.US, "#%06X", rgb);
            if (hexLabel[0] != null) hexLabel[0].setText(hex);
            if (swatch[0] != null) {
                GradientDrawable g = (GradientDrawable) swatch[0].getBackground();
                g.setColor(0xFF000000 | rgb);
            }
            for (int i = 0; i < PRESETS.length; i++) if (presetBtns[i] != null)
                presetBtns[i].setBackground(Ui.hoverable(c, PRESETS[i] == rgb ? Ui.ACCENT_SEL : Ui.FILL, 999, false));
            VrActivity.applyMr(pr);
        };

        String hex = String.format(Locale.US, "#%06X", pr.getInt("mrColor", 0x00FF00) & 0xFFFFFF);
        toggle(c, into, pr, I18n.t("Jugar en tu cuarto (MR · Pico 4)"),
                I18n.t("En el juego poné de fondo el color %s: ese color se vuelve transparente y se ve tu cuarto real.").replace("%s", hex),
                "mrOn", false, redraw);

        // Apagado: solo el interruptor, sin el resto de los ajustes
        if (!pr.getBoolean("mrOn", false)) return;

        // Color exacto: tres barras R/G/B de 0 a 255
        LinearLayout head = new LinearLayout(c);
        head.setOrientation(LinearLayout.HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        head.setPadding(dp(c, 18), dp(c, 10), dp(c, 14), dp(c, 4));
        head.addView(Ui.label(c, I18n.t("Color exacto (RGB)"), 16, Ui.TEXT, true),
                new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        hexLabel[0] = Ui.label(c, hex, 16, Ui.ACCENT_TEXT, true);
        head.addView(hexLabel[0]);
        into.addView(head);

        for (int ch = 0; ch < 3; ch++) {
            final int sh = shift[ch];
            String label = I18n.t(ch == 0 ? "R" : ch == 1 ? "G" : "B");
            int tint = Color.rgb(ch == 0 ? 230 : 60, ch == 1 ? 230 : 60, ch == 2 ? 230 : 60);
            LinearLayout row = new LinearLayout(c);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding(dp(c, 18), dp(c, 2), dp(c, 14), dp(c, 2));
            row.addView(Ui.label(c, label, 16, Ui.TEXT, true),
                    new LinearLayout.LayoutParams(dp(c, 30), ViewGroup.LayoutParams.WRAP_CONTENT));
            android.widget.SeekBar sb = new android.widget.SeekBar(c);
            sb.setMax(255);
            sb.setProgress((pr.getInt("mrColor", 0x00FF00) >> sh) & 255);
            sb.setProgressTintList(ColorStateList.valueOf(tint));
            sb.setProgressBackgroundTintList(ColorStateList.valueOf(Color.argb(70, 255, 255, 255)));
            sb.setThumbTintList(ColorStateList.valueOf(Ui.TEXT));
            TextView val = Ui.label(c, String.valueOf(sb.getProgress()), 15, Ui.TEXT, true);
            val.setGravity(Gravity.END);
            sb.setOnSeekBarChangeListener(new android.widget.SeekBar.OnSeekBarChangeListener() {
                @Override public void onProgressChanged(android.widget.SeekBar b, int p, boolean user) {
                    if (!user) return;
                    int rgb = pr.getInt("mrColor", 0x00FF00) & 0xFFFFFF;
                    rgb = (rgb & ~(255 << sh)) | (p << sh);
                    pr.edit().putInt("mrColor", rgb).apply();
                    val.setText(String.valueOf(p));
                    refresh.run();
                }
                @Override public void onStartTrackingTouch(android.widget.SeekBar b) { }
                @Override public void onStopTrackingTouch(android.widget.SeekBar b) { }
            });
            row.addView(sb, new LinearLayout.LayoutParams(0, dp(c, 44), 1f));
            row.addView(val, new LinearLayout.LayoutParams(dp(c, 44), ViewGroup.LayoutParams.WRAP_CONTENT));
            into.addView(row);
        }

        swatch[0] = new View(c);
        GradientDrawable sg = new GradientDrawable();
        sg.setColor(0xFF000000 | (pr.getInt("mrColor", 0x00FF00) & 0xFFFFFF));
        sg.setCornerRadius(dp(c, 14));
        swatch[0].setBackground(sg);
        LinearLayout.LayoutParams slp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(c, 36));
        slp.setMargins(dp(c, 18), dp(c, 6), dp(c, 14), dp(c, 8));
        into.addView(swatch[0], slp);

        // Presets rápidos
        LinearLayout presets = new LinearLayout(c);
        presets.setOrientation(LinearLayout.HORIZONTAL);
        presets.setPadding(dp(c, 14), dp(c, 4), dp(c, 14), dp(c, 8));
        int cur = pr.getInt("mrColor", 0x00FF00) & 0xFFFFFF;
        for (int i = 0; i < PRESETS.length; i++) {
            final int rgb = PRESETS[i];
            TextView b = Ui.pill(c, I18n.t(PRESET_NAMES[i]));
            b.setTextSize(13);
            b.setGravity(Gravity.CENTER);
            b.setOnClickListener(v -> { pr.edit().putInt("mrColor", rgb).apply(); refresh.run(); redraw.run(); });
            presetBtns[i] = b;
            presets.addView(b, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        }
        into.addView(presets);
        refresh.run();

        stepper(c, into, pr, I18n.t("Parecido (umbral)"),
                I18n.t("Cuánto se parece al color elegido para sacarlo. Si queda fondo, subilo."), "mrSim", 10);
        stepper(c, into, pr, I18n.t("Suavidad del borde"),
                I18n.t("Ancho del borde entre el fondo y los objetos."), "mrSoft", 7);
        stepper(c, into, pr, I18n.t("Quitar el halo de color"),
                I18n.t("Si los objetos tienen un borde verde, subilo hasta que desaparezca."), "mrSpill", 80);
        if (withOpacity) stepper(c, into, pr, I18n.t("Opacidad"),
                I18n.t("100%: el fondo desaparece del todo. Menos: se mezcla con tu cuarto."), "mrOpa", 100);
    }

    private static void toggle(Context c, LinearLayout into, SharedPreferences pr, String title, String hint,
                               String key, boolean def, Runnable redraw) {
        LinearLayout r = new LinearLayout(c);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(dp(c, 20), dp(c, 14), dp(c, 16), dp(c, 14));
        r.setBackground(Ui.hoverable(c, Ui.FILL, 22, false));
        r.setClickable(true);
        LinearLayout txt = new LinearLayout(c);
        txt.setOrientation(LinearLayout.VERTICAL);
        txt.addView(Ui.label(c, title, 17, Ui.TEXT, true));
        if (hint != null) txt.addView(Ui.label(c, hint, 13, Ui.TEXT2, false));
        r.addView(txt, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        boolean on = pr.getBoolean(key, def);
        FrameLayout sw = new FrameLayout(c);
        GradientDrawable track = new GradientDrawable();
        track.setColor(on ? Ui.ACCENT : Color.argb(70, 255, 255, 255));
        track.setCornerRadius(Ui.rad(c, 999));
        sw.setBackground(track);
        View thumb = new View(c);
        GradientDrawable th = new GradientDrawable();
        th.setCornerRadius(dp(c, 5));
        th.setColor(Color.WHITE);
        thumb.setBackground(th);
        FrameLayout.LayoutParams tlp = new FrameLayout.LayoutParams(dp(c, 26), dp(c, 26),
                Gravity.CENTER_VERTICAL | (on ? Gravity.END : Gravity.START));
        tlp.setMargins(dp(c, 3), 0, dp(c, 3), 0);
        sw.addView(thumb, tlp);
        r.addView(sw, new LinearLayout.LayoutParams(dp(c, 56), dp(c, 32)));
        r.setOnClickListener(v -> {
            pr.edit().putBoolean(key, !pr.getBoolean(key, def)).apply();
            VrActivity.applyMr(pr);
            redraw.run();
        });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(c, 8);
        into.addView(r, lp);
    }

    /// Ajuste de 0 a 100 con −10/−1/+1/+10 (se aplica al instante)
    private static void stepper(Context c, LinearLayout into, SharedPreferences pr, String title, String hint,
                                String key, int def) {
        LinearLayout box = new LinearLayout(c);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(c, 18), dp(c, 12), dp(c, 14), dp(c, 12));
        box.setBackground(Ui.hoverable(c, Ui.FILL, 22, false));
        box.addView(Ui.label(c, title, 16, Ui.TEXT, true));
        if (hint != null) box.addView(Ui.label(c, hint, 13, Ui.TEXT2, false));
        LinearLayout row = new LinearLayout(c);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, dp(c, 8), 0, 0);
        int cur = pr.getInt(key, def);
        TextView val = Ui.label(c, cur + "%", 20, cur == def ? Ui.TEXT : Ui.ACCENT_TEXT, true);
        val.setGravity(Gravity.CENTER);
        java.util.function.IntConsumer step = d -> {
            int v = Math.max(0, Math.min(100, pr.getInt(key, def) + d));
            pr.edit().putInt(key, v).apply();
            VrActivity.applyMr(pr);
            val.setText(v + "%");
            val.setTextColor(v == def ? Ui.TEXT : Ui.ACCENT_TEXT);
        };
        int[] deltas = {-10, -1, 0, 1, 10};
        for (int d : deltas) {
            if (d == 0) { row.addView(val, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.4f)); continue; }
            final int delta = d;
            TextView b = Ui.pill(c, d > 0 ? "+" + d : "−" + (-d));
            b.setTextSize(15);
            b.setOnClickListener(v -> step.accept(delta));
            row.addView(b, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        }
        box.addView(row);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(c, 8);
        into.addView(box, lp);
    }
}
