package org.questvrbridge.client;

import android.content.Context;
import android.graphics.Color;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.TextView;

import org.json.JSONObject;

/**
 * VRmin OS: la pantalla de la Mac como una ventana más (sin el menú viejo de VRmin adentro). Solo la imagen de la Mac;
 * mientras no llega, un cartel. Se mueve con su barra, se cierra con el puntito y cambia de tamaño con las esquinas.
 */
final class DeskUi implements Link.Listener {
    interface Host {
        /** Dónde está la imagen de la Mac dentro de la ventana (de 0 a 1), y si se ve. */
        void onDeskRect(boolean visible, float x0, float y0, float x1, float y1);
        /** La forma de la imagen de la Mac (ancho / alto), para que la ventana tome esa forma. */
        void onAspect(float aspect);
    }

    private final Host host;
    private final FrameLayout root;
    private final Ui.AspectFrame frame;
    private final TextView hint;
    private boolean showing = false;

    DeskUi(Context c, Host host) {
        this.host = host;
        root = new FrameLayout(c);
        root.setBackgroundColor(Color.TRANSPARENT);
        frame = new Ui.AspectFrame(c);
        frame.setVisibility(View.GONE);
        root.addView(frame, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT, Gravity.CENTER));
        final StreamDecoder.Host dhost = new StreamDecoder.Host() {
            @Override public void requestKey() { Link.I.send("{\"type\":\"deskkey\"}"); }
            @Override public void onSize(int w, int h) { root.post(() -> { frame.setAspect(w / (float) h); host.onAspect(w / (float) h); }); }
        };
        View video = VideoSurface.create(c, true, new VideoSurface.Callback() {
            @Override public void created(android.view.Surface s) { Link.I.desk.attach(s, dhost, true); VrActivity.nativeSetNativeDesk(true); }
            @Override public void destroyed() { VrActivity.nativeSetNativeDesk(false); Link.I.desk.detach(); }
        });
        frame.addView(video, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        Pointer.attach(video, Pointer.OPEN, (u, v, down, scroll) -> Link.I.send(Pointer.json("mouse", -1, u, v, down, scroll)));
        // el cartel mientras no hay imagen, en un vidrio como el resto de VRmin OS
        hint = new TextView(c);
        hint.setTextColor(WidgetKit.text());
        hint.setTextSize(22);
        hint.setGravity(Gravity.CENTER);
        int pad = WidgetKit.dp(c, 32);
        hint.setPadding(pad, pad, pad, pad);
        android.graphics.drawable.GradientDrawable g = WidgetKit.panel(c);
        g.setCornerRadius(WidgetKit.dp(c, 36));
        hint.setBackground(g);
        root.addView(hint, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        frame.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> report());
        paint(Link.I.state());
    }

    View view() { return root; }

    void start() {
        Link.I.addListener(this);
        if (Link.I.isConnected()) { sendCfg(); Link.I.send("{\"type\":\"desk\",\"on\":true}"); }
        OsLog.i("Pantalla de la Mac abierta (conectada: " + Link.I.isConnected() + ")");
    }

    void stop() {
        Link.I.removeListener(this);
        Link.I.send("{\"type\":\"desk\",\"on\":false}");
        host.onDeskRect(false, 0, 0, 1, 1);
    }

    /** Se cambia por otra ventana de la pantalla de la Mac (otro tamaño): se va sin apagar la pantalla en la Mac. */
    void dispose() { Link.I.removeListener(this); }

    @Override public void onState(JSONObject o) { root.post(() -> paint(o)); }

    @Override public void onConnection(boolean connected, String name) {
        root.post(() -> {
            if (connected) { sendCfg(); Link.I.send("{\"type\":\"desk\",\"on\":true}"); }
            paint(Link.I.state());
        });
    }

    private void paint(JSONObject st) {
        String err = st == null ? "" : st.optString("deskErr");
        boolean show = st != null && Link.I.isConnected() && st.optBoolean("desk") && err.isEmpty();
        hint.setText(!Link.I.isConnected() ? I18n.t("Conectate a tu Mac desde la app Mac.")
                : !err.isEmpty() ? I18n.t("Falta el permiso de grabación de pantalla en la Mac (Ajustes del Sistema → Privacidad y seguridad)")
                : I18n.t("Conectando con la pantalla de la Mac…"));
        hint.setVisibility(show ? View.GONE : View.VISIBLE);
        if (show == showing) return;
        showing = show;
        frame.setVisibility(show ? View.VISIBLE : View.GONE);
        OsLog.i(show ? "Pantalla de la Mac: llegó la imagen" : "Pantalla de la Mac: sin imagen");
        report();
    }

    /// Le cuenta a la parte nativa dónde está la imagen (lo de alrededor queda transparente)
    private void report() {
        int W = root.getWidth(), H = root.getHeight();
        if (W <= 0 || H <= 0) return;
        host.onDeskRect(showing, frame.getLeft() / (float) W, frame.getTop() / (float) H, frame.getRight() / (float) W, frame.getBottom() / (float) H);
    }

    private void sendCfg() { sendCfg(root.getContext()); }
    /// (VRmin OS: con el ahorro de batería, hasta 72 cuadros por segundo: el visor va a 72 Hz y lo demás se decodificaba
    /// para nada)
    static void sendCfg(Context c) {
        android.content.SharedPreferences p = c.getSharedPreferences("qvb", Context.MODE_PRIVATE);
        int fps = p.getInt("deskFps", 90);
        if (p.getBoolean("saver", true)) fps = Math.min(fps, 72);
        Link.I.send("{\"type\":\"deskcfg\",\"maxw\":" + p.getInt("deskMaxW", 2560) + ",\"fps\":" + fps
                + ",\"mbps\":" + p.getInt("deskMbps", 20) + ",\"audio\":\"" + p.getString("deskAudio", "mac") + "\"}");
    }
}
