package org.questvrbridge.client;

import java.io.*;
import java.nio.file.Files;
import java.util.*;
import java.util.function.LongConsumer;

// Publicar una copia completa antes de retirar únicamente los archivos ya verificados.
final class FileTransfer {
    volatile boolean cancelled;
    private long bytes, shown;
    private final LongConsumer progress;
    private final Map<File,File> files=new LinkedHashMap<>();
    private final List<File> folders=new ArrayList<>();
    FileTransfer(LongConsumer progress) { this.progress=progress; }
    private void check() throws IOException {
        if(cancelled) throw new InterruptedIOException();
    }
    boolean run(File src, File dst, boolean cut) throws IOException {
        check();
        if(Files.isSymbolicLink(src.toPath()) || dst.exists() ||
            dst.getCanonicalFile().toPath().startsWith(src.getCanonicalFile().toPath())) throw new IOException();
        if(cut && src.renameTo(dst)) return true;
        File stage=new File(dst.getParentFile(),".transfer-"+UUID.randomUUID());
        try {
            copy(src,stage);
            check();
            if(dst.exists()) throw new IOException();
            Files.move(stage.toPath(),dst.toPath());
        } finally { discard(stage); }
        if(!cut) return true;
        for(Map.Entry<File,File> e:files.entrySet()) {
            File f=e.getKey();
            File published=stage.equals(e.getValue()) ? dst :
                dst.toPath().resolve(stage.toPath().relativize(e.getValue().toPath())).toFile();
            if(cancelled || !same(f,published)) return false;
        }
        if(cancelled) return false;
        boolean ok=true;
        for(File f:files.keySet()) ok &= f.delete();
        for(File d:folders) ok &= d.delete();
        return ok;
    }
    private static boolean same(File a, File b) throws IOException {
        if(a.length()!=b.length()) return false;
        try(DataInputStream x=new DataInputStream(new FileInputStream(a));
            DataInputStream y=new DataInputStream(new FileInputStream(b))) {
            byte[] left=new byte[65536],right=new byte[left.length];
            int n;
            while((n=x.read(left))!=-1) {
                y.readFully(right,0,n);
                for(int i=0;i<n;i++) if(left[i]!=right[i]) return false;
            }
            return y.read()==-1;
        }
    }
    private void copy(File src,File dst) throws IOException {
        check();
        if(Files.isSymbolicLink(src.toPath())) throw new IOException();
        if(src.isDirectory()) {
            File[] entries=src.listFiles();
            if(entries==null || !dst.mkdir()) throw new IOException();
            for(File f:entries) copy(f,new File(dst,f.getName()));
            folders.add(src);
        } else {
            if(!src.isFile() || !dst.createNewFile()) throw new IOException();
            try(InputStream in=new FileInputStream(src); FileOutputStream out=new FileOutputStream(dst)) {
                byte[] buffer=new byte[262144];
                int n;
                while((n=in.read(buffer))!=-1) {
                    check();
                    out.write(buffer,0,n);
                    bytes+=n;
                    if(bytes-shown>=8388608) { progress.accept(bytes); shown=bytes; }
                }
                out.getFD().sync();
            }
            if(src.length()!=dst.length()) throw new IOException();
            files.put(src,dst);
        }
    }
    private static void discard(File f) {
        if(!Files.isSymbolicLink(f.toPath()) && f.isDirectory()) {
            File[] l=f.listFiles();
            if(l!=null) for(File x:l) discard(x);
        }
        f.delete();
    }
}
