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
            {"Abrí el Inicio", "Mirá la palma de tu mano y juntá el pulgar con el índice. Con los controles: tocá el botón de menú izquierdo."},
            {"El centro de control", "Mirá hacia arriba: aparece una flechita. Tocala para la batería, el lugar, la perilla y más."},
            {"Todo delante tuyo", "Mirá hacia abajo: la píldora que aparece mueve todas las ventanas juntas. O mantené el botón de menú."},
            {"La perilla", "Con los controles, mantené el gatillo de agarrar izquierdo y mové el joystick (o usá los botones de volumen): pasás de tu cuarto al lugar."},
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
            {"Mover", "Agarrá la píldora para mover la ventana."},
            {"Cerrar", "Este puntito cierra la ventana."},
            {"3D, curva y forma", "Este puntito abre los efectos de la pantalla: 3D, curva y forma (normal, ancha, ultra ancha)."},
            {"Tamaño", "Agarrá una esquina para agrandar o achicar la ventana."},
            {"Tu mouse", "Llevá el mouse más allá del borde de la pantalla: sigue en el espacio y llega a las otras ventanas. Agarrando la píldora con el mouse, la ruedita la acerca o la aleja."},
    };

    static View bubble(Context c, int i, String step, Runnable next) {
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
        LinearLayout row = new LinearLayout(c);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        TextView s = text(c, step);
        s.setGravity(Gravity.START);
        row.addView(s, new LinearLayout.LayoutParams(0, -2, 1f));
        row.addView(button(c, I18n.t("Entendido"), next), new LinearLayout.LayoutParams(dp(c, 110), dp(c, 34)));
        card.addView(row, top(c, 10));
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
     * La animación de cada tarjeta, dibujada (liviana, sigue el modo claro u oscuro): la mano que se da vuelta y
     * pellizca; la vista que sube y la flechita; la vista que baja y la píldora; el control con la perilla.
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
                // la mano: se da vuelta (la palma hacia vos) y el pulgar se junta con el índice; aparece el Inicio
                float turn = ease(k(0.05f, 0.35f, t)), pinch = ease(k(0.45f, 0.6f, t)) * (1 - ease(k(0.75f, 0.85f, t)));
                float sx = 0.25f + 0.75f * turn;   // (de canto a de frente)
                cv.save();
                cv.translate(cx - 20 * u, cy + 18 * u);
                cv.scale(sx, 1);
                fill.setColor(turn > 0.5f ? fg : dim);
                cv.drawRoundRect(new RectF(-22 * u, -18 * u, 22 * u, 24 * u), 14 * u, 14 * u, fill);   // palma
                for (int f = 0; f < 4; f++) {   // los dedos
                    float x = -16 * u + f * 10.5f * u;
                    float len = (f == 1 || f == 2 ? 34 : 28) * u;
                    float bend = f == 0 ? pinch * 14 * u : 0;
                    cv.drawRoundRect(new RectF(x - 4.5f * u, -18 * u - len + bend, x + 4.5f * u, -14 * u), 4.5f * u, 4.5f * u, fill);
                }
                cv.restore();
                // el pulgar y el índice: dos puntitos que se juntan
                float gap = (1 - pinch) * 16 * u;
                fill.setColor(ac);
                cv.drawCircle(cx - 38 * u, cy - 26 * u + gap / 2, 5 * u, fill);
                cv.drawCircle(cx - 38 * u, cy - 26 * u - gap / 2, 5 * u, fill);
                // el Inicio (una grilla de íconos) aparece al pellizcar
                float home = ease(k(0.55f, 0.7f, t)) * (1 - ease(k(0.92f, 1f, t)));
                if (home > 0.01f) {
                    fill.setColor(fg);
                    fill.setAlpha((int) (255 * home));
                    for (int r = 0; r < 2; r++) for (int q = 0; q < 3; q++)
                        cv.drawCircle(cx + 22 * u + q * 17 * u, cy - 20 * u + r * 17 * u, 6.5f * u, fill);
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
                // el control: el gatillo de agarrar se aprieta, los botones de volumen suben la perilla
                float grip = ease(k(0.05f, 0.2f, t)) * (1 - ease(k(0.9f, 1f, t)));
                float vol = ease(k(0.25f, 0.85f, t));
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
                fill.setColor(fg);
                fill.setTextSize(14 * u);
                fill.setTextAlign(Paint.Align.CENTER);
                cv.drawText("+", cx + 36 * u, cy + 42 * u, fill);
            }
            postInvalidateOnAnimation();
        }
    }

    private Tips() { }
}
