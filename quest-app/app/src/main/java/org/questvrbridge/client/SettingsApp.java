package org.questvrbridge.client;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.text.Editable;
import android.text.TextWatcher;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.text.Normalizer;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * VRmin OS: la app Ajustes, como la de visionOS: a la izquierda el buscador y las secciones; a la derecha, lo de la
 * sección. En cada sección primero lo simple (elecciones tipo «Ahorro · Equilibrada · Máxima») y abajo «Avanzado»,
 * que abre adentro las páginas completas de VRmin (las de siempre, que ya funcionan). El buscador entiende palabras
 * parecidas (sinónimos, sin tildes y con errores de tipeo chicos).
 */
final class SettingsApp {
    interface Host {
        EnergyHistory history();
        String workspace(int slot,boolean save);
        void arrange(boolean undo);
        SharedPreferences prefs();
        MenuUi.Host menuHost();
        void setEnvironment(int env);
        void setOpacity(float a);
        void setRealHands(boolean on);
        void setDeskQuality(int maxW, int fps);
        boolean portalOn();
        void setPortal(boolean on);
        boolean widgetOn(String file);
        void setWidget(String file, boolean on);
        void openMacApp();
        void report();
        void setAccent(int i);
        void setSaver(boolean on);
        void setLight(boolean on);
        void quitApp();
        void refresh();
        Boolean guion();   // el guion para grabar: prendido o no (null: no hay ninguno)
        void setGuion(boolean on);
        void showTips();   // los consejos de bienvenida y de las ventanas, otra vez
    }

    private static final String[] SECTIONS = {"General", "Mac", "Juegos", "Ventanas", "Manos y controles", "Comodidad", "Apariencia", "Energía", "Acerca de"};
    private static final String[] ICONS = {"sliders", "laptop", "gamepad", "window", "hand", "comfort", "palette", "battery", "help"};

