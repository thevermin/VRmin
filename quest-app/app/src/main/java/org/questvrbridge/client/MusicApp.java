package org.questvrbridge.client;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

import org.json.JSONObject;

/**
 * VRmin OS: la app Música, como el reproductor de visionOS: lo que suena en tu Mac (Spotify o Música), con pausar,
 * saltar y una barra para adelantar. La Mac contesta cada 2 s mientras la ventana está abierta (ver MacMusic).
 */
final class MusicApp {
    private final Context c;
    private final LinearLayout root;
    private final ImageView art;
    private final TextView title, artist, status, time, playBtn;
    private final View bar, barFill;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private String app = "", artUrl = "";
    private double pos = 0, dur = 0;
    private boolean playing = false, open = true;
    private long gotAt = 0;
    private final Runnable poll = new Runnable() {
        @Override public void run() {
            if (!open) return;
            ask(null, 0);
            ui.postDelayed(this,playing?2000:5000);
        }
    };
    private final Runnable tick = new Runnable() {   // (la barra avanza sola entre una respuesta y la otra)
        @Override public void run() {
            if (!open) return;
            if(playing) drawTime();
            ui.postDelayed(this,playing?500:1500);
        }
    };

    MusicApp(Context c,Runnable compact) {
        this.c = c;
        root = new LinearLayout(c);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setGravity(Gravity.CENTER);   // (centrado también a lo alto: sobraba lugar abajo)
        GradientDrawable g = WidgetKit.panel(c);
        g.setCornerRadius(dp(36));
        root.setBackground(g);
        root.setClipToOutline(true);
        root.setPadding(dp(28), dp(28), dp(28), dp(24));

        art = new ImageView(c);
        art.setScaleType(ImageView.ScaleType.CENTER_CROP);
        GradientDrawable ab = new GradientDrawable();
        ab.setCornerRadius(dp(26));
        ab.setColor(Color.argb(34, 255, 255, 255));
        art.setBackground(ab);
        art.setClipToOutline(true);
        art.setForeground(Icons.of(c, "music", 54, WidgetKit.sub()));
        art.setForegroundGravity(Gravity.CENTER);
        android.widget.FrameLayout cover=new android.widget.FrameLayout(c);
        cover.addView(art,new android.widget.FrameLayout.LayoutParams(dp(188),dp(188),Gravity.CENTER));
        View mini=HomeUi.round(c,"music",40,WidgetKit.track(),WidgetKit.text(),false,v->compact.run());
        mini.setContentDescription(I18n.english()?"Mini player":"Minirreproductor");
        cover.addView(mini,new android.widget.FrameLayout.LayoutParams(dp(40),dp(40),Gravity.END|Gravity.TOP));
        root.addView(cover,new LinearLayout.LayoutParams(-1,dp(188)));

        title = OsScreens.text(c, "", 20, true);
        title.setGravity(Gravity.CENTER);
        title.setSingleLine(true);
        title.setEllipsize(android.text.TextUtils.TruncateAt.END);
        LinearLayout.LayoutParams tl = new LinearLayout.LayoutParams(-1, -2);
        tl.topMargin = dp(18);
        root.addView(title, tl);
        artist = OsScreens.text(c, "", 15, false);
        artist.setGravity(Gravity.CENTER);
        artist.setSingleLine(true);
        artist.setEllipsize(android.text.TextUtils.TruncateAt.END);
        artist.setTextColor(WidgetKit.sub());
        root.addView(artist, new LinearLayout.LayoutParams(-1, -2));

        // la barra: tocá o arrastrá para adelantar
        android.widget.FrameLayout barBox = new android.widget.FrameLayout(c);
        bar = new View(c);
        GradientDrawable bb = new GradientDrawable();
        bb.setCornerRadius(dp(3));
        bb.setColor(Color.argb(46, 255, 255, 255));
        bar.setBackground(bb);
        barFill = new View(c);
        GradientDrawable bf = new GradientDrawable();
        bf.setCornerRadius(dp(3));
        bf.setColor(WidgetKit.ACCENT);
        barFill.setBackground(bf);
        android.widget.FrameLayout.LayoutParams bl = new android.widget.FrameLayout.LayoutParams(-1, dp(6), Gravity.CENTER_VERTICAL);
        barBox.addView(bar, bl);
        barBox.addView(barFill, new android.widget.FrameLayout.LayoutParams(0, dp(6), Gravity.CENTER_VERTICAL));
        barBox.setOnTouchListener((v, e) -> {
            if (dur <= 0) return false;
            if (e.getAction() == MotionEvent.ACTION_UP) {
                double to = Math.max(0, Math.min(1, e.getX() / v.getWidth())) * dur;
                pos = to; gotAt = System.currentTimeMillis();
                drawTime();
                ask("seek", to);
            }
            return true;
        });
        LinearLayout.LayoutParams bxl = new LinearLayout.LayoutParams(-1, dp(28));
        bxl.topMargin = dp(16);
        root.addView(barBox, bxl);
        time = OsScreens.text(c, "", 12, false);
        time.setTextColor(WidgetKit.sub());
        time.setGravity(Gravity.CENTER);
        root.addView(time, new LinearLayout.LayoutParams(-1, -2));

        // los botones: anterior, pausar o seguir, siguiente
        LinearLayout row = new LinearLayout(c);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER);
        row.setBackground(Ui.fill(c,0x18ffffff,999,false));
        row.setPadding(dp(12),0,dp(12),0);
        row.addView(round("prev", 52, false, v -> ask("prev", 0)));
        playBtn = round("play", 66, true, v -> { playing = !playing; drawPlay(); ask("playpause", 0); });
        LinearLayout.LayoutParams pl = new LinearLayout.LayoutParams(dp(66), dp(66));
        pl.leftMargin = dp(22); pl.rightMargin = dp(22);
        row.addView(playBtn, pl);
        row.addView(round("next", 52, false, v -> ask("next", 0)));
        LinearLayout.LayoutParams rl = new LinearLayout.LayoutParams(-2, -2);
        rl.topMargin = dp(10);
        root.addView(row, rl);

