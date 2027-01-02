package org.questvrbridge.client;

import android.content.Context;
import android.graphics.Color;
import android.util.Base64;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;

import org.json.JSONObject;

import java.io.InputStream;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

/**
 * La pantalla de SteamVR para cambiar los controles, en el menú del juego. La da el SteamVR de la Mac, solo dentro de la
 * Mac: acá se escucha en la misma dirección (127.0.0.1:27062) y cada conexión de la página va y viene por la conexión con
 * la Mac (del otro lado, SteamVRPage en main.swift). Solo mientras está abierta.
 */
final class SteamVrPage {
    private static final int PORT = 27062;
    private static int next = 1;
    private final Map<Integer, Socket> open = new ConcurrentHashMap<>();
    private ServerSocket server;
    final WebView web;

    SteamVrPage(Context c) {
        web = new WebView(c);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setUseWideViewPort(true);
        s.setAllowFileAccess(false);
        s.setAllowContentAccess(false);
        web.setBackgroundColor(Color.BLACK);
        web.setWebViewClient(new WebViewClient() {
            @Override public boolean shouldOverrideUrlLoading(WebView v, android.webkit.WebResourceRequest r) {
                return !("127.0.0.1".equals(r.getUrl().getHost()) && r.getUrl().getPort() == PORT);   // (de ahí no se sale)
            }
        });
        Link.steamVr = this::fromMac;
        Thread t = new Thread(this::accept, "steamvr-pagina");
        t.start();
    }

    private void accept() {
        try (ServerSocket s = new ServerSocket(PORT, 16, InetAddress.getByName("127.0.0.1"))) {
            server = s;
            web.post(() -> {
                if (web.getWidth() > 0) web.setInitialScale(Math.max(1, web.getWidth() * 100 / 1600));   // (está hecha para 1600 de ancho)
                web.loadUrl("http://127.0.0.1:" + PORT + "/dashboard/controllerbinding.html");
            });
            while (true) {
                Socket c = s.accept();
                int id;
                synchronized (SteamVrPage.class) { id = next++; }
                open.put(id, c);
                new Thread(() -> read(id, c), "steamvr-pagina-" + id).start();
            }
        } catch (Exception e) { OsLog.i("SteamVR: " + e); }   // (también al cerrarla)
    }

    private void read(int id, Socket c) {
        byte[] b = new byte[16 << 10];
        try {
            InputStream in = c.getInputStream();
            for (int n; (n = in.read(b)) > 0; )
                Link.I.send("{\"type\":\"svr\",\"id\":" + id + ",\"text\":\"" + Base64.encodeToString(b, 0, n, Base64.NO_WRAP) + "\"}");
        } catch (Exception ignored) { }
        if (open.remove(id) != null) Link.I.send("{\"type\":\"svr\",\"id\":" + id + "}");
        try { c.close(); } catch (Exception ignored) { }
    }

    private void fromMac(JSONObject o) {
        int id = o.optInt("id");
        Socket c = open.get(id);
        if (c == null) return;
        try {
            if (o.has("text")) c.getOutputStream().write(Base64.decode(o.optString("text"), Base64.NO_WRAP));
            else { open.remove(id); c.close(); }
        } catch (Exception e) { try { c.close(); } catch (Exception ignored) { } }   // (read avisa)
    }

    void close() {
        Link.steamVr = null;
        try { if (server != null) server.close(); } catch (Exception ignored) { }
        for (Socket c : open.values()) try { c.close(); } catch (Exception ignored) { }
        web.destroy();
    }
}
