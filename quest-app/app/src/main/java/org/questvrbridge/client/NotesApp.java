package org.questvrbridge.client;

import android.content.Context;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.text.Editable;
import android.text.TextWatcher;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

/**
 * Notas de VRmin OS: la lista a la izquierda y la nota a la derecha (como en visionOS). Se guardan en el Quest y, con la
 * Mac conectada, se sincronizan con la app Notas de la Mac (para los dos lados): cada nota recuerda cuál es en la Mac.
 */
final class NotesApp {
    interface Host { void keyboard(KeyboardUi.Target target); }

    private final Context c;
    private final Host host;
    private final File file;
    private JSONArray notes;
    private int current = 0;
    private boolean opening = false;   // (al abrir una nota no cuenta como cambio)
    private final LinearLayout list;
    private final EditText editor;
    private final View root;
    private final TextView status;
    private final android.os.Handler ui = new android.os.Handler(android.os.Looper.getMainLooper());
    private final Runnable push = this::pushCurrent;

    NotesApp(Context c, Host host) {
        this.c = c;
        this.host = host;
        file = new File(c.getFilesDir(), "notas.json");
        notes = load();
        if (notes.length() == 0) notes.put(newNote());

        list = new LinearLayout(c);
        list.setOrientation(LinearLayout.VERTICAL);
        editor = new EditText(c);
        editor.setShowSoftInputOnFocus(false);   // (el teclado es el del visor)
        editor.setTextColor(WidgetKit.text());
        editor.setTextSize(TypedValue.COMPLEX_UNIT_SP, 17);
        editor.setGravity(Gravity.TOP | Gravity.START);
        editor.setBackground(null);
        editor.setHint(I18n.t("Escribí acá…"));
        editor.setHintTextColor(WidgetKit.sub());
        editor.setOnClickListener(v -> host.keyboard(LocalInput.edit(editor, null)));
        editor.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int d) { }
            @Override public void onTextChanged(CharSequence s, int a, int b, int d) { }
            @Override public void afterTextChanged(Editable s) {
                if (opening) return;
                try { notes.getJSONObject(current).put("text", s.toString()).put("at", System.currentTimeMillis()); save(); renderList(); } catch (Exception ignored) { }
                ui.removeCallbacks(push); ui.postDelayed(push, 1500);   // (a la Mac, cuando dejás de escribir un momento)
            }
        });

        LinearLayout side = new LinearLayout(c);
        side.setOrientation(LinearLayout.VERTICAL);
        int p = WidgetKit.dp(c, 12);
        side.setPadding(p, p, p, p);
        GradientDrawable sb = new GradientDrawable();
        sb.setColor(Color.argb(20, 255, 255, 255));
        sb.setCornerRadius(WidgetKit.dp(c, 26));
        side.setBackground(sb);
        TextView add = new TextView(c);
        add.setText(I18n.t("+ Nueva nota"));
        add.setTextColor(WidgetKit.ACCENT);
        add.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        add.setTypeface(WidgetKit.MEDIUM);
        add.setPadding(WidgetKit.dp(c, 8), WidgetKit.dp(c, 6), 0, WidgetKit.dp(c, 10));
        add.setOnClickListener(v -> { notes.put(newNote()); open(notes.length() - 1); host.keyboard(LocalInput.edit(editor, null)); });
        side.addView(add);
        ScrollView sv = new ScrollView(c);
        sv.setVerticalScrollBarEnabled(false);
        sv.addView(list);
        side.addView(sv, new LinearLayout.LayoutParams(-1, 0, 1f));
        status = new TextView(c);   // (la sincronización con la Mac, abajo y chiquito)
        status.setTextColor(WidgetKit.sub());
        status.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        status.setPadding(WidgetKit.dp(c, 8), WidgetKit.dp(c, 6), WidgetKit.dp(c, 8), 0);
        side.addView(status);

        LinearLayout row = new LinearLayout(c);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.addView(side, new LinearLayout.LayoutParams(WidgetKit.dp(c, 230), -1));
        LinearLayout.LayoutParams el = new LinearLayout.LayoutParams(0, -1, 1f);
        el.leftMargin = WidgetKit.dp(c, 18);
        row.addView(editor, el);
        root = OsScreens.window(c, I18n.t("Notas"), row, false);
        open(newestIndex());
        // las notas de la Mac
        Link.notes = this::fromMac;
        if (Link.I.isConnected()) { status.setText(I18n.t("Buscando las notas de la Mac…")); Link.I.send("{\"type\":\"notes\",\"msg\":\"list\"}"); }
        else status.setText(I18n.t("Conectá la Mac para ver sus notas."));
    }

    /** Lo que contesta la Mac: sus notas (se suman o se actualizan), o que guardó una */
    private void fromMac(JSONObject o) {
        try {
            if (o.has("err")) {
                status.setText(I18n.t(o.optString("err").equals("permiso") ? "Permití que VRmin Host use Notas (Ajustes del Sistema › Privacidad › Automatización)."
                        : "No se pudieron leer las notas de la Mac."));
                return;
            }
            if (o.has("saved")) {
                JSONObject sv = o.getJSONObject("saved");
                for (int i = 0; i < notes.length(); i++) {
                    JSONObject n = notes.getJSONObject(i);
                    if (!n.optString("lid").equals(sv.optString("lid"))) continue;
                    boolean wasNew = n.optString("mac").isEmpty();
                    n.put("mac", sv.optString("id")); n.remove("pending");
                    if (wasNew) send(n);   // (lo que escribiste mientras se creaba allá)
                }
                save();
                return;
            }
            JSONArray list = o.optJSONArray("list");
            if (list == null) return;
            String cur = notes.optJSONObject(current) == null ? "" : notes.optJSONObject(current).optString("lid");
            for (int k = 0; k < list.length(); k++) {
                JSONObject m = list.getJSONObject(k);
                JSONObject mine = null;
                for (int i = 0; i < notes.length() && mine == null; i++) if (notes.getJSONObject(i).optString("mac").equals(m.optString("id"))) mine = notes.getJSONObject(i);
                if (mine == null) notes.put(new JSONObject().put("text", m.optString("text")).put("at", m.optLong("at")).put("mac", m.optString("id")).put("lid", java.util.UUID.randomUUID().toString()));
                else if (m.optLong("at") > mine.optLong("at") + 2000) mine.put("text", m.optString("text")).put("at", m.optLong("at"));
            }
            // las del visor que todavía no están en la Mac (con algo escrito): se crean allá
            for (int i = 0; i < notes.length(); i++) {
                JSONObject n = notes.getJSONObject(i);
                if (n.optString("mac").isEmpty() && !n.optString("text").trim().isEmpty()) send(n);
            }
            // (de la más vieja a la más nueva: la lista muestra arriba la última)
            java.util.List<JSONObject> l = new java.util.ArrayList<>();
            for (int i = 0; i < notes.length(); i++) l.add(notes.getJSONObject(i));
            l.sort((a, b) -> Long.compare(a.optLong("at"), b.optLong("at")));
            notes = new JSONArray(l);
            save();
            int at = 0;
            for (int i = 0; i < notes.length(); i++) if (notes.getJSONObject(i).optString("lid").equals(cur)) at = i;
            open(cur.isEmpty() ? newestIndex() : at);
            status.setText(I18n.t("Sincronizadas con la Mac"));
        } catch (Exception e) { status.setText(I18n.t("No se pudieron leer las notas de la Mac.")); }
    }

    private void pushCurrent() {
        JSONObject n = notes.optJSONObject(current);
        if (n != null && !n.optString("text").trim().isEmpty()) send(n);
    }

    /** Una nota a la Mac (nueva allá, o la misma de siempre) */
    private void send(JSONObject n) {
        if (!Link.I.isConnected()) return;
        try {
            if (n.optString("mac").isEmpty()) {   // (una nueva: se crea una sola vez; lo demás va cuando la Mac conteste)
                if (n.optBoolean("pending")) return;
                n.put("pending", true);
            }
            Link.I.send(new JSONObject().put("type", "notes").put("msg", "save").put("nid", n.optString("mac")).put("lid", n.optString("lid"))
                    .put("text", n.optString("text")).toString());
        } catch (Exception ignored) { }
    }

    View view() { return root; }

    private void open(int i) {
        current = Math.max(0, Math.min(notes.length() - 1, i));
        String t = notes.optJSONObject(current) == null ? "" : notes.optJSONObject(current).optString("text");
        opening = true;
        editor.setText(t);
        opening = false;
        editor.setSelection(editor.length());
        renderList();
    }

    private void renderList() {
        list.removeAllViews();
        for (int i = notes.length() - 1; i >= 0; i--) {
            JSONObject n = notes.optJSONObject(i);
            if (n == null) continue;
            String t = n.optString("text").trim();
            String title = t.isEmpty() ? I18n.t("Nota nueva") : t.split("\n", 2)[0];
            TextView v = new TextView(c);
            v.setText(title);
            v.setSingleLine(true);
            v.setEllipsize(android.text.TextUtils.TruncateAt.END);
            v.setTextColor(WidgetKit.text());
            v.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
            v.setTypeface(i == current ? WidgetKit.MEDIUM : null);
            int p = WidgetKit.dp(c, 10);
            v.setPadding(p, p, p, p);
            GradientDrawable g = new GradientDrawable();
            g.setColor(i == current ? Color.argb(40, 255, 255, 255) : Color.TRANSPARENT);
            g.setCornerRadius(WidgetKit.dp(c, 16));
            v.setBackground(WidgetKit.hover(c, g, 16));
            final int k = i;
            v.setOnClickListener(x -> open(k));
            list.addView(v, new LinearLayout.LayoutParams(-1, -2));
        }
    }

    private int newestIndex() {
        int best = 0; long at = -1;
        for (int i = 0; i < notes.length(); i++) { long a = notes.optJSONObject(i).optLong("at"); if (a > at) { at = a; best = i; } }
        return best;
    }

    private static JSONObject newNote() {
        try { return new JSONObject().put("text", "").put("at", System.currentTimeMillis()).put("lid", java.util.UUID.randomUUID().toString()); }
        catch (Exception e) { return new JSONObject(); }
    }

    private JSONArray load() {
        try {
            JSONArray a = file.exists() ? new JSONArray(new String(Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8)) : new JSONArray();
            for (int i = 0; i < a.length(); i++) {
                if (!a.getJSONObject(i).has("lid")) a.getJSONObject(i).put("lid", java.util.UUID.randomUUID().toString());   // (las de antes)
                a.getJSONObject(i).remove("pending");
            }
            return a;
        } catch (Exception e) { return new JSONArray(); }
    }

    private void save() {
        try {
            File tmp = new File(file.getPath() + ".nuevo");
            Files.write(tmp.toPath(), notes.toString().getBytes(StandardCharsets.UTF_8));
            if (!tmp.renameTo(file)) Files.write(file.toPath(), notes.toString().getBytes(StandardCharsets.UTF_8));
        } catch (Exception ignored) { }
    }
}
