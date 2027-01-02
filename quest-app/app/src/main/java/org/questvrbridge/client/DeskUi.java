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
        /** Tamaño real del video, sin el relleno del decodificador. */
        void onVideoSize(int width, int height);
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
            @Override public void onSize(int w, int h) {
                root.post(() -> {
                    if(disposed || w<=0 || h<=0) return;
                    frame.setAspect(w / (float) h);
                    host.onVideoSize(w,h);
                });
            }
        };
        // The VirtualDisplay only handles input and connection messages.
        // The video has its own Android Surface owned by the XR compositor.
        View video = new View(c);
        Link.I.desk.attach(null, dhost, true);
        VrActivity.nativeSetNativeDesk(true);
        frame.addView(video, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        Pointer.attach(video, Pointer.OPEN, (u, v, down, scroll) -> Link.I.send(Pointer.json("mouse", -1, u, v, down, scroll)));
        // el cartel mientras no hay imagen, en un vidrio como el resto de VRmin OS
        hint = new TextView(c);
        hint.setTextColor(WidgetKit.text());
        hint.setTextSize(20);
        hint.setLineSpacing(WidgetKit.dp(c,3),1f);
        hint.setTypeface(WidgetKit.MEDIUM);
        hint.setGravity(Gravity.CENTER);
        int pad = WidgetKit.dp(c, 32);
        hint.setPadding(pad, pad, pad, pad);
        android.graphics.drawable.GradientDrawable g = WidgetKit.panel(c);
        g.setCornerRadius(WidgetKit.dp(c, 36));
        hint.setBackground(g);
        hint.setMaxWidth(WidgetKit.dp(c,540));
        root.addView(hint,new FrameLayout.LayoutParams(-2,-2,Gravity.CENTER));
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
        dispose();
        Link.I.send("{\"type\":\"desk\",\"on\":false}");
        host.onDeskRect(false, 0, 0, 1, 1);
    }

    /** Se cambia por otra ventana de la pantalla de la Mac (otro tamaño): se va sin apagar la pantalla en la Mac. */
    private boolean disposed;
    void dispose() {
        if(disposed) return;
        disposed=true;
        root.removeCallbacks(checkSurface);
        Link.I.removeListener(this);
        VrActivity.nativeSetNativeDesk(false);
        Link.I.desk.detach();
    }

    /** Ancha o ultra ancha, si es la que elegiste */
    static void askShape(Context c) {
        float uw = c.getSharedPreferences("qvb", Context.MODE_PRIVATE).getFloat("ultrawide", 0f);
        if (uw > 0) Link.I.send("{\"type\":\"ultrawide\",\"aspect\":" + String.format(java.util.Locale.US, "%.4f", uw) + "}");
    }

    private final Runnable checkSurface = () -> paint(Link.I.state());

    @Override public void onState(JSONObject o) { root.post(() -> paint(o)); }

    @Override public void onConnection(boolean connected, String name) {
        root.post(() -> {
            if (connected) {
                sendCfg();
                Link.I.send("{\"type\":\"desk\",\"on\":true}");
                // (VRmin Host pudo reiniciarse, por ejemplo para abrir un juego con otra calidad: la forma se vuelve a pedir)
                askShape(root.getContext());
            }
            paint(Link.I.state());
        });
    }

    private void paint(JSONObject st) {
        if(disposed) return;
        root.removeCallbacks(checkSurface);
        String err = st == null ? "" : st.optString("deskErr");
        boolean show = st != null && Link.I.isConnected() && st.optBoolean("desk") && err.isEmpty();
        int state=VrActivity.nativeDeskStatus();
        boolean pending=show && state<=0;
        if(pending) {
            show=false;
            root.postDelayed(checkSurface, state<0?750:120);
        }
        hint.setText(pending && state==-1 ? (I18n.english()?"This headset does not support direct OpenXR video.":"Este visor no admite video directo de OpenXR.")
                : pending && state==-2 ? (I18n.english()?"Couldn’t start direct video. Retrying…":"No se pudo iniciar el video directo. Reintentando…")
                : !Link.I.isConnected() ? I18n.host("Conectate a tu Mac desde la app Mac.")
                : !err.isEmpty() && Link.I.windowsHost() ? (I18n.english() ? "Could not capture the Windows desktop. Check the display in Host." : "No se pudo capturar el escritorio de Windows. Revisá la pantalla en Host.")
                : !err.isEmpty() ? I18n.t("Falta el permiso de grabación de pantalla en la Mac (Ajustes del Sistema → Privacidad y seguridad)")
                : I18n.host("Conectando con la pantalla de la Mac…"));
        hint.setVisibility(show ? View.GONE : View.VISIBLE);
        if (show == showing) return;
        showing = show;
        frame.setVisibility(show ? View.VISIBLE : View.GONE);
        OsLog.i(show ? "Pantalla de la Mac: llegó la imagen" : "Pantalla de la Mac: sin imagen");
        report();
    }

    /// Le cuenta a la parte nativa dónde está la imagen (lo de alrededor queda transparente)
    private void report() {
        if(disposed) return;
        int W = root.getWidth(), H = root.getHeight();
        if (W <= 0 || H <= 0) return;
        host.onDeskRect(showing, frame.getLeft() / (float) W, frame.getTop() / (float) H, frame.getRight() / (float) W, frame.getBottom() / (float) H);
    }

    private void sendCfg() { sendCfg(root.getContext()); }
    /// (VRmin OS: con el ahorro de batería, hasta 72 cuadros por segundo: el visor va a 72 Hz y lo demás se decodificaba
    /// para nada)
    static int videoLimit(android.content.SharedPreferences p) {
        return Math.min(p.getInt("deskFps",60), p.getBoolean("saver",false) ? 72 : 120);
    }
    static void sendCfg(Context c) {
        android.content.SharedPreferences p = c.getSharedPreferences("qvb", Context.MODE_PRIVATE);
        int fps=videoLimit(p);
        Link.I.send("{\"type\":\"deskcfg\",\"maxw\":" + p.getInt("deskMaxW", 2560) + ",\"fps\":" + fps
                + ",\"mbps\":" + p.getInt("deskMbps", 20) + ",\"audio\":\"" + p.getString("deskAudio", "mac") + "\"}");
    }
}
