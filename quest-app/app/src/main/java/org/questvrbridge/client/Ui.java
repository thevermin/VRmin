package org.questvrbridge.client;

import android.content.Context;
import android.graphics.Color;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * Estilo inspirado en visionOS: vidrio translúcido con un brillo suave arriba, esquinas muy redondeadas,
 * botones tipo píldora e íconos de línea (ver Icons). Todo lo que tiene esquinas usa los mismos radios.
 */
final class Ui {
    static final class Slider extends android.widget.SeekBar {
        Slider(android.content.Context c) { super(c); }
        private OnSeekBarChangeListener listener;
        @Override public void setOnSeekBarChangeListener(OnSeekBarChangeListener l){
            listener=l;super.setOnSeekBarChangeListener(l);
        }
        private boolean dragging;
        @Override public boolean onTouchEvent(android.view.MotionEvent e) {
            if(!isEnabled()) return false;
            int action=e.getActionMasked();
            if(action==android.view.MotionEvent.ACTION_DOWN){
                dragging=true;setPressed(true);
                if(getParent()!=null) getParent().requestDisallowInterceptTouchEvent(true);
                if(listener!=null) listener.onStartTrackingTouch(this);
            }
            if(!dragging) return false;
            if(action!=android.view.MotionEvent.ACTION_CANCEL){
                float f=(e.getX()-getPaddingLeft())/Math.max(1,getWidth()-getPaddingLeft()-getPaddingRight());
                if(getLayoutDirection()==LAYOUT_DIRECTION_RTL) f=1-f;
                int value=getMin()+Math.round(Math.max(0,Math.min(1,f))*(getMax()-getMin()));
                if(value!=getProgress()){
                    // One change per sample. Keep native keyboard/accessibility events intact.
                    super.setOnSeekBarChangeListener(null);
                    try { setProgress(value); }
                    finally { super.setOnSeekBarChangeListener(listener); }
                    if(listener!=null) listener.onProgressChanged(this,value,true);
                }
            }
            if(action==android.view.MotionEvent.ACTION_UP || action==android.view.MotionEvent.ACTION_CANCEL){
                dragging=false;setPressed(false);
                if(getParent()!=null) getParent().requestDisallowInterceptTouchEvent(false);
                if(listener!=null)listener.onStopTrackingTouch(this);
            }
            return true;
        }
    }
    // Paleta «Grafito + ámbar»: grises neutros, algo de transparencia, y el ámbar del logo para lo importante
    static final int TEXT = Color.rgb(245, 244, 241);
    static final int TEXT2 = Color.argb(196, 245, 244, 241);
    static final int TEXT3 = Color.argb(160, 245, 244, 241);
    static final int BG = Color.rgb(23, 23, 22);
    static final int SEL = Color.argb(34, 255, 255, 255);    // elegido sin énfasis
    static final int FILL = Color.argb(16, 255, 255, 255);   // filas y tarjetas
    // (el color de todo: lo cambia WidgetKit.setAccent)
    static int ACCENT = Color.rgb(242, 182, 90);       // ámbar (el de VRmin OS)
    static int ACCENT_TEXT = Color.rgb(242, 194, 122); // ámbar claro (texto sobre gris)
    static int ACCENT_DARK = Color.rgb(26, 19, 8);     // texto sobre ámbar
    static int ACCENT_SEL = Color.argb(41, 230, 168, 74);   // fondo de lo elegido (pestaña)
    static int ACCENT_SEG = Color.argb(56, 230, 168, 74);   // opción elegida
    static final Typeface MEDIUM = Typeface.create("sans-serif-medium", Typeface.NORMAL);

    static int dp(Context c, float v) { return (int) (v * c.getResources().getDisplayMetrics().density + 0.5f); }

    static float rad(Context c, float radiusDp) {
        return dp(c, radiusDp >= 100 ? 64 : Math.min(36f, radiusDp));
    }

