package org.questvrbridge.client;

import android.content.Context;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/**
 * VRmin OS: la app Consejos, como la de visionOS: a la izquierda los temas; a la derecha, tarjetas cortas de cómo se
 * hace cada cosa. Sin animaciones (una que se mueve redibuja la ventana todo el tiempo y gasta batería).
 */
final class TipsApp {
    /** Un tema: ícono, nombre y sus consejos ({ícono, título, texto}). */
    private static final Object[][] TOPICS = {
            {"bulb", "Lo básico", new String[][]{
                    {"pinch", "Abrí el Inicio", "Juntá el pulgar con el meñique de la mano izquierda. Con los controles: tocá el botón de menú izquierdo."},
                    {"sliders", "El centro de control", "Mirá hacia arriba: aparece una flechita. Tocala para la batería, el espacio, la perilla y más."},
                    {"move", "Todo delante tuyo", "Mirá hacia abajo: la píldora que aparece mueve todas las ventanas juntas. O mantené el botón de menú."},
                    {"joystick", "La perilla", "Con los controles, mantené el gatillo de agarrar izquierdo y mové el joystick: pasás de tu cuarto al espacio."},
            }},
            {"window", "Ventanas", new String[][]{
                    {"move", "Mover", "Agarrá la píldora para mover la ventana. Llevala al borde de otra y se pegan."},
                    {"close", "Cerrar", "El puntito al lado de la píldora cierra la ventana."},
                    {"cube", "3D, curva y forma", "El otro puntito abre los efectos de la pantalla: 3D, curva y forma (normal, ancha, ultra ancha)."},
                    {"size", "Tamaño", "Agarrá una esquina para agrandar o achicar la ventana."},
                    {"panel", "Pegar ventanas", "Acercá el borde de una ventana a otra: aparecen unos puntitos y el control vibra. Al soltarla, quedan pegadas."},
                    {"curve", "Un grupo como una sola pantalla", "La píldora larga debajo de un grupo lo mueve entero, y su puntito lo curva a tu alrededor. La píldora de una ventana la saca del grupo."},
            }},
            {"mountain", "Espacios", new String[][]{
                    {"mountain", "Elegir un espacio", "En el Inicio, tocá Espacios. Señalá uno para ver dónde es y quién sacó la foto."},
                    {"eye", "Tu cuarto", "La perilla mezcla el espacio con tu cuarto real: de a poco o del todo."},
                    {"photo", "Fotos espaciales", "En Fotos, abrí una foto y tocá Espacial (con la Mac conectada): la foto toma profundidad, como una ventana a ese lugar."},
            }},
            {"gamepad", "Juegos", new String[][]{
                    {"gamepad", "Jugar", "En el Inicio, tocá Juegos y elegí uno. Corre en tu Mac y lo jugás en el visor."},
                    {"menu", "El menú del juego", "Mientras jugás, mantené el botón de menú del control izquierdo: seguir, recentrar, grabar o salir, y los ajustes de la imagen."},
                    {"recenter", "Recentrar", "Si quedaste mirando para otro lado, tocá Recentrar en el menú del juego: volvés al medio, mirando hacia adelante."},
                    {"record", "Grabar", "Grabar, en el menú del juego, guarda un video en la Mac (en Películas › VRmin)."},
                    {"eye", "Modo Centinela", "Jugá sin el visor puesto: apoyalo mirándote y el juego se ve en la Mac. Está en el menú del juego, en la pestaña Juego."},
            }},
            {"laptop", "Tu Mac", new String[][]{
                    {"laptop", "Tus pantallas", "En el Inicio, tocá Mac: abrís la pantalla de tu Mac y el monitor virtual."},
                    {"laser", "Tu mouse", "Llevá el mouse más allá del borde de la pantalla: sigue en el espacio y llega a las otras ventanas. Agarrando la píldora con el mouse, la ruedita la acerca o la aleja."},
                    {"panel", "Tus notas", "Notas comparte tus notas con la app Notas de la Mac: lo que escribís en un lado aparece en el otro."},
            }},
    };

    private final Context c;
    private final LinearLayout root, list;
    private final FrameLayout right;
    private int topic = 0;

    TipsApp(Context c) {
        this.c = c;
        root = new LinearLayout(c);
        root.setOrientation(LinearLayout.HORIZONTAL);
        GradientDrawable g = WidgetKit.panel(c);
        g.setCornerRadius(dp(36));
        root.setBackground(g);
        root.setClipToOutline(true);
        LinearLayout side = new LinearLayout(c);
        side.setOrientation(LinearLayout.VERTICAL);
        side.setPadding(dp(18), dp(22), dp(14), dp(18));
        GradientDrawable sg = new GradientDrawable();
        sg.setColor(Color.argb(30, 0, 0, 0));
        side.setBackground(sg);
        TextView title = OsScreens.text(c, I18n.t("Consejos"), 26, true);
        title.setPadding(dp(6), 0, 0, dp(12));
        side.addView(title);
        list = new LinearLayout(c);
        list.setOrientation(LinearLayout.VERTICAL);
        side.addView(list);
        root.addView(side, new LinearLayout.LayoutParams(dp(230), -1));
        right = new FrameLayout(c);
        root.addView(right, new LinearLayout.LayoutParams(0, -1, 1f));
        draw();
    }

