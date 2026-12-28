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
        tint(g,cap);
        return g;
    }

    private static int ambient = 0xffaaa9a6;
    private static int last = -1;

    // Una muestra pequeña por cambio de entorno. No se lee la cámara ni el framebuffer.
    static void environment(android.content.Context c,int env) {
        if (env == last) return;
        last = env;
        ambient = 0xffaaa9a6;
        android.graphics.Bitmap image = Panos.thumb(c,env,1.85f);
        if (image != null && !image.isRecycled()) {
            int r=0,g=0,b=0;
            for(int y=1;y<=5;y++) for(int x=1;x<=7;x++) {
                int rgb=image.getPixel(image.getWidth()*x/8,image.getHeight()*y/6);
                r+=Color.red(rgb); g+=Color.green(rgb); b+=Color.blue(rgb);
            }
            int m=Math.max(600,Math.max(r,Math.max(g,b)));
            // Keep glass neutral in blue scenes. Only luminance and a mild warm reflection carry through.
            int y=82+(r*3+g*6+b)/35/10;
            y=Math.min(204,y);
            int warmth=Math.min(12,Math.max(0,(r-b)*8/m));
            ambient=Color.rgb(y+warmth,y,y-warmth);
        }
        VrActivity.nativeGlassTint(ambient);
        retint();
    }
    static int reflected(int alpha) { return (ambient & 0xffffff) | (alpha<<24); }
    private static int mix(int base, int weight) {
        return Color.argb(Color.alpha(base),
            (Color.red(base)*(100-weight)+Color.red(ambient)*weight)/100,
            (Color.green(base)*(100-weight)+Color.green(ambient)*weight)/100,
            (Color.blue(base)*(100-weight)+Color.blue(ambient)*weight)/100);
    }
    static void inset(GradientDrawable g) {
        glass.put(g,-2); tint(g,-2);
    }
    private static void tint(GradientDrawable g,int cap) {
        if(g==null) return;
        int base=glassColor(cap);
        g.setOrientation(GradientDrawable.Orientation.TL_BR);
        if(cap==-3) {
            g.setOrientation(GradientDrawable.Orientation.TOP_BOTTOM);
            g.setColors(WidgetKit.light ? new int[]{0xeafaf9f6,0xcef8f7f4,0x68f8f7f4,0xdaf8f7f4,0xe8f7f6f3,0xf0f7f6f3}
                                       : new int[]{0xca141413,0xad141413,0x34141413,0xbd141413,0xd9141413,0xe0141413},
                    new float[]{0f,.21f,.29f,.41f,.65f,1f});
        } else if(cap==-2) g.setColors(WidgetKit.light ? new int[]{0x96ffffff,0x55ffffff}
                                                  : new int[]{reflected(62),reflected(26)});
        else g.setColors(new int[]{mix(base,WidgetKit.light?18:34),mix(base,13),mix(base,6),mix(base,20)});
    }

    static int glassColor(int cap) {
        float o = WidgetKit.opacity;
        int a = cap < 0 ? Math.round(Math.max(0.3f, Math.min(1f, o)) * 255) : Math.min(cap, Math.round(o * 255));
        return WidgetKit.light ? Color.argb(cap<0 || cap>=180 ? Math.max(210,a) : a, 247, 246, 243) : Color.argb(a, 23, 23, 22);
    }

    /** Cambió el modo o la transparencia: se vuelve a teñir todo el vidrio */
    static void retint() {
        for (Map.Entry<GradientDrawable, Integer> e : new ArrayList<>(glass.entrySet())) tint(e.getKey(),e.getValue());
    }

    /** El color de modo claro para uno de modo oscuro (lo demás, como el color de acento o las fotos, queda igual) */
    private static int toLight(int c, boolean fill) {
        if(!fill && (c==Ui.ACCENT_TEXT || c==WidgetKit.ACCENT)) return WidgetKit.accentInk();
        int r = Color.red(c), g = Color.green(c), b = Color.blue(c), a = Color.alpha(c);
        if (!fill && a>0 && Math.min(r,Math.min(g,b))>=145 && Math.max(r,Math.max(g,b))-Math.min(r,Math.min(g,b))<36) return Color.argb(Math.max(221,a),28,27,25);
        if (r >= 200 && g >= 200 && b >= 200 && (!fill || a < 250)) return Color.argb(a, 25, 25, 24);   // (lo opaco blanco de un fondo, como la página del navegador, no)
        if (fill && r < 70 && g < 70 && b < 70 && a < 250) return Color.argb(a, 247, 246, 243);
        return c;
    }

    /** Pasa una ventana (y lo que tiene adentro) al modo de ahora */
    static void apply(View v) {
        if (v == null) return;
        // Los rótulos de Inicio flotan directamente sobre el paisaje en los dos modos.
        if ("floatingCaption".equals(v.getTag())) return;
        if (v instanceof android.webkit.WebView) return;   // (las páginas se ven como son)
        if (v instanceof android.widget.CheckBox && "auroraAuto".equals(v.getTag())) {
            int ink=WidgetKit.light ? 0xff754310 : WidgetKit.ACCENT;
            ((android.widget.CheckBox)v).setButtonTintList(android.content.res.ColorStateList.valueOf(ink));
        }
        if (v instanceof TextView) {
            TextView t = (TextView) v;
            if("accentChoice".equals(t.getTag())) {
                int ink=t.isSelected()?Ui.ACCENT_DARK:WidgetKit.text();
                if(t.getCurrentTextColor()!=ink) t.setTextColor(ink);
            } else if("vrminKey".equals(t.getTag())){
                // El texto de una tecla cambia con la pulsación. Conservar ambos estados.
                int ink=WidgetKit.text();
                if(t.getTextColors().getDefaultColor()!=ink)
                    t.setTextColor(KeyboardUi.keyInk(ink));
            } else {
                Integer d = dark.get(t);
                // También registrar controles creados directamente en modo claro.
                if(WidgetKit.light && d==null){
                    int current=t.getCurrentTextColor();
                    if(current==WidgetKit.text()) d=Color.WHITE;
                    else if(current==WidgetKit.sub()) d=Color.rgb(231,230,227);
                    else if(current==WidgetKit.accentInk()) d=WidgetKit.ACCENT;
                }
                if (WidgetKit.light) {
                    int base = d != null ? d : t.getCurrentTextColor(), l = toLight(base, false);
                    if (l != base || d != null) { dark.put(t, base); if (t.getCurrentTextColor() != l) t.setTextColor(l); }
                } else if (d != null) { dark.remove(t); t.setTextColor(d); }
            }
            if(t instanceof android.widget.EditText && t.getCurrentHintTextColor()!=WidgetKit.sub())
                t.setHintTextColor(WidgetKit.sub());
            for (Drawable cd : t.getCompoundDrawablesRelative()) drawable(cd);
        }
        if (v instanceof ImageView) drawable(((ImageView) v).getDrawable());
        if(!"exactColor".equals(v.getTag())) drawable(v.getBackground());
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
