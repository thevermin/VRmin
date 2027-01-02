package org.questvrbridge.client;

import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageInstaller;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.media.MediaScannerConnection;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.provider.Settings;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.security.SecureRandom;
import java.text.DateFormat;
import java.util.Arrays;
import java.util.Date;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * VRmin OS: la app Archivos. A la izquierda las carpetas del visor; a la derecha lo que hay adentro. Un archivo se manda
 * a la Mac (queda en su carpeta Descargas) y un APK se instala. Desde la Mac, un archivo que arrastrás en el Finder más
 * allá del borde de la pantalla llega acá, a la carpeta que estás viendo.
 * Los archivos viajan aparte de la conexión del visor (por el puerto de archivos de VRmin Host), así el video no se
 * traba; cada uno con una clave que vale para ese archivo nomás.
 */
final class FilesApp {
    private static final String[][] PLACES = {
            {"down", "Descargas", Environment.DIRECTORY_DOWNLOADS},
            {"play", "Películas", Environment.DIRECTORY_MOVIES},
            {"photo", "Imágenes", Environment.DIRECTORY_PICTURES},
            {"camera", "Cámara", Environment.DIRECTORY_DCIM},
            {"panel", "Documentos", Environment.DIRECTORY_DOCUMENTS},
            {"music", "Música", Environment.DIRECTORY_MUSIC},
            {"visor", "Todo el visor", ""},
    };

    // (lo que pasa con los archivos sigue aunque cierres la ventana)
    private static final ExecutorService work = Executors.newSingleThreadExecutor();
    private static final android.os.Handler ui = new android.os.Handler(android.os.Looper.getMainLooper());
    private static volatile FileTransfer transfer;
    private static String tr(String es,String en) { return I18n.english()?en:es; }
    private static volatile String status = "";
    private static volatile FilesApp live;
    private static File current;   // (la carpeta que estás viendo: ahí llega lo que traés de la Mac)
    private static int place = 0;
    private static File viewing;              // (una foto o un video abierto)
    private static File clip; private static boolean clipCut;   // (lo que copiaste o cortaste, para pegarlo en otra carpeta)
    private static String expanded, askDelete;                  // (el archivo con sus acciones a la vista; el que preguntás si borrar)
    private android.media.MediaPlayer player;

    private final Context c;
    private final LinearLayout root, sideList;
    private final FrameLayout right;

    FilesApp(Context c) {
        this.c = c;
        live = this;
        if (current == null) current = placeDir(0);
        root = new LinearLayout(c);
        root.setOrientation(LinearLayout.HORIZONTAL);
        GradientDrawable g = WidgetKit.panel(c);
        g.setCornerRadius(dp(36));
        root.setBackground(g);
        root.setClipToOutline(true);
        LinearLayout side = new LinearLayout(c);
        OsScreens.sidebar(c,side,I18n.t("Archivos"),"folder");
        sideList = new LinearLayout(c);
        sideList.setOrientation(LinearLayout.VERTICAL);
        ScrollView places=new ScrollView(c);
        OsScreens.scrollCue(places);
        places.addView(sideList);
        side.addView(places,new LinearLayout.LayoutParams(-1,0,1f));
        TextView hint = OsScreens.text(c, Link.I.windowsHost() ? (I18n.english() ? "Drop files from File Explorer into VRmin Host." : "Arrastrá archivos del Explorador a VRmin Host.") : I18n.host("Arrastrá un archivo del Finder más allá del borde de la pantalla de la Mac para traerlo acá."), 12, false);
        hint.setTextColor(WidgetKit.sub());
        hint.setPadding(dp(6), 0, dp(4), 0);
        side.addView(hint);
        LinearLayout.LayoutParams column=new LinearLayout.LayoutParams(dp(230),-1);
        column.setMargins(dp(10),dp(10),0,dp(10));
        root.addView(side,column);
        right = new FrameLayout(c);
        root.addView(right, new LinearLayout.LayoutParams(0, -1, 1f));
        draw();
    }

    View view() { return root; }

    void dispose() { stopPlayer(); if (live == this) live = null; }

    private void stopPlayer() { if (player != null) { try { player.release(); } catch (Exception ignored) { } player = null; } }

    // ------------------------------------------------------------------ carpetas

    private static boolean allFiles() {
        return Build.VERSION.SDK_INT >= Build.VERSION_CODES.R && Environment.isExternalStorageManager();
    }

    private static File placeDir(int i) {
        File r = Environment.getExternalStorageDirectory();
        return PLACES[i][2].isEmpty() ? r : new File(r, PLACES[i][2]);
    }

