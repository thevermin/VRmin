// unzstd < file.zst > file: Valve's package is a .tar.zst, and the Mac's own tar can't open it. Built with the decoder of
// Zstandard (BSD), that build.sh puts in one file (zstddeclib.c).
#include <stdio.h>
#include <stdlib.h>
#include "zstddeclib.c"
int main(void) {
    ZSTD_DStream *z = ZSTD_createDStream();
    ZSTD_DCtx_setParameter(z, ZSTD_d_windowLogMax, 31);
    size_t n = 1 << 20, r = 1;
    char *in = malloc(n), *out = malloc(n);
    for (size_t got; (got = fread(in, 1, n, stdin)) > 0;) {
        ZSTD_inBuffer i = {in, got, 0};
        for (ZSTD_outBuffer o = {out, n, n}; i.pos < i.size || o.pos == n;) {   // (what didn't fit before, also with no input left)
            o.pos = 0;
            r = ZSTD_decompressStream(z, &o, &i);
            if (ZSTD_isError(r)) { fprintf(stderr, "unzstd: %s\n", ZSTD_getErrorName(r)); return 1; }
            if (fwrite(out, 1, o.pos, stdout) != o.pos) { perror("unzstd"); return 1; }
        }
    }
    if (r) fputs("unzstd: it ends before its end\n", stderr);
    return r != 0 || fflush(stdout) != 0;
}
