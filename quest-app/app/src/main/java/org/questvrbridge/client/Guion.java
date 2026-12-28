package org.questvrbridge.client;

import android.content.Context;
import android.graphics.Color;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;

/**
 * Un guion para grabar videos, que solo ve quien tiene el visor puesto (su capa no sale en la grabación). Muestra un paso por
 * vez; los que piden hacer algo esperan a que pase. Sale de un archivo de texto, con los pasos separados por un renglón vacío:
 *
 *   # Parte 1                       el título de la parte (vale hasta el próximo)
 *   Lo que hay que decir.           uno o más renglones
 *   > Abrí el centro de control     qué hay que hacer
 *   @ Centro de control abierto     sigue solo cuando el registro (OsLog) dice esto; varias opciones se separan con |
 */
final class Guion {
    private static final class Paso { String parte = "", decir = "", hacer = ""; String[] espera = {}; }
    private final List<Paso> pasos = new ArrayList<>();
    private int en;
    private TextView arriba, texto, hacer, sigue;

    Guion(String archivo) {
        String parte = "";
        for (String bloque : archivo.replace("\r", "").split("\n[ \t]*\n+")) {
            Paso p = new Paso();
            for (String l : bloque.split("\n")) {
                l = l.trim();
                if (l.startsWith("#")) parte = l.substring(1).trim();
                else if (l.startsWith(">")) p.hacer = l.substring(1).trim();
                else if (l.startsWith("@")) p.espera = l.substring(1).trim().split("\\s*\\|\\s*");
                else if (!l.isEmpty()) p.decir += (p.decir.isEmpty() ? "" : "\n") + l;
            }
            p.parte = parte;
            if (!p.decir.isEmpty() || !p.hacer.isEmpty()) pasos.add(p);
        }
    }
    boolean vacio() { return pasos.isEmpty(); }

    /** Pasó algo en la app: ¿era lo que esperaba este paso? */
    boolean paso(String registro) {
        if (en < pasos.size()) for (String e : pasos.get(en).espera) if (!e.isEmpty() && registro.contains(e)) return true;
        return false;
    }
    void mover(int d) { en = Math.max(0, Math.min(pasos.size(), en + d)); pintar(); }

    View vista(Context c) {
        LinearLayout b = new LinearLayout(c);
        b.setOrientation(LinearLayout.VERTICAL);
        b.setPadding(Ui.dp(c, 26), Ui.dp(c, 14), Ui.dp(c, 26), Ui.dp(c, 16));
        b.setBackground(Ui.glass(c, 26, 225));
        arriba = Ui.label(c, "", 13, Ui.TEXT2, false);
        texto = Ui.label(c, "", 24, Ui.TEXT, true);
        texto.setLineSpacing(0, 1.12f);
        hacer = Ui.label(c, "", 18, WidgetKit.ACCENT, true);
        sigue = Ui.label(c, "", 13, Ui.TEXT2, false);
        sigue.setSingleLine(true);
        sigue.setEllipsize(android.text.TextUtils.TruncateAt.END);
        for (TextView t : new TextView[]{arriba, texto, hacer, sigue}) {
            LinearLayout.LayoutParams l = new LinearLayout.LayoutParams(-1, -2);
            if (t != arriba) l.topMargin = Ui.dp(c, t == texto ? 4 : 9);
            b.addView(t, l);
        }
        FrameLayout root = new FrameLayout(c);
        root.setBackgroundColor(Color.TRANSPARENT);
        root.addView(b, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP));
        pintar();
        return root;
    }
    private void pintar() {
        if (texto == null) return;
        boolean fin = en >= pasos.size();
        Paso p = fin ? new Paso() : pasos.get(en);
        arriba.setText(fin ? "" : (p.parte.isEmpty() ? "" : p.parte + "  ·  ") + (en + 1) + " / " + pasos.size());
        texto.setText(fin ? I18n.t("Fin del guion") : p.decir);
        texto.setTextSize(p.decir.length() > 260 ? 19 : p.decir.length() > 170 ? 21 : 24);
        texto.setVisibility(texto.length() == 0 ? View.GONE : View.VISIBLE);
        hacer.setText(p.espera.length > 0 ? "▸ " + p.hacer : p.hacer);
        hacer.setVisibility(p.hacer.isEmpty() ? View.GONE : View.VISIBLE);
        Paso q = en + 1 < pasos.size() ? pasos.get(en + 1) : null;
        sigue.setText(q == null ? "" : I18n.t("Sigue: ") + (q.decir.isEmpty() ? q.hacer : q.decir.replace('\n', ' ')));
        sigue.setVisibility(q == null ? View.GONE : View.VISIBLE);
    }
}