    /** Vidrio: un poco más claro arriba (como si le diera la luz) y un borde fino que brilla apenas. */
    static GradientDrawable glass(Context c, float radiusDp, int alpha) {
        // VRmin OS: el tinte «Humo» (casi negro al 66%, se ve el cuarto a través) con un borde fino
        GradientDrawable g = Theme.glass(new WidgetKit.Glass(dp(c,1)), alpha);   // (el modo y la transparencia lo tiñen en vivo)
        g.setCornerRadius(rad(c, radiusDp));
        return g;
    }

    /** Ícono en un cuadradito redondeado (las filas de las listas). */
    static android.view.View iconTile(Context c, String icon) {
        android.view.View v = new android.view.View(c);
        GradientDrawable g = new GradientDrawable();
        g.setColor(Color.argb(34, 255, 255, 255));
        g.setCornerRadius(rad(c, 12));
        v.setBackground(g);
        v.setForeground(Icons.of(c, icon, 22, TEXT));
        v.setForegroundGravity(Gravity.CENTER);
        return v;
    }

    /** Los íconos se piden por nombre; por las dudas también se aceptan los emoji de antes. */
    static String iconName(String s) {
        switch (s) {
            case "💻": return "laptop";
            case "🖥": return "display";
            case "➕": return "addDisplay";
            case "❐": return "window";
            default: return s;
        }
    }

