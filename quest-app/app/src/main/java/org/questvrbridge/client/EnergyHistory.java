package org.questvrbridge.client;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.util.ArrayDeque;
import java.util.Locale;

/** UI thread only. Reuses the 30 s battery samples. Stores only local summaries. */
final class EnergyHistory {
    private static final long SPAN=30*60*1000L;
    private static final class Point {
        long at;
        int level,env;
        boolean mac;
        float temp;
        boolean cable,limited,split;
    }
    private final ArrayDeque<Point> points=new ArrayDeque<>();
    private boolean interrupted;

    void interrupt() { interrupted=true; }

    private android.content.SharedPreferences history;
    private long thermalMs;
    private String lastSession="";
    private String previousSessions="";
    private int sessionStart=-1;
    private long sessionMs;
    void sample(Context c,long at,int level,float temp,boolean cable,boolean limited,int env,boolean mac) {
        if(history==null) {
            history=c.getSharedPreferences("energy.trends",0);
            lastSession=history.getString("last","");
            previousSessions=history.getString("recent","");
            if(!lastSession.isEmpty()) {
                String[] list=(lastSession+"\\n"+previousSessions).split("\\n");
                previousSessions=String.join("\\n",java.util.Arrays.copyOf(list,Math.min(3,list.length)));
                history.edit().putString("recent",previousSessions).remove("last").apply();
            }
        }
        if(level<0 || level>100) { interrupt(); return; }
        Point prev=points.peekLast(), p=new Point();
        p.at=at; p.env=env; p.mac=mac;
        p.level=level;
        p.temp=temp;
        p.cable=cable;
        p.limited=limited;
        p.split=interrupted || prev==null || prev.cable!=cable || at<=prev.at || at-prev.at>45000;
        if(!p.split) {
            long dt=at-prev.at;
            if(prev.limited) thermalMs+=dt;
            if(!cable && prev.env==env && prev.mac==mac && Math.abs(prev.level-level)<=4) {
                String key=env+(mac?":mac":":solo");
                long elapsed=history.getLong("ms"+key,0)+dt;
                int drop=history.getInt("drop"+key,0)+prev.level-level;
                history.edit().putLong("ms"+key,elapsed).putInt("drop"+key,drop).apply();
            }
            if(!cable && sessionStart>=0) {
                sessionMs+=dt;
                if(sessionMs>=300000) history.edit().putString("last",sessionStart+"% → "+level+"% · "+sessionMs/60000+" min").apply();
            }
        } else { sessionStart=cable?-1:level; sessionMs=0; }
        interrupted=false;
        points.addLast(p);
        while(points.size()>61 || points.getFirst().at<at-SPAN) points.removeFirst();
    }

    private static String degrees(float t) {
        return Float.isFinite(t)?String.format(Locale.getDefault(),"%.1f °C",t):"—";
    }

