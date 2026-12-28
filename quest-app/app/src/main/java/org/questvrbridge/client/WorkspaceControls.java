package org.questvrbridge.client;

import android.content.Context;
import android.widget.LinearLayout;
import android.widget.TextView;

final class WorkspaceControls {
    // macOS puede reasignar un identificador. No recuperar otra ventana
    // por coincidencia de número ni adivinar entre dos títulos iguales.
    static org.json.JSONObject matchWindow(org.json.JSONObject state,org.json.JSONObject saved,int id) {
        org.json.JSONArray list=state==null?null:state.optJSONArray("windows");
        if(list==null || saved.optString("app").isEmpty()) return null;
        org.json.JSONObject match=null;
        int count=0;
        for(int i=0;i<list.length();i++){
            org.json.JSONObject w=list.optJSONObject(i);
            if(w==null || w.optInt("id")<=1 || w.optInt("w")<=0 || w.optInt("h")<=0 ||
               !saved.optString("app").equals(w.optString("app")) ||
               !saved.optString("title").equals(w.optString("title"))) continue;
            if(w.optInt("id")==id) return w;
            count++;match=w;
        }
        return count==1 && !saved.optString("title").isEmpty()?match:null;
    }
    static void add(Context c,LinearLayout b,SettingsApp.Host host) {
        boolean en=I18n.english();
        LinearLayout actions=new LinearLayout(c);
        actions.addView(OsScreens.button(c,en?"Arrange in front":"Ordenar al frente",false,v->host.arrange(false)),new LinearLayout.LayoutParams(0,-2,1));
        LinearLayout.LayoutParams undo=new LinearLayout.LayoutParams(0,-2,1);
        undo.leftMargin=Ui.dp(c,8);
        actions.addView(OsScreens.button(c,en?"Undo move":"Deshacer movimiento",false,v->host.arrange(true)),undo);
        b.addView(actions,OsScreens.wrap(c,10));
        b.addView(OsScreens.note(c,en?"Arranging separates groups.":"Ordenar separa los grupos."));
        b.addView(OsScreens.section(c,en?"Saved workspaces":"Espacios guardados"));
        TextView info=OsScreens.note(c,"");
        String[] names=en?new String[]{"Work","Study","Cinema","Custom"}:new String[]{"Trabajo","Estudio","Cine","Personal"};
        for(int i=0;i<names.length;i++) {
            int slot=i;
            LinearLayout row=new LinearLayout(c); row.setGravity(android.view.Gravity.CENTER_VERTICAL);
            row.addView(OsScreens.text(c,names[i],16,true),new LinearLayout.LayoutParams(0,-2,1));
            TextView load=OsScreens.button(c,en?"Load":"Recuperar",false,v->info.setText(host.workspace(slot,false)));
            load.setEnabled(host.prefs().contains("workspace."+i));
            TextView save=OsScreens.button(c,en?"Save":"Guardar",false,null);
            save.setOnClickListener(v->{
                if(load.isEnabled() && v.getTag()==null) {
                    v.setTag(true); save.setText(en?"Replace?":"¿Reemplazar?");
                    v.postDelayed(()->{v.setTag(null);save.setText(en?"Save":"Guardar");},3000);
                    return;
                }
                info.setText(host.workspace(slot,true)); load.setEnabled(host.prefs().contains("workspace."+slot)); load.setAlpha(load.isEnabled()?1f:.4f);
                v.setTag(null); save.setText(en?"Save":"Guardar");
            });
            load.setAlpha(load.isEnabled()?1f:.4f);
            row.addView(load,new LinearLayout.LayoutParams(Ui.dp(c,140),-2));
            LinearLayout.LayoutParams saveLayout=new LinearLayout.LayoutParams(Ui.dp(c,144),-2);
            saveLayout.leftMargin=Ui.dp(c,8);
            row.addView(save,saveLayout); b.addView(row,OsScreens.wrap(c,6));
        }
        b.addView(info);
    }
}