    static GradientDrawable fill(Context c, int color, float radiusDp, boolean oval) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        if (oval) g.setShape(GradientDrawable.OVAL); else g.setCornerRadius(rad(c, radiusDp));
        return g;
    }

    /** One cached highlight per hovered tool. No timer or frame loop. */
    static final class ToolLight extends Drawable {
        private final android.graphics.Paint paint=new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG);
        private final android.graphics.Matrix position=new android.graphics.Matrix();
        private final android.graphics.RadialGradient gradient;
        private final float radius,step;
        private long last;
        private float x,y;
        private boolean visibleOnTool;
        ToolLight(Context c) {
            radius=dp(c,12);
            step=dp(c,2);
            int tint=WidgetKit.light?0x26000000:0x39fff3dc;
            gradient=new android.graphics.RadialGradient(0,0,dp(c,32),tint,tint&0x00ffffff,android.graphics.Shader.TileMode.CLAMP);
            paint.setShader(gradient);
        }
        void update(android.view.View v,android.view.MotionEvent e,boolean quiet) {
            if(quiet || e.getActionMasked()==android.view.MotionEvent.ACTION_HOVER_EXIT) {
                if(visibleOnTool) v.getOverlay().remove(this);
                visibleOnTool=false;
                return;
            }
            if(visibleOnTool && (e.getEventTime()-last<50 ||
                    (Math.abs(e.getX()-x)<step && Math.abs(e.getY()-y)<step))) return;
            last=e.getEventTime();
            x=e.getX(); y=e.getY();
            position.setTranslate(x,y);
            gradient.setLocalMatrix(position);
            setBounds(0,0,v.getWidth(),v.getHeight());
            if(!visibleOnTool) v.getOverlay().add(this);
            visibleOnTool=true;
            invalidateSelf();
        }
        @Override public void draw(android.graphics.Canvas canvas) {
            canvas.drawRoundRect(0,0,getBounds().width(),getBounds().height(),radius,radius,paint);
        }
        @Override public void setAlpha(int alpha) { paint.setAlpha(alpha); }
        @Override public void setColorFilter(android.graphics.ColorFilter f) { paint.setColorFilter(f); }
        @Override public int getOpacity() { return android.graphics.PixelFormat.TRANSLUCENT; }
    }

    /** Fondo que se ilumina al apuntar con el control (como el "hover" de visionOS). */
    static Drawable hoverable(Context c, int base, float radiusDp, boolean oval) {
        if (!oval) return WidgetKit.hover(c,fill(c,base,radiusDp,false),radiusDp);
        StateListDrawable s = new StateListDrawable();
        s.addState(new int[]{android.R.attr.state_pressed}, fill(c, Color.argb(110, 255, 255, 255), radiusDp, oval));
        s.addState(new int[]{android.R.attr.state_hovered}, fill(c, Color.argb(60, 255, 255, 255), radiusDp, oval));
        s.addState(new int[]{}, fill(c, base, radiusDp, oval));
        s.setEnterFadeDuration(110);   // (el brillo aparece y se va de a poco, no de golpe)
        s.setExitFadeDuration(170);
        return s;
    }

    // ---------------------------------------------------------------- Al apretar
    // Una onda sobre lo que apretás (VrActivity lo hace para todos los paneles).
    static void liftPress(android.view.View v) { ripple(v); }

    /** Onda al apretar (una vez por botón: se queda como su «frente»). */
    private static void ripple(android.view.View v) {
        if (v.getForeground() != null) return;
        float r = dp(v.getContext(), 12);
        Drawable bg = v.getBackground();
        if (bg != null) {
            android.graphics.Outline o = new android.graphics.Outline();
            bg.setBounds(0, 0, v.getWidth(), v.getHeight());
            bg.getOutline(o);
            if (o.getRadius() > 0) r = o.getRadius();
        }
        GradientDrawable mask = new GradientDrawable();
        mask.setColor(Color.WHITE);
        mask.setCornerRadius(r);
        v.setForeground(new android.graphics.drawable.RippleDrawable(
                android.content.res.ColorStateList.valueOf(Color.argb(95, 255, 255, 255)), null, mask));
    }

    static TextView label(Context c, String text, float sp, int color, boolean medium) {
        TextView t = new TextView(c);
        t.setText(text);
        t.setTextSize(sp);
        t.setTextColor(color);
        if (medium) t.setTypeface(MEDIUM);
        return t;
    }

    /** Fila de lista: título y subtítulo opcional. */
    static LinearLayout row(Context c, String icon, String title, String subtitle) {
        LinearLayout r = new LinearLayout(c);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(dp(c, 12), dp(c, 10), dp(c, 16), dp(c, 10));
        r.setBackground(hoverable(c, FILL, 20, false));
        r.setClickable(true);
        r.setFocusable(true);
        r.addView(iconTile(c, iconName(icon)), new LinearLayout.LayoutParams(dp(c, 44), dp(c, 44)));
        LinearLayout col = new LinearLayout(c);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(dp(c, 14), 0, 0, 0);
        TextView t = label(c, title, 18, TEXT, true);
        t.setSingleLine(true);
        t.setEllipsize(android.text.TextUtils.TruncateAt.END);
        col.addView(t);
        if (subtitle != null && !subtitle.isEmpty()) {
            TextView s = label(c, subtitle, 14, TEXT2, false);
            s.setMaxLines(2);
            s.setEllipsize(android.text.TextUtils.TruncateAt.END);
            col.addView(s);
        }
        r.addView(col, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(c, 8);
        r.setLayoutParams(lp);
        return r;
    }

    /** Botón principal: ámbar con texto oscuro (la acción más importante de la pantalla). */
    static TextView primary(Context c, String text) {
        return action(c,text,true);
    }

    /** Ícono a la izquierda del texto de un botón o pestaña. */
    static void leadingIcon(TextView t, String icon, float sizeDp, int color) {
        t.setCompoundDrawablesRelativeWithIntrinsicBounds(Icons.of(t.getContext(), icon, sizeDp, color), null, null, null);
        t.setCompoundDrawablePadding(dp(t.getContext(), 12));
    }

    /** Botón píldora. */
    static TextView pill(Context c, String text) {
        return action(c,text,false);
    }

    private static TextView action(Context c,String text,boolean primary) {
        TextView b = label(c, text, 16, primary ? ACCENT_DARK : TEXT, true);
        b.setGravity(Gravity.CENTER);
        b.setPadding(dp(c, 20), dp(c, 11), dp(c, 20), dp(c, 11));
        b.setBackground(OsScreens.actionSurface(c,primary));
        b.setClickable(true);
        b.setFocusable(true);
        return b;
    }

    /** Botón redondo (para la esquina). */
    static TextView circle(Context c, String text) {
        TextView b = label(c, text, 22, TEXT, true);
        b.setGravity(Gravity.CENTER);
        b.setBackground(hoverable(c, Color.argb(34, 255, 255, 255), 999, true));
        b.setClickable(true);
        b.setFocusable(true);
        return b;
    }

    static TextView section(Context c, String text) {
        return OsScreens.section(c,text);
    }

    static void tint(android.widget.SeekBar sb) {
        sb.setProgressTintList(android.content.res.ColorStateList.valueOf(ACCENT));
        sb.setProgressBackgroundTintList(android.content.res.ColorStateList.valueOf(Color.argb(70, 255, 255, 255)));
        sb.setThumbTintList(android.content.res.ColorStateList.valueOf(TEXT));
    }

    /**
     * Logo de VRmin: «VR» en negrita y «min» fino, y el punto de la «i» es un visor ámbar
     * (la misma forma que el ícono de la app).
     */
    static final class Logo extends android.view.View {
        private final android.graphics.Paint bold = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG),
                thin = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG),
                visor = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG);
        private final android.graphics.Path path = new android.graphics.Path();
        private final float size;

        Logo(Context c, float sizeSp) {
            super(c);
            size = sizeSp * c.getResources().getDisplayMetrics().scaledDensity;
            bold.setTypeface(Typeface.create("sans-serif", Typeface.BOLD));
            thin.setTypeface(Typeface.create("sans-serif-thin", Typeface.NORMAL));
            for (android.graphics.Paint p : new android.graphics.Paint[]{bold, thin}) {
                p.setTextSize(size);
                p.setColor(TEXT);
                p.setLetterSpacing(-0.03f);
            }
            visor.setColor(ACCENT);
            // visor en una grilla de 26×14: píldora con el arco de la nariz abajo al medio
            path.moveTo(7, 0); path.lineTo(19, 0);
            path.arcTo(new RectF(12, 0, 26, 14), -90, 180);
            path.lineTo(16.6f, 14); path.quadTo(13, 7.2f, 9.4f, 14);
            path.lineTo(7, 14);
            path.arcTo(new RectF(0, 0, 14, 14), 90, 180);
            path.close();
            setContentDescription("VRmin");
        }

        private float width() { return bold.measureText("VR") + thin.measureText("m\u0131n"); }

        @Override protected void onMeasure(int w, int h) {
            setMeasuredDimension(resolveSize((int) Math.ceil(width() + size * 0.1f), w), resolveSize((int) Math.ceil(size * 1.35f), h));
        }

        @Override protected void onDraw(android.graphics.Canvas c) {
            float x = (getWidth() - width()) / 2f, base = getHeight() - size * 0.28f;
            c.drawText("VR", x, base, bold);
            x += bold.measureText("VR");
            c.drawText("m", x, base, thin);
            x += thin.measureText("m");
            float iw = thin.measureText("\u0131");
            c.drawText("\u0131", x, base, thin);
            // el visor va donde iría el punto de la «i»
            float vw = size * 0.53f, k = vw / 26f;
            c.save();
            c.translate(x + iw / 2f - vw / 2f, base - size * 0.66f - 14 * k);
            c.scale(k, k);
            c.drawPath(path, visor);
            c.restore();
            x += iw;
            c.drawText("n", x, base, thin);
        }
    }

    /** Contenedor que mantiene la forma de la imagen de la Mac (sin estirarla). */
    static class AspectFrame extends FrameLayout {
        private float aspect = 16f / 10f;
        AspectFrame(Context c) { super(c); }
        void setAspect(float a) { if (a > 0 && Math.abs(a - aspect) > 0.001f) { aspect = a; requestLayout(); } }
        @Override
        protected void onMeasure(int wSpec, int hSpec) {
            int w = MeasureSpec.getSize(wSpec), h = MeasureSpec.getSize(hSpec);
            if (h > 0 && w / (float) h > aspect) w = Math.round(h * aspect); else h = Math.round(w / aspect);
            super.onMeasure(MeasureSpec.makeMeasureSpec(w, MeasureSpec.EXACTLY), MeasureSpec.makeMeasureSpec(h, MeasureSpec.EXACTLY));
        }
    }

}
