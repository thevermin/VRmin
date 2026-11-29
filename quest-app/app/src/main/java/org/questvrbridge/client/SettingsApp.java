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
        void quitApp();
        void refresh();
    }

    private static final String[] SECTIONS = {"General", "Mac", "Juegos", "Lugares", "Manos y controles", "Movimiento", "Apariencia", "Acerca de"};
    private static final String[] ICONS = {"sliders", "laptop", "gamepad", "mountain", "hand", "move", "window", "help"};

    /** Una opción que se puede buscar: en qué sección está, su nombre, palabras extra y (si tiene) su página completa. */
    private static final class Entry {
        final int section; final String title, words, page;
        Entry(int section, String title, String words, String page) { this.section = section; this.title = title; this.words = words; this.page = page; }
    }
    private static final Entry[] ENTRIES = {
            new Entry(0, "Idioma", "language ingles español english", null),
            new Entry(0, "Abrir el teclado solo", "teclado escribir campo keyboard", null),
            new Entry(0, "Solo por cable USB-C", "cable usb wifi conexion red", null),
            new Entry(1, "Calidad de la pantalla de la Mac", "calidad nitidez resolucion fps fluidez escritorio", null),
            new Entry(1, "Conexión con la Mac", "conectar emparejar codigo red mac", null),
            new Entry(1, "Escritorio y ventanas", "ancho pixeles mbps sonido codec monitores", "desk"),
            new Entry(1, "Imagen y filtros", "brillo contraste saturacion calidez filtro noche cine vivido", "image"),
            new Entry(1, "Pantalla en 3D", "3d profundidad sbs lado a lado arriba abajo", "3d"),
            new Entry(2, "Calidad de los juegos", "juegos calidad hz fps mbps foveated sgsr escala campo de vision index vive", "games"),
            new Entry(3, "Lugar", "sala fondo ambiente paisaje entorno playa prado montañas mar", null),
            new Entry(3, "Portal al cuarto real", "portal cuarto real ver afuera passthrough mundo", null),
            new Entry(4, "Tus manos", "manos reales virtuales seguimiento tracking", null),
            new Entry(4, "Manos: color y borde", "manos color borde suavidad seguimiento", "hands"),
            new Entry(4, "Gestos", "gestos pellizco sin controles jugar con las manos", "gestures"),
            new Entry(4, "Láser", "laser puntero rayo color intensidad", "laser"),
            new Entry(4, "Menú mirando la mano", "menu reloj palma mano muñeca", null),
            new Entry(5, "Tu altura", "altura sentado de pie parado piso", "height"),
            new Entry(5, "Girar y desplazarte", "girar giro rotar caminar teletransporte mareo viñeta", "move"),
            new Entry(6, "Transparencia de las ventanas", "transparencia opacidad vidrio ventanas", null),
            new Entry(6, "Indicador de rendimiento", "rendimiento fps mbps demora indicador estadisticas", null),
            new Entry(7, "Ayuda", "ayuda tutoriales como se usa", null),
            new Entry(7, "Algo anda mal", "reporte error problema falla bug registros", null),
            new Entry(7, "Cerrar VRmin", "cerrar salir quit", null),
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
            {"mareo", "nauseas", "girar", "giro", "rotar", "moverse", "moverte", "caminar", "teletransporte", "vineta", "comodidad", "turn"},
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
    private String page = null;   // la página completa abierta (Avanzado), o null
    private MenuUi legacy;

    SettingsApp(Context c, Host h) {
        this.c = c; this.h = h;
        root = new LinearLayout(c);
        root.setOrientation(LinearLayout.HORIZONTAL);
        GradientDrawable g = WidgetKit.panel(c);
        g.setCornerRadius(dp(36));
        root.setBackground(g);
        root.setClipToOutline(true);
        side = new LinearLayout(c);
        side.setOrientation(LinearLayout.VERTICAL);
        side.setPadding(dp(18), dp(22), dp(14), dp(18));
        GradientDrawable sg = new GradientDrawable();
        sg.setColor(Color.argb(30, 0, 0, 0));
        side.setBackground(sg);
        TextView title = OsScreens.text(c, I18n.t("Ajustes"), 26, true);
        title.setPadding(dp(6), 0, 0, dp(12));
        side.addView(title);
        search = new EditText(c);
        search.setHint(I18n.t("Buscar"));
        search.setSingleLine(true);
        search.setTextSize(15);
        search.setTextColor(WidgetKit.text());
        search.setHintTextColor(WidgetKit.sub());
        GradientDrawable sb = new GradientDrawable();
        sb.setColor(Color.argb(34, 255, 255, 255));
        sb.setCornerRadius(dp(18));
        search.setBackground(sb);
        search.setPadding(dp(14), dp(8), dp(14), dp(8));
        search.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int d) { }
            @Override public void onTextChanged(CharSequence s, int a, int b, int d) { }
            @Override public void afterTextChanged(Editable e) { drawSide(); if (e.length() == 0) drawRight(); }
        });
        side.addView(search, new LinearLayout.LayoutParams(-1, dp(40)));
        list = new LinearLayout(c);
        list.setOrientation(LinearLayout.VERTICAL);
        ScrollView ls = new ScrollView(c);
        ls.setVerticalScrollBarEnabled(false);
        ls.addView(list);
        LinearLayout.LayoutParams lsl = new LinearLayout.LayoutParams(-1, 0, 1f);
        lsl.topMargin = dp(12);
        side.addView(ls, lsl);
        root.addView(side, new LinearLayout.LayoutParams(dp(250), -1));
        right = new FrameLayout(c);
        root.addView(right, new LinearLayout.LayoutParams(0, -1, 1f));
        drawSide();
        drawRight();
    }

    View view() { return root; }

    /** Algo cambió (por ejemplo, un ajuste desde otro lado): se vuelve a dibujar lo de la derecha (no las páginas completas). */
    void refresh() { if (page == null) drawRight(); }

    void dispose() { if (legacy != null) { legacy.stop(); legacy = null; } }

    // ---------------------------------------------------------------- izquierda: secciones o resultados de búsqueda
    private void drawSide() {
        list.removeAllViews();
        String q = norm(search.getText().toString());
        if (q.isEmpty()) {
            for (int i = 0; i < SECTIONS.length; i++) {
                final int k = i;
                list.addView(sideRow(ICONS[i], I18n.t(SECTIONS[i]), i == section && page == null, v -> { section = k; openPage(null); }));
            }
            return;
        }
        List<Entry> res = find(q);
        if (res.isEmpty()) { TextView n = OsScreens.note(c, I18n.t("No encontré nada parecido.")); n.setPadding(dp(8), dp(8), 0, 0); list.addView(n); return; }
        for (Entry e : res) {
            list.addView(sideRow(ICONS[e.section], I18n.t(e.title), false, v -> {
                section = e.section;
                search.setText("");
                openPage(e.page);
            }));
        }
    }

    private View sideRow(String icon, String name, boolean on, View.OnClickListener click) {
        LinearLayout r = new LinearLayout(c);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(dp(10), dp(9), dp(10), dp(9));
        GradientDrawable b = new GradientDrawable();
        b.setCornerRadius(dp(16));
        b.setColor(on ? Color.argb(46, 255, 255, 255) : Color.TRANSPARENT);
        r.setBackground(WidgetKit.hover(c, b, 16));
        View ic = new View(c);
        ic.setBackground(Icons.of(c, icon, 20, on ? WidgetKit.ACCENT : WidgetKit.text()));
        r.addView(ic, new LinearLayout.LayoutParams(dp(20), dp(20)));
        TextView t = OsScreens.text(c, name, 15, true);
        t.setPadding(dp(12), 0, 0, 0);
        r.addView(t, new LinearLayout.LayoutParams(0, -2, 1f));
        r.setClickable(true);
        r.setOnClickListener(click);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.topMargin = dp(2);
        r.setLayoutParams(lp);
        return r;
    }

    // ---------------------------------------------------------------- derecha
    private void openPage(String p) {
        page = p;
        drawSide();
        drawRight();
    }

    private void drawRight() {
        right.removeAllViews();
        if (legacy != null) { legacy.stop(); legacy = null; }
        if (page != null) {   // una página completa (Avanzado): con «‹ sección» arriba
            LinearLayout col = new LinearLayout(c);
            col.setOrientation(LinearLayout.VERTICAL);
            TextView back = OsScreens.button(c, "‹ " + I18n.t(SECTIONS[section]), false, v -> openPage(null));
            LinearLayout.LayoutParams bl = new LinearLayout.LayoutParams(-2, -2);
            bl.setMargins(dp(26), dp(20), 0, 0);
            col.addView(back, bl);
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
        body.setPadding(dp(28), dp(24), dp(28), dp(24));
        TextView t = OsScreens.text(c, I18n.t(SECTIONS[section]), 26, true);
        t.setPadding(dp(4), 0, 0, dp(6));
        body.addView(t);
        switch (section) {
            case 0: general(body); break;
            case 1: mac(body); break;
            case 2: games(body); break;
            case 3: places(body); break;
            case 4: hands(body); break;
            case 5: movement(body); break;
            case 6: looks(body); break;
            default: about(body); break;
        }
        ScrollView sv = new ScrollView(c);
        sv.setVerticalScrollBarEnabled(false);
        sv.addView(body);
        right.addView(sv);
    }

    private void general(LinearLayout b) {
        b.addView(OsScreens.section(c, I18n.english() ? "Language" : "Idioma"));
        b.addView(OsScreens.chips(c, new String[]{"English", "Español"}, I18n.english() ? 0 : 1, k -> { I18n.setLang(k == 0 ? "en" : "es"); h.refresh(); }), OsScreens.wrap(c, 0));
        toggle(b, I18n.t("Abrir el teclado solo"), I18n.t("Cuando tocás un lugar para escribir en la Mac."), h.prefs().getBoolean("kbAuto", true),
                on -> h.prefs().edit().putBoolean("kbAuto", on).apply());
        toggle(b, I18n.t("Solo por cable USB-C"), I18n.t("Los juegos y las pantallas van siempre por el cable (sin Wi-Fi)."), h.prefs().getBoolean("cableOnly", false),
                on -> { h.prefs().edit().putBoolean("cableOnly", on).apply(); h.menuHost().setCableOnly(on); });
    }

    private void mac(LinearLayout b) {
        b.addView(OsScreens.section(c, I18n.t("Calidad de la pantalla de la Mac")));
        int w = h.prefs().getInt("deskMaxW", 2560), f = h.prefs().getInt("deskFps", 90);
        int at = w <= 1280 ? 0 : w <= 1920 && f <= 60 ? 1 : 2;
        b.addView(OsScreens.chips(c, new String[]{I18n.t("Ahorro"), I18n.t("Equilibrada"), I18n.t("Máxima")}, at, k -> {
            if (k == 0) h.setDeskQuality(1280, 60); else if (k == 1) h.setDeskQuality(1920, 60); else h.setDeskQuality(2560, 90);
            drawRight();
        }), OsScreens.wrap(c, 0));
        b.addView(OsScreens.note(c, I18n.t("Ahorro: menos Wi-Fi y menos calor. Máxima: la más nítida y fluida.")));
        b.addView(OsScreens.section(c, I18n.t("Conexión")));
        TextView con = OsScreens.button(c, Link.I.isConnected() && Link.I.target() != null ? Link.I.target().name : I18n.t("Conectar con la Mac"), false, v -> h.openMacApp());
        b.addView(con, OsScreens.wrap(c, 0));
        advanced(b, new String[]{"Escritorio y ventanas", "Imagen y filtros", "Pantalla en 3D"}, new String[]{"desk", "image", "3d"});
    }

    private void games(LinearLayout b) {
        b.addView(OsScreens.note(c, I18n.t("La calidad de los juegos se elige para todos o para cada juego. Se guarda en la Mac.")));
        advanced(b, new String[]{"Calidad de los juegos"}, new String[]{"games"});
    }

    private void places(LinearLayout b) {
        b.addView(OsScreens.section(c, I18n.t("Lugar")));
        int env = h.prefs().getInt("env", 3);
        int[] envs = Panos.all();
        String[] names = new String[envs.length];
        int at = 0;
        for (int i = 0; i < envs.length; i++) { names[i] = Panos.name(envs[i]); if (envs[i] == env) at = i; }
        b.addView(OsScreens.chips(c, names, at, k -> { h.setEnvironment(envs[k]); drawRight(); }), OsScreens.wrap(c, 0));
        b.addView(OsScreens.note(c, I18n.t("Grip izquierdo + joystick: cuánto del lugar se ve sobre tu cuarto.")));
        toggle(b, I18n.t("Portal al cuarto real"), I18n.t("Dibujá un círculo alrededor de algo (por ejemplo, tu taza) y esa zona se ve hasta que lo apagues."),
                h.portalOn(), on -> h.setPortal(on));
    }

    private void hands(LinearLayout b) {
        b.addView(OsScreens.section(c, I18n.t("Tus manos")));
        boolean real = h.prefs().getBoolean("realHands", true);
        b.addView(OsScreens.chips(c, new String[]{I18n.t("Tus manos reales"), I18n.t("Manos virtuales")}, real ? 0 : 1, k -> { h.setRealHands(k == 0); drawRight(); }), OsScreens.wrap(c, 0));
        toggle(b, I18n.t("Menú mirando la mano"), I18n.t("Mirá el borde de la mano, del lado del meñique, un momento."), h.prefs().getBoolean("palmMenu", true),
                on -> { h.prefs().edit().putBoolean("palmMenu", on).apply(); h.menuHost().setWatch(on); });
        advanced(b, new String[]{"Manos: color y borde", "Gestos", "Láser"}, new String[]{"hands", "gestures", "laser"});
    }

    private void movement(LinearLayout b) {
        b.addView(OsScreens.note(c, I18n.t("Tu altura y cómo girar y desplazarte en los juegos y en la sala.")));
        advanced(b, new String[]{"Tu altura", "Girar y desplazarte"}, new String[]{"height", "move"});
    }

    private void looks(LinearLayout b) {
        b.addView(OsScreens.section(c, I18n.t("Transparencia de las ventanas")));
        float[] ops = {0.5f, 0.66f, 0.8f, 0.95f};
        int oi = 1;
        for (int i = 0; i < ops.length; i++) if (Math.abs(ops[i] - WidgetKit.opacity) < 0.03f) oi = i;
        b.addView(OsScreens.chips(c, new String[]{I18n.t("Mucha"), I18n.t("Normal"), I18n.t("Poca"), I18n.t("Nada")}, oi, k -> { h.setOpacity(ops[k]); drawRight(); }), OsScreens.wrap(c, 0));
        toggle(b, I18n.t("Indicador de rendimiento"), I18n.t("Cuadros por segundo, Mbps y demora, como un widget."), h.widgetOn("performance.js"),
                on -> h.setWidget("performance.js", on));
    }

    private void about(LinearLayout b) {
        String v;
        try { v = c.getPackageManager().getPackageInfo(c.getPackageName(), 0).versionName; } catch (Exception e) { v = "?"; }
        b.addView(OsScreens.note(c, "VRmin OS " + v + I18n.t(" · en la Mac: VRmin OS Host")));
        b.addView(OsScreens.button(c, I18n.t("Ayuda"), false, x -> { if (root.getRootView() instanceof FrameLayout) Tutorials.showHelp((FrameLayout) root.getRootView()); }), OsScreens.wrap(c, 14));
        b.addView(OsScreens.button(c, I18n.t("Algo anda mal"), false, x -> h.report()), OsScreens.wrap(c, 8));
        b.addView(OsScreens.note(c, I18n.t("Arma un reporte con los registros en el Escritorio de la Mac (sin claves ni datos personales).")));
        b.addView(OsScreens.button(c, I18n.t("Cerrar VRmin"), false, x -> h.quitApp()), OsScreens.wrap(c, 14));
    }

    /** «Avanzado»: las páginas completas, plegadas al final */
    private void advanced(LinearLayout b, String[] names, String[] pages) {
        b.addView(OsScreens.section(c, I18n.t("Avanzado")));
        for (int i = 0; i < names.length; i++) {
            final String p = pages[i];
            LinearLayout r = OsScreens.row(c);
            r.addView(OsScreens.text(c, I18n.t(names[i]), 16, true), new LinearLayout.LayoutParams(0, -2, 1f));
            r.addView(OsScreens.text(c, "›", 20, true));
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
        col.addView(OsScreens.text(c, name, 16, true));
        if (sub != null) { TextView s = OsScreens.text(c, sub, 13, false); s.setTextColor(WidgetKit.sub()); col.addView(s); }
        r.addView(col, new LinearLayout.LayoutParams(0, -2, 1f));
        final boolean[] state = {on};
        TextView sw = OsScreens.button(c, on ? I18n.t("Sí") : I18n.t("No"), on, null);
        sw.setOnClickListener(v -> { state[0] = !state[0]; set.accept(state[0]); drawRight(); });
        r.addView(sw);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.topMargin = dp(10);
        b.addView(r, lp);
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
