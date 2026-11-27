package org.questvrbridge.client;

import android.content.Context;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;

/**
 * El navegador de VRmin OS: una ventana de vidrio con la dirección arriba y la página abajo (el motor web del Quest).
 * Se escribe con el teclado del visor: en la dirección, o en el campo de la página que tocaste.
 */
final class BrowserApp {
    interface Host {
        void keyboard(KeyboardUi.Target target);
        /** Un video pasó a pantalla completa: la ventana toma su forma (ancho / alto); 0 = vuelve a como estaba */
        void videoShape(float aspect);
    }

    private static final String HOME = "file:///android_asset/start.html";   // (los accesos directos y la hora)
    private final WebView web;
    private final EditText address;
    private final View root;
    private final Host host;
    private final FrameLayout outer;          // (la ventana, y encima el video en pantalla completa)
    private View full; private WebChromeClient.CustomViewCallback fullCb;

    /** El de una computadora con Linux, con la versión de Chrome que trae el motor web del Quest */
    static String desktopAgent(String mobile) {
        java.util.regex.Matcher m = java.util.regex.Pattern.compile("Chrome/([0-9.]+)").matcher(mobile);
        String v = m.find() ? m.group(1) : "130.0.0.0";
        return "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/" + v + " Safari/537.36";
    }

