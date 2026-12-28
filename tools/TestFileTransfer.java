package org.questvrbridge.client;

import java.io.*;
import java.nio.file.*;
import java.util.Arrays;

// Run with an empty temporary directory. No Android framework or real data.
public final class TestFileTransfer {
    public static void main(String[] args) throws Exception {
        Path root=Files.createTempDirectory(Paths.get(args[0]),"vrmin-files-");
        Path src=Files.createDirectories(root.resolve("source/sub"));
        Path file=src.resolve("sample");
        byte[] bytes=new byte[9*1024*1024];
        Arrays.fill(bytes,(byte)79);
        Files.write(file,bytes);
        FileTransfer transfer=new FileTransfer(n->{});
        File source=root.resolve("source").toFile();
        File destination=root.resolve("destination").toFile();
        assert transfer.run(source,destination,false);
        assert Arrays.equals(bytes,Files.readAllBytes(destination.toPath().resolve("sub/sample")));
        for(File invalid:new File[]{destination,src.resolve("nested").toFile()}) {
            try { new FileTransfer(n->{}).run(source,invalid,true); throw new AssertionError(); }
            catch(IOException expected) { assert Files.exists(file); }
        }
        FileTransfer[] cancel=new FileTransfer[1];
        cancel[0]=new FileTransfer(n->cancel[0].cancelled=true);
        File interrupted=root.resolve("interrupted").toFile();
        try {cancel[0].run(source,interrupted,false); throw new AssertionError();}
        catch(InterruptedIOException expected){assert !interrupted.exists() && Files.exists(file);}
        Files.createSymbolicLink(src.resolve("loop"),root);
        try {new FileTransfer(n->{}).run(source,interrupted,false);throw new AssertionError();}
        catch(IOException expected){assert !interrupted.exists() && Files.exists(file);}
        Files.delete(src.resolve("loop"));
        File fallback=new File(source.getPath()) {
            @Override public boolean renameTo(File f){return false;}
        };
        assert new FileTransfer(n->{}).run(fallback,interrupted,true);
        assert !source.exists() && Arrays.equals(bytes,Files.readAllBytes(interrupted.toPath().resolve("sub/sample")));
        System.out.println("PASS: copy, move fallback, collision, cancellation, recursion, symlinks");
    }
}
