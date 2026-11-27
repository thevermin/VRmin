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
    interface Host { void keyboard(KeyboardUi.Target target); }

    private static final String HOME = "file:///android_asset/start.html";   // (los accesos directos y la hora)
    private final WebView web;
    private final EditText address;
    private final View root;

    BrowserApp(Context c, Host host, String startUrl) {
        web = new WebView(c);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setUseWideViewPort(true);
        s.setLoadWithOverviewMode(true);
        s.setSupportZoom(false);
        s.setMediaPlaybackRequiresUserGesture(false);
        web.setBackgroundColor(Color.WHITE);
        web.setWebChromeClient(new WebChromeClient());
        web.setWebViewClient(new WebViewClient() {
            @Override public boolean shouldOverrideUrlLoading(WebView v, WebResourceRequest r) {
                String sch = r.getUrl().getScheme();
                return sch == null || !(sch.equals("http") || sch.equals("https"));   // (solo páginas web)
            }
            @Override public void onPageStarted(WebView v, String url, android.graphics.Bitmap f) { if (!address.hasFocus()) address.setText(shortUrl(url)); }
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
        go(startUrl == null || startUrl.isEmpty() ? HOME : startUrl);
    }

    View view() { return root; }
    String url() { return web.getUrl(); }
    void destroy() { web.stopLoading(); web.destroy(); }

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
