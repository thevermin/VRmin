package org.questvrbridge.client;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.drawable.GradientDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * VRmin OS: los consejos. Al abrir la app por primera vez, unas tarjetas de bienvenida (una por vez, con una animación
 * que muestra el gesto); y en la primera ventana, globitos que señalan cada parte (la píldora, cerrar, los efectos, la
 * esquina). Cortos, para que se entiendan y se recuerden. Se ven una sola vez (en Ajustes se pueden volver a ver).
 */
final class Tips {
    static final int INTRO_W = 400, INTRO_H = 400, BUBBLE_W = 300, BUBBLE_H = 150;

    // ---------------------------------------------------------------- las tarjetas de bienvenida
    static final int A_HOME = 0, A_CONTROL = 1, A_MOVE_ALL = 2, A_DIAL = 3;
    static final String[][] INTRO = {
            {"Abrí el Inicio", "Juntá el pulgar con el meñique de la mano izquierda. Con los controles: tocá el botón de menú izquierdo."},
            {"El centro de control", "Mirá hacia arriba: aparece una flechita. Tocala para la batería, el espacio, la perilla y más."},
            {"Todo delante tuyo", "Mirá hacia abajo: la píldora que aparece mueve todas las ventanas juntas. O mantené el botón de menú."},
            {"La perilla", "Con los controles, mantené el gatillo de agarrar izquierdo y mové el joystick: pasás de tu cuarto al espacio."},
    };

    static View intro(Context c, int i, Runnable next) {
        LinearLayout card = card(c, 28);
        card.addView(new Anim(c, i), new LinearLayout.LayoutParams(dp(c, 220), dp(c, 140)));
        card.addView(title(c, I18n.t(INTRO[i][0])), top(c, 14));
        card.addView(text(c, I18n.t(INTRO[i][1])), top(c, 6));
        LinearLayout row = new LinearLayout(c);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        TextView step = text(c, (i + 1) + " / " + INTRO.length);
        step.setGravity(Gravity.START);
        row.addView(step, new LinearLayout.LayoutParams(0, -2, 1f));
        row.addView(button(c, I18n.t(i == INTRO.length - 1 ? "Listo" : "Siguiente"), next), new LinearLayout.LayoutParams(dp(c, 130), dp(c, 42)));
        card.addView(row, top(c, 18));
        return card;
    }

    // ---------------------------------------------------------------- los globitos de cada ventana
    static final int AT_PILL = 0, AT_CLOSE = 1, AT_FX = 2, AT_CORNER = 3;
    static final String[][] WINDOW = {
            {"Mover", "Agarrá la píldora para mover la ventana. Llevala al borde de otra y se pegan."},
            {"Cerrar", "Este puntito cierra la ventana."},
            {"3D, curva y forma", "Este puntito abre los efectos de la pantalla: 3D, curva y forma (normal, ancha, ultra ancha)."},
            {"Tamaño", "Agarrá una esquina para agrandar o achicar la ventana."},
            {"Tu mouse", "Llevá el mouse más allá del borde de la pantalla: sigue en el espacio y llega a las otras ventanas. Agarrando la píldora con el mouse, la ruedita la acerca o la aleja."},
    };