    /** Adónde llega lo que traés de la Mac: la carpeta que estás viendo (sin el permiso, la carpeta propia de VRmin) */
    private static File target(Context c) {
        if (allFiles() && current != null && current.canWrite()) return current;
        if (allFiles()) return placeDir(0);
        File own = new File(c.getExternalFilesDir(null), "Recibidos");
        own.mkdirs();
        return own;
    }

    private void draw() {
        sideList.removeAllViews();
        for (int i = 0; i < PLACES.length; i++) {
            final int k = i;
            sideList.addView(sideRow(PLACES[i][0], I18n.t(PLACES[i][1]), i == place, v -> { place = k; current = placeDir(k); draw(); }));
        }
        right.removeAllViews();
        stopPlayer();
        if (viewing != null) { drawViewer(); return; }
        LinearLayout col = new LinearLayout(c);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(dp(24), dp(22), dp(24), dp(16));
        // arriba: volver, el nombre de la carpeta y lo que se está pasando
        LinearLayout head = new LinearLayout(c);
        head.setOrientation(LinearLayout.HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        File base = placeDir(place);
        if (current != null && !current.equals(base) && current.getParentFile() != null) {
            View back=HomeUi.round(c,"back",44,WidgetKit.track(),WidgetKit.text(),false,
                    v->{current=current.getParentFile(); draw();});
            back.setContentDescription(I18n.t("Atrás"));
            LinearLayout.LayoutParams backLp=new LinearLayout.LayoutParams(dp(44),dp(44));
            backLp.rightMargin=dp(10);
            back.setLayoutParams(backLp);
            head.addView(back);
        }
        TextView name = OsScreens.text(c, current == null || current.equals(base) ? I18n.t(PLACES[place][1]) : current.getName(), 22, true);
        name.setAccessibilityHeading(true);
        name.setSingleLine(true);
        name.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        head.addView(name, new LinearLayout.LayoutParams(0, -2, 1f));
        if (clip != null) {   // (pegar acá lo que copiaste o cortaste)
            head.addView(button(String.format(I18n.t("Pegar «%s»"), clip.getName()), true, v -> paste()));
            View g = new View(c);
            head.addView(g, new LinearLayout.LayoutParams(dp(6), 1));
            head.addView(button("×", false, v -> { clip = null; draw(); }));
        }
        FileTransfer active=transfer;
        if(active!=null) head.addView(button(I18n.t("Cancelar"),false,v->active.cancelled=true));
        col.addView(head);
        if(current!=null) col.addView(OsScreens.note(c,android.text.format.Formatter.formatFileSize(c,current.getUsableSpace())+tr(" disponibles"," available")));
        android.content.SharedPreferences bin=c.getSharedPreferences("vrmin.bin",0);
        if(!bin.getAll().isEmpty()) {
            String key=java.util.Collections.max(bin.getAll().keySet());
            File old=new File(bin.getString(key,""));
            File trash=new File(old.getParentFile(),".vrmin-trash-"+key);
            LinearLayout row=new LinearLayout(c);
            row.addView(button(tr("Restaurar ","Restore ")+old.getName(),false,v->{
                if(trash.exists() && trash.renameTo(unique(old.getParentFile(),old.getName()))) {
                    bin.edit().remove(key).apply(); draw();
                } else setStatus(tr("No se pudo restaurar","Could not restore"));
            }));
            row.addView(button(tr("Papelera","Trash")+" ("+bin.getAll().size()+")",false,v->showBin(bin)));
            col.addView(row);
        }
        TextView st = OsScreens.text(c, status, 13, false);
        st.setTextColor(WidgetKit.ACCENT);
        st.setPadding(0, dp(4), 0, dp(8));
        st.setVisibility(status.isEmpty() ? View.GONE : View.VISIBLE);
        col.addView(st);
        if (!allFiles()) col.addView(permissionCard());
        LinearLayout rows = new LinearLayout(c);
        rows.setOrientation(LinearLayout.VERTICAL);
        File[] list = current == null ? null : current.listFiles();
        if(list!=null) list=java.util.Arrays.stream(list).filter(f->!f.getName().startsWith(".")).toArray(File[]::new);
        if (list == null || list.length == 0) {
            TextView empty = OsScreens.text(c, allFiles() && list!=null ? I18n.t("Esta carpeta está vacía.") : I18n.t("Sin permiso para ver esta carpeta."), 15, false);
            empty.setTextColor(WidgetKit.sub());
            empty.setPadding(dp(6), dp(18), 0, 0);
            rows.addView(empty);
        } else {
            Arrays.sort(list, (a, b) -> a.isDirectory() != b.isDirectory() ? (a.isDirectory() ? -1 : 1)
                    : a.getName().compareToIgnoreCase(b.getName()));
            for (File f : list) rows.addView(row(f));
        }
        ScrollView sv = new ScrollView(c);
        OsScreens.scrollCue(sv);
        sv.addView(rows);
        col.addView(sv, new LinearLayout.LayoutParams(-1, 0, 1f));
        right.addView(col, new FrameLayout.LayoutParams(-1, -1));
    }

    /** Sin el permiso de todos los archivos: cómo darlo (una sola vez) */
    private View permissionCard() {
        LinearLayout k = new LinearLayout(c);
        k.setOrientation(LinearLayout.VERTICAL);
        k.setPadding(dp(16), dp(14), dp(16), dp(14));
        GradientDrawable b = new GradientDrawable();
        b.setCornerRadius(dp(20));
        b.setColor(Color.argb(26, 255, 255, 255));
        k.setBackground(b);
        k.addView(OsScreens.text(c, I18n.t("Para ver todos los archivos del visor, VRmin necesita permiso."), 15, true));
        TextView how = OsScreens.text(c, I18n.host("Si el botón no abre los ajustes, en la Mac: adb shell appops set com.vrmin.app MANAGE_EXTERNAL_STORAGE allow"), 12, false);
        how.setTextColor(WidgetKit.sub());
        how.setPadding(0, dp(4), 0, dp(10));
        k.addView(how);
        k.addView(button(I18n.t("Dar permiso"), true, v -> {
            try {
                c.startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:" + c.getPackageName()))
                        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            } catch (Exception e) { setStatus(I18n.t("No se pudieron abrir los ajustes: usá el comando de adb.")); }
        }));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.bottomMargin = dp(10);
        k.setLayoutParams(lp);
        return k;
    }

    /** Un archivo o carpeta: ícono, nombre, tamaño y fecha; a la derecha, mandarlo a la Mac (o instalarlo, si es un APK) */
    private View row(File f) {
        LinearLayout r = new LinearLayout(c);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(dp(10), dp(8), dp(10), dp(8));
        GradientDrawable b = new GradientDrawable();
        b.setCornerRadius(dp(16));
        b.setColor(f.getAbsolutePath().equals(expanded)?Ui.ACCENT_SEL:Color.TRANSPARENT);
        r.setBackground(WidgetKit.hover(c, b, 16));
        View ic = new View(c);
        ic.setBackground(Icons.of(c, iconFor(f), 22, f.isDirectory() ? WidgetKit.ACCENT : WidgetKit.text()));
        r.addView(ic, new LinearLayout.LayoutParams(dp(22), dp(22)));
        LinearLayout txt = new LinearLayout(c);
        txt.setOrientation(LinearLayout.VERTICAL);
        txt.setPadding(dp(14), 0, dp(8), 0);
        TextView n = OsScreens.text(c, f.getName(), 15, true);
        n.setSingleLine(true);
        n.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        txt.addView(n);
        String sub = DateFormat.getDateInstance(DateFormat.MEDIUM).format(new Date(f.lastModified()));
        if (!f.isDirectory()) sub = size(f.length()) + " · " + sub;
        TextView s = OsScreens.text(c, sub, 12, false);
        s.setTextColor(WidgetKit.sub());
        txt.addView(s);
        r.addView(txt, new LinearLayout.LayoutParams(0, -2, 1f));
        r.setClickable(true);
        if (f.isDirectory()) r.setOnClickListener(v -> { current = f; expanded = null; draw(); });
        else r.setOnClickListener(v -> {
            String k = iconFor(f);
            if (k.equals("photo") || k.equals("play")) { viewing = f; draw(); }
            else if (k.equals("cube")) install(c, f);
            else { expanded = f.getAbsolutePath(); draw(); }
        });
        final String path = f.getAbsolutePath();
        r.addView(button("⋯", false, v -> { expanded = path.equals(expanded) ? null : path; askDelete = null; draw(); }));
        LinearLayout box = new LinearLayout(c);
        box.setOrientation(LinearLayout.VERTICAL);
        box.addView(r, new LinearLayout.LayoutParams(-1, -2));
        if (path.equals(expanded)) box.addView(actions(f));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.topMargin = dp(2);
        box.setLayoutParams(lp);
        return box;
    }

    /** Lo que se puede hacer con un archivo o carpeta (o, si tocaste Borrar, la pregunta) */
    private View actions(File f) {
        LinearLayout a = new LinearLayout(c);
        a.setOrientation(LinearLayout.HORIZONTAL);
        a.setGravity(Gravity.CENTER_VERTICAL);
        a.setPadding(dp(46), dp(2), dp(10), dp(10));
        if (f.getAbsolutePath().equals(askDelete)) {
            TextView q = OsScreens.text(c, String.format(tr("¿Mover «%s» a la papelera?","Move “%s” to trash?"), f.getName()), 13, false);
            q.setTextColor(WidgetKit.sub());
            a.addView(q, new LinearLayout.LayoutParams(0, -2, 1f));
            add(a, button(I18n.t("Cancelar"), false, v -> { askDelete = null; draw(); }));
            add(a, button(tr("A la papelera","Move to trash"), true, v -> { askDelete = null; expanded = null; delete(f); }));
            return a;
        }
        if (!f.isDirectory()) {
            if (f.getName().toLowerCase(Locale.ROOT).endsWith(".apk")) add(a, button(I18n.t("Instalar"), true, v -> install(c, f)));
            add(a, button(I18n.host("A la Mac"), false, v -> sendToMac(f)));
        }
        add(a, button(I18n.t("Copiar"), false, v -> { clip = f; clipCut = false; expanded = null; draw(); }));
        add(a, button(I18n.t("Cortar"), false, v -> { clip = f; clipCut = true; expanded = null; draw(); }));
        add(a, button(I18n.t("Borrar"), false, v -> { askDelete = f.getAbsolutePath(); draw(); }));
        return a;
    }

    private void add(LinearLayout a, View b) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-2, -2);
        lp.rightMargin = dp(6);
        a.addView(b, lp);
    }

    /** Una foto o un video, en grande; arriba, volver a la carpeta */
    private void drawViewer() {
        final File f = viewing;
        LinearLayout col = new LinearLayout(c);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(dp(20), dp(18), dp(20), dp(18));
        LinearLayout head = new LinearLayout(c);
        head.setOrientation(LinearLayout.HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        TextView back = OsScreens.text(c, "‹", 28, true);
        back.setPadding(dp(4), 0, dp(14), dp(2));
        back.setClickable(true);
        back.setOnClickListener(v -> { viewing = null; draw(); });
        head.addView(back);
        TextView name = OsScreens.text(c, f.getName(), 18, true);
        name.setAccessibilityHeading(true);
        name.setSingleLine(true);
        name.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        head.addView(name, new LinearLayout.LayoutParams(0, -2, 1f));
        col.addView(head);
        FrameLayout stage = new FrameLayout(c);
        GradientDrawable sb = new GradientDrawable();
        sb.setCornerRadius(dp(22));
        sb.setColor(Color.argb(60, 0, 0, 0));
        stage.setBackground(sb);
        stage.setClipToOutline(true);
        LinearLayout.LayoutParams slp = new LinearLayout.LayoutParams(-1, 0, 1f);
        slp.topMargin = dp(10);
        col.addView(stage, slp);
        if (iconFor(f).equals("photo")) {
            android.widget.ImageView iv = new android.widget.ImageView(c);
            iv.setScaleType(android.widget.ImageView.ScaleType.FIT_CENTER);
            stage.addView(iv, new FrameLayout.LayoutParams(-1, -1));
            work.execute(() -> {   // (achicada a lo que se ve: una foto de 48 MP no entra en memoria)
                android.graphics.BitmapFactory.Options o = new android.graphics.BitmapFactory.Options();
                o.inJustDecodeBounds = true;
                android.graphics.BitmapFactory.decodeFile(f.getAbsolutePath(), o);
                int k = 1;
                while (Math.max(o.outWidth, o.outHeight) / k > 2048) k *= 2;
                o = new android.graphics.BitmapFactory.Options();
                o.inSampleSize = k;
                final android.graphics.Bitmap b = android.graphics.BitmapFactory.decodeFile(f.getAbsolutePath(), o);
                ui.post(() -> { if (viewing == f) iv.setImageBitmap(b); });
            });
        } else {
            // un video: tocalo para pausar o seguir
            android.view.TextureView tv = new android.view.TextureView(c);
            stage.addView(tv, new FrameLayout.LayoutParams(-1, -1, Gravity.CENTER));
            tv.setSurfaceTextureListener(new android.view.TextureView.SurfaceTextureListener() {
                @Override public void onSurfaceTextureAvailable(android.graphics.SurfaceTexture st, int w, int h) {
                    try {
                        stopPlayer();
                        player = new android.media.MediaPlayer();
                        player.setDataSource(f.getAbsolutePath());
                        player.setSurface(new android.view.Surface(st));
                        player.setOnVideoSizeChangedListener((mp, vw, vh) -> {   // (sin deformarlo: entra entero en el lugar)
                            if (vw <= 0 || vh <= 0) return;
                            float k = Math.min((float) stage.getWidth() / vw, (float) stage.getHeight() / vh);
                            tv.setLayoutParams(new FrameLayout.LayoutParams(Math.round(vw * k), Math.round(vh * k), Gravity.CENTER));
                        });
                        player.setOnPreparedListener(android.media.MediaPlayer::start);
                        player.prepareAsync();
                    } catch (Exception e) { setStatus(String.format(I18n.t("No se puede abrir «%s»"), f.getName())); }
                }
                @Override public void onSurfaceTextureSizeChanged(android.graphics.SurfaceTexture st, int w, int h) { }
                @Override public boolean onSurfaceTextureDestroyed(android.graphics.SurfaceTexture st) { stopPlayer(); return true; }
                @Override public void onSurfaceTextureUpdated(android.graphics.SurfaceTexture st) { }
            });
            stage.setClickable(true);
            stage.setOnClickListener(v -> { if (player != null) { if (player.isPlaying()) player.pause(); else player.start(); } });
        }
        right.addView(col, new FrameLayout.LayoutParams(-1, -1));
    }

    // ------------------------------------------------------------------ copiar, cortar, pegar, borrar

    private void paste() {
        final File src = clip, dir = current;
        final boolean cut = clipCut;
        if (src == null || dir == null) return;
        if (src.isDirectory() && (dir.equals(src) || dir.getAbsolutePath().startsWith(src.getAbsolutePath() + "/"))) {
            setStatus(I18n.t("No se puede pegar una carpeta adentro de sí misma.")); return;
        }
        if(transfer!=null) return;
        FileTransfer task=new FileTransfer(bytes->setStatus(tr("Copiando ","Copying ")+android.text.format.Formatter.formatFileSize(c,bytes)));
        transfer=task;
        clip = null;
        setStatus(tr("Preparando copia…","Preparing copy…"));
        work.execute(() -> {
            File out = unique(dir, src.getName());
            try {
                if(!task.run(src,out,cut)) {
                    setStatus(tr("Copia creada. Revisá los originales que quedaron.","Copy created. Check remaining originals."));
                    return;
                }
                MediaScannerConnection.scanFile(c, new String[]{out.getAbsolutePath(), src.getAbsolutePath()}, null, null);
                setStatus(String.format(cut ? I18n.t("«%s» movido") : I18n.t("«%s» copiado"), out.getName()));
            } catch (Exception e) {
                if(task.cancelled) { setStatus(tr("Copia cancelada","Copy cancelled")); return; }
                setStatus(String.format(I18n.t("No se pudo pegar «%s»"), src.getName()));
                log("Archivos: no se pudo pegar " + src + ": " + e);
            } finally { transfer=null; ui.post(()->{ if(live!=null) live.draw(); }); }
        });
    }

    private void delete(File f) {
        work.execute(() -> {
            String key=System.currentTimeMillis()+"-"+java.util.UUID.randomUUID();
            File trash=new File(f.getParentFile(),".vrmin-trash-"+key);
            android.content.SharedPreferences bin=c.getSharedPreferences("vrmin.bin",0);
            boolean ok=bin.edit().putString(key,f.getPath()).commit() && f.renameTo(trash);
            if(!ok) bin.edit().remove(key).apply();
            MediaScannerConnection.scanFile(c, new String[]{f.getAbsolutePath()}, null, null);
            setStatus(String.format(ok ? tr("«%s» en la papelera","“%s” moved to trash") : I18n.t("No se pudo borrar «%s»"), f.getName()));
        });
    }

    private void showBin(android.content.SharedPreferences bin) {
        LinearLayout body=new LinearLayout(c);body.setOrientation(LinearLayout.VERTICAL);
        body.addView(button(I18n.t("Atrás"),false,v->draw()));
        for(String key:new java.util.TreeSet<>(bin.getAll().keySet())) {
            File old=new File(bin.getString(key,""));
            File trash=new File(old.getParentFile(),".vrmin-trash-"+key);
            body.addView(OsScreens.note(c,old.getPath()));
            LinearLayout line=new LinearLayout(c);
            line.addView(button(tr("Restaurar","Restore"),false,v->{
                if(trash.exists() && trash.renameTo(unique(old.getParentFile(),old.getName()))) {
                    bin.edit().remove(key).apply();draw();
                } else setStatus(tr("No se pudo restaurar","Could not restore"));
            }));
            line.addView(button(tr("Eliminar…","Delete…"),false,v->{
                line.removeAllViews();
                line.addView(button(I18n.t("Cancelar"),false,x->showBin(bin)));
                line.addView(button(tr("Borrar para siempre","Delete permanently"),true,x->{
                    x.setEnabled(false);
                    work.execute(()->{
                        if(deleteAll(trash)) { bin.edit().remove(key).apply(); setStatus(tr("Eliminado","Deleted")); }
                        else setStatus(tr("No se pudo eliminar","Could not delete"));
                    });
                }));
            }));
            body.addView(line);
        }
        ScrollView scroll=new ScrollView(c);OsScreens.scrollCue(scroll);scroll.addView(body);
        right.removeAllViews();right.addView(scroll);
    }

    private static boolean deleteAll(File f) {
        if (!java.nio.file.Files.isSymbolicLink(f.toPath()) && f.isDirectory()) {
            File[] children=f.listFiles();if(children==null)return false;
            for(File x:children) if(!deleteAll(x))return false;
        }
        return f.delete();
    }

    private static String iconFor(File f) {
        if (f.isDirectory()) return "folder";
        String n = f.getName().toLowerCase(Locale.ROOT);
        if (n.matches(".*\\.(jpe?g|png|heic|webp|gif)$")) return "photo";
        if (n.matches(".*\\.(mp4|mov|mkv|webm|avi)$")) return "play";
        if (n.matches(".*\\.(mp3|m4a|wav|flac|ogg|aac)$")) return "music";
        if (n.endsWith(".apk")) return "cube";
        return "file";
    }

    private static String size(long b) {
        if (b < 1024) return b + " B";
        if (b < 1024 * 1024) return String.format(Locale.ROOT, "%.0f KB", b / 1024.0);
        if (b < 1024L * 1024 * 1024) return String.format(Locale.ROOT, "%.1f MB", b / 1048576.0);
        return String.format(Locale.ROOT, "%.2f GB", b / 1073741824.0);
    }

    /** Al registro del visor y al de la Mac (ahí se ve qué falló) */
    private static void log(String m) {
        OsLog.i(m);
        try { Link.I.send(new JSONObject().put("type", "log").put("msg", m).toString()); } catch (Exception ignored) { }
    }

    private static void setStatus(String s) {
        status = s;
        ui.post(() -> { FilesApp a = live; if (a != null) a.draw(); });
    }

    // ------------------------------------------------------------------ con la Mac

    /** Una conexión con el puerto de archivos de VRmin Host (por el cable, si es por ahí que está conectada). Directa,
     *  como la del visor: Android no deja abrir pedidos web sin cifrar (http://) desde una app, y así fallaba todo */
    private static Socket connect(int port) throws Exception {
        Link.Mac m = Link.I.target();
        if (m == null) throw new Exception("sin Mac");
        Socket s = new Socket();
        android.net.Network usb = UsbLink.I.net;
        if (m.usb && usb != null) usb.bindSocket(s);
        s.connect(new InetSocketAddress(m.ip, port), 5000);
        s.setSoTimeout(30000);
        String[] id = {Link.I.identity(m.name)};
        return id[0] == null ? s : Link.secure(s, m.ip, port, id);   // (cifrada, como la del visor)
    }

    /** La respuesta de VRmin Host: el código (200 si salió bien) y el largo; lo que sigue en «in» es el archivo */
    private static long[] readHead(InputStream in) throws Exception {
        StringBuilder h = new StringBuilder();
        int b, nl = 0;
        while (nl < 4 && h.length() < 16384 && (b = in.read()) >= 0) {
            h.append((char) b);
            nl = (b == '\r' || b == '\n') ? nl + 1 : 0;
        }
        String[] lines = h.toString().split("\r\n");
        String[] first = lines[0].split(" ");
        long code = first.length > 1 ? Long.parseLong(first[1]) : 0, len = -1;
        for (String l : lines) if (l.toLowerCase(Locale.ROOT).startsWith("content-length:")) len = Long.parseLong(l.substring(15).trim());
        return new long[]{code, len};
    }

    /** Llegan archivos que arrastraste desde la Mac: se bajan a la carpeta que estás viendo */
    static void receive(Context c, JSONObject msg) {
        JSONArray files = msg.optJSONArray("files");
        int port = msg.optInt("port", 9102);
        if (files == null) return;
        final File base = target(c);
        final String grp = msg.optString("grp");
        for (int i = 0; i < files.length(); i++) {
            JSONObject f = files.optJSONObject(i);
            if (f == null) continue;
            final String tok = f.optString("tok"), name = new File(f.optString("fname", "archivo")).getName();
            final long total = f.optLong("fsize", 0);
            final String sub = f.optString("dir");   // (vino adentro de una carpeta: dónde va)
            work.execute(() -> {
                if(name.isEmpty() || name.equals(".") || name.equals("..")) return;
                File dir = sub.isEmpty() ? base : folder(base, grp, sub);
                if (dir == null) { setStatus(String.format(I18n.t("No llegó «%s»"), name)); log("Archivos: carpeta no válida para " + name); return; }
                File out = unique(dir, name);
                File staging=new File(dir,".vrmin-receive-"+java.util.UUID.randomUUID());
                try (Socket sk = connect(port)) {
                    sk.getOutputStream().write(("GET /f/" + tok + " HTTP/1.1\r\nHost: vrmin\r\nConnection: close\r\n\r\n").getBytes(StandardCharsets.US_ASCII));
                    InputStream in = new java.io.BufferedInputStream(sk.getInputStream(), 256 << 10);
                    long[] hd = readHead(in);
                    if (hd[0] != 200) throw new Exception("respuesta " + hd[0]);
                    long got = 0, shown = 0;
                    byte[] buf = new byte[256 << 10];
                    try (OutputStream o = new FileOutputStream(staging)) {
                        int n;
                        while ((n = in.read(buf)) > 0) {
                            o.write(buf, 0, n);
                            got += n;
                            if (got - shown > (4 << 20)) {
                                shown = got;
                                setStatus(String.format(I18n.t("Recibiendo «%s» · %d %%"), name, total > 0 ? (int) (got * 100 / total) : 0));
                            }
                        }
                    }
                    if(hd[1]<0 || got!=hd[1] || total>0 && got!=total) throw new java.io.EOFException();
                    java.nio.file.Files.move(staging.toPath(),out.toPath());
                    MediaScannerConnection.scanFile(c, new String[]{out.getAbsolutePath()}, null, null);
                    setStatus(String.format(I18n.host("«%s» llegó de la Mac"), out.getName()));
                    log("Archivos: llegó de la Mac " + out.getName() + " (" + got + " bytes) a " + dir);
                } catch (Exception e) {
                    staging.delete();
                    setStatus(String.format(I18n.t("No llegó «%s»"), name));
                    log("Archivos: no llegó " + name + ": " + e);
                }
            });
        }
    }

    private static String lastGroup = "", lastTop = "";
    private static File lastRoot;
    /** La carpeta para un archivo que vino adentro de otra («Viaje/Día 1»). Si «Viaje» ya estaba, todo lo de este
     *  arrastre va a «Viaje (1)». null si el nombre no es válido. */
    static File folder(File base, String grp, String sub) {
        String[] parts = sub.split("/");
        for (String p : parts) if (p.isEmpty() || p.equals(".") || p.equals("..") || p.indexOf('\0') >= 0) return null;
        if (parts.length == 0) return null;
        if (lastRoot == null || !lastGroup.equals(grp) || !lastTop.equals(parts[0]) || !base.equals(lastRoot.getParentFile())) {
            lastRoot = unique(base, parts[0]); lastGroup = grp; lastTop = parts[0];
        }
        File d = lastRoot;
        for (int i = 1; i < parts.length; i++) d = new File(d, parts[i]);
        return d.isDirectory() || d.mkdirs() ? d : null;
    }

    /** Un archivo del visor a la Mac: queda en su carpeta Descargas */
    private static void sendToMac(File f) {
        final String name = f.getName();
        work.execute(() -> {
            try {
                if (!Link.I.isConnected() && Link.I.target() == null) throw new Exception("sin Mac");
                byte[] r = new byte[16];
                new SecureRandom().nextBytes(r);
                StringBuilder tok = new StringBuilder();
                for (byte x : r) tok.append(String.format("%02x", x));
                Link.I.send(new JSONObject().put("type", "files").put("op", "put").put("tok", tok.toString())
                        .put("fname", name).put("fsize", f.length()).toString());
                Thread.sleep(400);   // (que la Mac anote la clave antes de que llegue el archivo)
                long sent = 0, shown = 0, total = Math.max(1, f.length());
                byte[] buf = new byte[256 << 10];
                try (Socket sk = connect(9102); InputStream in = new FileInputStream(f)) {
                    OutputStream o = new java.io.BufferedOutputStream(sk.getOutputStream(), 256 << 10);
                    o.write(("PUT /f/" + tok + " HTTP/1.1\r\nHost: vrmin\r\nContent-Length: " + f.length() + "\r\nConnection: close\r\n\r\n").getBytes(StandardCharsets.US_ASCII));
                    int n;
                    while ((n = in.read(buf)) > 0) {
                        o.write(buf, 0, n);
                        sent += n;
                        if (sent - shown > (4 << 20)) { shown = sent; setStatus(String.format(I18n.t("Mandando «%s» · %d %%"), name, (int) (sent * 100 / total))); }
                    }
                    o.flush();
                    long[] hd = readHead(sk.getInputStream());
                    if (hd[0] != 200) throw new Exception("respuesta " + hd[0]);
                }
                setStatus(String.format((Link.I.windowsHost() ? (I18n.english()?"Received %s in Downloads/VRmin":"Recibido %s en Descargas/VRmin") : I18n.host("«%s» está en Descargas, en la Mac")), name));
            } catch (Exception e) {
                setStatus(String.format(I18n.host("No se pudo mandar «%s» a la Mac"), name));
                log("Archivos: no se pudo mandar " + name + ": " + e);
            }
        });
    }

    /** Instalar un APK: Android pide que lo confirmes (y, la primera vez, el permiso de instalar apps) */
    private static void install(Context c, File f) {
        if (!c.getPackageManager().canRequestPackageInstalls()) {
            try {
                c.startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:" + c.getPackageName()))
                        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
                setStatus(I18n.t("Permití instalar apps y tocá Instalar de nuevo."));
            } catch (Exception e) {
                setStatus(I18n.host("Para instalar, en la Mac: adb shell appops set com.vrmin.app REQUEST_INSTALL_PACKAGES allow"));
            }
            return;
        }
        final Context app = c.getApplicationContext();
        work.execute(() -> {
            try {
                PackageInstaller pi = app.getPackageManager().getPackageInstaller();
                int sid = pi.createSession(new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL));
                try (PackageInstaller.Session s = pi.openSession(sid)) {
                    try (InputStream in = new FileInputStream(f); OutputStream o = s.openWrite("app.apk", 0, f.length())) {
                        byte[] buf = new byte[256 << 10];
                        int n;
                        while ((n = in.read(buf)) > 0) o.write(buf, 0, n);
                        s.fsync(o);
                    }
                    String action = app.getPackageName() + ".INSTALADO";
                    app.registerReceiver(new BroadcastReceiver() {
                        @Override public void onReceive(Context cx, Intent i) {
                            int st = i.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
                            if (st == PackageInstaller.STATUS_PENDING_USER_ACTION) {
                                Intent ask = i.getParcelableExtra(Intent.EXTRA_INTENT);
                                if (ask != null) cx.startActivity(ask.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
                                return;
                            }
                            cx.unregisterReceiver(this);
                            setStatus(st == PackageInstaller.STATUS_SUCCESS ? String.format(I18n.t("«%s» quedó instalada"), f.getName())
                                    : String.format(I18n.t("No se instaló «%s»"), f.getName()));
                        }
                    }, new IntentFilter(action), Build.VERSION.SDK_INT >= 33 ? Context.RECEIVER_NOT_EXPORTED : 0);
                    PendingIntent done = PendingIntent.getBroadcast(app, sid, new Intent(action).setPackage(app.getPackageName()),
                            PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_MUTABLE);
                    s.commit(done.getIntentSender());
                }
                setStatus(String.format(I18n.t("Instalando «%s»…"), f.getName()));
            } catch (Exception e) {
                setStatus(String.format(I18n.t("No se instaló «%s»"), f.getName()));
                log("Archivos: no se instaló " + f.getName() + ": " + e);
            }
        });
    }

    /** «foto.jpg» ya está: «foto (1).jpg» */
    private static File unique(File dir, String name) {
        File f = new File(dir, name);
        if (!f.exists()) return f;
        int dot = name.lastIndexOf('.');
        String base = dot > 0 ? name.substring(0, dot) : name, ext = dot > 0 ? name.substring(dot) : "";
        for (int i = 1; ; i++) { f = new File(dir, base + " (" + i + ")" + ext); if (!f.exists()) return f; }
    }

    // ------------------------------------------------------------------ piezas

    private View button(String text, boolean primary, View.OnClickListener click) {
        TextView t=OsScreens.button(c,text,primary,click);
        t.setTextSize(14);
        t.setMinHeight(dp(40));
        t.setSingleLine(true);
        t.setMaxWidth(dp(230));
        t.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        t.setPadding(dp(12),0,dp(12),0);
        return t;
    }

    private View sideRow(String icon, String name, boolean on, View.OnClickListener click) {
        return OsScreens.navRow(c,icon,name,on,click);
    }

    private int dp(float v) { return WidgetKit.dp(c, v); }
}
