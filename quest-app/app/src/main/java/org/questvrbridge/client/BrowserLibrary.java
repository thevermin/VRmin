package org.questvrbridge.client;

import android.content.Context;
import android.content.SharedPreferences;
import java.util.*;
import org.json.JSONArray;

// Solo direcciones y títulos locales. Nunca se serializa el contenido de formularios.
final class BrowserLibrary {
    final SharedPreferences prefs;
    BrowserLibrary(Context c) { prefs=c.getSharedPreferences("browser.library",0); }
    static boolean valid(String u) {
        return u!=null && u.length()<=8192 && (u.startsWith("https://") || u.startsWith("http://"));
    }
    List<String> session() {
        List<String> result=new ArrayList<>();
        try {
            JSONArray a=new JSONArray(prefs.getString("tabs","[]"));
            for(int i=0;i<a.length() && i<20;i++) {
                String u=a.optString(i);
                result.add(valid(u)?u:"file:///android_asset/start.html");
            }
        } catch (Exception e) { OsLog.fallo(e); }
        return result;
    }
    LinkedHashMap<String,String> read(String key) {
        LinkedHashMap<String,String> entries=new LinkedHashMap<>();
        try {
            JSONArray a=new JSONArray(prefs.getString(key,"[]"));
            for(int i=0;i<a.length();i++) {
                JSONArray pair=a.getJSONArray(i);
                if(valid(pair.optString(0))) entries.put(pair.getString(0),pair.optString(1));
            }
        } catch (Exception e) { OsLog.fallo(e); }
        return entries;
    }
    private void write(String key,LinkedHashMap<String,String> entries) {
        JSONArray a=new JSONArray();
        for(Map.Entry<String,String> e:entries.entrySet()) {
            if(key.equals("history") && a.length()>=100) break;
            a.put(new JSONArray().put(e.getKey()).put(e.getValue()));
        }
        prefs.edit().putString(key,a.toString()).apply();
    }
    void add(String key,String url,String title) {
        if(!valid(url)) return;
        LinkedHashMap<String,String> entries=new LinkedHashMap<>();
        entries.put(url,title==null?url:title.substring(0,Math.min(160,title.length())));
        LinkedHashMap<String,String> old=read(key);old.remove(url); entries.putAll(old);
        write(key,entries);
    }
    void remove(String key,String url) {
        LinkedHashMap<String,String> entries=read(key);
        entries.remove(url);write(key,entries);
    }
}