    static View bubble(Context c, int i, String step, Runnable next, Runnable never) {
        FrameLayout root = new FrameLayout(c);
        // la flechita que señala hacia arriba (a la parte de la ventana); el último no señala nada
        if (i != 4) {
            View arrow = new View(c) {
                final Paint pt = new Paint(Paint.ANTI_ALIAS_FLAG);
                @Override protected void onDraw(Canvas cv) {
                    pt.setColor(WidgetKit.ACCENT);
                    Path p = new Path();
                    float w = getWidth(), h = getHeight();
                    p.moveTo(w / 2, 0); p.lineTo(w, h); p.lineTo(0, h); p.close();
                    cv.drawPath(p, pt);
                }
            };
            root.addView(arrow, new FrameLayout.LayoutParams(dp(c, 22), dp(c, 12), Gravity.TOP | Gravity.CENTER_HORIZONTAL));
        }
        LinearLayout card = card(c, 16);
        GradientDrawable g = (GradientDrawable) card.getBackground();
        g.setStroke(dp(c, 2), WidgetKit.ACCENT);
        card.setGravity(Gravity.START);
        TextView tt = title(c, I18n.t(WINDOW[i][0]));
        tt.setGravity(Gravity.START);
        card.addView(tt);
        TextView t = text(c, I18n.t(WINDOW[i][1]));
        t.setGravity(Gravity.START);
        card.addView(t, top(c, 4));
        // VRmin OS: un tilde para no ver más este tutorial: se marca (o se desmarca) y vale recién al tocar «Entendido»
        LinearLayout tick = new LinearLayout(c);
        tick.setOrientation(LinearLayout.HORIZONTAL);
        tick.setGravity(Gravity.CENTER_VERTICAL);
        TextView box = new TextView(c);
        box.setGravity(Gravity.CENTER);
        box.setTextColor(Color.WHITE);
        box.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        GradientDrawable bb = new GradientDrawable();
        bb.setCornerRadius(dp(c, 5));
        bb.setStroke(dp(c, 1.5f), Color.argb(170, 255, 255, 255));
        box.setBackground(bb);
        tick.addView(box, new LinearLayout.LayoutParams(dp(c, 20), dp(c, 20)));
        TextView tl = text(c, I18n.t("No volver a mostrar"));
        tl.setGravity(Gravity.START);
        tl.setPadding(dp(c, 8), 0, 0, 0);
        tick.addView(tl);
        tick.setPadding(0, dp(c, 6), dp(c, 10), dp(c, 6));
        final boolean[] ticked = {false};
        tick.setClickable(true);
        tick.setOnClickListener(v -> {
            ticked[0] = !ticked[0];
            bb.setColor(ticked[0] ? WidgetKit.ACCENT : Color.TRANSPARENT);
            bb.setStroke(dp(c, 1.5f), ticked[0] ? WidgetKit.ACCENT : Color.argb(170, 255, 255, 255));
            box.setText(ticked[0] ? "✓" : "");
        });
        card.addView(tick, top(c, 8));
        LinearLayout row = new LinearLayout(c);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        TextView s = text(c, step);
        s.setGravity(Gravity.START);
        row.addView(s, new LinearLayout.LayoutParams(0, -2, 1f));
        row.addView(button(c, I18n.t("Entendido"), () -> (ticked[0] ? never : next).run()), new LinearLayout.LayoutParams(dp(c, 110), dp(c, 34)));
        card.addView(row, top(c, 4));
        FrameLayout.LayoutParams cl = new FrameLayout.LayoutParams(-1, -1);
        cl.topMargin = dp(c, 11);
        root.addView(card, cl);
        return root;
    }