    /** Una opción que se puede buscar: en qué sección está, su nombre, palabras extra y (si tiene) su página completa. */
    private static final class Entry {
        final int section; final String title, words, page;
        Entry(int section, String title, String words, String page) { this.section = section; this.title = title; this.words = words; this.page = page; }
    }
    private static final Entry[] ENTRIES = {
            new Entry(0, "Idioma", "language ingles español english", null),
            new Entry(0, "Mostrar teclado", "teclado real visible fisico keyboard passthrough", null),
            new Entry(0, "Abrir el teclado solo", "teclado escribir campo keyboard", null),
            new Entry(0, "Solo por cable USB-C", "cable usb wifi conexion red", null),
            new Entry(7, "Ahorro de batería", "bateria energia carga duracion consumo hz", null),
            new Entry(1, "Calidad de la pantalla de la Mac", "calidad nitidez resolucion fps fluidez escritorio", null),
            new Entry(1, "Conexión con la Mac", "conectar emparejar codigo red mac", null),
            new Entry(1, "Video y sonido", "ancho pixeles mbps sonido codec monitores", "desk"),
            new Entry(6, "Imagen y filtros", "brillo contraste saturacion calidez filtro noche cine vivido", "image"),
            new Entry(2, "SGSR para juegos VR", "reescalado nitidez", null),
            new Entry(2, "Calidad de los juegos", "juegos calidad hz fps mbps foveated escala campo de vision index vive", "games"),
            new Entry(3, "Espacios de trabajo", "guardar recuperar ordenar grupos alinear trackpad workspaces save load arrange", null),
            new Entry(7, "Consumo y autonomía", "temperatura historial minuto estimacion thermal runtime battery history rate", null),
            new Entry(3, "Cine", "cine cinema focus atenuar fondo ventana concentración", null),
            new Entry(5, "Reposo de lectura", "reposo batería mac energia reading rest power", null),
            new Entry(6, "Brillo por espacio", "brillo ambiente brightness environment", null),
            new Entry(3, "Tamaño automático", "alejar acercar tamaño distancia escala ventana size distance scale", null),
            new Entry(6, "Transparencia de las ventanas", "transparencia opacidad vidrio ventanas", null),
            new Entry(4, "Ver tus manos reales", "manos reales seguimiento tracking camara", null),
            new Entry(4, "Seguimiento de manos", "manos tracking seguimiento", null),
            new Entry(4, "Gestos", "gestos pellizco sin controles jugar con las manos", "gestures"),
            new Entry(5, "Tu altura", "altura sentado de pie parado piso", "height"),
            new Entry(4, "Mirar y pellizcar", "mirar pellizcar vista ojos mirada apuntar sin laser gaze eye", null),
            new Entry(6, "Modo claro u oscuro", "modo claro oscuro tema blanco negro dark light", null),
            new Entry(5, "Reducir movimiento", "animación mareo motion comfort", null),
            new Entry(6, "Luz de la pantalla", "iluminación ambiente mac reflejo glow screen light", null),
            new Entry(6, "Reflejos en el lago", "agua aurora ventanas reflections lake", null),
            new Entry(6, "Color", "color acento ambar azul verde rosa violeta tema laser puntero rgb hex hexadecimal personalizado custom wheel rueda", null),
            new Entry(7, "Indicador de rendimiento", "rendimiento fps mbps demora indicador estadisticas", null),
            new Entry(7, "Energía", "temperatura calor batería consumo historial energy battery thermal", null),
            new Entry(8, "Ayuda", "ayuda tutoriales como se usa", null),
            new Entry(8, "Algo anda mal", "reporte error problema falla bug registros", null),
            new Entry(8, "Cerrar VRmin", "cerrar salir quit", null),
    };
    // palabras parecidas: buscar cualquiera de un grupo encuentra las demás
    private static final String[][] SYN = {
            {"brillo", "luz", "oscuro", "claro", "contraste", "color", "colores", "filtro", "saturacion", "calidez", "imagen", "brightness"},
            {"calidad", "nitidez", "resolucion", "definicion", "pixeles", "borroso", "nitido", "quality", "resolution", "sharp"},
            {"fps", "fluidez", "cuadros", "hz", "lag", "delay", "demora", "latencia", "lento", "tirones", "rendimiento", "performance"},
            {"mbps", "wifi", "red", "internet", "bitrate", "senal", "conexion", "cable", "usb"},
            {"sonido", "audio", "volumen", "parlantes", "auriculares", "musica", "sound", "volume"},
            {"manos", "mano", "hand", "hands", "dedos", "seguimiento", "tracking"},
            {"gestos", "pellizco", "pinch", "gesture", "gesto"},
            {"laser", "puntero", "rayo", "pointer", "apuntar"},
            {"altura", "sentado", "parado", "pie", "piso", "height"},
            {"portal", "cuarto", "real", "afuera", "passthrough", "mundo", "habitacion"},
            {"lugar", "sala", "fondo", "ambiente", "paisaje", "entorno", "environment", "place"},
            {"transparencia", "opacidad", "vidrio", "transparente"},
            {"idioma", "lenguaje", "ingles", "espanol", "language"},
            {"teclado", "escribir", "keyboard", "tipear"},
            {"3d", "profundidad", "relieve", "sbs", "estereo"},
            {"juego", "juegos", "steam", "game", "games", "jugar"},
            {"mac", "computadora", "pantalla", "escritorio", "monitor", "desktop", "ventanas"},
            {"ayuda", "tutorial", "tutoriales", "help"},
            {"reporte", "error", "problema", "falla", "bug", "anda", "mal"},
            {"cerrar", "salir", "quit"},
            {"controles", "joystick", "index", "vive", "control"},
            {"menu", "reloj", "palma", "muneca", "wrist"},
    };

    private final Context c;
    private final Host h;
    private final LinearLayout root, side, list;
    private final FrameLayout right;
    private final EditText search;
    private int section = 0;
    private String jumpTitle;
    private final int[] offsets = new int[SECTIONS.length];
    private ScrollView activeScroll;
    private int activeSection;
    private String page = null;   // la página completa abierta (Avanzado), o null
    private MenuUi legacy;
    private EnergyHistory.Card energy;
    void refreshEnergy() { if(energy!=null) energy.refresh(); }

