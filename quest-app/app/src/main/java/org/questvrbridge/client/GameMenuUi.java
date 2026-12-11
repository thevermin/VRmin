package org.questvrbridge.client;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONObject;

import static org.questvrbridge.client.Ui.dp;

/**
 * Menú del juego VR (mantener el botón de menú del control izquierdo): seguir jugando, cerrar el juego,
 * abrir ventanas y monitores de la Mac que flotan durante el juego, y algunos ajustes. No es el menú de la sala.
 */
final class GameMenuUi implements Link.Listener {
    interface Host {
        void closeGameMenu();
        /** El juego pasa a creer que estás en el centro, mirando hacia adelante (ver nativeGameRecenter). */
        void recenterGame();
        void openGameWindow(int id, String app, String title, int w, int h);
        boolean isWindowOpen(int id);
        void setHud(boolean on);
        void setGameHands(boolean on);
        void setHandGestures(boolean on);
        default void setHandAngles(float pitch, float roll) { }
        default void setVigia(boolean on) { }
        default boolean vigia() { return false; }
        default void vigiaCalibrate() { }
        default void applyHeight() { }
        default void applyGestures() { }
        /** Calibrar las manos (con los controles agarrados): avisa qué manos quedaron (bit 0 izquierda, bit 1 derecha; 8 = no se pudo). */
        default void handCalibrate(java.util.function.IntConsumer done) { }
        default void resetHandCal() { }
    }

    private final Context ctx;
    private final Host host;
    private LinearLayout list;
    private final FrameLayout root;
    private boolean confirmQuit = false;
    private String drawnKey = "";

    private final LinearLayout left, right, head, actions, tabs;
    private boolean showGestures = false;
    // Imagen del juego (se guarda en la Mac): lo elegido acá hasta tocar «Aplicar»
    private static final int[] EYES = {1024, 1280, 1536, 1832, 2048, 2304, 2560}, FPSS = {72, 90, 120}, MBPSS = {40, 70, 100, 150, 200};
    private int selEye = -1, selFps = -1, selMbps = -1, selFov = 0, selFovC = 1;
    private boolean showDetail = false, applied = false;
    private int custEye = -1, custFps = -1, custMbps = -1;   // lo último personalizado
    private int qAll = -1;                 // la imagen se cambia para: 1 = todos los juegos · 0 = este juego (-1 = según tenga la suya)
    // Pestañas (como la barra lateral de visionOS): 0 Juego · 1 Mac · 2 Imagen · 3 Controles. Siempre abre en «Juego»
    private static final String[] TAB_ICONS = {"gamepad", "laptop", "photo", "hand"};
    private static final String[] TAB_NAMES = {"Juego", "Mac", "Imagen", "Controles"};
    private int tab = 0;
    private boolean advPage = false;       // página «Avanzado» (de este juego), dentro de «Imagen»
    private boolean advAll = false;        // en «Avanzado»: configurando todos los juegos en vez de este
    private boolean gesturesPage = false;  // página «Gestos de las manos», dentro de «Controles»
    private int gestureProfile = 1;        // (en el menú del juego empieza en «Juegos»)
    private String calMsg = null;          // calibración de las manos: lo que se muestra mientras dura
    private TextView headSub;              // «Jugando hace 12 min · 90 cps · 8 ms» (se actualiza cada segundo)
    private final Runnable tick = new Runnable() {
        @Override public void run() { updateSub(); root.postDelayed(this, 1000); }
    };