    // ---------------------------------------------------------------- piezas
    private static LinearLayout card(Context c, int padDp) {
        LinearLayout l = new LinearLayout(c);
        l.setOrientation(LinearLayout.VERTICAL);
        l.setGravity(Gravity.CENTER_HORIZONTAL);
        int pad = dp(c, padDp);
        l.setPadding(pad, pad, pad, pad);
        GradientDrawable g = WidgetKit.panel(c);
        g.setCornerRadius(dp(c, padDp > 20 ? 32 : 22));
        l.setBackground(g);
        return l;
    }
    private static TextView title(Context c, String s) {
        TextView t = new TextView(c);
        t.setText(s);
        t.setTextColor(WidgetKit.text());
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
        t.setTypeface(WidgetKit.MEDIUM);
        t.setGravity(Gravity.CENTER);
        return t;
    }
    private static TextView text(Context c, String s) {
        TextView t = new TextView(c);
        t.setText(s);
        t.setTextColor(WidgetKit.sub());
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        t.setGravity(Gravity.CENTER);
        return t;
    }
    private static TextView button(Context c, String s, Runnable act) {
        TextView b = new TextView(c);
        b.setText(s);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        b.setTypeface(WidgetKit.MEDIUM);
        b.setGravity(Gravity.CENTER);
        b.setTextColor(WidgetKit.ON_ACCENT);
        GradientDrawable g = new GradientDrawable();
        g.setCornerRadius(dp(c, 21));
        g.setColor(WidgetKit.ACCENT);
        b.setBackground(WidgetKit.hover(c, g, 21));
        b.setClickable(true);
        b.setOnClickListener(v -> act.run());
        return b;
    }
    private static LinearLayout.LayoutParams top(Context c, int dpTop) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.topMargin = dp(c, dpTop);
        return lp;
    }
    private static int dp(Context c, float v) { return WidgetKit.dp(c, v); }

    /**
     * La animación de cada tarjeta, dibujada (liviana, sigue el modo claro u oscuro): la mano que junta el pulgar y
     * el meñique; la vista que sube y la flechita; la vista que baja y la píldora; el control con la perilla.
     */
    static final class Anim extends View {
        private final int kind;
        private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final long t0 = android.os.SystemClock.uptimeMillis();
        Anim(Context c, int kind) {
            super(c);
            this.kind = kind;
            line.setStyle(Paint.Style.STROKE);
            line.setStrokeCap(Paint.Cap.ROUND);
            line.setStrokeJoin(Paint.Join.ROUND);
        }
        private float k(float a, float b, float t) { return Math.max(0f, Math.min(1f, (t - a) / (b - a))); }
        private float ease(float x) { return x * x * (3 - 2 * x); }

        @Override protected void onDraw(Canvas cv) {
            final float w = getWidth(), h = getHeight(), u = Math.min(w, h) / 140f;
            final float t = ((android.os.SystemClock.uptimeMillis() - t0) % 3200) / 3200f;   // (una vuelta cada 3,2 s)
            final int fg = WidgetKit.text(), ac = WidgetKit.ACCENT;
            final int dim = Color.argb(70, Color.red(fg), Color.green(fg), Color.blue(fg));
            line.setStrokeWidth(3.5f * u);
            float cx = w / 2, cy = h / 2;
            if (kind == A_HOME) {
                // la mano izquierda, con la palma hacia vos: el pulgar y el meñique (en color) se juntan sobre la palma, un pulso
                // donde se tocan, y aparece el Inicio. Los otros dedos, apagados, para que se note cuáles importan.
                float pinch = ease(k(0.2f, 0.4f, t)) * (1 - ease(k(0.82f, 0.95f, t)));
                float hx = cx - 26 * u, hy = cy + 24 * u;   // (el centro de la palma)
                fill.setColor(dim);
                cv.drawRoundRect(new RectF(hx - 22 * u, hy - 20 * u, hx + 22 * u, hy + 26 * u), 16 * u, 16 * u, fill);   // la palma
                line.setStrokeWidth(10 * u);
                line.setColor(dim);
                for (int f = 1; f < 4; f++) {   // anular, mayor e índice (rectos)
                    float x = hx - 16 * u + f * 11 * u, len = (f == 2 ? 40 : 37) * u;
                    cv.drawLine(x, hy - 16 * u, x, hy - 16 * u - len, line);
                }
                // el meñique (a la izquierda) se dobla hacia la palma; el pulgar (abajo a la derecha) la cruza hasta él
                line.setColor(ac);
                float meetX = hx - 9 * u, meetY = hy - 12 * u;                     // (donde se tocan)
                float kx = hx - 16 * u, ky = hy - 16 * u;                          // (nudillo del meñique)
                float mx = kx - 2 * u * pinch, my = ky - 16 * u + 6 * u * pinch;   // (la mitad del dedo)
                float px = kx + (meetX - kx) * pinch, py = (ky - 30 * u) + (meetY - (ky - 30 * u)) * pinch;
                cv.drawLine(kx, ky, mx, my, line);
                cv.drawLine(mx, my, px, py, line);
                float bx = hx + 20 * u, by = hy + 12 * u;                          // (base del pulgar)
                float tx = (bx + 26 * u) + (meetX + 4 * u - (bx + 26 * u)) * pinch, ty = (by - 10 * u) + (meetY + 3 * u - (by - 10 * u)) * pinch;
                cv.drawLine(bx, by, tx, ty, line);
                line.setStrokeWidth(3.5f * u);
                // el pulso donde se tocan
                float pulse = k(0.4f, 0.65f, t);
                if (pulse > 0 && pulse < 1) {
                    line.setColor(ac);
                    line.setAlpha((int) (255 * (1 - pulse)));
                    cv.drawCircle(meetX, meetY, (6 + 16 * pulse) * u, line);
                    line.setAlpha(255);
                }
                // el Inicio (una grilla de íconos) aparece al juntarlos
                float home = ease(k(0.45f, 0.6f, t)) * (1 - ease(k(0.9f, 1f, t)));
                if (home > 0.01f) {
                    fill.setColor(fg);
                    fill.setAlpha((int) (255 * home));
                    for (int r = 0; r < 2; r++) for (int q = 0; q < 3; q++)
                        cv.drawCircle(cx + 26 * u + q * 16 * u, cy - 26 * u + r * 16 * u, 6 * u, fill);
                    fill.setAlpha(255);
                }
            } else if (kind == A_CONTROL || kind == A_MOVE_ALL) {
                // la cabeza (de costado) que mira arriba o abajo; arriba aparece la flechita, abajo la píldora
                final boolean up = kind == A_CONTROL;
                float look = ease(k(0.1f, 0.35f, t)) * (1 - ease(k(0.85f, 1f, t)));
                float ang = (up ? -1 : 1) * 25 * look;
                line.setColor(fg);
                cv.save();
                cv.rotate(ang, cx - 30 * u, cy + 10 * u);
                cv.drawCircle(cx - 30 * u, cy + 10 * u, 24 * u, line);                       // la cabeza
                cv.drawRoundRect(new RectF(cx - 14 * u, cy + 2 * u, cx + 2 * u, cy + 16 * u), 5 * u, 5 * u, line);   // el visor
                cv.restore();
                float show = ease(k(0.35f, 0.5f, t)) * (1 - ease(k(0.85f, 1f, t)));
                if (show > 0.01f) {
                    line.setColor(ac);
                    line.setAlpha((int) (255 * show));
                    if (up) {   // la flechita que rebota
                        float b = (float) Math.sin(t * 6.28f * 3) * 3 * u;
                        Path p = new Path();
                        p.moveTo(cx + 22 * u, cy - 30 * u + b); p.lineTo(cx + 34 * u, cy - 42 * u + b); p.lineTo(cx + 46 * u, cy - 30 * u + b);
                        cv.drawPath(p, line);
                    } else {    // la píldora, y dos ventanas que se mueven juntas
                        float mv = ease(k(0.55f, 0.8f, t)) * 14 * u;
                        cv.drawRoundRect(new RectF(cx + 18 * u + mv, cy + 40 * u, cx + 50 * u + mv, cy + 48 * u), 4 * u, 4 * u, line);
                        line.setColor(fg); line.setAlpha((int) (255 * show));
                        cv.drawRoundRect(new RectF(cx + 8 * u + mv, cy - 30 * u, cx + 34 * u + mv, cy - 8 * u), 4 * u, 4 * u, line);
                        cv.drawRoundRect(new RectF(cx + 38 * u + mv, cy - 26 * u, cx + 60 * u + mv, cy - 4 * u), 4 * u, 4 * u, line);
                    }
                    line.setAlpha(255);
                }
            } else {
                // el control: el gatillo de agarrar se aprieta y el joystick sube la perilla
                float grip = ease(k(0.05f, 0.2f, t)) * (1 - ease(k(0.9f, 1f, t)));
                float vol = ease(k(0.25f, 0.85f, t));
                float push = k(0.25f, 0.3f, t) * (1 - k(0.85f, 0.9f, t));   // (el joystick, empujado hacia arriba)
                line.setColor(fg);
                cv.drawRoundRect(new RectF(cx - 60 * u, cy - 30 * u, cx - 20 * u, cy + 44 * u), 18 * u, 18 * u, line);   // el control
                fill.setColor(grip > 0.5f ? ac : dim);
                cv.drawRoundRect(new RectF(cx - 22 * u, cy - 4 * u, cx - 14 * u, cy + 22 * u), 4 * u, 4 * u, fill);      // el gatillo de agarrar
                // la perilla: un arco que se llena
                line.setColor(dim);
                RectF arc = new RectF(cx + 8 * u, cy - 32 * u, cx + 64 * u, cy + 24 * u);
                cv.drawArc(arc, 135, 270, false, line);
                line.setColor(ac);
                cv.drawArc(arc, 135, 270 * (0.2f + 0.8f * vol * grip), false, line);
                // el joystick arriba del control: se mueve hacia arriba mientras se llena
                fill.setColor(push > 0.5f ? ac : fg);
                cv.drawCircle(cx - 40 * u, cy - 14 * u - 7 * u * push, 7 * u, fill);
            }
            postInvalidateOnAnimation();
        }
    }

    private Tips() { }
}