    SettingsApp(Context c, Host h) {
        this.c = c; this.h = h;
        root = new LinearLayout(c);
        root.setOrientation(LinearLayout.HORIZONTAL);
        GradientDrawable g = WidgetKit.panel(c);
        g.setCornerRadius(dp(36));
        root.setBackground(g);
        root.setClipToOutline(true);
        side = new LinearLayout(c);
        OsScreens.sidebar(c,side,I18n.t("Ajustes"),"sliders");
        search = new EditText(c);
        search.setHint(I18n.t("Buscar"));
        OsScreens.field(c,search);
        search.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int d) { }
            @Override public void onTextChanged(CharSequence s, int a, int b, int d) { }
            @Override public void afterTextChanged(Editable e) { drawSide(); if (e.length() == 0) drawRight(); }
        });
        side.addView(search, new LinearLayout.LayoutParams(-1, dp(44)));
        list = new LinearLayout(c);
        list.setOrientation(LinearLayout.VERTICAL);
        ScrollView ls = new ScrollView(c);
        ls.setVerticalScrollBarEnabled(true);
        ls.setScrollbarFadingEnabled(false);
        ls.setVerticalFadingEdgeEnabled(true);
        ls.setFadingEdgeLength(Ui.dp(c,14));
        ls.addView(list);
        LinearLayout.LayoutParams lsl = new LinearLayout.LayoutParams(-1, 0, 1f);
        lsl.topMargin = dp(12);
        side.addView(ls, lsl);
        LinearLayout.LayoutParams column = new LinearLayout.LayoutParams(dp(256), -1);
        column.setMargins(dp(10),dp(10),0,dp(10));
        root.addView(side,column);
        right = new FrameLayout(c);
        root.addView(right, new LinearLayout.LayoutParams(0, -1, 1f));
        drawSide();
        drawRight();
    }

    View view() { return root; }

    /** Algo cambió (por ejemplo, un ajuste desde otro lado): se vuelve a dibujar lo de la derecha (no las páginas completas). */
    void refresh() { if (page == null) drawRight(); }

    private TextView displayStats;
    private final Runnable updateDisplay=new Runnable(){
        public void run(){
            TextView row=displayStats;
            if(row==null) return;
            if(row.isShown() && !VrActivity.isGamingForSettings()) {
                try {
                    boolean en=I18n.english();
                    org.json.JSONObject stats=new org.json.JSONObject(VrActivity.nativeWidgetStats());
                    org.json.JSONObject st=Link.I.state();
                    int hz=st==null?0:st.optInt("macHz");
                    String text=(en?"Headset ":"Visor ")+stats.optInt("hz")+" Hz"+
                        (Link.I.isConnected()?" · Mac "+(hz>0?hz+" Hz":"—")+" · "+stats.optInt("received")+" "+(en?"received":"recibidos")+" · "+stats.optInt("macFps")+" FPS "+(en?"decoded":"decodificados"):"");
                    if(!text.contentEquals(row.getText())) row.setText(text);
                }catch (Exception e) { OsLog.fallo(e); }
            }
            row.postDelayed(this,1000);
        }
    };
    private void stopDisplay(){
        if(displayStats!=null)displayStats.removeCallbacks(updateDisplay);
        displayStats=null;
    }
    void dispose() { stopDisplay(); if (legacy != null) { legacy.stop(); legacy = null; } }

    // ---------------------------------------------------------------- izquierda: secciones o resultados de búsqueda
    int selectedTab(){ return section; }
    int selectedOffset(){ return activeScroll==null?0:activeScroll.getScrollY(); }
    void restoreTab(int tab,int offset){
        section=tab;
        activeScroll=null;
        offsets[tab]=offset;
        drawSide();
        drawRight();
    }

    private void drawSide() {
        list.removeAllViews();
        String q = norm(search.getText().toString());
        if (q.isEmpty()) {
            for (int i = 0; i < SECTIONS.length; i++) {
                final int k = i;
                list.addView(sideRow(ICONS[i], I18n.t(SECTIONS[i]), i == section, v -> { section = k; openPage(null); }));
            }
            return;
        }
        List<Entry> res = find(q);
        if (res.isEmpty()) { TextView n = OsScreens.note(c, I18n.t("No encontré nada parecido.")); n.setPadding(dp(8), dp(8), 0, 0); list.addView(n); return; }
        for (Entry e : res) {
            list.addView(sideRow(ICONS[e.section], I18n.t(e.title), false, v -> {
                section = e.section;
                page=e.page;
                jumpTitle=page==null ? I18n.t(e.title) : null;
                search.setText(""); // afterTextChanged actualiza ambos paneles una sola vez.
            }));
        }
    }

    private View sideRow(String icon, String name, boolean on, View.OnClickListener click) {
        return OsScreens.navRow(c,icon,name,on,click);
    }

    // ---------------------------------------------------------------- derecha
    private void openPage(String p) {
        page = p;
        drawSide();
        drawRight();
    }

    private void drawRight() {
        if(activeScroll != null) offsets[activeSection]=activeScroll.getScrollY();
        activeScroll=null;
        stopDisplay(); energy=null;
        right.removeAllViews();
        if (legacy != null) { legacy.stop(); legacy = null; }
        if (page != null) {   // una página completa (Avanzado): con «‹ sección» arriba
            LinearLayout col = new LinearLayout(c);
            col.setOrientation(LinearLayout.VERTICAL);
            TextView back = OsScreens.button(c, I18n.t(SECTIONS[section]), false, v -> openPage(null));
            Ui.leadingIcon(back,"back",18,WidgetKit.text());
            LinearLayout.LayoutParams bl = OsScreens.fullRow(c,20);
            bl.leftMargin=dp(26);
            LinearLayout heading=new LinearLayout(c);
            heading.setGravity(Gravity.CENTER_VERTICAL);
            heading.addView(back);
            String name=page.equals("games")?"Calidad de los juegos":page.equals("height")?"Tu altura":
                    page.equals("desk")?"Video y sonido":page.equals("image")?"Imagen y filtros":"Gestos";
            TextView title=OsScreens.text(c,I18n.t(name),22,true);
            title.setAccessibilityHeading(true);
            title.setPadding(dp(16),0,dp(12),0);
            heading.addView(title,new LinearLayout.LayoutParams(0,-2,1f));
            col.addView(heading,bl);
            legacy = new MenuUi(c, h.menuHost(), true);
            View pv = legacy.embedSettings(page);
            legacy.start();
            if (pv.getParent() != null) ((ViewGroup) pv.getParent()).removeView(pv);
            col.addView(pv, new LinearLayout.LayoutParams(-1, 0, 1f));
            right.addView(col);
            return;
        }
        LinearLayout body = new LinearLayout(c);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(dp(28), dp(4), dp(28), dp(24));
        LinearLayout layout = new LinearLayout(c);
        layout.setOrientation(LinearLayout.VERTICAL);
        TextView t = OsScreens.text(c, I18n.t(SECTIONS[section]), 26, true);
        Ui.leadingIcon(t,ICONS[section],24,WidgetKit.ACCENT);
        t.setCompoundDrawablePadding(dp(12));
        t.setPadding(dp(32),dp(22),dp(20),dp(12));
        t.setAccessibilityHeading(true);
        layout.addView(t);
        switch (section) {
            case 0: general(body); break;
            case 1: mac(body); break;
            case 2: games(body); break;
            case 3: windows(body); break;
            case 4: hands(body); break;
            case 5: comfort(body); break;
            case 6: looks(body); break;
            case 7:
                performance(body);
                energy=h.history().new Card(c);
                body.addView(energy);
                body.addView(OsScreens.note(c,I18n.english()
                    ?"Last 30 minutes, sampled every 30 seconds. Gaps separate pauses and power changes. Stored only in memory."
                    :"Últimos 30 minutos, con muestras cada 30 segundos. Las pausas y los cambios de alimentación cortan la línea. Solo se guarda en memoria."));
                boolean en=I18n.english();
                toggle(body,I18n.t("Ahorro de batería"),en?
                    "Manual. Outside games, requests 72 Hz, caps Mac video at 72 FPS, lowers scenery resolution and pauses shadows, window reflections and screen lighting.":
                    "Manual. Fuera de los juegos pide 72 Hz, limita la Mac a 72 FPS, baja bastante la resolución del espacio y pausa sombras, reflejos de ventanas y luz de pantalla.",
                    h.prefs().getBoolean("saver",false),h::setSaver);
                break;
            default: about(body); break;
        }
        ScrollView sv = new ScrollView(c);
        sv.setVerticalScrollBarEnabled(true);
        sv.setScrollbarFadingEnabled(false);
        sv.addView(body);
        sv.setClipToPadding(false);
        sv.setVerticalFadingEdgeEnabled(true);
        sv.setFadingEdgeLength(dp(14));
        activeScroll=sv;
        activeSection=section;
        final int restore=offsets[section];
        layout.addView(sv,new LinearLayout.LayoutParams(-1,0,1f));
        right.addView(layout);
        String jump=jumpTitle;
        jumpTitle=null;
        if(jump!=null || restore>0) sv.post(() -> {
            if(activeScroll!=sv) return;
            View row=jump==null?null:body.findViewWithTag("setting:"+jump);
            sv.scrollTo(0,jump==null ? restore : row==null ? 0 : Math.max(0,row.getTop()-dp(14)));
            if(row!=null) row.sendAccessibilityEvent(android.view.accessibility.AccessibilityEvent.TYPE_VIEW_FOCUSED);
        });
    }

    private void general(LinearLayout b) {
        b.addView(OsScreens.section(c, I18n.english() ? "Language" : "Idioma"));
        b.addView(OsScreens.chips(c, new String[]{"English", "Español"}, I18n.english() ? 0 : 1, k -> { I18n.setLang(k == 0 ? "en" : "es"); h.refresh(); }), OsScreens.wrap(c, 0));
        TextView title=OsScreens.section(c,VrActivity.keyboardTitle());
        title.setTag("setting:"+VrActivity.keyboardTitle());
        b.addView(title);
        VrActivity.keyboardOptions(c,b,h.prefs(),this::drawRight);
        b.addView(OsScreens.section(c,I18n.english()?"Virtual keyboard":"Teclado virtual"));
        toggle(b, I18n.t("Abrir el teclado solo"),null, h.prefs().getBoolean("kbAuto", true),
                on -> h.prefs().edit().putBoolean("kbAuto", on).apply());
        b.addView(OsScreens.section(c,I18n.english()?"Power and connection":"Energía y conexión"));
        toggle(b, I18n.t("Solo por cable USB-C"),null, h.prefs().getBoolean("cableOnly", false),
                on -> { h.prefs().edit().putBoolean("cableOnly", on).apply(); h.menuHost().setCableOnly(on); });
        b.addView(OsScreens.button(c, I18n.t("Ver los consejos otra vez"), false, x -> h.showTips()), OsScreens.wrap(c, 14));
    }

    private void comfort(LinearLayout b) {
        visualOption(b,"quietMotion",false,"Reducir movimiento","Usá fundidos al abrir ventanas y pausá las animaciones de Aurora y Órbita. La hora sigue funcionando.");
        toggle(b,I18n.t("Reposo de lectura"),I18n.english()?"When reading, reduce scenery to 96% per axis. Power saving reduces it further.":"Al leer, el espacio baja al 96 % por eje. Con ahorro de batería baja más.",
                h.prefs().getBoolean("readingRest",true),on->{
                    h.prefs().edit().putBoolean("readingRest",on).apply();
                    VrActivity.applyWorkspace(h.prefs());
                });
        advanced(b,new String[]{"Tu altura"},new String[]{"height"});
    }

    private void mac(LinearLayout b) {
        b.addView(OsScreens.section(c, I18n.t("Calidad de la pantalla de la Mac")));
        boolean en=I18n.english();
        org.json.JSONObject st=Link.I.state();
        int hz=st==null?0:st.optInt("macHz");
        boolean wide=st!=null && st.optDouble("ultrawide",0)>0;
        int fps=DeskUi.videoLimit(h.prefs());
        if(wide) fps=Math.min(60,fps);
        if(hz>0) fps=Math.min(fps,hz);
        String reason=fps>=h.prefs().getInt("deskFps",60)?"":wide && fps==60?"Wide / Ultrawide":hz>0 && hz==fps?(en?"Display":"Monitor"):
            h.prefs().getBoolean("saver",false)?I18n.t("Ahorro de batería"):
            "";
        b.addView(OsScreens.note(c,h.prefs().getInt("deskMaxW",2560)+" px · "+h.prefs().getInt("deskMbps",20)+" Mbps\n"+
            (en?"Requested ":"Elegido ")+h.prefs().getInt("deskFps",60)+" FPS · "+(en?"Limit ":"Límite ")+fps+" FPS"+(reason.isEmpty()?"":" · "+reason)));
        displayStats=OsScreens.note(c,"—");
        b.addView(displayStats);
        displayStats.post(updateDisplay);
        b.addView(OsScreens.note(c,en?"Wide, Ultrawide and secondary displays cap at 60 FPS. Game settings are separate.":"Wide, Ultrawide y pantallas secundarias llegan hasta 60 FPS. Los juegos se ajustan aparte."));
        b.addView(OsScreens.section(c, I18n.t("Conexión")));
        TextView con = OsScreens.button(c, Link.I.isConnected() && Link.I.target() != null ? Link.I.target().name : I18n.t("Conectar con la Mac"), false, v -> h.openMacApp());
        b.addView(con, OsScreens.wrap(c, 0));
        advanced(b, new String[]{"Video y sonido"}, new String[]{"desk"});
    }

    private void games(LinearLayout b) {
        if(!Link.I.isConnected()) b.addView(OsScreens.button(c,I18n.t("Conectar con la Mac"),false,v->h.openMacApp()),OsScreens.wrap(c,0));
        b.addView(OsScreens.section(c,I18n.t("Rendimiento")));
        toggle(b,I18n.t("SGSR para juegos VR"),I18n.t("Mejora la imagen al ampliarla en el visor. Requiere desactivar la codificación foveada."),
            h.prefs().getBoolean("gameSgsr",false),on->{
                h.prefs().edit().putBoolean("gameSgsr",on).apply();
                h.menuHost().setSgsr(on);
            });
        if (VrActivity.isPicoRuntime()) {
            b.addView(OsScreens.section(c, I18n.t("Generar cuadros")));
            int fg = Math.max(0, Math.min(2, h.prefs().getInt("frameGen", 0)));
            LinearLayout g = OsScreens.group(c);
            g.addView(OsScreens.item(c, I18n.t("Generar cuadros"),
                    OsScreens.chips(c, new String[]{I18n.t("Apagado"), I18n.t("Completar"), I18n.t("Mitad")}, fg, k -> {
                        h.prefs().edit().putInt("frameGen", k).apply();
                        h.menuHost().setFrameGen(k);
                        drawRight();
                    })));
            b.addView(g, new LinearLayout.LayoutParams(-1, -2));
            b.addView(OsScreens.note(c, VrActivity.frameGenHint()));
        }
        b.addView(OsScreens.note(c, I18n.t("La calidad de los juegos se elige para todos o para cada juego. Se guarda en la Mac.")));
        advanced(b, new String[]{"Calidad de los juegos"}, new String[]{"games"});
        VRtice.library(c,b,this::drawRight);
        if (VrActivity.isPico()) MrUi.add(c, b, h.prefs(), this::drawRight);   // (Pico: juegos en realidad mixta)
    }

    private void windows(LinearLayout b) {
        boolean en=I18n.english();
        b.addView(OsScreens.section(c,en?"Windows":"Ventanas"));
        toggle(b,I18n.t("Tamaño automático"),en?"Scale windows and groups with distance":"Ajustar ventanas y grupos según la distancia",
            h.prefs().getBoolean("distanceScale",false), on -> {
                h.prefs().edit().putBoolean("distanceScale",on).apply();
                VrActivity.nativeDistanceScale(on);
            });
        WorkspaceControls.add(c,b,h);
        b.addView(OsScreens.section(c,en?"Cinema dimming":"Atenuación de Cine"));
            b.addView(slider((h.prefs().getInt("focusStrength",65)-20)*100/80,value->{
                h.prefs().edit().putInt("focusStrength",20+Math.round(value*.8f)).apply();
                VrActivity.applyWorkspace(h.prefs());
            }));
    }

    private void hands(LinearLayout b) {
        boolean tracking=h.prefs().getBoolean("handTracking",true);
        toggle(b,I18n.t("Seguimiento de manos"),I18n.english()?"Turn off to use controllers only.":"Desactivá para usar solo los controles.",tracking,on->{
            h.prefs().edit().putBoolean("handTracking",on).apply();
            h.menuHost().setHandTracking(on);
        });
        if(!tracking) return;
        toggle(b, I18n.t("Ver tus manos reales"),null, h.prefs().getBoolean("realHands", true),
                on -> h.setRealHands(on));
        toggle(b, I18n.t("Mirar y pellizcar"), I18n.t("Sin láser: apuntás con la vista y pellizcás para tocar (como en visionOS). En el Quest Pro sigue tus ojos; en el Quest 3, un punto al centro de lo que mirás."),
                h.prefs().getBoolean("gazePinch", false), on -> { h.prefs().edit().putBoolean("gazePinch", on).apply(); VrActivity.nativeSetGaze(on); });
        advanced(b, new String[]{"Gestos"}, new String[]{"gestures"});
    }

    private void visualOption(LinearLayout b,String key,boolean initial,String title,String note) {
        toggle(b,I18n.t(title),I18n.t(note),h.prefs().getBoolean(key,initial),on->{
            h.prefs().edit().putBoolean(key,on).apply();
            VrActivity.applyVisuals(h.prefs());
        });
    }

    private void looks(LinearLayout b) {
        b.addView(OsScreens.section(c, I18n.t("Modo")));
        b.addView(OsScreens.chips(c, new String[]{I18n.t("Oscuro"), I18n.t("Claro")}, WidgetKit.light ? 1 : 0, k -> h.setLight(k == 1)), OsScreens.wrap(c, 0));
        b.addView(OsScreens.section(c, I18n.t("Color")));
        LinearLayout sw = new LinearLayout(c);
        sw.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = 0; i < WidgetKit.ACCENTS.length; i++) {
            final int k = i;
            View dot = new View(c);
            GradientDrawable g = new GradientDrawable();
            g.setShape(GradientDrawable.OVAL);
            g.setColor(WidgetKit.ACCENTS[i]);
            if (i == WidgetKit.accentIndex) g.setStroke(dp(3), WidgetKit.text());
            dot.setTag("exactColor"); dot.setBackground(g);
            dot.setContentDescription(I18n.t(WidgetKit.ACCENT_NAMES[i]));
            dot.setClickable(true);
            dot.setOnClickListener(v -> h.setAccent(k));
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(dp(34), dp(34));
            if (i > 0) lp.leftMargin = dp(10);
            sw.addView(dot, lp);
        }
        ColorEditor custom=new ColorEditor(c,WidgetKit.ACCENT,h::setAccent);
        LinearLayout.LayoutParams wheel=new LinearLayout.LayoutParams(dp(34),dp(34));
        wheel.leftMargin=dp(10);
        sw.addView(custom.swatch,wheel);
        b.addView(sw, OsScreens.wrap(c, 2));
        b.addView(custom,OsScreens.wrap(c,8));

        b.addView(OsScreens.section(c, I18n.t("Transparencia de las ventanas")));
        b.addView(slider(Math.round((1f - (WidgetKit.opacity - 0.35f) / 0.63f) * 100), p -> h.setOpacity(0.98f - p / 100f * 0.63f)));
        toggle(b,I18n.t("Brillo por espacio"),null,
            h.prefs().getBoolean("spaceDim",false),on->{
                h.prefs().edit().putBoolean("spaceDim",on).apply();
                VrActivity.nativeSetEnvDim(VrActivity.spaceDim(h.prefs(),h.prefs().getInt("env",3))/100f);
            });
        b.addView(OsScreens.section(c,I18n.t("Efectos del entorno")));
        visualOption(b,"screenGlow",false,"Luz de la pantalla","La pantalla de la Mac ilumina el piso de los espacios. Se suspende con ahorro.");
        visualOption(b,"lakeEcho",true,"Reflejos en el lago","En Aurora, reflejá hasta dos paneles desde 0,7 m. Se pausa en juegos y con ahorro.");
        advanced(b,new String[]{"Imagen y filtros"},new String[]{"image"});
    }

    private void performance(LinearLayout b) {
        toggle(b, I18n.t("Indicador de rendimiento"),null, h.widgetOn("performance.js"),
                on -> h.setWidget("performance.js", on));
    }

    private void about(LinearLayout b) {
        String v;
        try { v = c.getPackageManager().getPackageInfo(c.getPackageName(), 0).versionName; } catch (Exception e) { v = "?"; }
        b.addView(OsScreens.note(c, "VRmin OS " + v + I18n.t(" · en la Mac: VRmin Host")));
        b.addView(OsScreens.button(c, I18n.t("Ayuda"), false, x -> { if (root.getRootView() instanceof FrameLayout) Tutorials.showHelp((FrameLayout) root.getRootView()); }), OsScreens.wrap(c, 14));
        b.addView(OsScreens.button(c, I18n.t("Algo anda mal"), false, x -> h.report()), OsScreens.wrap(c, 8));
        b.addView(OsScreens.note(c, I18n.t("Arma un reporte con los registros en el Escritorio de la Mac (sin claves ni datos personales).")));
        b.addView(OsScreens.button(c, I18n.t("Cerrar VRmin"), false, x -> h.quitApp()), OsScreens.wrap(c, 14));
        Boolean guion = h.guion();
        if (guion != null) toggle(b, I18n.t("Guion para grabar"), I18n.t("Solo lo ves vos: no sale en la grabación. Clic en el joystick derecho, sigue; en el izquierdo, vuelve."), guion, h::setGuion);
    }

    /** «Avanzado»: las páginas completas, plegadas al final */
    private void advanced(LinearLayout b, String[] names, String[] pages) {
        b.addView(OsScreens.section(c, I18n.t("Avanzado")));
        for (int i = 0; i < names.length; i++) {
            final String p = pages[i];
            LinearLayout r = OsScreens.row(c);
            TextView label=OsScreens.text(c,I18n.t(names[i]),17,true);
            String icon=p.equals("image")?"sun":p.equals("desk")?"window":ICONS[section];
            Ui.leadingIcon(label,icon,20,WidgetKit.light?WidgetKit.text():WidgetKit.ACCENT);
            label.setCompoundDrawablePadding(dp(12));
            r.addView(label, new LinearLayout.LayoutParams(0, -2, 1f));
            View arrow=new View(c);
            arrow.setBackground(Icons.of(c,"chevron",18,WidgetKit.sub()));
            r.addView(arrow,dp(20),dp(20));
            r.setClickable(true);
            r.setOnClickListener(v -> openPage(p));
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
            lp.bottomMargin = dp(8);
            b.addView(r, lp);
        }
    }

    private void toggle(LinearLayout b, String name, String sub, boolean on, java.util.function.Consumer<Boolean> set) {
        LinearLayout r = OsScreens.row(c);
        LinearLayout col = new LinearLayout(c);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(0,0,dp(14),0);
        col.addView(OsScreens.text(c, name, 17, true));
        if (sub != null) { TextView s = OsScreens.text(c, sub, 15, false); s.setTextColor(WidgetKit.sub()); col.addView(s,OsScreens.wrap(c,4)); }
        r.addView(col, new LinearLayout.LayoutParams(0, -2, 1f));
        r.setTag("setting:"+name);
        View control = OsScreens.toggle(c, on, v -> { set.accept(v); drawRight(); });
        control.setContentDescription(name+" · "+I18n.t(on?"Sí":"No"));
        r.addView(control,new LinearLayout.LayoutParams(dp(54),dp(32)));
        r.setClickable(true);
        r.setOnClickListener(v -> { set.accept(!on); drawRight(); });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.topMargin = dp(10);
        b.addView(r, lp);
    }

    /** Un deslizador (0 a 100): avisa al soltarlo. */
    private View slider(int value, java.util.function.IntConsumer set) {
        android.widget.SeekBar s = new Ui.Slider(c);
        s.setMax(100);
        s.setProgress(Math.max(0, Math.min(100, value)));
        android.content.res.ColorStateList ac = android.content.res.ColorStateList.valueOf(WidgetKit.ACCENT);
        s.setProgressTintList(ac);
        s.setThumbTintList(android.content.res.ColorStateList.valueOf(Color.WHITE));
        s.setProgressBackgroundTintList(android.content.res.ColorStateList.valueOf(WidgetKit.track()));
        s.setOnSeekBarChangeListener(new android.widget.SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(android.widget.SeekBar b, int p, boolean user) { }
            @Override public void onStartTrackingTouch(android.widget.SeekBar b) { }
            @Override public void onStopTrackingTouch(android.widget.SeekBar b) { set.accept(b.getProgress()); }   // (al soltar)
        });
        s.setPadding(dp(14), dp(10), dp(14), dp(10));
        return s;
    }

    // ---------------------------------------------------------------- buscador
    private static String norm(String s) {
        s = Normalizer.normalize(s.toLowerCase(Locale.ROOT), Normalizer.Form.NFD).replaceAll("\\p{M}", "");
        return s.replaceAll("[^a-z0-9 ]", " ").replaceAll(" +", " ").trim();
    }

    /** Las opciones que se parecen a lo que escribiste: por nombre, palabras extra, sinónimos y errores chicos. */
    private static List<Entry> find(String q) {
        String[] qs = q.split(" ");
        List<Entry> out = new ArrayList<>();
        List<Integer> score = new ArrayList<>();
        for (Entry e : ENTRIES) {
            String[] ws = norm(I18n.t(e.title) + " " + e.title + " " + e.words + " " + SECTIONS[e.section]).split(" ");
            int sc = 0;
            boolean all = true;
            for (String t : qs) {
                if (t.isEmpty()) continue;
                int best = 0;
                for (String w : ws) best = Math.max(best, match(t, w));
                if (best == 0) for (String syn : synonyms(t)) for (String w : ws) best = Math.max(best, match(syn, w) > 0 ? 2 : 0);
                if (best == 0) all = false;
                sc += best;
            }
            if (!all || sc == 0) continue;
            String title=norm(I18n.t(e.title));
            if(title.equals(q)) sc+=20;
            else if(title.startsWith(q)) sc+=9;
            else if(title.contains(q)) sc+=5;
            int at = 0;
            while (at < score.size() && score.get(at) >= sc) at++;
            out.add(at, e); score.add(at, sc);
        }
        return out.size() > 12 ? out.subList(0, 12) : out;
    }

    private static int match(String t, String w) {
        if (w.isEmpty()) return 0;
        if (w.equals(t)) return 4;
        if (t.length() >= 2 && w.startsWith(t)) return 3;
        if (t.length() >= 4 && w.length() >= 4 && lev(t, w.length() > t.length() + 2 ? w.substring(0, t.length()) : w) <= (t.length() >= 7 ? 2 : 1)) return 2;
        return 0;
    }

    private static List<String> synonyms(String t) {
        List<String> r = new ArrayList<>();
        for (String[] g : SYN) {
            boolean in = false;
            for (String w : g) if (match(t, w) >= 2) { in = true; break; }
            if (in) for (String w : g) r.add(w);
        }
        return r;
    }

    private static int lev(String a, String b) {
        int[] p = new int[b.length() + 1], q = new int[b.length() + 1];
        for (int j = 0; j <= b.length(); j++) p[j] = j;
        for (int i = 1; i <= a.length(); i++) {
            q[0] = i;
            for (int j = 1; j <= b.length(); j++)
                q[j] = Math.min(Math.min(q[j - 1] + 1, p[j] + 1), p[j - 1] + (a.charAt(i - 1) == b.charAt(j - 1) ? 0 : 1));
            int[] t = p; p = q; q = t;
        }
        return p[b.length()];
    }

    private int dp(float v) { return WidgetKit.dp(c, v); }
}