        status = OsScreens.text(c, "", 13, false);
        status.setTextColor(WidgetKit.sub());
        status.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams sl = new LinearLayout.LayoutParams(-1, -2);
        sl.topMargin = dp(12);
        android.widget.ScrollView message=new android.widget.ScrollView(c);
        OsScreens.scrollCue(message);
        message.addView(status);
        root.addView(message, sl);

        Link.music = this::fromMac;
        show(Link.I.isConnected()?Link.macMusic:null);
        ui.post(poll);
        ui.post(tick);
    }

    View view() { return root; }

    void recolor() {
        ((GradientDrawable)barFill.getBackground()).setColor(WidgetKit.ACCENT);
        GradientDrawable bg=new GradientDrawable();
        bg.setShape(GradientDrawable.OVAL);
        bg.setColor(WidgetKit.ACCENT);
        playBtn.setBackground(WidgetKit.hover(c,bg,33f));
        drawPlay();
        barFill.invalidate();
    }
    void active(boolean value) {
        ui.removeCallbacks(poll); ui.removeCallbacks(tick);
        if(value && open) { ui.post(poll);ui.post(tick); }
    }
    void dispose() { open = false; if (Link.music != null) Link.music = null; ui.removeCallbacksAndMessages(null); }

    private void ask(String cmd, double at) {
        if (!Link.I.isConnected()) { show(null); return; }
        try {
            JSONObject o = new JSONObject().put("type", "music").put("msg", cmd == null ? "status" : cmd);
            if (cmd != null && !app.isEmpty()) o.put("game", app);   // (a cuál de las dos)
            if ("seek".equals(cmd)) o.put("off", at);
            Link.I.send(o.toString());
        } catch (Exception e) { OsLog.fallo(e); }
    }

    private void fromMac(JSONObject o) {
        if (!open) return;
        show(o);
    }

    private void show(JSONObject o) {
        String st = o == null ? "" : o.optString("state");
        boolean has = "playing".equals(st) || "paused".equals(st);
        if (o == null) status.setText(Link.I.isConnected() ? I18n.host("Preguntando a la Mac…") : I18n.host("Conectá la Mac para ver qué está sonando."));
        else if ("windows".equals(o.optString("os")) && o.has("err"))
            status.setText(I18n.english()?"Windows media controls unavailable":"Controles multimedia de Windows no disponibles");
        else if ("windows".equals(o.optString("os")) && !has)
            status.setText(I18n.english()?"Play something on your PC":"Reproducí algo en la PC");
        else if ("permiso".equals(st)) status.setText(String.format(I18n.host("La Mac necesita permiso para manejar %s: aceptalo en la Mac (Ajustes del Sistema › Privacidad y seguridad › Automatización)."), o.optString("app")));
        else if (!has) status.setText(I18n.host("Abrí Spotify o Música en tu Mac y poné algo."));
        else status.setText(String.format(I18n.host("Sonando en tu Mac, en %s"), "Music".equals(o.optString("app")) ? I18n.t("Música") : o.optString("app")));
        int size=dp(has?188:142);
        if(art.getLayoutParams().width!=size) art.setLayoutParams(new android.widget.FrameLayout.LayoutParams(size,size,Gravity.CENTER));
        if (!has) {
            title.setText(I18n.t("Nada sonando"));
            artist.setText("");
            dur = 0; pos = 0; playing = false;
            setArt("");
        } else {
            app = o.optString("app");
            title.setText(o.optString("title"));
            String a = o.optString("artist"), al = o.optString("album");
            artist.setText(al.isEmpty() ? a : a + " — " + al);
            playing = "playing".equals(st);
            dur = o.optDouble("dur", 0); pos = o.optDouble("pos", 0); gotAt = System.currentTimeMillis();
            setArt(o.optString("art"));
        }
        drawPlay();
        drawTime();
    }

    private void drawPlay() { playBtn.setForeground(Icons.of(c, playing ? "pause" : "play", 30, WidgetKit.ON_ACCENT)); }

    private void drawTime() {
        double p = pos + (playing ? (System.currentTimeMillis() - gotAt) / 1000.0 : 0);
        if (dur > 0) p = Math.min(p, dur);
        int w = bar.getWidth();
        android.view.ViewGroup.LayoutParams lp = barFill.getLayoutParams();
        int fw = dur > 0 && w > 0 ? (int) (w * p / dur) : 0;
        if (lp.width != fw) { lp.width = fw; barFill.setLayoutParams(lp); }
        time.setText(dur > 0 ? mmss(p) + "  ·  " + mmss(dur) : "");
    }

    private static String mmss(double s) { int t = (int) s; return (t / 60) + ":" + String.format(java.util.Locale.US, "%02d", t % 60); }

    /** La tapa del disco (Spotify da su dirección; Música no: queda el ícono). */
    private void setArt(String url) {
        if (url.equals(artUrl)) return;
        artUrl = url;
        if (url.isEmpty()) { art.setImageBitmap(null); art.setForeground(Icons.of(c, "music", 54, WidgetKit.sub())); return; }
        new Thread(() -> {
            try {
                java.net.HttpURLConnection h = (java.net.HttpURLConnection) new java.net.URL(url).openConnection();
                h.setConnectTimeout(8000); h.setReadTimeout(8000);
                try (java.io.InputStream in = h.getInputStream()) {
                    Bitmap b = BitmapFactory.decodeStream(in);
                    ui.post(() -> { if (url.equals(artUrl) && b != null) { art.setImageBitmap(b); art.setForeground(null); } });
                }
            } catch (Exception e) { OsLog.fallo(e); }
        }, "musica-tapa").start();
    }

    private TextView round(String icon, int sizeDp, boolean primary, View.OnClickListener click) {
        TextView b = new TextView(c);
        GradientDrawable g = new GradientDrawable();
        g.setShape(GradientDrawable.OVAL);
        g.setColor(primary ? WidgetKit.ACCENT : Color.TRANSPARENT);
        b.setBackground(WidgetKit.hover(c, g, sizeDp / 2f));
        b.setContentDescription(icon.equals("prev")?(I18n.english()?"Previous":"Anterior"):
                icon.equals("next")?(I18n.english()?"Next":"Siguiente"):(I18n.english()?"Play or pause":"Reproducir o pausar"));
        b.setForeground(Icons.of(c, icon, primary ? 30 : 24, primary ? WidgetKit.ON_ACCENT : WidgetKit.text()));
        b.setForegroundGravity(Gravity.CENTER);
        b.setClickable(true);
        b.setOnClickListener(click);
        b.setLayoutParams(new LinearLayout.LayoutParams(dp(sizeDp), dp(sizeDp)));
        return b;
    }

    private int dp(float v) { return WidgetKit.dp(c, v); }
}
