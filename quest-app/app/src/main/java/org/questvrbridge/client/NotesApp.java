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
    private final java.util.Map<String,String> sending=new java.util.HashMap<>();
    private final java.util.Map<String,String> tokens=new java.util.HashMap<>();
    private boolean closed,readError,writeError;
    private static String tr(String es,String en){return I18n.english()?en:es;}
    private void state() {
        boolean dirty=false;
        for(int i=0;i<notes.length();i++) dirty |= notes.optJSONObject(i).optBoolean("dirty");
        status.setText(readError || writeError ? tr("No se pudo guardar. Revisá el almacenamiento.","Save failed. Check storage.") :
            !sending.isEmpty()?tr("Esperando confirmación…","Waiting for confirmation…"):
            dirty?tr("Guardado local · Tocar para sincronizar","Saved locally · Tap to sync"):
            Link.I.isConnected()?I18n.host("Sincronizadas con la Mac"):tr("Guardado en el visor","Saved on headset"));
    }
    void reconnect() {
        if(!closed && Link.I.isConnected()) Link.I.send("{\"type\":\"notes\",\"msg\":\"list\"}");
    }
    private boolean localPending;
    private final Runnable flushLocal=()->flush();
    void flush() {
        ui.removeCallbacks(flushLocal);
        if(localPending){save();renderList();}
    }
    void dispose() {
        flush(); ui.removeCallbacksAndMessages(null);
        closed=true; Link.notes=null;
    }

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
        editor.setLineSpacing(WidgetKit.dp(c,3),1f);
        editor.setHighlightColor(Ui.ACCENT_SEG);
        editor.setBackground(null);
        editor.setHint(I18n.t("Escribí acá…"));
        editor.setHintTextColor(WidgetKit.sub());
        editor.setOnClickListener(v -> host.keyboard(LocalInput.edit(editor, null)));
        editor.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int d) { }
            @Override public void onTextChanged(CharSequence s, int a, int b, int d) { }
            @Override public void afterTextChanged(Editable s) {
                if (opening) return;
                try { JSONObject n=notes.getJSONObject(current);
                    if(!n.optBoolean("dirty")) n.put("previous",n.optString("text"));
                    n.put("dirty",true).put("text", s.toString()).put("at", System.currentTimeMillis());
                    if(!localPending) ui.postDelayed(flushLocal,250);
                    localPending=true;
                    status.setText(tr("Guardando…","Saving…")); } catch (Exception e) { OsLog.fallo(e); }
                ui.removeCallbacks(push); ui.postDelayed(push, 1500);   // (a la Mac, cuando dejás de escribir un momento)
            }
        });

        LinearLayout side = new LinearLayout(c);
        OsScreens.sidebar(c,side,I18n.t("Notas"),"panel");
        TextView add=OsScreens.button(c,I18n.t("+ Nueva nota"),false,null);
        add.setOnClickListener(v -> { notes.put(newNote()); open(notes.length() - 1); host.keyboard(LocalInput.edit(editor, null)); });
        side.addView(add,new LinearLayout.LayoutParams(-1,-2));
        list.setPadding(0,WidgetKit.dp(c,10),0,0);
        ScrollView sv = new ScrollView(c);
        OsScreens.scrollCue(sv);
        sv.addView(list);
        side.addView(sv, new LinearLayout.LayoutParams(-1, 0, 1f));
        status = new TextView(c);   // (la sincronización con la Mac, abajo y chiquito)
        status.setTextColor(WidgetKit.sub());
        status.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        status.setPadding(WidgetKit.dp(c, 8), WidgetKit.dp(c, 6), WidgetKit.dp(c, 8), 0);
        side.addView(status);

        LinearLayout row = new LinearLayout(c);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.addView(side, new LinearLayout.LayoutParams(WidgetKit.dp(c, 230), -1));
        // Al achicar la ventana, reservar espacio para el editor sin esconder la lista.
        row.addOnLayoutChangeListener((v,l,t,r,b,ol,ot,or,ob)->{
            int width=Math.min(WidgetKit.dp(c,230),Math.max(WidgetKit.dp(c,156),(r-l)*2/5));
            if(side.getLayoutParams().width!=width) {
                android.view.ViewGroup.LayoutParams lp=side.getLayoutParams();
                lp.width=width;
                side.setLayoutParams(lp);
            }
        });
        LinearLayout.LayoutParams el = new LinearLayout.LayoutParams(0, -1, 1f);
        el.leftMargin = WidgetKit.dp(c, 18);
        row.addView(editor, el);
        editor.setPadding(WidgetKit.dp(c,6),WidgetKit.dp(c,16),WidgetKit.dp(c,14),WidgetKit.dp(c,16));
        editor.setVerticalScrollBarEnabled(true);
        editor.setScrollbarFadingEnabled(false);
        root = OsScreens.window(c,null,row,false);
        root.setAccessibilityPaneTitle(I18n.t("Notas"));
        open(newestIndex());
        // las notas de la Mac
        Link.notes = this::fromMac;
        status.setOnClickListener(v->{ if(save()) { reconnect(); state(); } });
        TextView undo=OsScreens.button(c,tr("Versión anterior","Previous version"),false,v->{
            JSONObject n=notes.optJSONObject(current);
            if(n==null || !n.has("previous")) return;
            String old=n.optString("previous"), now=n.optString("text");
            editor.setText(old);
            try { n.put("previous",now); save(); } catch (Exception e) { OsLog.fallo(e); }
        });
        side.addView(undo);
        if(readError) { editor.setEnabled(false); add.setEnabled(false); state(); return; }
        if (Link.I.isConnected()) { status.setText(I18n.host("Buscando las notas de la Mac…")); Link.I.send("{\"type\":\"notes\",\"msg\":\"list\"}"); }
        else status.setText(I18n.host("Conectá la Mac para ver sus notas."));
    }

    /** Lo que contesta la Mac: sus notas (se suman o se actualizan), o que guardó una */
    private void fromMac(JSONObject o) {
        if(closed || readError) return;
        try {
            if (o.has("err")) {
                String id=o.optString("lid");
                if(!id.isEmpty() && o.optString("token").equals(tokens.get(id))) {
                    sending.remove(id); tokens.remove(id);
                    if("conflict".equals(o.optString("err"))) {
                        for(int i=0;i<notes.length();i++) {
                            JSONObject n=notes.getJSONObject(i);
                            if(id.equals(n.optString("lid"))) { n.remove("mac"); n.remove("base"); n.remove("createToken"); }
                        }
                        save(); reconnect();
                        status.setText(tr("Cambios en ambos equipos. Se conservarán dos notas.","Both devices edited this note. Keeping both copies."));
                        return;
                    }
                }
                if("guardar".equals(o.optString("err"))) { status.setText(tr("Error en la Mac · Tocar para reintentar","Mac save failed · Tap to retry")); return; }
                status.setText(I18n.t(o.optString("err").equals("permiso") ? "Permití que VRmin Host use Notas (Ajustes del Sistema › Privacidad › Automatización)."
                        : "No se pudieron leer las notas de la Mac."));
                return;
            }
            if (o.has("saved")) {
                JSONObject sv = o.getJSONObject("saved");
                for (int i = 0; i < notes.length(); i++) {
                    JSONObject n = notes.getJSONObject(i);
                    if (!n.optString("lid").equals(sv.optString("lid"))) continue;
                    String id=n.optString("lid");
                    if(!tokens.containsKey(id) || (sv.has("token") && !sv.optString("token").equals(tokens.get(id)))) continue;
                    tokens.remove(id);
                    String sent=sending.remove(id);
                    n.put("mac",sv.getString("id")).put("base",sv.has("token")?sv.getLong("at"):0);
                    n.remove("createToken"); n.remove("creating");
                    n.put("dirty",!n.optString("text").equals(sent));
                    if(save() && n.optBoolean("dirty")) send(n);
                }
                state();
                return;
            }
            JSONArray list = o.optJSONArray("list");
            if (list == null) return;
            String cur = notes.optJSONObject(current) == null ? "" : notes.optJSONObject(current).optString("lid");
            for (int k = 0; k < list.length(); k++) {
                JSONObject m = list.getJSONObject(k);
                JSONObject mine = null;
                for (int i = 0; i < notes.length() && mine == null; i++) if (notes.getJSONObject(i).optString("mac").equals(m.optString("id"))) mine = notes.getJSONObject(i);
                if(mine==null && m.has("creation")) {
                    for(int i=0;i<notes.length();i++) {
                        JSONObject local=notes.getJSONObject(i);
                        if(local.has("createToken") && local.optString("createToken").equals(m.optString("creation"))) {
                            mine=local;
                            local.put("mac",m.getString("id")).put("base",m.optLong("at"));
                            local.put("dirty",!local.optString("text").equals(local.optString("creating")));
                            local.remove("createToken"); local.remove("creating");
                            sending.remove(local.optString("lid"));tokens.remove(local.optString("lid"));
                            break;
                        }
                    }
                }
                if (mine == null) notes.put(new JSONObject().put("text", m.optString("text")).put("at", m.optLong("at")).put("base",m.optLong("at")).put("mac", m.optString("id")).put("lid", java.util.UUID.randomUUID().toString()));
                else if(!mine.optBoolean("dirty")) {
                    if(m.optLong("at")>mine.optLong("base",mine.optLong("at"))) {
                        if(!mine.optString("text").equals(m.optString("text"))) mine.put("previous",mine.optString("text"));
                        mine.put("text",m.optString("text")).put("at",m.optLong("at"));
                    }
                    mine.put("base",m.optLong("at"));
                }
            }
            // las del visor que todavía no están en la Mac (con algo escrito): se crean allá
            for (int i = 0; i < notes.length(); i++) {
                JSONObject n = notes.getJSONObject(i);
                if(n.optBoolean("dirty") || n.optString("mac").isEmpty()) send(n);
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
            state();
        } catch (Exception e) { status.setText(I18n.host("No se pudieron leer las notas de la Mac.")); }
    }

    private void pushCurrent() {
        if(closed) return;
        for(int i=0;i<notes.length();i++) if(notes.optJSONObject(i).optBoolean("dirty")) send(notes.optJSONObject(i));
        state();
    }
    private void send(JSONObject n) {
        String id=n.optString("lid"), text=n.optString("text");
        if(!Link.I.isConnected() || sending.containsKey(id) || (text.trim().isEmpty() && n.optString("mac").isEmpty())) return;
        String token=n.optString("createToken",java.util.UUID.randomUUID().toString());
        try {
            n.put("dirty",true);
            if(n.optString("mac").isEmpty()) {
                if(!n.has("createToken")) n.put("createToken",token).put("creating",text);
                text=n.optString("creating",text);
                if(!save()) return;
            }
            sending.put(id,text); tokens.put(id,token);
            Link.I.send(new JSONObject().put("type","notes").put("msg","save").put("nid",n.optString("mac"))
                .put("lid",id).put("noteBase",n.optLong("base")).put("noteToken",token).put("text",text).toString());
            ui.postDelayed(()->{
                if(!closed && token.equals(tokens.get(id))) {
                    sending.remove(id); tokens.remove(id); state();
                }
            },20000);
        } catch(Exception e) { sending.remove(id); tokens.remove(id); state(); }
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
            OsScreens.selection(c,v,i==current);
            if(i==current) v.setTextColor(WidgetKit.accentInk());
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
            android.util.AtomicFile store=new android.util.AtomicFile(file);
            JSONArray a;
            try { a=new JSONArray(new String(store.readFully(),StandardCharsets.UTF_8)); }
            catch(java.io.FileNotFoundException missing) { if(file.exists()) throw missing; a=new JSONArray(); }
            for (int i = 0; i < a.length(); i++) {
                if (!a.getJSONObject(i).has("lid")) a.getJSONObject(i).put("lid", java.util.UUID.randomUUID().toString());   // (las de antes)
                a.getJSONObject(i).remove("pending");
            }
            return a;
        } catch (Exception e) { readError=true; return new JSONArray(); }
    }

    private boolean save() {
        if(readError) return false;
        ui.removeCallbacks(flushLocal);localPending=false;
        android.util.AtomicFile store=new android.util.AtomicFile(file);
        java.io.FileOutputStream out=null;
        try {
            out=store.startWrite();
            out.write(notes.toString().getBytes(StandardCharsets.UTF_8));
            store.finishWrite(out); writeError=false;
        } catch(Exception e) { if(out!=null) store.failWrite(out); writeError=true; }
        state(); return !writeError;
    }
}