    View view() { return root; }

    private void draw() {
        list.removeAllViews();
        for (int i = 0; i < TOPICS.length; i++) {
            final int k = i;
            list.addView(sideRow((String) TOPICS[i][0], I18n.t((String) TOPICS[i][1]), i == topic, v -> { topic = k; draw(); }));
        }
        right.removeAllViews();
        LinearLayout col = new LinearLayout(c);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(dp(26), dp(26), dp(26), dp(26));
        col.addView(OsScreens.text(c, I18n.t((String) TOPICS[topic][1]), 24, true));
        // las tarjetas, de a dos por fila
        String[][] tips = (String[][]) TOPICS[topic][2];
        LinearLayout row = null;
        for (int i = 0; i < tips.length; i++) {
            if (i % 2 == 0) {
                row = new LinearLayout(c);
                row.setOrientation(LinearLayout.HORIZONTAL);
                LinearLayout.LayoutParams rl = new LinearLayout.LayoutParams(-1, -2);
                rl.topMargin = dp(14);
                col.addView(row, rl);
            }
            LinearLayout.LayoutParams cl = new LinearLayout.LayoutParams(0, -1, 1f);
            if (i % 2 == 1) cl.leftMargin = dp(14);
            row.addView(card(tips[i]), cl);
        }
        if (tips.length % 2 == 1) row.addView(new View(c), withLeft(new LinearLayout.LayoutParams(0, 1, 1f)));
        ScrollView sv = new ScrollView(c);
        sv.setVerticalScrollBarEnabled(false);
        sv.addView(col);
        right.addView(sv, new FrameLayout.LayoutParams(-1, -1));
    }

    private LinearLayout.LayoutParams withLeft(LinearLayout.LayoutParams lp) { lp.leftMargin = dp(14); return lp; }

    /** Una tarjeta: el ícono en su cuadradito, el título y cómo se hace. */
    private View card(String[] t) {
        LinearLayout k = new LinearLayout(c);
        k.setOrientation(LinearLayout.VERTICAL);
        k.setPadding(dp(18), dp(16), dp(18), dp(18));
        GradientDrawable b = new GradientDrawable();
        b.setCornerRadius(dp(22));
        b.setColor(Color.argb(26, 255, 255, 255));
        k.setBackground(b);
        View ic = new View(c);
        GradientDrawable ib = new GradientDrawable();
        ib.setCornerRadius(dp(12));
        ib.setColor(Color.argb(40, Color.red(WidgetKit.ACCENT), Color.green(WidgetKit.ACCENT), Color.blue(WidgetKit.ACCENT)));
        ic.setBackground(ib);
        ic.setForeground(Icons.of(c, t[0], 22, WidgetKit.ACCENT));
        ic.setForegroundGravity(Gravity.CENTER);
        k.addView(ic, new LinearLayout.LayoutParams(dp(42), dp(42)));
        TextView tt = OsScreens.text(c, I18n.t(t[1]), 17, true);
        tt.setPadding(0, dp(12), 0, 0);
        k.addView(tt);
        TextView tx = OsScreens.text(c, I18n.t(t[2]), 14, false);
        tx.setTextColor(WidgetKit.sub());
        tx.setPadding(0, dp(4), 0, 0);
        k.addView(tx);
        return k;
    }

    private View sideRow(String icon, String name, boolean on, View.OnClickListener click) {
        LinearLayout r = new LinearLayout(c);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(dp(10), dp(9), dp(10), dp(9));
        GradientDrawable b = new GradientDrawable();
        b.setCornerRadius(dp(16));
        b.setColor(on ? Color.argb(46, 255, 255, 255) : Color.TRANSPARENT);
        r.setBackground(WidgetKit.hover(c, b, 16));
        View ic = new View(c);
        ic.setBackground(Icons.of(c, icon, 20, on ? WidgetKit.ACCENT : WidgetKit.text()));
        r.addView(ic, new LinearLayout.LayoutParams(dp(20), dp(20)));
        TextView t = OsScreens.text(c, name, 15, true);
        t.setPadding(dp(12), 0, 0, 0);
        r.addView(t, new LinearLayout.LayoutParams(0, -2, 1f));
        r.setClickable(true);
        r.setOnClickListener(click);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.topMargin = dp(2);
        r.setLayoutParams(lp);
        return r;
    }

    private int dp(float v) { return WidgetKit.dp(c, v); }
}