    BrowserApp(Context c, Host host, String startUrl) {
        this.host = host;
        outer = new FrameLayout(c);
        web = new WebView(c);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setUseWideViewPort(true);
        s.setLoadWithOverviewMode(true);
        s.setSupportZoom(false);
        s.setMediaPlaybackRequiresUserGesture(false);
        // como el navegador del Quest: las páginas de computadora (Spotify, etc. no abren con un navegador «de celular»)
        s.setUserAgentString(desktopAgent(s.getUserAgentString()));
        s.setDatabaseEnabled(true);
        s.setJavaScriptCanOpenWindowsAutomatically(true);   // (los inicios de sesión que abren otra ventana: se abren acá)
        s.setSupportMultipleWindows(false);
        android.webkit.CookieManager.getInstance().setAcceptCookie(true);
        android.webkit.CookieManager.getInstance().setAcceptThirdPartyCookies(web, true);   // (iniciar sesión con Google, Facebook…)
        web.addJavascriptInterface(new Object() {   // (lo que suena en la página: solo lo cuenta, para el centro de control)
            @android.webkit.JavascriptInterface public void report(String json) { onMediaReport(json); }
        }, "vrminMedia");
        web.setBackgroundColor(Color.WHITE);
        web.setWebChromeClient(new WebChromeClient() {
            // la música y los videos protegidos (Spotify, Netflix…) piden permiso para el contenido protegido: sí
            @Override public void onPermissionRequest(android.webkit.PermissionRequest r) {
                for (String res : r.getResources())
                    if (android.webkit.PermissionRequest.RESOURCE_PROTECTED_MEDIA_ID.equals(res)) {
                        r.grant(new String[]{android.webkit.PermissionRequest.RESOURCE_PROTECTED_MEDIA_ID});
                        return;
                    }
                r.deny();
            }
            // pantalla completa de un video: el video ocupa toda la ventana (como en visionOS; la agrandás desde las esquinas)
            @Override public void onShowCustomView(View v, CustomViewCallback cb) {
                if (full != null) { cb.onCustomViewHidden(); return; }
                full = v; fullCb = cb;
                v.setBackgroundColor(Color.BLACK);
                v.setClipToOutline(true);
                v.setOutlineProvider(new android.view.ViewOutlineProvider() {
                    @Override public void getOutline(View x, android.graphics.Outline o) { o.setRoundRect(0, 0, x.getWidth(), x.getHeight(), WidgetKit.dp(c, 36)); }
                });
                outer.addView(v, new FrameLayout.LayoutParams(-1, -1));
                root.setVisibility(View.INVISIBLE);
                web.evaluateJavascript("(function(){var f=document.fullscreenElement,v=f&&f.tagName==='VIDEO'?f:(f&&f.querySelector('video'))||document.querySelector('video');"
                        + "return v&&v.videoWidth?v.videoWidth/v.videoHeight:0;})()", r -> {
                    try { float a = Float.parseFloat(r); if (a > 0.2f && a < 5f && full != null) host.videoShape(a); } catch (Exception ignored) { }
                });
            }
            @Override public void onHideCustomView() { leaveFull(); }
        });
        web.setWebViewClient(new WebViewClient() {
            @Override public boolean shouldOverrideUrlLoading(WebView v, WebResourceRequest r) {
                String sch = r.getUrl().getScheme();
                return sch == null || !(sch.equals("http") || sch.equals("https"));   // (solo páginas web)
            }
            @Override public void onPageStarted(WebView v, String url, android.graphics.Bitmap f) { if (!address.hasFocus()) address.setText(shortUrl(url)); }
            @Override public void onPageFinished(WebView v, String url) { v.evaluateJavascript(MEDIA_WATCH, null); }
        });
        // al tocar la página, el teclado escribe en ella
        web.setOnTouchListener((v, e) -> {   // (si el teclado está abierto, escribe en la página que tocaste)
            if (e.getAction() == android.view.MotionEvent.ACTION_UP) {
                LocalInput.last = LocalInput.web(web);   // (el teclado de la Mac escribe en la página que tocaste)
                if (KeyboardUi.local != null) KeyboardUi.local = LocalInput.last;
            }
            return false;
        });

        address = new EditText(c);
        address.setShowSoftInputOnFocus(false);   // (el teclado es el del visor)
        address.setSingleLine(true);
        address.setTextColor(WidgetKit.text());
        address.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        address.setGravity(Gravity.CENTER);
        address.setHint(I18n.t("Buscar o escribir una dirección"));
        address.setHintTextColor(WidgetKit.sub());
        address.setPadding(WidgetKit.dp(c, 16), 0, WidgetKit.dp(c, 16), 0);
        GradientDrawable ab = new GradientDrawable();
        ab.setColor(Color.argb(30, 255, 255, 255));
        ab.setCornerRadius(WidgetKit.dp(c, 20));
        address.setBackground(ab);
        address.setOnClickListener(v -> {
            address.setText(web.getUrl() == null ? "" : web.getUrl());
            address.selectAll();
            host.keyboard(LocalInput.edit(address, () -> { go(address.getText().toString()); host.keyboard(null); }));
        });

        LinearLayout bar = new LinearLayout(c);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.addView(HomeUi.round(c, "back", 40, Color.argb(30, 255, 255, 255), WidgetKit.text(), false, v -> { if (web.canGoBack()) web.goBack(); }),
                new LinearLayout.LayoutParams(WidgetKit.dp(c, 40), WidgetKit.dp(c, 40)));
        LinearLayout.LayoutParams al = new LinearLayout.LayoutParams(0, WidgetKit.dp(c, 40), 1f);
        al.leftMargin = WidgetKit.dp(c, 8);
        al.rightMargin = WidgetKit.dp(c, 8);
        bar.addView(address, al);
        bar.addView(HomeUi.round(c, "room", 40, Color.argb(30, 255, 255, 255), WidgetKit.text(), false, v -> web.loadUrl(HOME)),
                new LinearLayout.LayoutParams(WidgetKit.dp(c, 40), WidgetKit.dp(c, 40)));
        View gap = new View(c);
        bar.addView(gap, new LinearLayout.LayoutParams(WidgetKit.dp(c, 8), 1));
        bar.addView(HomeUi.round(c, "keyboard", 40, Color.argb(30, 255, 255, 255), WidgetKit.text(), false, v -> host.keyboard(LocalInput.web(web))),
                new LinearLayout.LayoutParams(WidgetKit.dp(c, 40), WidgetKit.dp(c, 40)));

        LinearLayout col = new LinearLayout(c);
        col.setOrientation(LinearLayout.VERTICAL);
        col.addView(bar, new LinearLayout.LayoutParams(-1, -2));
        FrameLayout page = new FrameLayout(c);
        page.setClipToOutline(true);
        GradientDrawable pg = new GradientDrawable();
        pg.setColor(Color.WHITE);
        pg.setCornerRadius(WidgetKit.dp(c, 22));
        page.setBackground(pg);
        page.addView(web, new FrameLayout.LayoutParams(-1, -1));
        LinearLayout.LayoutParams pl = new LinearLayout.LayoutParams(-1, 0, 1f);
        pl.topMargin = WidgetKit.dp(c, 10);
        col.addView(page, pl);
        root = OsScreens.window(c, I18n.t("Navegador"), col, false);
        outer.addView(root, new FrameLayout.LayoutParams(-1, -1));
        go(startUrl == null || startUrl.isEmpty() ? HOME : startUrl);
    }

    // ---------------------------------------------------------------- lo que se está reproduciendo
    /** Lo que suena en el navegador (como «Ahora suena» en el centro de control de visionOS). */
    static final class Media {
        String title = "", artist = "", art = ""; boolean playing; android.graphics.Bitmap image;
    }
    private Media media;                  // (null = no suena nada)
    private Runnable onMedia = () -> { };