    final class Card extends LinearLayout {
        final TextView status,detail,summary;
        final View plot;
        Card(Context c) {
            super(c);
            setOrientation(VERTICAL);
            android.graphics.drawable.GradientDrawable panel=new android.graphics.drawable.GradientDrawable();
            Theme.inset(panel);
            panel.setCornerRadius(WidgetKit.dp(c,20));
            setBackground(panel);
            int pad=WidgetKit.dp(c,18);
            setPadding(pad,pad,pad,pad);
            addView(OsScreens.section(c,I18n.t("Consumo y autonomía")));
            status=OsScreens.text(c,"",20,true);
            Ui.leadingIcon(status,"battery",22,WidgetKit.accentInk());
            status.setAccessibilityHeading(true);
            detail=OsScreens.note(c,"");
            summary=OsScreens.note(c,"");
            addView(status);
            addView(detail);
            plot=new View(c) {
                private final Paint ink=new Paint(Paint.ANTI_ALIAS_FLAG);
                @Override protected void onDraw(Canvas canvas) {
                    super.onDraw(canvas);
                    Point last=points.peekLast();
                    if(last==null) return;
                    float unit=getResources().getDisplayMetrics().density;
                    float left=46*unit, right=getWidth()-6*unit, top=16*unit, bottom=getHeight()-22*unit;
                    if(right<=left || bottom<=top) return;
                    ink.setTextSize(13*unit);
                    ink.setStrokeWidth(unit);
                    for(int t=20;t<=60;t+=10) {
                        float y=bottom-(bottom-top)*(t-20)/40f;
                        ink.setColor(WidgetKit.sub());
                        canvas.drawText(t+"°",0,y+4*unit,ink);
                        ink.setColor(WidgetKit.track());
                        canvas.drawLine(left,y,right,y,ink);
                    }
                    ink.setColor(WidgetKit.sub());
                    canvas.drawText("−30 min",left,getHeight()-3*unit,ink);
                    String label=I18n.english()?"Now":"Ahora";
                    canvas.drawText(label,right-ink.measureText(label),getHeight()-3*unit,ink);
                    float prevX=0,prevY=0;
                    boolean linked=false;
                    ink.setStrokeWidth(2*unit);
                    for(Point p:points) {
                        if(!Float.isFinite(p.temp)) { linked=false; continue; }
                        float x=right-(right-left)*(last.at-p.at)/SPAN;
                        float y=bottom-(bottom-top)*(Math.min(60,Math.max(20,p.temp))-20)/40f;
                        ink.setColor(p.cable?WidgetKit.sub():WidgetKit.accentInk());
                        if(linked && !p.split) canvas.drawLine(prevX,prevY,x,y,ink);
                        if(!linked || p.split || p==last) canvas.drawCircle(x,y,3*unit,ink);
                        prevX=x; prevY=y; linked=true;
                    }
                }
            };
            addView(plot,new LinearLayout.LayoutParams(-1,WidgetKit.dp(c,164)));
            addView(summary);
            refresh();
        }

        void refresh() {
            Point last=points.peekLast();
            boolean en=I18n.english();
            if(last==null) { status.setText(en?"Waiting for the first sample":"Esperando la primera muestra"); return; }
            Point first=points.getFirst();
            float peak=Float.NEGATIVE_INFINITY;
            for(Point p:points) {
                if(p.split) first=p;
                if(Float.isFinite(p.temp)) peak=Math.max(peak,p.temp);
            }
            status.setText(last.level+"%   ·   "+degrees(last.temp)+(last.limited?(en?"   ·   Thermal limit":"   ·   Límite térmico"):""));
            detail.setText((en?"Battery temperature · Peak ":"Temperatura de batería · Máxima ")+degrees(peak));
            String delta=String.format(Locale.getDefault(),"%d%% → %d%% · %.1f min",first.level,last.level,(last.at-first.at)/60000.);
            String power=last.cable?(en?"External power":"Con alimentación externa"):(en?"On battery":"Sin alimentación externa");
            summary.setText((en?"Amber · battery     Gray · external power":"Ámbar · batería     Gris · alimentación externa")+"\n"+power+" · "+delta);
            double minutes=(last.at-first.at)/60000.;
            int used=first.level-last.level;
            if(!last.cable && minutes>=5 && used>=2) {
                double rate=used/minutes;
                summary.append(String.format(Locale.getDefault(),"\n≈ %.2f %%/min · %.1f %%/h · ~%d min",rate,rate*60,Math.round(last.level/rate)));
            } else if(!last.cable) summary.append(en?"\nEstimating after 5 min and a 2% drop…":"\nEstimación desde 5 min y 2 % de consumo…");
            summary.append((en?"\nThermal limit · ":"\nLímite térmico · ")+thermalMs/60000+" min");
            if(!previousSessions.isEmpty()) summary.append((en?"\nPrevious sessions\n":"\nSesiones anteriores\n")+previousSessions);
            for(String k:new java.util.TreeSet<>(history.getAll().keySet())) if(k.startsWith("ms")) {
                long ms=history.getLong(k,0);
                int drop=history.getInt("drop"+k.substring(2),0);
                if(ms<600000 || drop<2) continue;
                int env=Integer.parseInt(k.substring(2,k.indexOf(':')));
                String name=env<0?I18n.t("Juegos"):Panos.name(env);
                summary.append(String.format(Locale.getDefault(),"\n%s · %s · %.1f %%/h (%d min)",name,k.endsWith(":mac")?"Mac":"Quest",3600000.*drop/ms,ms/60000));
            }
            plot.setContentDescription(detail.getText());
            plot.invalidate();
        }
    }
}
