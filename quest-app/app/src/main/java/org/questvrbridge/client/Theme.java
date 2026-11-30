package org.questvrbridge.client;

import android.graphics.Color;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.DrawableContainer;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.LayerDrawable;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ImageView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.Map;
import java.util.WeakHashMap;

/**
 * VRmin OS: el modo claro u oscuro y la transparencia, en vivo en todas las ventanas abiertas (sin volver a armarlas).
 * El vidrio se anota al crearse y se vuelve a teñir; en el contenido, lo blanco pasa a casi negro (con la misma
 * transparencia) y lo oscuro translúcido a claro, y al volver a oscuro se recupera el color de antes.
 */
final class Theme {
    private Theme() { }

    private static final Map<GradientDrawable, Integer> glass = new WeakHashMap<>();   // (el vidrio y su tope de opacidad; -1 = el de los widgets)
    private static final Map<Object, Integer> dark = new WeakHashMap<>();             // (el color de modo oscuro de lo que se cambió)

    /** Anota un vidrio (se tiñe ahora y cada vez que cambia el modo o la transparencia) */
    static GradientDrawable glass(GradientDrawable g, int cap) {
        glass.put(g, cap);
        g.setColor(glassColor(cap));
        return g;
    }

    static int glassColor(int cap) {
        float o = WidgetKit.opacity;
        int a = cap < 0 ? Math.round(Math.max(0.3f, Math.min(1f, o)) * 255) : Math.min(cap, Math.round(o * 255));
        return WidgetKit.light ? Color.argb(a, 246, 246, 248) : Color.argb(a, 18, 18, 20);
    }

    /** Cambió el modo o la transparencia: se vuelve a teñir todo el vidrio */
    static void retint() {
        for (Map.Entry<GradientDrawable, Integer> e : new ArrayList<>(glass.entrySet())) e.getKey().setColor(glassColor(e.getValue()));
    }

    /** El color de modo claro para uno de modo oscuro (lo demás, como el color de acento o las fotos, queda igual) */
    private static int toLight(int c, boolean fill) {
        int r = Color.red(c), g = Color.green(c), b = Color.blue(c), a = Color.alpha(c);
        if (r >= 200 && g >= 200 && b >= 200 && (!fill || a < 250)) return Color.argb(a, 17, 17, 20);   // (lo opaco blanco de un fondo, como la página del navegador, no)
        if (fill && r < 70 && g < 70 && b < 70 && a < 250) return Color.argb(a, 246, 246, 248);
        return c;
    }

    /** Pasa una ventana (y lo que tiene adentro) al modo de ahora */
    static void apply(View v) {
        if (v == null) return;
        if (v instanceof android.webkit.WebView) return;   // (las páginas se ven como son)
        if (v instanceof TextView) {
            TextView t = (TextView) v;
            Integer d = dark.get(t);
            if (WidgetKit.light) {
                int base = d != null ? d : t.getCurrentTextColor(), l = toLight(base, false);
                if (l != base || d != null) { dark.put(t, base); if (t.getCurrentTextColor() != l) t.setTextColor(l); }
            } else if (d != null) { dark.remove(t); t.setTextColor(d); }
            for (Drawable cd : t.getCompoundDrawablesRelative()) drawable(cd);
        }
        if (v instanceof ImageView) drawable(((ImageView) v).getDrawable());
        drawable(v.getBackground());
        drawable(v.getForeground());
        v.invalidate();
        if (v instanceof ViewGroup) {
            ViewGroup g = (ViewGroup) v;
            for (int i = 0; i < g.getChildCount(); i++) apply(g.getChildAt(i));
        }
    }

    private static void drawable(Drawable d) {
        if (d == null) return;
        if (d instanceof Icons.Icon) {
            Icons.Icon ic = (Icons.Icon) d;
            swap(ic, ic.color(), false, ic::color);
        } else if (d instanceof GradientDrawable) {
            GradientDrawable g = (GradientDrawable) d;
            if (glass.containsKey(g) || g.getColor() == null) return;
            swap(g, g.getColor().getDefaultColor(), true, g::setColor);
        } else if (d instanceof LayerDrawable) {
            LayerDrawable l = (LayerDrawable) d;
            for (int i = 0; i < l.getNumberOfLayers(); i++) drawable(l.getDrawable(i));
        } else if (d instanceof DrawableContainer && d.getConstantState() instanceof DrawableContainer.DrawableContainerState) {
            for (Drawable c : ((DrawableContainer.DrawableContainerState) d.getConstantState()).getChildren()) drawable(c);
        }
    }

    private static void swap(Object key, int now, boolean fill, java.util.function.IntConsumer set) {
        Integer d = dark.get(key);
        if (WidgetKit.light) {
            int base = d != null ? d : now, l = toLight(base, fill);
            if (l != base || d != null) { dark.put(key, base); if (now != l) set.accept(l); }
        } else if (d != null) { dark.remove(key); set.accept(d); }
    }
}
