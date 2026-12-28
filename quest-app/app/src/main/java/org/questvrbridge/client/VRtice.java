package org.questvrbridge.client;

import android.content.Context;
import android.graphics.Bitmap;
import android.os.Handler;
import android.os.Looper;
import android.widget.ImageView;
import android.widget.LinearLayout;
import java.io.*;
import java.nio.ByteBuffer;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.function.Consumer;

/** Opt-in stereo snapshots. All persistent data stays in private no-backup storage. */
final class VRtice {
    static final int FIRST=25,LAST=27;
    private static final int MAGIC=0x56525433,STEREO=0x56525432,OLD=0x56525431,SIZE=4096*2048*8,THUMB=256*128;
    private static final int HEAD=4+4*THUMB;
    private static final long LENGTH=(long)HEAD+SIZE,OLD_LENGTH=(long)HEAD+SIZE/4;   // (los de antes: una panorámica por ojo. OLD: además, a la mitad de tamaño)
    static final int TARGETS=38,ALL=TARGETS+3*16;   // (vrtice_scene.h: aims; el comienzo, y tres lugares más)
    private static final AtomicBoolean writing=new AtomicBoolean();
    private static final java.util.concurrent.ExecutorService writer=Executors.newSingleThreadExecutor();
    private static final Handler ui=new Handler(Looper.getMainLooper());
    static native int control(int action);
    static native int guide();
    private static native int[] preview();
    /** Desde dónde se saca ahora y cuánto falta moverse (ver vrtice.h) */
    static native int place();
    /** Cuánto lleva armado del lugar en 3D, de 0 a 99 */
    static native int progress();
    private static native void folder(String path);
    private static native boolean build(String path);
    private static native boolean open(int id,String path,long from);
    private static native boolean transfer(int id,ByteBuffer bytes);
    static int start(Context c,int action){ folder(c.getNoBackupFilesDir().getPath()); return control(action); }
    static boolean slot(int id){return id>=FIRST && id<=LAST;}
    static String title(int id){return "VRtice · "+(id-FIRST+1);}
    private static File file(Context c,int id){
        if(!slot(id))throw new IllegalArgumentException();
        return new File(c.getNoBackupFilesDir(),"vrtice-"+id+".vrt");
    }
    static boolean exists(Context c,int id){long n=file(c,id).length(); return n>=LENGTH || n==OLD_LENGTH;}
    static boolean delete(Context c,int id){return file(c,id).delete();}
    static int free(Context c){
        for(int i=FIRST;i<=LAST;i++)if(!file(c,i).exists())return i;
        return -1;
    }
    static int[] spaces(Context c,int[] defaults){
        int n=0;
        int[] saved=new int[LAST-FIRST+1];
        for(int i=FIRST;i<=LAST;i++)if(exists(c,i))saved[n++]=i;
        if(n==0)return defaults;
        int[] all=new int[defaults.length+n];
        all[0]=defaults[0];
        System.arraycopy(saved,0,all,1,n);
        int k=1+n;
        System.arraycopy(defaults,1,all,k,defaults.length-1);
        return all;
    }
    private static Bitmap bitmap(int[] pixels){
        return Bitmap.createBitmap(pixels,256,128,Bitmap.Config.ARGB_8888);
    }
    static Bitmap thumb(Context c,int id){
        try(DataInputStream in=new DataInputStream(new BufferedInputStream(new FileInputStream(file(c,id))))){
            int magic=in.readInt();
            if(magic!=MAGIC && magic!=STEREO && magic!=OLD)return null;
            int[] pixels=new int[THUMB];
            for(int i=0;i<THUMB;i++)pixels[i]=in.readInt();
            return bitmap(pixels);
        }catch(IOException e){return null;}
    }
    // Called on Panos' serial loader. Header contains version and a left-eye thumbnail.
    static boolean load(Context c,int id){
        if(!exists(c,id))return false;
        try(FileInputStream stream=new FileInputStream(file(c,id))){
            int magic=new DataInputStream(stream).readInt();
            if(magic==MAGIC)return open(id,file(c,id).getPath(),HEAD);
            if(magic!=STEREO && magic!=OLD)return false;
            java.nio.channels.FileChannel io=stream.getChannel();
            io.position(4+4*THUMB);
            ByteBuffer data=ByteBuffer.allocateDirect(magic==OLD?SIZE/4:SIZE);
            while(data.hasRemaining())if(io.read(data)<=0)return false;
            data.rewind();
            return transfer(id,data);
        }catch(IOException|OutOfMemoryError ex){return false;}
    }
    static boolean writing(){return writing.get();}
    static void save(Context c,Consumer<String> finish){
        int id=free(c);
        if(id<0 || !writing.compareAndSet(false,true))return;
        File target=file(c,id);
        File temp=new File(target.getPath()+".tmp");
        writer.execute(()->{
            boolean saved=false;
            try{
                int[] pic=preview();
                if(pic==null)throw new IOException();
                try(FileOutputStream output=new FileOutputStream(temp)){
                    DataOutputStream header=new DataOutputStream(new BufferedOutputStream(output));
                    header.writeInt(MAGIC);
                    for(int pixel:pic)header.writeInt(pixel);
                    header.flush();
                }
                saved=build(temp.getPath()) && !target.exists() && temp.renameTo(target);
            }catch(IOException ignored){
            }finally{
                if(!saved)temp.delete();
                final boolean ok=saved;
                ui.post(()->{
                    if(ok)control(3);
                    writing.set(false);
                    finish.accept(ok?(I18n.english()?"Saved in Spaces · ":"Guardado en Espacios · ")+title(id):
                        (I18n.english()?"Save failed. Check storage.":"No se guardó. Revisá el almacenamiento."));
                });
            }
        });
    }
    static void review(Context c,LinearLayout into){
        int[] pic=preview();
        if(pic==null)return;
        ImageView image=new ImageView(c);
        image.setImageBitmap(bitmap(pic));
        image.setAdjustViewBounds(true);
        image.setContentDescription(I18n.english()?"Stereo scan coverage":"Cobertura del escaneo");
        into.addView(image,new LinearLayout.LayoutParams(-1,Ui.dp(c,146)));
    }
    static void library(Context c,LinearLayout into,Runnable redraw){
        boolean en=I18n.english();
        into.addView(OsScreens.section(c,"VRtice"));
        into.addView(OsScreens.note(c,en?"Hold the left menu button during a VR game and choose VRtice. A guide shows you where to look. Up to three local 3D spaces, about 90 MB each.":"En un juego de RV, mantené el botón de menú izquierdo y elegí VRtice. Una guía te muestra adónde mirar. Hasta tres espacios en 3D, locales, de unos 90 MB cada uno."));
        for(int i=FIRST;i<=LAST;i++){
            final int id=i;
            if(!file(c,id).exists())continue;
            boolean selected=c.getSharedPreferences("qvb",Context.MODE_PRIVATE).getInt("env",3)==id;
            if(selected){
                into.addView(OsScreens.note(c,title(id)+(en?" · Switch spaces before deleting":" · Cambiá de espacio para borrarlo")));
                continue;
            }
            android.widget.TextView b=OsScreens.button(c,(en?"Delete ":"Borrar ")+title(id),false,null);
            b.setOnClickListener(v->{
                b.setText(en?"Confirm deletion":"Confirmar borrado");
                b.setOnClickListener(confirm->{
                    if(delete(c,id))redraw.run();
                    else b.setText(en?"Delete failed":"No se pudo borrar");
                });
            });
            into.addView(b,OsScreens.wrap(c,6));
        }
    }
}
