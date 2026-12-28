package org.questvrbridge.client;

import android.content.Context;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.ArrayDeque;
import java.util.LinkedHashMap;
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
    private WebView web;
    private final Context context;
    private final FrameLayout page;
    private final android.widget.ProgressBar progress;
    private final LinearLayout strip,tools;
    private final android.widget.HorizontalScrollView tabsView;
    private final android.widget.ScrollView library;
    private final BrowserLibrary store;
    private final ArrayList<Tab> tabs=new ArrayList<>();
    private final ArrayDeque<Tab> closedTabs=new ArrayDeque<>();
    private Tab active;
    private int zoom;
    private boolean desktop,disposed;
    private KeyboardUi.Target lastInput;
    private void keyboard(KeyboardUi.Target target) {
        if(target==null && LocalInput.last==lastInput) LocalInput.last=null;
        lastInput=target;host.keyboard(target);
    }
    void active(boolean visible) {
        if(disposed || web==null) return;
        if(visible) web.onResume(); else { persist(); web.onPause(); }
    }
    private static final class Tab {
        String url=HOME,title="";
        android.os.Bundle state;
        int scroll;
    }
    private String tr(String es,String en){ return I18n.english()?en:es; }
    private int dp(int n){return WidgetKit.dp(context,n);}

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
        context=c;
        store=new BrowserLibrary(c);
        desktop=store.prefs.getBoolean("desktop",true);
        zoom=store.prefs.getInt("zoom",100);
        address = new EditText(c);
        address.setShowSoftInputOnFocus(false);   // (el teclado es el del visor)
        OsScreens.field(c,address);
        address.setGravity(Gravity.CENTER_VERTICAL|Gravity.START);
        address.setHint(I18n.t("Buscar o escribir una dirección"));
        address.setOnClickListener(v -> {
            address.setText(HOME.equals(web.getUrl()) ? "" : web.getUrl());
            address.selectAll();
            keyboard(LocalInput.edit(address, () -> { go(address.getText().toString()); keyboard(null); }));
        });

        LinearLayout bar = new LinearLayout(c);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(WidgetKit.dp(c,6),WidgetKit.dp(c,4),WidgetKit.dp(c,6),WidgetKit.dp(c,4));
        bar.addView(HomeUi.round(c, "back", 44, Color.TRANSPARENT, WidgetKit.text(), false, v -> { if(libraryVisible())hideLibrary();else if (web.canGoBack()) web.goBack(); }),
                new LinearLayout.LayoutParams(WidgetKit.dp(c, 44), WidgetKit.dp(c, 44)));
        bar.getChildAt(0).setContentDescription(I18n.t("Atrás"));
        View forward=HomeUi.round(c,"chevron",44,Color.TRANSPARENT,WidgetKit.text(),false,
                v->{ if(web.canGoForward()) web.goForward(); });
        forward.setContentDescription(I18n.english()?"Forward":"Adelante");
        bar.addView(forward,WidgetKit.dp(c,44),WidgetKit.dp(c,44));
        LinearLayout.LayoutParams al = new LinearLayout.LayoutParams(0, WidgetKit.dp(c, 44), 1f);
        al.leftMargin = WidgetKit.dp(c, 8);
        al.rightMargin = WidgetKit.dp(c, 8);
        bar.addView(address, al);
        bar.addView(HomeUi.round(c, "room", 44, WidgetKit.track(), WidgetKit.text(), false, v -> go(HOME)),
                new LinearLayout.LayoutParams(WidgetKit.dp(c, 44), WidgetKit.dp(c, 44)));
        bar.getChildAt(bar.getChildCount()-1).setContentDescription(I18n.t("Inicio"));
        View gap = new View(c);
        bar.addView(gap, new LinearLayout.LayoutParams(WidgetKit.dp(c, 8), 1));
        bar.addView(HomeUi.round(c, "keyboard", 44, WidgetKit.track(), WidgetKit.text(), false, v -> keyboard(LocalInput.web(web))),
                new LinearLayout.LayoutParams(WidgetKit.dp(c, 44), WidgetKit.dp(c, 44)));

        bar.getChildAt(bar.getChildCount()-1).setContentDescription(I18n.t("Teclado"));
        LinearLayout col = new LinearLayout(c);
        col.setOrientation(LinearLayout.VERTICAL);
        col.addView(bar, new LinearLayout.LayoutParams(-1, -2));
        bar.addView(action("＋",tr("Nueva pestaña","New tab"),v->newTab(HOME)));
        bar.addView(action("•••",tr("Opciones","Options"),v->{if(libraryVisible()) hideLibrary();else showLibrary("menu");}));
        tabsView=new android.widget.HorizontalScrollView(c);
        tabsView.setHorizontalScrollBarEnabled(false);
        strip=new LinearLayout(c); tabsView.addView(strip);
        col.addView(tabsView,new LinearLayout.LayoutParams(-1,dp(44)));
        tools=new LinearLayout(c); tools.setVisibility(View.GONE); col.addView(tools);
        progress=new android.widget.ProgressBar(c,null,android.R.attr.progressBarStyleHorizontal);
        progress.setProgressTintList(android.content.res.ColorStateList.valueOf(WidgetKit.accentInk()));
        col.addView(progress,new LinearLayout.LayoutParams(-1,dp(3)));
        page = new FrameLayout(c);
        page.setClipToOutline(true);
        GradientDrawable pg = new GradientDrawable();
        pg.setColor(Color.WHITE);
        pg.setCornerRadius(WidgetKit.dp(c, 22));
        page.setBackground(pg);
        library=new android.widget.ScrollView(c);
        OsScreens.scrollCue(library);
        library.setVisibility(View.GONE);
        page.addView(library,new FrameLayout.LayoutParams(-1,-1));
        LinearLayout.LayoutParams pl = new LinearLayout.LayoutParams(-1, 0, 1f);
        pl.topMargin = WidgetKit.dp(c, 10);
        col.addView(page, pl);
        root = OsScreens.window(c, null, col, false);
        root.setAccessibilityPaneTitle(I18n.t("Navegador"));
        outer.addView(root, new FrameLayout.LayoutParams(-1, -1));
        for(String url:store.session()) { Tab t=new Tab(); t.url=url; tabs.add(t); }
        if(tabs.isEmpty()) newTab(BrowserLibrary.valid(startUrl)?startUrl:HOME);
        else switchTo(tabs.get(Math.min(tabs.size()-1,Math.max(0,store.prefs.getInt("index",0)))));
    }

    private WebView createWeb(Context c) {
        final WebView web = new WebView(c);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setUseWideViewPort(true);
        s.setLoadWithOverviewMode(true);
        s.setSupportZoom(true);
        s.setBuiltInZoomControls(true);
        s.setDisplayZoomControls(false);
        s.setTextZoom(zoom);
        s.setAllowFileAccess(false);
        s.setAllowContentAccess(false);
        s.setMediaPlaybackRequiresUserGesture(false);
        // como el navegador del Quest: las páginas de computadora (Spotify, etc. no abren con un navegador «de celular»)
        if(desktop) s.setUserAgentString(desktopAgent(s.getUserAgentString()));
        s.setDatabaseEnabled(true);
        s.setJavaScriptCanOpenWindowsAutomatically(false);
        s.setSupportMultipleWindows(false);
        android.webkit.CookieManager.getInstance().setAcceptCookie(true);
        android.webkit.CookieManager.getInstance().setAcceptThirdPartyCookies(web, true);   // (iniciar sesión con Google, Facebook…)
        web.addJavascriptInterface(new Object() {   // (lo que suena en la página: solo lo cuenta, para el centro de control)
            @android.webkit.JavascriptInterface public void report(String json) { if(json!=null && json.length()<16384) web.post(()->{if(BrowserApp.this.web==web) onMediaReport(json);}); }
        }, "vrminMedia");
        web.setBackgroundColor(Color.WHITE);
        web.setWebChromeClient(new WebChromeClient() {
            @Override public void onProgressChanged(WebView v,int percent) {
                if(v!=BrowserApp.this.web) return;
                progress.setProgress(percent); progress.setVisibility(percent>=100?View.INVISIBLE:View.VISIBLE);
            }
            @Override public void onReceivedTitle(WebView v,String title) {
                if(v==BrowserApp.this.web && title!=null) { active.title=title; paintTabs(); }
            }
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
                if(web!=BrowserApp.this.web || full != null) { cb.onCustomViewHidden(); return; }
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
            @Override public void onHideCustomView() { if(web==BrowserApp.this.web) leaveFull(); }
        });
        web.setWebViewClient(new WebViewClient() {
            @Override public boolean onRenderProcessGone(WebView v,android.webkit.RenderProcessGoneDetail detail) {
                if(v!=BrowserApp.this.web) return true;
                if(LocalInput.last==lastInput) LocalInput.last=null;
                if(KeyboardUi.local==lastInput) KeyboardUi.local=null;
                lastInput=null;
                BrowserApp.this.web=null;
                page.removeView(v);
                v.destroy();
                media=null;
                onMedia.run();
                BrowserApp.this.web=createWeb(context);
                page.addView(BrowserApp.this.web,0,new FrameLayout.LayoutParams(-1,-1));
                leaveFull();
                tools.removeAllViews();tools.setVisibility(View.VISIBLE);
                tools.addView(action(tr("Recuperar pestaña","Recover tab"),title(active),x->go(active.url)));
                return true;
            }
            @Override public boolean shouldOverrideUrlLoading(WebView v, WebResourceRequest r) {
                String sch = r.getUrl().getScheme();
                return sch == null || !(sch.equals("http") || sch.equals("https"));   // (solo páginas web)
            }
            @Override public void onReceivedError(WebView view,WebResourceRequest request,android.webkit.WebResourceError error) {
                if(!request.isForMainFrame() || view!=BrowserApp.this.web) return;
                progress.setVisibility(View.INVISIBLE);
                tools.removeAllViews();tools.setVisibility(View.VISIBLE);
                TextView reason=OsScreens.text(context,tr("No se pudo cargar la página","Could not load page"),14,false);
                tools.addView(reason,new LinearLayout.LayoutParams(0,-2,1));
                tools.addView(action(tr("Reintentar","Retry"),tr("Reintentar","Retry"),v->{tools.setVisibility(View.GONE);view.reload();}));
            }
            @Override public void onPageStarted(WebView v, String url, android.graphics.Bitmap f) { if(v!=BrowserApp.this.web) return;
                if(BrowserLibrary.valid(url) || HOME.equals(url)) active.url=url;
                if (!address.hasFocus()) address.setText(shortUrl(url));
                media=null; onMedia.run();
             }
            @Override public void onPageFinished(WebView v, String url) { if(v!=BrowserApp.this.web || !url.equals(v.getUrl())) return;
                restyleStart(); v.evaluateJavascript(MEDIA_WATCH, null);
                if(BrowserLibrary.valid(url)) {
                    active.url=url;
                    store.add("history",url,v.getTitle());
                }
                if(active.scroll>0) { int y=active.scroll; active.scroll=0; v.post(()->{if(v==BrowserApp.this.web)v.scrollTo(0,y);}); }
                persist(); paintTabs();
             }
        });
        // al tocar la página, el teclado escribe en ella
        web.setDownloadListener((url,agent,disposition,mime,length)->{
            if(web!=BrowserApp.this.web || !BrowserLibrary.valid(url)) return;
            String suggested=android.webkit.URLUtil.guessFileName(url,disposition,mime);
            String file=new java.io.File(suggested).getName().replaceAll("[\\\\/:*?<>|]","_");
            if(file.isEmpty() || file.startsWith(".")) return;
            tools.removeAllViews();tools.setVisibility(View.VISIBLE);
            TextView caption=OsScreens.text(context,file,14,false);
            caption.setMaxLines(2);
            caption.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
            tools.addView(caption,new LinearLayout.LayoutParams(0,-2,1));
            tools.addView(action(tr("Descargar","Download"),file,x->{
                try {
                    android.app.DownloadManager.Request req=new android.app.DownloadManager.Request(android.net.Uri.parse(url));
                    req.setTitle(file);
                    req.setDestinationInExternalPublicDir(android.os.Environment.DIRECTORY_DOWNLOADS,file);
                    req.setNotificationVisibility(android.app.DownloadManager.Request.VISIBILITY_VISIBLE_NOTIFY_COMPLETED);
                    context.getSystemService(android.app.DownloadManager.class).enqueue(req);
                    caption.setText(tr("En cola · Archivos › Descargas","Queued · Files › Downloads"));
                    x.setVisibility(View.GONE);
                } catch(RuntimeException e){ caption.setText(tr("No se pudo iniciar la descarga","Could not start download")); }
            }));
            tools.addView(action("×",I18n.t("Cerrar"),x->tools.setVisibility(View.GONE)));
        });
        web.setOnLongClickListener(v->{
            WebView.HitTestResult hit=web.getHitTestResult();
            if(hit==null || (hit.getType()!=WebView.HitTestResult.SRC_ANCHOR_TYPE && hit.getType()!=WebView.HitTestResult.SRC_IMAGE_ANCHOR_TYPE) ||
               !BrowserLibrary.valid(hit.getExtra())) return false;
            String url=hit.getExtra();
            tools.removeAllViews();tools.setVisibility(View.VISIBLE);
            tools.addView(action(tr("Abrir en otra pestaña","Open in new tab"),url,x->newTab(url)));
            tools.addView(action(tr("Leer luego","Read later"),url,x->{store.add("reading",url,shortUrl(url));tools.setVisibility(View.GONE);}));
            tools.addView(action("×",I18n.t("Cerrar"),x->tools.setVisibility(View.GONE)));
            return true;
        });
        web.setOnTouchListener((v, e) -> {   // (si el teclado está abierto, escribe en la página que tocaste)
            if (e.getAction() == android.view.MotionEvent.ACTION_UP) {
                lastInput=LocalInput.last = LocalInput.web(web);   // (el teclado de la Mac escribe en la página que tocaste)
                if (KeyboardUi.local != null) KeyboardUi.local = LocalInput.last;
            }
            return false;
        });

        return web;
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
            media = fm; onMedia.run();
        } catch (Exception e) { OsLog.fallo(e); }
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
            } catch (Exception e) { OsLog.fallo(e); }
        }, "vrmin-tapa").start();
    }

    Media media() { return media; }
    void onMedia(Runnable r) { onMedia = r; }
    /** "toggle", "next" o "prev" */
    void mediaControl(String action) { if(web!=null) web.evaluateJavascript(MEDIA_CTRL + "('" + action + "')", null); }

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
    void restyleStart() {
        if (HOME.equals(web.getUrl())) web.evaluateJavascript(
                "if(location.href==='file:///android_asset/start.html') document.documentElement.classList.toggle('light',"+WidgetKit.light+")",null);
    }

    String url() { return active==null?HOME:active.url; }
    void destroy() {
        if(disposed) return;
        disposed=true; persist(); releaseWeb();
    }
    private void releaseWeb() {
        if(web==null) return;
        tools.removeAllViews();
        if(LocalInput.last==lastInput) LocalInput.last=null;
        if(KeyboardUi.local==lastInput) KeyboardUi.local=null;
        lastInput=null;
        leaveFull();
        WebView old=web;
        if(address.hasFocus()) address.clearFocus();
        web=null;
        old.stopLoading(); old.removeJavascriptInterface("vrminMedia"); page.removeView(old); old.destroy();
        media=null; onMedia.run();
    }
    private TextView action(String label,String description,View.OnClickListener fn) {
        TextView t=OsScreens.text(context,label,16,true);
        t.setGravity(Gravity.CENTER); t.setContentDescription(description); t.setOnClickListener(fn);
        t.setMinWidth(dp(44)); t.setMinHeight(dp(42)); t.setSingleLine(true);
        t.setPadding(dp(10),0,dp(10),0); return t;
    }
    private void persist() {
        org.json.JSONArray urls=new org.json.JSONArray();
        for(Tab t:tabs) urls.put(t.url);
        store.prefs.edit().putString("tabs",urls.toString()).putInt("index",tabs.indexOf(active)).apply();
    }
    boolean shortcut(String key) {
        if(disposed || web==null || full!=null || key==null) return false;
        switch(key.toLowerCase(java.util.Locale.ROOT)) {
            case "l": hideLibrary();address.performClick();break;
            case "f": find();break;
            case "t": newTab(HOME);break;
            case "w": closeTab(active);break;
            case "r": hideLibrary();web.reload();break;
            case "[": hideLibrary();if(web.canGoBack())web.goBack();break;
            case "]": hideLibrary();if(web.canGoForward())web.goForward();break;
            case "d":
                if(BrowserLibrary.valid(active.url)) {
                    store.add("bookmarks",active.url,title(active));
                    showLibrary("bookmarks");
                }
                break;
            case "1":case "2":case "3":case "4":case "5":case "6":case "7":case "8":case "9":
                int i=key.charAt(0)-'1';
                if(i<tabs.size()) switchTo(tabs.get(i));
                break;
            default:return false;
        }
        return true;
    }
    private void newTab(String url) {
        if(tabs.size()>=20){ showLibrary("tabs");return; }
        Tab tab=new Tab(); tab.url=url; tabs.add(tab); switchTo(tab);
    }
    private void switchTo(Tab tab) {
        hideLibrary();
        tools.setVisibility(View.GONE);
        if(active==tab) return;
        if(web!=null) {
            active.scroll=web.getScrollY();
            active.state=new android.os.Bundle();
            web.saveState(active.state);
            if(active.state.size()==0) active.state=null;
            releaseWeb();
        }
        active=tab;address.clearFocus();keyboard(null);
        web=createWeb(context); page.addView(web,0,new FrameLayout.LayoutParams(-1,-1));
        address.setText(shortUrl(tab.url));
        if(tab.state==null || web.restoreState(tab.state)==null) go(tab.url);
        tab.state=null; paintTabs();persist();
    }
    private void closeTab(Tab tab) {
        int i=tabs.indexOf(tab);
        if(i<0) return;
        tabs.remove(i);
        if(!HOME.equals(tab.url)) {
            closedTabs.addFirst(tab);
            if(closedTabs.size()>5) closedTabs.removeLast();
        }
        if(active==tab) {
            if(tabs.isEmpty()) newTab(HOME);
            else switchTo(tabs.get(Math.min(i,tabs.size()-1)));
        } else {paintTabs();persist();}
    }
    private String title(Tab t) {
        if(HOME.equals(t.url)) return I18n.t("Inicio");
        return t.title.isEmpty()?shortUrl(t.url):t.title;
    }
    private void paintTabs() {
        strip.removeAllViews();
        for(Tab t:tabs) {
            LinearLayout chip=new LinearLayout(context);
            chip.setGravity(Gravity.CENTER_VERTICAL);
            OsScreens.selection(context,chip,t==active);
            TextView label=action(title(t),title(t),v->switchTo(t));
            label.setEllipsize(android.text.TextUtils.TruncateAt.END);
            if(active==t) label.setTextColor(WidgetKit.accentInk());
            chip.addView(label,new LinearLayout.LayoutParams(dp(146),-1));
            chip.addView(action("×",tr("Cerrar pestaña","Close tab"),v->closeTab(t)));
            strip.addView(chip,new LinearLayout.LayoutParams(-2,dp(42)));
            if(active==t) chip.post(()->{if(chip.getParent()!=null)tabsView.smoothScrollTo(Math.max(0,chip.getLeft()-dp(32)),0);});
        }
        strip.addView(action(web!=null && web.getProgress()<100?"×":"↻",tr("Detener o recargar","Stop or reload"),
            v->{ if(web.getProgress()<100)web.stopLoading();else web.reload(); }));
    }
    private boolean libraryVisible(){ return library.getVisibility()==View.VISIBLE; }
    private void hideLibrary(){
        library.setVisibility(View.GONE);
        if(web!=null)web.setVisibility(View.VISIBLE);
    }
    private void item(LinearLayout list,String label,Runnable run) {
        TextView b=OsScreens.button(context,label,false,v->run.run());
        b.setMaxLines(2);b.setEllipsize(android.text.TextUtils.TruncateAt.END);
        list.addView(b,OsScreens.fullRow(context,6));
    }
    private void showLibrary(String key) {
        tools.setVisibility(View.GONE);
        library.removeAllViews(); web.setVisibility(View.INVISIBLE); library.setVisibility(View.VISIBLE);
        library.setBackground(WidgetKit.panel(context));
        LinearLayout body=new LinearLayout(context); body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(dp(20),dp(12),dp(20),dp(20)); library.addView(body);
        boolean menu="menu".equals(key);
        item(body,menu?tr("Volver a la página","Back to page"):tr("‹ Opciones","‹ Options"),()->{if(menu)hideLibrary();else showLibrary("menu");});
        String[] keys={"tabs","bookmarks","reading","history"};
        String[] labels={tr("Pestañas","Tabs")+" · "+tabs.size()+"/20",tr("Favoritos","Favorites"),tr("Lista de lectura","Reading list"),tr("Historial","History")};
        for(int i=0;i<keys.length;i++) {
            String k=keys[i];
            if(menu) item(body,labels[i],()->showLibrary(k));
            else if(key.equals(k)) body.addView(OsScreens.section(context,labels[i]));
        }
        if(menu) {
            body.addView(OsScreens.note(context,tr("⌘L Dirección · ⌘T Nueva · ⌘W Cerrar · ⌘F Buscar · ⌘D Favorito · ⌘1–9 Pestañas",
                "⌘L Address · ⌘T New · ⌘W Close · ⌘F Find · ⌘D Bookmark · ⌘1–9 Tabs")));
            if(!closedTabs.isEmpty() && tabs.size()<20) item(body,tr("Reabrir pestaña cerrada","Reopen closed tab"),()->{
                Tab t=closedTabs.removeFirst();tabs.add(t);switchTo(t);
            });
            if(BrowserLibrary.valid(active.url)) {
                for(String k:new String[]{"bookmarks","reading"}) {
                    boolean saved=store.read(k).containsKey(active.url);
                    String label=k.equals("bookmarks")?labels[1]:labels[2];
                    item(body,(saved?"− ":"＋ ")+label,()->{
                        if(saved)store.remove(k,active.url);else store.add(k,active.url,title(active));
                        showLibrary("menu");
                    });
                }
                item(body,tr("Copiar enlace","Copy link"),()->{
                    context.getSystemService(android.content.ClipboardManager.class).setPrimaryClip(android.content.ClipData.newPlainText("URL",active.url)); hideLibrary();
                });
            }
            item(body,tr("Buscar en la página","Find on page"),this::find);
            item(body,desktop?tr("Usar versión móvil","Use mobile website"):tr("Usar versión de escritorio","Use desktop website"),()->{
                desktop=!desktop;store.prefs.edit().putBoolean("desktop",desktop).apply();
                String agent=WebSettings.getDefaultUserAgent(context);
                hideLibrary();web.getSettings().setUserAgentString(desktop?desktopAgent(agent):agent);
            });
            LinearLayout size=new LinearLayout(context);
            for(int step:new int[]{-10,0,10}) size.addView(action(step==0?zoom+"%":step<0?"A−":"A＋",step==0?tr("Restablecer","Reset"):"Zoom",v->{
                zoom=step==0?100:Math.max(60,Math.min(200,zoom+step));store.prefs.edit().putInt("zoom",zoom).apply();
                web.getSettings().setTextZoom(zoom);showLibrary("menu");
            }));
            body.addView(size);
        } else if(key.equals("tabs")) {
            for(Tab t:tabs)item(body,(active==t?"● ":"")+title(t),()->switchTo(t));
        } else {
            LinkedHashMap<String,String> entries=store.read(key);
            if(entries.isEmpty())body.addView(OsScreens.note(context,tr("Todavía no hay páginas.","No pages yet.")));
            for(String url:entries.keySet()) {
                LinearLayout line=new LinearLayout(context);
                TextView entry=action(entries.get(url)+" · "+shortUrl(url),url,v->{hideLibrary();go(url);});
                entry.setEllipsize(android.text.TextUtils.TruncateAt.END);
                line.addView(entry,new LinearLayout.LayoutParams(0,-2,1));
                line.addView(action("×",tr("Quitar","Remove"),v->{store.remove(key,url);showLibrary(key);}));
                body.addView(line);
            }
            if("history".equals(key) && !entries.isEmpty()) item(body,tr("Borrar historial","Clear history"),()->{
                body.removeAllViews();
                item(body,tr("Confirmar borrado","Confirm deletion"),()->{store.prefs.edit().remove(key).apply(); web.clearHistory();closedTabs.clear();for(Tab t:tabs)t.state=null;showLibrary("history");});
                item(body,I18n.t("Cancelar"),()->showLibrary("history"));
            });
        }
        library.scrollTo(0,0);
    }
    private void find() {
        hideLibrary(); tools.removeAllViews();tools.setVisibility(View.VISIBLE);
        EditText input=new EditText(context);OsScreens.field(context,input);input.setSingleLine(true);input.setShowSoftInputOnFocus(false);
        TextView count=OsScreens.text(context,"",14,false);
        web.setFindListener((i,n,done)->{if(done)count.setText(n==0?"0":(i+1)+"/"+n);});
        Runnable search=()->web.findAllAsync(input.getText().toString());
        input.setOnClickListener(v->keyboard(LocalInput.edit(input,search)));
        tools.addView(input,new LinearLayout.LayoutParams(0,dp(44),1));tools.addView(count);
        tools.addView(action("⌕",tr("Buscar","Find"),v->search.run()));
        tools.addView(action("↑",tr("Anterior","Previous"),v->web.findNext(false)));
        tools.addView(action("↓",tr("Siguiente","Next"),v->web.findNext(true)));
        tools.addView(action("×",I18n.t("Cerrar"),v->{web.clearMatches();web.setFindListener(null);tools.setVisibility(View.GONE);keyboard(null);}));
        input.performClick();
    }

    /** Una dirección, o si no parece una, una búsqueda. */
    private void go(String q) {
        hideLibrary(); tools.setVisibility(View.GONE); q = q.trim();
        if (q.isEmpty()) return;
        String url;
        if (HOME.equals(q)) url=HOME;
        else if (q.startsWith("http://") || q.startsWith("https://")) url = q;
        else if (!q.contains(" ") && q.contains(".")) url = "https://" + q;
        else url = "https://duckduckgo.com/?q=" + android.net.Uri.encode(q);
        if(!HOME.equals(url) && !BrowserLibrary.valid(url)) return;
        address.clearFocus();
        address.setText(shortUrl(url));
        active.url=url; web.loadUrl(url);
    }

    private static String shortUrl(String u) {
        if (u == null || u.startsWith("file:")) return "";
        String s = u.replaceFirst("^https?://(www\\.)?", "");
        return s.endsWith("/") ? s.substring(0, s.length() - 1) : s;
    }
}
