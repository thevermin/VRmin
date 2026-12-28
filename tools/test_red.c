// cc -O2 -Icomun -Icomun/mbedtls/include -Icomun/mbedtls/library '-DMBEDTLS_CONFIG_FILE="red_mbedtls.h"' tools/test_red.c comun/red.c comun/mbedtls/library/*.c -lpthread
// Dos puntas de verdad: cifrada, sin cifrar, huella, lo que se ve en el cable, dos sentidos a la vez y cortes.
#undef NDEBUG
#include "red.h"
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
static double ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static char huella[RED_HUELLA];
static int par[2];
/* (por TCP, como de verdad: los sockets locales de macOS son otra cosa) */
static void conectar(void) {
    int l = socket(AF_INET, SOCK_STREAM, 0); struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) }; socklen_t n = sizeof a;
    assert(!bind(l, (void *)&a, n) && !listen(l, 1) && !getsockname(l, (void *)&a, &n));
    par[1] = socket(AF_INET, SOCK_STREAM, 0); assert(!connect(par[1], (void *)&a, n)); par[0] = accept(l, 0, 0); assert(par[0] >= 0); close(l);
}
static void *atender(void *x) { *(int *)x = red_atender(par[0], 3000); return NULL; }
static void unir(int cifrar) {
    pthread_t t; int r = 9; char h[RED_HUELLA] = "";
    conectar(); pthread_create(&t, NULL, atender, &r);
    if (cifrar) { assert(!red_cifrar(par[1], 3000, h)); assert(!strcmp(h, huella)); }
    else assert(red_mandar(par[1], "\0\0\0\4hola", 8, -1) == 8);
    pthread_join(t, NULL); assert(r == cifrar); assert(red_cifrada(par[0]) == cifrar && red_cifrada(par[1]) == cifrar);
}
static void todo(int fd, uint8_t *b, size_t n) { size_t o = 0; while (o < n) { ssize_t r = red_recibir(fd, b + o, n - o, 5000); assert(r > 0); o += (size_t)r; } }
enum { VUELTAS = 200 }; static size_t largo = 300000;
static void *mandar(void *x) {
    int fd = *(int *)x; uint8_t *b = malloc(largo);
    for (int k = 0; k < VUELTAS; k++) { memset(b, k + fd % 7, largo); assert(red_mandar(fd, b, largo, -1) == (ssize_t)largo); }
    free(b); return NULL;
}
int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0); alarm(90);   // (si algo se cuelga, se corta solo)
    char arch[] = "/tmp/vrmin-red-XXXXXX"; close(mkstemp(arch)); unlink(arch);
    assert(!red_identidad(arch, huella)); assert(strlen(huella) == 64);
    struct stat s; assert(!stat(arch, &s) && (s.st_mode & 0777) == 0600);
    uint8_t *b = malloc(largo);
    for (int cif = 0; cif < 2; cif++) {
        unir(cif);
        if (!cif) { todo(par[0], b, 8); assert(!memcmp(b + 4, "hola", 4)); }
        assert(red_mandar(par[1], "clave", 5, 20) == 5); todo(par[0], b, 5); assert(!memcmp(b, "clave", 5));
        pthread_t t[2]; double a = ms();   // (los dos lados mandan a la vez: 60 MB cada uno)
        for (int i = 0; i < 2; i++) pthread_create(&t[i], NULL, mandar, &par[i]);
        uint8_t *c = malloc(largo);
        for (int k = 0; k < VUELTAS; k++) { todo(par[0], b, largo); todo(par[1], c, largo); assert(b[0] == (uint8_t)(k + par[1] % 7) && c[largo - 1] == (uint8_t)(k + par[0] % 7)); }
        for (int i = 0; i < 2; i++) pthread_join(t[i], NULL);
        free(c);
        printf("%s: %.0f MB/s\n", cif ? "cifrada" : "sin cifrar", 2. * VUELTAS * largo / 1e6 / ((ms() - a) / 1e3));
        assert(red_recibir(par[0], b, 1, 50) == -1);   // nada que recibir: se acaba el tiempo
        red_cerrar(par[1]); assert(red_recibir(par[0], b, 1, 1000) == 0); red_cerrar(par[0]);
    }
    puts("en el cable");
    // lo que viaja no muestra el mensaje: se mira el cable con un cable propio en el medio
    unir(1); assert(red_mandar(par[1], "contraseña-secreta", 19, -1) == 19);
    usleep(100000); static uint8_t cable[4096]; ssize_t n = recv(par[0], cable, sizeof cable, MSG_PEEK); assert(n > 19);
    for (ssize_t i = 0; i + 6 < n; i++) assert(memcmp(cable + i, "secret", 6)); assert(cable[0] == 0x17);
    // un byte cambiado en el camino: se corta, no llega
    cable[n - 1] ^= 1; recv(par[0], b, (size_t)n, 0); int d[2]; assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, d));
    send(d[1], cable, (size_t)n, 0); dup2(d[0], par[0]); assert(red_recibir(par[0], b, 50, 1000) == -1);
    close(d[0]); close(d[1]); red_cerrar(par[0]); red_cerrar(par[1]);
    puts("sin lector");
    // el que recibe no lee: con tiempo límite se corta en vez de colgarse, y sin lugar para empezar no manda nada
    unir(1); double a = ms(); ssize_t r = 1; for (int i = 0; i < 50 && r > 0; i++) r = red_mandar(par[1], b, largo, 20); assert(r <= 0 && ms() - a < 1000);
    red_cerrar(par[0]); red_cerrar(par[1]);
    puts("conexiones raras");
    // alguien que se conecta y no dice nada, o dice cualquier cosa
    conectar(); assert(red_atender(par[0], 100) == -1);
    assert(send(par[1], "\x16\x03\x01\x00\x05" "basura", 11, 0) == 11); assert(red_atender(par[0], 300) == -1); red_cerrar(par[0]); red_cerrar(par[1]);
    unlink(arch); free(b); puts("red: bien"); return 0;
}
