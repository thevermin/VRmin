#!/bin/bash
# Las partes grandes de una .dll mal alineada se usan de una copia compartida (arreglo_errores.c): el contenido tiene que
# ser idéntico, la copia una sola, y lo que no es una parte de una .dll se lee como siempre. Se corre ese mismo código
cd "$(dirname "$0")/.."; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
{ printf '#define _GNU_SOURCE\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n#include <stdint.h>\n#define DYLD_INTERPOSE(a,b)\n'
  awk '/^#include <fcntl.h>/,/^DYLD_INTERPOSE\(vrmin_pread/' mac/app/recursos/arreglo_errores.c
  cat <<'C'
#include <dirent.h>
#define TAM (5u << 20)
static int copias(const char* d) { int n = 0; DIR* x = opendir(d); struct dirent* e; while (x && (e = readdir(x))) n += e->d_name[0] != '.'; if (x) closedir(x); return n; }
static int mal; static void ver(const char* q, int ok) { printf("%s  %s\n", ok ? "bien" : "MAL ", q); mal |= !ok; }
static int igual(int fd, off_t pos, size_t n) {
  unsigned char *a = mmap(NULL, n + 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0), *b = malloc(n);
  memset(a, 7, n + 4096);
  int ok = vrmin_pread(fd, a, n, pos) == (ssize_t) n && pread(fd, b, n, pos) == (ssize_t) n && !memcmp(a, b, n) && a[(n + 4095) & ~4095ul] == 7;
  a[5] ^= 1; unsigned char c; pread(fd, &c, 1, pos + 5); ok = ok && c == b[5];   // (escribir no cambia el archivo)
  munmap(a, n + 4096); free(b); return ok;
}
int main(int c, char** v) {   // carpeta de copias, archivo
  size_t total = 0x600 + TAM + 0x200; unsigned char* d = malloc(total); for (size_t i = 0; i < total; i++) d[i] = i * 31 + (i >> 9);
  memset(d, 0, 0x600); memcpy(d, "MZ", 2); d[0x3c] = 0x80; memcpy(d + 0x80, "PE\0\0", 4); d[0x86] = 1; d[0x94] = 0xf0;
  uint32_t tam = TAM - 0x200, donde = 0x600; memcpy(d + 0x188 + 16, &tam, 4); memcpy(d + 0x188 + 20, &donde, 4);
  int fd = open(v[2], O_RDWR | O_CREAT | O_TRUNC, 0600); write(fd, d, total);
  ver("la primera vez, igual", igual(fd, 0x600, tam)); ver("queda una copia", copias(v[1]) == 1);
  ver("la segunda, igual y sin otra copia", igual(fd, 0x600, tam) && copias(v[1]) == 1);
  ver("otra posición se lee como siempre", igual(fd, 0x800, tam - 0x200) && copias(v[1]) == 1);
  lseek(fd, 0, 0); write(fd, "XX", 2); ver("lo que no es un programa, también", igual(fd, 0x600, tam) && copias(v[1]) == 1);
  lseek(fd, 0, 0); write(fd, "MZ", 2); char o[300]; snprintf(o, 300, "rm -rf '%s'", v[1]); system(o);
  ver("sin dónde guardarla, también", igual(fd, 0x600, tam));
  return mal;
}
C
} > "$T/p.c"
mkdir "$T/copias"; cc -O1 -w "$T/p.c" -o "$T/p" && VRMIN_DLL_CACHE="$T/copias" "$T/p" "$T/copias" "$T/prueba.dll"