    /** Cada segundo, la página cuenta qué suena (los datos que la misma página le da al sistema: título, artista y tapa). */
    private static final String MEDIA_WATCH = "(function(){if(window.__vrm)return;window.__vrm=1;var last='';"
            + "setInterval(function(){try{var ms=navigator.mediaSession,md=ms&&ms.metadata,els=document.querySelectorAll('audio,video'),pl=false,n=0;"
            + "for(var i=0;i<els.length;i++){if(els[i].duration>0)n++;if(!els[i].paused&&!els[i].ended)pl=true;}"
            + "if(ms&&ms.playbackState==='playing')pl=true;if(ms&&ms.playbackState==='paused')pl=false;"
            + "var art='';if(md&&md.artwork&&md.artwork.length)art=md.artwork[md.artwork.length-1].src;"
            + "var o=JSON.stringify({t:md?md.title:'',a:md?md.artist:'',art:art,p:pl,has:!!(md&&md.title)||n>0});"
            + "if(o!==last){last=o;vrminMedia.report(o);}}catch(e){}},1000);})();";

    /** Los botones de la página (Spotify, YouTube…), y si no los hay, el video o el audio directamente. */
    private static final String MEDIA_CTRL = "(function(a){var s={toggle:['[data-testid=\"control-button-playpause\"]','.ytp-play-button','button[aria-label*=\"Pause\" i]','button[aria-label*=\"Play\" i]'],"
            + "next:['[data-testid=\"control-button-skip-forward\"]','.ytp-next-button','button[aria-label*=\"Next\" i]'],"
            + "prev:['[data-testid=\"control-button-skip-back\"]','.ytp-prev-button','button[aria-label*=\"Previous\" i]']}[a];"
            + "for(var i=0;i<s.length;i++){var b=document.querySelector(s[i]);if(b){b.click();return;}}"
            + "if(a==='toggle'){var e=document.querySelector('video,audio');if(e){if(e.paused)e.play();else e.pause();}}})";

    private void onMediaReport(String json) {   // (hilo del motor web)
        try {
            org.json.JSONObject o = new org.json.JSONObject(json);
            Media m = null;
            if (o.optBoolean("has")) {
                m = new Media();
                m.title = o.optString("t"); m.artist = o.optString("a"); m.art = o.optString("art"); m.playing = o.optBoolean("p");
                if (m.title.isEmpty()) m.title = web.getTitle() == null ? "" : web.getTitle();
                Media old = media;
                if (old != null && old.art.equals(m.art)) m.image = old.image;
                else if (m.art.startsWith("https://")) loadArt(m);
            }
            final Media fm = m;
            root.post(() -> { media = fm; onMedia.run(); });
        } catch (Exception ignored) { }
    }

    private void loadArt(Media m) {
        new Thread(() -> {
            try {
                java.net.HttpURLConnection h = (java.net.HttpURLConnection) new java.net.URL(m.art).openConnection();
                h.setConnectTimeout(5000); h.setReadTimeout(5000);
                try (java.io.InputStream in = h.getInputStream()) {
                    android.graphics.Bitmap b = android.graphics.BitmapFactory.decodeStream(in);
                    if (b != null) b = android.graphics.Bitmap.createScaledBitmap(b, 160, 160 * b.getHeight() / Math.max(1, b.getWidth()), true);
                    final android.graphics.Bitmap fb = b;
                    root.post(() -> { m.image = fb; if (media == m) onMedia.run(); });
                }
            } catch (Exception ignored) { }
        }, "vrmin-tapa").start();
    }

    Media media() { return media; }
    void onMedia(Runnable r) { onMedia = r; }
    /** "toggle", "next" o "prev" */
    void mediaControl(String action) { web.evaluateJavascript(MEDIA_CTRL + "('" + action + "')", null); }

    View view() { return outer; }

    private void leaveFull() {
        if (full == null) return;
        outer.removeView(full);
        full = null;
        root.setVisibility(View.VISIBLE);
        WebChromeClient.CustomViewCallback cb = fullCb; fullCb = null;
        host.videoShape(0);
        if (cb != null) cb.onCustomViewHidden();
    }
    String url() { return web.getUrl(); }
    void destroy() { leaveFull(); web.stopLoading(); web.destroy(); }

    /** Una dirección, o si no parece una, una búsqueda. */
    private void go(String q) {
        q = q.trim();
        if (q.isEmpty()) return;
        String url;
        if (q.startsWith("http://") || q.startsWith("https://")) url = q;
        else if (!q.contains(" ") && q.contains(".")) url = "https://" + q;
        else url = "https://duckduckgo.com/?q=" + android.net.Uri.encode(q);
        address.clearFocus();
        address.setText(shortUrl(url));
        web.loadUrl(url);
    }

    private static String shortUrl(String u) {
        if (u == null || u.startsWith("file:")) return "";
        String s = u.replaceFirst("^https?://(www\\.)?", "");
        return s.endsWith("/") ? s.substring(0, s.length() - 1) : s;
    }
}