    GameMenuUi(Context c, Host h) {
        ctx = c; host = h;
        root = new FrameLayout(c);
        root.setBackgroundColor(Color.TRANSPARENT);
        LinearLayout outer = new LinearLayout(c);   // la barra de pestañas a la izquierda, afuera del vidrio (un «ornamento»)
        outer.setOrientation(LinearLayout.HORIZONTAL);
        outer.setGravity(Gravity.CENTER_VERTICAL);
        tabs = new LinearLayout(c);
        tabs.setOrientation(LinearLayout.VERTICAL);
        tabs.setBackground(Ui.glass(c, 999, 238));
        tabs.setPadding(dp(c, 8), dp(c, 8), dp(c, 8), dp(c, 8));
        LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        tlp.rightMargin = dp(c, 16);
        outer.addView(tabs, tlp);
        LinearLayout card = new LinearLayout(c);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(Ui.glass(c, 28, 238));
        card.setPadding(dp(c, 30), dp(c, 24), dp(c, 30), dp(c, 20));
        outer.addView(card, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
        // Arriba: el juego (o el título de la página) y las acciones grandes
        head = new LinearLayout(c);
        head.setOrientation(LinearLayout.HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        card.addView(head, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        actions = new LinearLayout(c);
        actions.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams alp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        alp.topMargin = dp(c, 18);
        card.addView(actions, alp);
        // Debajo: dos columnas, cada una con su desplazamiento
        LinearLayout cols = new LinearLayout(c);
        cols.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
        clp.topMargin = dp(c, 8);
        card.addView(cols, clp);
        left = new LinearLayout(c); left.setOrientation(LinearLayout.VERTICAL);
        right = new LinearLayout(c); right.setOrientation(LinearLayout.VERTICAL);
        ScrollView ls = new ScrollView(c); ls.addView(left);
        ScrollView rs = new ScrollView(c); rs.addView(right);
        LinearLayout.LayoutParams lp1 = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);
        LinearLayout.LayoutParams lp2 = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);
        lp2.leftMargin = dp(c, 26);
        cols.addView(ls, lp1);
        cols.addView(rs, lp2);
        TextView foot = Ui.label(c, I18n.t("Mantené el botón de menú del control izquierdo para abrir o cerrar este menú."), 13, Ui.TEXT3, false);
        foot.setPadding(dp(c, 4), dp(c, 12), 0, 0);
        card.addView(foot);
        list = left;   // (compatibilidad con el resto de la clase)
        root.addView(outer, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        render();
    }

    View view() { return root; }
    void start() { Link.I.addListener(this); Tutorials.auto(root, "juego_menu"); root.post(tick); }
    void stop() { Link.I.removeListener(this); root.removeCallbacks(tick); }

    private SharedPreferences prefs() { return ctx.getSharedPreferences("qvb", Context.MODE_PRIVATE); }

    @Override public void onState(JSONObject o) { render(); }
    @Override public void onConnection(boolean connected, String name) { render(); }

    /// Fila de una pantalla: ícono, nombre, y a la derecha «Abrir» o «Abierta»
    private void screenRow(LinearLayout into, String icon, String title, String sub, boolean open, Runnable act) {
        LinearLayout r = Ui.row(ctx, icon, title, sub);
        TextView chip = open ? Ui.pill(ctx, I18n.t("Abierta")) : Ui.primary(ctx, I18n.t("Abrir"));
        chip.setTextSize(14);
        chip.setPadding(dp(ctx, 16), dp(ctx, 6), dp(ctx, 16), dp(ctx, 6));
        if (open) chip.setAlpha(0.6f);
        r.addView(chip);
        r.setOnClickListener(v -> { act.run(); drawnKey = ""; r.postDelayed(this::render, 200); });
        chip.setOnClickListener(v -> r.performClick());
        into.addView(r);
    }

    /// «Jugando hace 12 min · 90 cps · 8 ms»
    private void updateSub() {
        if (headSub == null) return;
        StringBuilder b = new StringBuilder();
        long since = VrActivity.gameSince;
        if (since > 0) {
            long min = (android.os.SystemClock.uptimeMillis() - since) / 60000;
            b.append(min < 1 ? I18n.t("Recién empezado") : min < 60 ? String.format(I18n.t("Jugando hace %d min"), min)
                    : String.format(I18n.t("Jugando hace %d h %d min"), min / 60, min % 60));
        }
        try {
            JSONObject o = new JSONObject(VrActivity.nativeWidgetStats());
            if (o.optBoolean("connected")) {
                if (b.length() > 0) b.append("  ·  ");
                b.append(o.optInt("fps")).append(" fps  ·  ").append(o.optInt("latency")).append(" ms");
            }
        } catch (Exception ignored) { }
        headSub.setText(b.toString());
    }

    /// Botón grande de la fila de acciones: ícono arriba y el nombre abajo
    private TextView bigButton(String icon, String text, boolean primary) {
        TextView b = primary ? Ui.primary(ctx, text) : Ui.pill(ctx, text);
        b.setTextSize(15);
        b.setPadding(dp(ctx, 10), dp(ctx, 14), dp(ctx, 10), dp(ctx, 14));
        b.setCompoundDrawablesRelativeWithIntrinsicBounds(null, Icons.of(ctx, icon, 28, primary ? Ui.ACCENT_DARK : Ui.TEXT), null, null);
        b.setCompoundDrawablePadding(dp(ctx, 6));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        if (actions.getChildCount() > 0) lp.leftMargin = dp(ctx, 12);
        actions.addView(b, lp);
        return b;
    }

    /// La barra de pestañas: la elegida en ámbar
    private void renderTabs() {
        tabs.removeAllViews();
        for (int i = 0; i < TAB_ICONS.length; i++) {
            final int k = i;
            boolean on = i == tab;
            TextView t = new TextView(ctx);
            t.setGravity(Gravity.CENTER);
            t.setBackground(Ui.hoverable(ctx, on ? Ui.ACCENT_SEL : Color.TRANSPARENT, 999, true));
            t.setForeground(Icons.of(ctx, TAB_ICONS[i], 26, on ? Ui.ACCENT : Ui.TEXT2));
            t.setForegroundGravity(Gravity.CENTER);
            t.setContentDescription(I18n.t(TAB_NAMES[i]));
            t.setClickable(true);
            t.setOnClickListener(v -> {
                if (tab == k && !advPage && !gesturesPage) return;
                int dir = k > tab ? 1 : -1;
                tab = k; advPage = false; gesturesPage = false; drawnKey = ""; render(); slide(dir);
            });
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(dp(ctx, 60), dp(ctx, 60));
            if (i > 0) lp.topMargin = dp(ctx, 6);
            tabs.addView(t, lp);
        }
    }

    private void render() {
        JSONObject st = Link.I.state();
        String key = (st == null ? "" : String.valueOf(st.optJSONArray("windows")) + st.optJSONArray("displays") + st.optJSONObject("mainDisplay")) + confirmQuit + showGestures + tab + advPage + gesturesPage + MenuUi.recording() + (st == null ? "" : st.optString("gameName") + st.optJSONObject("adv"))
                + prefs().getBoolean("gameHands", false) + prefs().getBoolean("handGestures", true) + prefs().getBoolean("hud", false) + prefs().getInt(handKey("handPitchOffL"), 0) + prefs().getInt(handKey("handRollOffL"), 0)
                + prefs().getInt("posture", 0) + prefs().getFloat("heightM", 1.75f) + prefs().getBoolean("standReal", true) + host.vigia()
                + selEye + selFps + selMbps + selFov + selFovC + showDetail + applied + qAll + (st == null ? "" : String.valueOf(st.optJSONObject("cfg")))
                + host.isWindowOpen(WindowUi.MONITOR_ID) + calMsg;
        if (key.equals(drawnKey)) return;
        drawnKey = key;
        head.removeAllViews(); actions.removeAllViews(); left.removeAllViews(); right.removeAllViews();
        renderTabs();
        list = left;

        // Arriba: en una página interna, «Volver» y su título; si no, el juego que está abierto
        headSub = null;
        if (advPage || gesturesPage) {
            TextView back = Ui.pill(ctx, I18n.t("‹ Volver"));
            back.setOnClickListener(v -> { advPage = false; gesturesPage = false; drawnKey = ""; render(); slide(-1); });
            head.addView(back);
            TextView title = Ui.label(ctx, "  " + I18n.t(advPage ? "Avanzado" : "Gestos de las manos"), 28, Ui.TEXT, true);
            head.addView(title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        } else {
            head.addView(Ui.iconTile(ctx, "gamepad"), new LinearLayout.LayoutParams(dp(ctx, 56), dp(ctx, 56)));
            LinearLayout col = new LinearLayout(ctx);
            col.setOrientation(LinearLayout.VERTICAL);
            col.setPadding(dp(ctx, 16), 0, 0, 0);
            String game = st == null ? "" : st.optString("gameName", "");
            TextView title = Ui.label(ctx, game.isEmpty() ? I18n.t("Juego en curso") : game, 26, Ui.TEXT, true);
            title.setSingleLine(true);
            title.setEllipsize(android.text.TextUtils.TruncateAt.END);
            col.addView(title);
            headSub = Ui.label(ctx, "", 14, Ui.TEXT2, false);
            col.addView(headSub);
            head.addView(col, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            updateSub();
        }
        TextView help = Ui.circle(ctx, "");   // Ayuda: todos los tutoriales
        Icons.on(help, "help", 24);
        help.setOnClickListener(v -> Tutorials.showHelp(root));
        LinearLayout.LayoutParams hlp = new LinearLayout.LayoutParams(dp(ctx, 46), dp(ctx, 46));
        hlp.leftMargin = dp(ctx, 12);
        head.addView(help, hlp);

        // Las acciones grandes: seguir, recentrar, grabar y salir (salir pide un segundo toque)
        bigButton("play", I18n.t("Seguir jugando"), true).setOnClickListener(v -> host.closeGameMenu());
        bigButton("recenter", I18n.t("Recentrar"), false).setOnClickListener(v -> { host.recenterGame(); host.closeGameMenu(); });
        boolean rec = MenuUi.recording();
        bigButton("record", rec ? I18n.t("Detener grabación") : I18n.t("Grabar"), false).setOnClickListener(v -> { MenuUi.toggleRecording(); drawnKey = ""; render(); });
        TextView quit = bigButton("exit", confirmQuit ? I18n.t("Tocá de nuevo para salir") : I18n.t("Salir del juego"), false);
        quit.setTextColor(confirmQuit ? Ui.ACCENT_TEXT : Ui.TEXT);
        quit.setOnClickListener(v -> {
            if (!confirmQuit) { confirmQuit = true; drawnKey = ""; render(); root.postDelayed(() -> { confirmQuit = false; drawnKey = ""; render(); }, 4000); return; }
            confirmQuit = false;
            Link.I.send("{\"type\":\"quitgame\"}");
            host.closeGameMenu();
        });

        if (advPage) { renderAdvanced(st); return; }
        if (gesturesPage) { renderGestures(); return; }
        switch (tab) {
            case 1: renderScreens(st); return;
            case 2: renderImage(st); return;
            case 3: renderHands(); return;
            default: renderGame(); return;
        }
    }

    /// Pestaña «Juego»: vos (postura y altura) a la izquierda; los modos a la derecha
    private void renderGame() {
        left.addView(Ui.section(ctx, I18n.t("Vos")));
        {
            android.content.SharedPreferences pr = prefs();
            boolean standing = pr.getInt("posture", pr.getFloat("heightM", 1.75f) <= 0.5f ? 1 : 0) == 1;
            boolean real = standing && pr.getBoolean("standReal", true);
            float cur = pr.getFloat("heightM", 1.75f);
            pills(new String[]{I18n.t("Sentado"), I18n.t("De pie")}, standing ? 1 : 0,
                    i -> { pr.edit().putInt("posture", i).apply(); host.applyHeight(); });
            String[] names = new String[MenuUi.HEIGHTS.length + (standing ? 1 : 0)];
            int off = standing ? 1 : 0, sel = real ? 0 : -1;
            if (standing) names[0] = I18n.t("Real");
            for (int i = 0; i < MenuUi.HEIGHTS.length; i++) {
                names[i + off] = String.format(java.util.Locale.US, "%.2f", MenuUi.HEIGHTS[i]);
                if (!real && Math.abs(MenuUi.HEIGHTS[i] - cur) < 0.01f) sel = i + off;
            }
            pills(names, sel, i -> {
                if (i < off) pr.edit().putBoolean("standReal", true).apply();
                else pr.edit().putFloat("heightM", MenuUi.HEIGHTS[i - off]).putBoolean("standReal", false).apply();
                host.applyHeight();
            });
            TextView hh = Ui.label(ctx, I18n.t("Metros. En el Modo Centinela la cabeza va siempre a la altura elegida (1,75 si elegiste «Real»)."), 13, Ui.TEXT2, false);
            hh.setPadding(dp(ctx, 4), dp(ctx, 4), 0, 0);
            left.addView(hh);
        }

        // Modo Centinela: jugar sin el visor puesto, mirando la Mac
        list = right;
        right.addView(Ui.section(ctx, I18n.t("Modos")));
        if (!host.vigia()) {
            // Tocarlo muestra su tutorial (con «Empezar»); si lo apagaste, empieza directo
            LinearLayout vg = Ui.row(ctx, "eye", I18n.t("Modo Centinela"), I18n.t("Jugá sin el visor puesto: el juego se ve en la Mac"));
            TextView go = Ui.primary(ctx, I18n.t("Empezar"));
            go.setTextSize(14);
            go.setPadding(dp(ctx, 16), dp(ctx, 6), dp(ctx, 16), dp(ctx, 6));
            vg.addView(go);
            Runnable start = () -> Tutorials.orStart(root, "centinela", I18n.t("Empezar el Modo Centinela"), () -> host.setVigia(true));
            vg.setOnClickListener(v -> start.run());
            go.setOnClickListener(v -> start.run());
            right.addView(vg);
        } else {
            LinearLayout cal = Ui.row(ctx, "recenter", I18n.t("Calibrar la altura"), I18n.t("Parate derecho con los controles delante del pecho: en 3 segundos se toma tu posición"));
            cal.setOnClickListener(v -> host.vigiaCalibrate());
            right.addView(cal);
            toggle(I18n.t("Modo Centinela"), I18n.t("Encendido: el juego se ve en la Mac"), true, on -> { if (!on) host.setVigia(false); });
        }
        toggle(I18n.t("Indicador de rendimiento"), I18n.t("Cuadros por segundo, Wi-Fi y demora"),
                prefs().getBoolean("hud", false), on -> { prefs().edit().putBoolean("hud", on).apply(); host.setHud(on); });
        list = left;
    }

    /// Pestaña «Imagen»: la calidad a la derecha; a la izquierda lo avanzado (y en Pico, la realidad mixta)
    private void renderImage(JSONObject st) {
        gameQuality(st);
        left.addView(Ui.section(ctx, I18n.t("Más ajustes")));
        LinearLayout adv = Ui.row(ctx, "sliders", I18n.t("Avanzado"), I18n.t("Escala de render, campo de visión, controles de Index"));
        adv.addView(Ui.label(ctx, "›", 26, Ui.TEXT2, false));
        adv.setOnClickListener(v -> { advPage = true; drawnKey = ""; render(); slide(1); });
        left.addView(adv);
        // (Pico) la realidad mixta del juego, sin la opacidad: cuánto se ve tu cuarto se elige en Ajustes, no jugando
        if (VrActivity.isPico()) MrUi.add(ctx, left, prefs(), () -> { drawnKey = ""; render(); }, false);
    }

    /// Página «Avanzado»: lo de este juego (se guarda en la Mac y se usa la próxima vez que lo abras)
    private void renderAdvanced(JSONObject st) {
        JSONObject a = st == null ? null : st.optJSONObject("adv");
        JSONObject g = a == null ? null : a.optJSONObject("game");
        list = left;
        if (g == null) { left.addView(Ui.label(ctx, I18n.t("Sin conexión con la Mac"), 15, Ui.TEXT2, false)); return; }
        // Para qué se configura: este juego (no se puede elegir otro desde acá) o todos los juegos
        JSONObject adv = st == null ? null : st.optJSONObject("adv");
        JSONObject all = adv == null ? null : adv.optJSONObject("all");
        final String scope = advAll ? "all" : "game";
        JSONObject v = advAll ? all : g;
        if (v == null) v = new JSONObject();
        left.addView(Ui.section(ctx, I18n.t("Configurando")));
        leftPills(I18n.t("Para qué juego son estos ajustes"), null,
                new String[]{g.optString("name"), I18n.t("Todos los juegos")}, advAll ? 1 : 0, i -> { advAll = i == 1; drawnKey = ""; render(); });
        TextView d = Ui.label(ctx, I18n.t("Si un juego tiene ajustes propios, siempre se usan esos. Si no, usa los de «Todos los juegos». Para que un juego vuelva a usar los generales, tocá «Usar los de todos los juegos»."), 13, Ui.TEXT2, false);
        d.setPadding(dp(ctx, 4), dp(ctx, 8), 0, dp(ctx, 6));
        left.addView(d);
        if (!advAll && g.optBoolean("own")) {
            TextView r = Ui.pill(ctx, I18n.t("Usar los de todos los juegos"));
            r.setOnClickListener(x -> Link.I.send("{\"type\":\"gamecfg\",\"scope\":\"game\",\"reset\":true}"));
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.topMargin = dp(ctx, 6);
            left.addView(r, lp);
        }
        final String again = "\n" + I18n.t("Hay que volver a abrir el juego para que se aplique.");
        toggle(I18n.t("Escala automática"), I18n.t("Si el juego no llega a los cuadros por segundo, baja la escala; si sobra, la sube. Aprende de cada partida.") + again,
                v.optBoolean("auto"), on -> MenuUi.sendAdv(scope, "auto", String.valueOf(on)));
        // (con SteamVR real los controles los maneja SteamVR: sus perfiles, en su menú)
        if (g.optBoolean("steamvr")) {
            TextView sv = Ui.label(ctx, I18n.t("Con SteamVR real los controles los maneja SteamVR (sus perfiles de controles, en su menú)."), 13, Ui.TEXT2, false);
            sv.setPadding(dp(ctx, 4), dp(ctx, 8), 0, dp(ctx, 6));
            left.addView(sv);
        } else {
            toggle(I18n.t("Emular controles de Valve Index"), I18n.t("Para juegos que funcionan mejor con Index: los dedos se mueven según cómo tocás los botones") + again,
                    v.optBoolean("index"), on -> MenuUi.sendAdv(scope, "index", String.valueOf(on)));
            toggle(I18n.t("Emular controles de HTC Vive"), I18n.t("Para juegos hechos para los controles de Vive: el stick hace de trackpad (moverlo es deslizar el dedo, hundirlo es hacer clic)") + again,
                    v.optBoolean("vive"), on -> MenuUi.sendAdv(scope, "vive", String.valueOf(on)));
            // (dicho simple: con SteamVR estas dos opciones no hacen nada)
            TextView sv = Ui.label(ctx, I18n.t("Emular controles hace que el juego crea que tenés otros controles en la mano. Solo sirve en los juegos que se abren sin SteamVR: con SteamVR no cambia nada (ahí los controles los elige SteamVR)."), 13, Ui.TEXT2, false);
            sv.setPadding(dp(ctx, 4), dp(ctx, 8), 0, dp(ctx, 6));
            left.addView(sv);
        }
        right.addView(Ui.section(ctx, I18n.t("Rendimiento")));
        int sc = (int) Math.round(v.optDouble("scale", 1) * 100), fk = (int) Math.round(v.optDouble("fovk", 1) * 100);
        String[] sn = new String[MenuUi.ADV_SCALES.length];
        int si = -1;
        for (int i = 0; i < sn.length; i++) { sn[i] = MenuUi.ADV_SCALES[i] + "%"; if (MenuUi.ADV_SCALES[i] == sc) si = i; }
        pills(I18n.t("Escala de render"), I18n.t("El juego dibuja menos píxeles y la Mac los agranda con MetalFX: más cuadros por segundo") + again,
                sn, si, i -> MenuUi.sendAdv(scope, "scale", String.valueOf(MenuUi.ADV_SCALES[i] / 100.0)));
        String[] fn = new String[MenuUi.ADV_FOVS.length];
        int fi = -1;
        for (int i = 0; i < fn.length; i++) { fn[i] = MenuUi.ADV_FOVS[i] + "%"; if (MenuUi.ADV_FOVS[i] == fk) fi = i; }
        pills(I18n.t("Campo de visión"), I18n.t("Las esquinas casi no se ven por las lentes: si el juego no las dibuja, rinde más") + again,
                fn, fi, i -> MenuUi.sendAdv(scope, "fovk", String.valueOf(MenuUi.ADV_FOVS[i] / 100.0)));
    }

    /// Página «Manos y láser»: a la izquierda jugar con las manos y sus gestos; a la derecha el ángulo de las manos del juego
    private void renderHands() {
        list = left;
        left.addView(Ui.section(ctx, I18n.t("Jugar con las manos")));
        toggle(I18n.t("Jugar con las manos (experimental)"), I18n.t("Sin controles, tus manos hacen de control con gestos. No se recomienda en juegos rápidos."),
                prefs().getBoolean("handGestures", true), on -> { prefs().edit().putBoolean("handGestures", on).apply(); host.setHandGestures(on); });
        LinearLayout gn = Ui.row(ctx, "hand", I18n.t("Gestos de las manos"), I18n.t("Joystick virtual, qué hace cada gesto y macros (con dibujos)"));
        gn.addView(Ui.label(ctx, "›", 26, Ui.TEXT2, false));
        gn.setOnClickListener(v -> { gesturesPage = true; drawnKey = ""; render(); slide(1); });
        left.addView(gn);
        if (prefs().getBoolean("handGestures", true)) {
            LinearLayout cr = Ui.row(ctx, "hand", I18n.t("Calibrar las manos"), I18n.t("Con los controles en la mano: después, sin controles, el juego ve tus manos como si los tuvieras agarrados"));
            TextView go = Ui.primary(ctx, I18n.t("Calibrar"));
            go.setOnClickListener(v -> { if (calMsg == null) calibrate(5); });
            cr.addView(go);
            left.addView(cr);
            if (calMsg != null) {
                TextView m = Ui.label(ctx, calMsg, 16, Ui.ACCENT_TEXT, true);
                m.setPadding(dp(ctx, 8), dp(ctx, 10), dp(ctx, 8), dp(ctx, 4));
                left.addView(m);
            }
        }
        left.addView(Ui.section(ctx, I18n.t("Cámara")));
        toggle(I18n.t("Manos reales en el juego (experimental)"), I18n.t("Tus manos con la cámara del visor, encima del juego"),
                prefs().getBoolean("gameHands", false), on -> { prefs().edit().putBoolean("gameHands", on).apply(); host.setGameHands(on); });

        // Derecha: el ángulo de las manos (y del láser) del juego, que se nota al instante
        right.addView(Ui.section(ctx, I18n.t("Ángulo de las manos y el láser del juego")));
        TextView hint = Ui.label(ctx, I18n.t("Para cuando jugás con las manos: si la mano o el láser del juego no coinciden con tu mano, probá estas opciones mirando el juego. Se guardan para cada juego."), 13, Ui.TEXT2, false);
        hint.setPadding(dp(ctx, 4), 0, 0, dp(ctx, 4));
        right.addView(hint);
        for (String side : new String[]{"L", "R"}) {
            TextView hs = Ui.label(ctx, I18n.t(side.equals("L") ? "Mano izquierda" : "Mano derecha"), 15, Ui.ACCENT_TEXT, true);
            hs.setPadding(dp(ctx, 4), dp(ctx, 14), 0, 0);
            right.addView(hs);
            stepper(I18n.t("Inclinación"), I18n.t("Hacia abajo si apunta muy arriba; hacia arriba si apunta muy abajo"), handKey("handPitchOff" + side), 90,
                    I18n.t("abajo"), I18n.t("arriba"));
            stepper(I18n.t("Giro"), I18n.t("Si la palma del juego mira a otro lado que la tuya"), handKey("handRollOff" + side), 180,
                    I18n.t("izquierda"), I18n.t("derecha"));
        }
        TextView reset = Ui.pill(ctx, I18n.t("Volver a lo recomendado"));
        reset.setOnClickListener(v -> { prefs().edit().remove(handKey("handPitchOffL")).remove(handKey("handRollOffL")).remove(handKey("handPitchOffR")).remove(handKey("handRollOffR")).apply(); host.resetHandCal(); applyAngles(); drawnKey = ""; render(); });
        LinearLayout.LayoutParams rlp2 = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rlp2.topMargin = dp(ctx, 12);
        right.addView(reset, rlp2);
    }

    /// Página «Gestos de las manos»: arriba el perfil (sala VR o juegos); mano izquierda a la izquierda, derecha a la derecha
    private void renderGestures() {
        Runnable redraw = () -> { drawnKey = ""; render(); };
        GestureUi gu = new GestureUi(ctx, prefs(), host::applyGestures, redraw);
        gu.profilePicker(left, gestureProfile, i -> { gestureProfile = i; drawnKey = ""; render(); });
        GestureUi.note(ctx, left);
        gu.actions(left, gestureProfile, 0);
        gu.actions(right, gestureProfile, 1);
        gu.macrosSection(left, gestureProfile);   // (al final, después de los gestos)
    }

    /// Página «Ventanas y pantallas»: a la izquierda las pantallas, a la derecha las ventanas (agrupadas por app)
    private void renderScreens(JSONObject st) {
        if (st == null) { left.addView(Ui.label(ctx, I18n.t("Sin conexión con la Mac"), 15, Ui.TEXT2, false)); return; }
        left.addView(Ui.section(ctx, I18n.t("Pantallas")));
        JSONObject md = st.optJSONObject("mainDisplay");
        if (md != null) {
            final int id = md.optInt("id"), w = md.optInt("w"), h = md.optInt("h");
            final String name = I18n.t("Pantalla principal");
            screenRow(left, "display", name, md.optString("name") + " · " + w + "×" + h, host.isWindowOpen(id), () -> host.openGameWindow(id, name, "", w, h));
        }
        JSONArray ds = st.optJSONArray("displays");
        for (int i = 0; ds != null && i < ds.length(); i++) {
            JSONObject d = ds.optJSONObject(i);
            final int id = d.optInt("id"), w = d.optInt("w"), h = d.optInt("h");
            final String name = d.optString("name");
            screenRow(left, "display", name, I18n.t("Monitor · ") + w + "×" + h, host.isWindowOpen(id), () -> host.openGameWindow(id, name, "", w, h));
        }
        left.addView(Ui.section(ctx, I18n.t("Monitor virtual")));
        screenRow(left, "addDisplay", I18n.t("Monitor virtual"), I18n.t("Una pantalla más, solo en el Quest"), host.isWindowOpen(WindowUi.MONITOR_ID),
                () -> host.openGameWindow(WindowUi.MONITOR_ID, I18n.t("Monitor virtual"), "", 1600, 1000));

        right.addView(Ui.section(ctx, I18n.t("Ventanas")));
        JSONArray ws = st.optJSONArray("windows");
        if (ws == null || ws.length() == 0) {
            right.addView(Ui.label(ctx, I18n.t("No hay ventanas abiertas en la Mac."), 15, Ui.TEXT2, false));
            return;
        }
        // Agrupadas por app, en orden alfabético
        java.util.TreeMap<String, java.util.List<JSONObject>> byApp = new java.util.TreeMap<>(String.CASE_INSENSITIVE_ORDER);
        for (int i = 0; i < ws.length(); i++) {
            JSONObject w = ws.optJSONObject(i);
            byApp.computeIfAbsent(w.optString("app"), k -> new java.util.ArrayList<>()).add(w);
        }
        for (java.util.Map.Entry<String, java.util.List<JSONObject>> e : byApp.entrySet()) {
            TextView appName = Ui.label(ctx, e.getKey(), 14, Ui.TEXT2, true);
            appName.setPadding(dp(ctx, 4), dp(ctx, 12), 0, 0);
            right.addView(appName);
            for (JSONObject w : e.getValue()) {
                final int id = w.optInt("id"), ww = w.optInt("w"), hh = w.optInt("h");
                final String app = w.optString("app"), t = w.optString("title");
                screenRow(right, "window", t.isEmpty() ? app : t, ww + "×" + hh, host.isWindowOpen(id), () -> host.openGameWindow(id, app, t, ww, hh));
            }
        }
    }

    /// Animación al cambiar de página: las columnas entran deslizándose
    private void slide(int dir) {
        for (View v : new View[]{left, right}) {
            v.animate().cancel();
            v.setAlpha(0f); v.setTranslationX(dir * dp(ctx, 30));
            v.animate().alpha(1f).translationX(0).setDuration(200).setInterpolator(new android.view.animation.DecelerateInterpolator(1.6f)).start();
        }
    }

    /// Calibrar las manos: cuenta regresiva con el pedido, después mide (1,5 s) y muestra el resultado
    private void calibrate(int n) {
        String ask = I18n.t("Agarrá los dos controles como para jugar, delante tuyo y a la vista del visor. Quedate quieto…");
        if (n > 0) { calMsg = ask + " " + n; render(); left.postDelayed(() -> calibrate(n - 1), 1000); return; }
        calMsg = I18n.t("Midiendo… no te muevas"); render();
        host.handCalibrate(st -> {
            calMsg = st == 3 ? I18n.t("Listo: las dos manos quedaron calibradas.")
                   : st == 1 ? I18n.t("Solo se calibró la mano izquierda (la derecha no se vio bien). Probá de nuevo.")
                   : st == 2 ? I18n.t("Solo se calibró la mano derecha (la izquierda no se vio bien). Probá de nuevo.")
                   : st == 8 ? I18n.t("Tu visor no pudo seguir las manos y los controles a la vez. Actualizá el visor y probá de nuevo.")
                   : I18n.t("No vi tus manos con los controles. Probá de nuevo, con los controles a la vista.");
            render();
            left.postDelayed(() -> { calMsg = null; render(); }, 6000);
        });
    }

    /// El ángulo de las manos se guarda por juego (cada juego pone la mano a su manera): la clave lleva el nombre del juego abierto
    static String handKey(String base) {
        org.json.JSONObject st = Link.I.state();
        String g = st == null ? "" : st.optString("gameName", "");
        return g.isEmpty() ? base : base + "@" + g;
    }

    private void applyAngles() { host.setHandAngles(0, 0); }   // (la parte VR lee los valores de cada mano)

    /// Ajuste fino de a 5°: «−» valor «+» (y se aplica al instante); mantener apretado repite
    private void stepper(String title, String hint, String key, int max, String lessName, String moreName) {
        LinearLayout box = new LinearLayout(ctx);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(ctx, 18), dp(ctx, 12), dp(ctx, 14), dp(ctx, 12));
        box.setBackground(Ui.hoverable(ctx, Ui.FILL, 20, false));
        box.addView(Ui.label(ctx, title, 16, Ui.TEXT, true));
        if (hint != null) box.addView(Ui.label(ctx, hint, 13, Ui.TEXT2, false));
        LinearLayout row = new LinearLayout(ctx);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, dp(ctx, 10), 0, 0);
        final int cur = prefs().getInt(key, 0);
        TextView val = Ui.label(ctx, (cur > 0 ? "+" : "") + cur + "°", 22, cur == 0 ? Ui.TEXT : Ui.ACCENT_TEXT, true);
        val.setGravity(Gravity.CENTER);
        java.util.function.IntConsumer step = d -> {
            int v = Math.max(-max, Math.min(max, prefs().getInt(key, 0) + d));
            prefs().edit().putInt(key, v).apply();
            applyAngles();
            val.setText((v > 0 ? "+" : "") + v + "°");
            val.setTextColor(v == 0 ? Ui.TEXT : Ui.ACCENT_TEXT);
        };
        String[][] btns = {{"−15", "-15"}, {"−5", "-5"}, null, {"+5", "5"}, {"+15", "15"}};
        for (String[] bt : btns) {
            if (bt == null) { row.addView(val, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.4f)); continue; }
            final int d = Integer.parseInt(bt[1]);
            TextView b = Ui.pill(ctx, bt[0]);
            b.setTextSize(15);
            b.setOnClickListener(v -> step.accept(d));
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            lp.leftMargin = dp(ctx, 4); lp.rightMargin = dp(ctx, 4);
            row.addView(b, lp);
        }
        box.addView(row);
        LinearLayout ends = new LinearLayout(ctx);
        ends.setOrientation(LinearLayout.HORIZONTAL);
        TextView l = Ui.label(ctx, "← " + lessName, 12, Ui.TEXT3, false), r = Ui.label(ctx, moreName + " →", 12, Ui.TEXT3, false);
        ends.addView(l, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        r.setGravity(Gravity.END);
        ends.addView(r, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        ends.setPadding(dp(ctx, 4), dp(ctx, 4), dp(ctx, 4), 0);
        box.addView(ends);
        LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        blp.topMargin = dp(ctx, 8);
        right.addView(box, blp);
    }

    /// Igual que pills(), pero en la columna izquierda
    private void leftPills(String title, String hint, String[] names, int cur, java.util.function.IntConsumer pick) {
        int before = right.getChildCount();
        pills(title, hint, names, cur, pick);
        View v = right.getChildAt(before);
        right.removeViewAt(before);
        left.addView(v);
    }

    private static int indexOf(int[] a, int v) {
        int best = 0;
        for (int i = 0; i < a.length; i++) if (Math.abs(a[i] - v) < Math.abs(a[best] - v)) best = i;
        return best;
    }

    /// Imagen del juego: perfil rápido, detalle opcional y «Aplicar» (lo guarda la Mac)
    private void gameQuality(JSONObject st) {
        right.addView(Ui.section(ctx, I18n.t("Imagen del juego")));
        JSONObject cfg = st == null ? null : st.optJSONObject("cfg");
        if (cfg == null) {
            right.addView(Ui.label(ctx, I18n.t("Sin conexión con la Mac"), 15, Ui.TEXT2, false));
            return;
        }
        // Para este juego o para todos: si el juego ya tiene su propia calidad, arranca en «este juego»
        JSONObject advSt = st.optJSONObject("adv"), g = advSt == null ? null : advSt.optJSONObject("game");
        JSONObject ownAll = advSt == null ? null : advSt.optJSONObject("own");
        JSONObject own = g == null || ownAll == null ? null : ownAll.optJSONObject(g.optString("name"));
        if (qAll < 0) qAll = own != null && own.has("eye") ? 0 : 1;
        if (g != null) pills(I18n.t("Para"), I18n.t("Un juego con calidad propia siempre usa la suya"),
                new String[]{I18n.t("Este juego"), I18n.t("Todos los juegos")}, qAll, i -> { qAll = i; selEye = -1; applied = false; });
        else qAll = 1;
        JSONObject q = cfg;   // lo que vale ahora para lo elegido: la general o la del juego encima
        if (qAll == 0 && own != null) {
            try { q = new JSONObject(cfg.toString()); for (String k : new String[]{"eye", "fps", "mbps", "fov"}) if (own.has(k)) q.put(k, own.get(k)); }
            catch (Exception ignored) { }
        }
        int curEye = indexOf(EYES, q.optInt("eye", 1024)), curFps = indexOf(FPSS, q.optInt("fps", 90)), curMbps = indexOf(MBPSS, q.optInt("mbps", 70));
        int curFov = MenuUi.fovLevel(q), curFovC = MenuUi.fovSize(q);
        if (selEye < 0) { selEye = curEye; selFps = curFps; selMbps = curMbps; selFov = curFov; selFovC = curFovC; }
        int prof = MenuUi.presetOf(selEye, selFps, selMbps);
        if (prof < 0) { custEye = selEye; custFps = selFps; custMbps = selMbps; }   // (para volver a «Personalizado» con lo tuyo)
        final int nP = MenuUi.PRESETS.length;
        String[] pn = new String[nP + 1];
        for (int i = 0; i < nP; i++) pn[i] = I18n.t(MenuUi.PRESET_NAMES[i]) + (i == MenuUi.recommendedPreset() ? " ★" : "");
        pn[nP] = I18n.t("Personalizado");
        final boolean custom = showDetail || prof < 0;
        pills(I18n.t("Calidad"), custom ? I18n.t("Elegí cada ajuste a tu gusto") : I18n.t(MenuUi.presetFor(prof)),
                pn, custom ? nP : prof, i -> {
                    if (i == nP) {
                        showDetail = true;
                        if (custEye >= 0) { selEye = custEye; selFps = custFps; selMbps = custMbps; }
                    } else { showDetail = false; selEye = MenuUi.PRESETS[i][0]; selFps = MenuUi.PRESETS[i][1]; selMbps = MenuUi.PRESETS[i][2]; }
                    applied = false;
                });
        if (showDetail || prof < 0) {
            pills(I18n.t("Nitidez"), I18n.t("Píxeles por ojo · más = la Mac trabaja más") + "\n" + I18n.t("Hay que volver a abrir el juego para que se aplique."),
                    new String[]{"1024", "1280", "1536", "1832", "2048", "2304", "2560"}, selEye, i -> { selEye = i; applied = false; });
            pills(I18n.t("Fluidez"), I18n.t("Cuadros por segundo del visor"),
                    new String[]{"72 Hz", "90 Hz", "120 Hz"}, selFps, i -> { selFps = i; applied = false; });
            pills(I18n.t("Calidad de imagen"), I18n.t("Más = menos manchas, pide más al Wi-Fi"),
                    new String[]{"40", "70", "100", "150", "200 Mbps"}, selMbps, i -> { selMbps = i; applied = false; });
        }
        // Foveated encoding: el borde de cada ojo va más chico (menos demora, más nitidez en el centro)
        pills(I18n.t("Foveated encoding"), I18n.t("Borde más liviano: menos demora y un centro más nítido"),
                new String[]{I18n.t("Apagado"), I18n.t("Suave"), I18n.t("Medio"), I18n.t("Fuerte")}, selFov, i -> { selFov = i; applied = false; });
        if (selFov > 0) pills(I18n.t("Tamaño del centro nítido"), null,
                new String[]{I18n.t("Chico"), I18n.t("Medio"), I18n.t("Grande")}, selFovC, i -> { selFovC = i; applied = false; });
        boolean changed = selEye != curEye || selFps != curFps || selMbps != curMbps || selFov != curFov || (selFov > 0 && selFovC != curFovC);
        LinearLayout row = new LinearLayout(ctx);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(ctx, 4), dp(ctx, 10), 0, dp(ctx, 6));
        TextView apply = changed ? Ui.primary(ctx, I18n.t("Aplicar")) : Ui.pill(ctx, I18n.t(applied ? "Aplicado" : "Así está ahora"));
        apply.setEnabled(changed);
        if (!changed) apply.setAlpha(0.6f);
        apply.setOnClickListener(v -> {
            String vals = "\"eye\":" + EYES[selEye] + ",\"fps\":" + FPSS[selFps] + ",\"mbps\":" + MBPSS[selMbps]
                    + ",\"fov\":\"" + MenuUi.fovString(ctx, selFov, selFovC) + "\"";
            Link.I.send(qAll == 0 ? "{\"type\":\"gamecfg\",\"scope\":\"game\"," + vals + "}" : "{\"type\":\"settings\"," + vals + "}");
            applied = true; drawnKey = ""; render();
        });
        row.addView(apply);
        TextView now = Ui.label(ctx, "  " + I18n.t("Ahora: ") + cfg.optString("run", EYES[curEye] + " · " + FPSS[curFps] + " Hz · " + MBPSS[curMbps] + " Mbps"), 13, Ui.TEXT3, false);
        row.addView(now);
        right.addView(row);
        if (changed || applied) {
            TextView n = Ui.label(ctx, I18n.t("Al aplicar, la imagen se corta unos segundos. La nitidez nueva se ve del todo la próxima vez que abras el juego."), 13, Ui.TEXT2, false);
            n.setPadding(dp(ctx, 4), 0, 0, dp(ctx, 6));
            right.addView(n);
        }
    }

    /// Fila de opciones (pastillas): título, ayuda y una opción elegida
    private void pills(String title, String hint, String[] names, int cur, java.util.function.IntConsumer pick) {
        LinearLayout box = new LinearLayout(ctx);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(ctx, 18), dp(ctx, 12), dp(ctx, 14), dp(ctx, 12));
        box.setBackground(Ui.hoverable(ctx, Ui.FILL, 20, false));
        box.addView(Ui.label(ctx, title, 16, Ui.TEXT, true));
        if (hint != null) box.addView(Ui.label(ctx, hint, 13, Ui.TEXT2, false));
        LinearLayout row = new LinearLayout(ctx);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setPadding(0, dp(ctx, 10), 0, 0);
        for (int i = 0; i < names.length; i++) {
            final int m = i;
            TextView b = i == cur ? Ui.primary(ctx, names[i]) : Ui.pill(ctx, names[i]);
            b.setTextSize(14);
            b.setGravity(Gravity.CENTER);
            b.setOnClickListener(v -> { pick.accept(m); drawnKey = ""; render(); });
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            if (i > 0) lp.leftMargin = dp(ctx, 8);
            row.addView(b, lp);
        }
        box.addView(row);
        LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        blp.topMargin = dp(ctx, 8);
        right.addView(box, blp);
    }

    /// Fila de opciones cortas (la elegida resaltada); al tocar se aplica y se vuelve a dibujar
    private void pills(String[] names, int sel, java.util.function.IntConsumer pick) {
        LinearLayout r = new LinearLayout(ctx);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setPadding(0, dp(ctx, 4), 0, dp(ctx, 4));
        for (int i = 0; i < names.length; i++) {
            final int k = i;
            TextView b = i == sel ? Ui.primary(ctx, names[i]) : Ui.pill(ctx, names[i]);
            b.setTextSize(14);
            b.setPadding(dp(ctx, 14), dp(ctx, 6), dp(ctx, 14), dp(ctx, 6));
            b.setOnClickListener(v -> { pick.accept(k); drawnKey = ""; render(); });
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.rightMargin = dp(ctx, 6);
            r.addView(b, lp);
        }
        left.addView(r);
    }

    private void toggle(String title, String hint, boolean on, java.util.function.Consumer<Boolean> set) {
        LinearLayout r = new LinearLayout(ctx);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(dp(ctx, 18), dp(ctx, 12), dp(ctx, 14), dp(ctx, 12));
        r.setBackground(Ui.hoverable(ctx, Ui.FILL, 20, false));
        r.setClickable(true);
        LinearLayout txt = new LinearLayout(ctx);
        txt.setOrientation(LinearLayout.VERTICAL);
        txt.addView(Ui.label(ctx, title, 16, Ui.TEXT, true));
        if (hint != null) txt.addView(Ui.label(ctx, hint, 13, Ui.TEXT2, false));
        r.addView(txt, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        FrameLayout sw = new FrameLayout(ctx);
        GradientDrawable track = new GradientDrawable();
        track.setColor(on ? Ui.ACCENT : Color.argb(70, 255, 255, 255));
        track.setCornerRadius(Ui.rad(ctx, 999));
        sw.setBackground(track);
        View thumb = new View(ctx);
        GradientDrawable th = new GradientDrawable();
        th.setCornerRadius(Ui.dp(ctx, 5));   // (casi cuadrado, como el resto)
        th.setColor(Color.WHITE);
        thumb.setBackground(th);
        FrameLayout.LayoutParams tlp = new FrameLayout.LayoutParams(dp(ctx, 26), dp(ctx, 26), Gravity.CENTER_VERTICAL | (on ? Gravity.END : Gravity.START));
        tlp.setMargins(dp(ctx, 3), 0, dp(ctx, 3), 0);
        sw.addView(thumb, tlp);
        r.addView(sw, new LinearLayout.LayoutParams(dp(ctx, 56), dp(ctx, 32)));
        r.setOnClickListener(v -> { set.accept(!on); drawnKey = ""; render(); });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(ctx, 8);
        list.addView(r, lp);
    }
}
