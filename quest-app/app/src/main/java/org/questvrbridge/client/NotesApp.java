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

/** Notas de VRmin OS: la lista a la izquierda y la nota a la derecha (como en visionOS). Se guardan en el Quest. */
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

        LinearLayout row = new LinearLayout(c);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.addView(side, new LinearLayout.LayoutParams(WidgetKit.dp(c, 230), -1));
        LinearLayout.LayoutParams el = new LinearLayout.LayoutParams(0, -1, 1f);
        el.leftMargin = WidgetKit.dp(c, 18);
        row.addView(editor, el);
        root = OsScreens.window(c, I18n.t("Notas"), row, false);
        open(newestIndex());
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
        try { return new JSONObject().put("text", "").put("at", System.currentTimeMillis()); } catch (Exception e) { return new JSONObject(); }
    }

    private JSONArray load() {
        try { return file.exists() ? new JSONArray(new String(Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8)) : new JSONArray(); }
        catch (Exception e) { return new JSONArray(); }
    }

    private void save() {
        try {
            File tmp = new File(file.getPath() + ".nuevo");
            Files.write(tmp.toPath(), notes.toString().getBytes(StandardCharsets.UTF_8));
            if (!tmp.renameTo(file)) Files.write(file.toPath(), notes.toString().getBytes(StandardCharsets.UTF_8));
        } catch (Exception ignored) { }
    }
}
