#include "red.h"
#include <errno.h>
#include <fcntl.h>
#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#include <io.h>
#define fsync _commit
#else
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#endif
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sys/socket.h>
#endif
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/ecp.h"
#include "mbedtls/entropy.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"

#ifdef MSG_NOSIGNAL
#define SIN_SENAL MSG_NOSIGNAL
#else
#define SIN_SENAL 0   /* (en la Mac, SO_NOSIGPIPE: ver nuevo()) */
#endif
#define MAXFD 4096

#ifndef _WIN32
typedef struct { mbedtls_ssl_context ssl; pthread_mutex_t traba; int fd; } Canal;
static Canal *canales[MAXFD];
static pthread_mutex_t trabaCanales = PTHREAD_MUTEX_INITIALIZER;
#endif
static pthread_mutex_t trabaRng = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t una = PTHREAD_ONCE_INIT;
static mbedtls_entropy_context entropia;
static mbedtls_ctr_drbg_context rng;
static mbedtls_ssl_config confServidor, confCliente;
static mbedtls_x509_crt cert;
static mbedtls_pk_context clave;
static int listo, conIdentidad;

static int azar(void *c, unsigned char *b, size_t n) {
    pthread_mutex_lock(&trabaRng);
    int r = mbedtls_ctr_drbg_random(c, b, n);
    pthread_mutex_unlock(&trabaRng);
    return r;
}
static void iniciar(void) {
    mbedtls_entropy_init(&entropia); mbedtls_ctr_drbg_init(&rng);
    mbedtls_ssl_config_init(&confServidor); mbedtls_ssl_config_init(&confCliente);
    mbedtls_x509_crt_init(&cert); mbedtls_pk_init(&clave);
    if (psa_crypto_init() != PSA_SUCCESS || mbedtls_ctr_drbg_seed(&rng, mbedtls_entropy_func, &entropia, NULL, 0)) return;
    mbedtls_ssl_config *c[2] = { &confServidor, &confCliente };
    for (int i = 0; i < 2; i++) {
        if (mbedtls_ssl_config_defaults(c[i], i ? MBEDTLS_SSL_IS_CLIENT : MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT)) return;
        mbedtls_ssl_conf_rng(c[i], azar, &rng);
        mbedtls_ssl_conf_min_tls_version(c[i], MBEDTLS_SSL_VERSION_TLS1_3);
        /* El certificado lo hizo la Mac: ninguna autoridad lo firma. El visor lo reconoce por su huella (red_cifrar la
         * devuelve, y quien llama la compara), y TLS comprueba que la Mac tenga la clave de ese certificado. */
        mbedtls_ssl_conf_authmode(c[i], MBEDTLS_SSL_VERIFY_NONE);
    }
    listo = 1;
}

static void hex(const mbedtls_x509_crt *c, char huella[RED_HUELLA]) {
    unsigned char h[32];
    mbedtls_sha256(c->raw.p, c->raw.len, h, 0);
    for (int i = 0; i < 32; i++) snprintf(huella + i * 2, 3, "%02x", h[i]);
}

/* Clave P-256 y certificado, en un archivo que solo puede leer el usuario */
static int crear(const red_path *archivo) {
    mbedtls_pk_context k; mbedtls_x509write_cert w;
    mbedtls_pk_init(&k); mbedtls_x509write_crt_init(&w);
    unsigned char serie[16], pemK[1024], pemC[2048];
    int r = -1, fd = -1;
#ifdef _WIN32
    wchar_t nuevo[MAX_PATH + 16];
    if (swprintf(nuevo, MAX_PATH + 16, L"%ls.nuevo", archivo) < 0) goto fin;
#else
    char nuevo[1024];
    if (snprintf(nuevo, sizeof nuevo, "%s.nuevo", archivo) >= (int)sizeof nuevo) goto fin;
#endif
    if (mbedtls_pk_setup(&k, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) ||
        mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(k), azar, &rng) || azar(&rng, serie, sizeof serie)) goto fin;
    serie[0] = (serie[0] & 0x7f) | 1;
    mbedtls_x509write_crt_set_version(&w, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&w, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&w, &k); mbedtls_x509write_crt_set_issuer_key(&w, &k);
    if (mbedtls_x509write_crt_set_subject_name(&w, "CN=VRmin Host") || mbedtls_x509write_crt_set_issuer_name(&w, "CN=VRmin Host") ||
        mbedtls_x509write_crt_set_serial_raw(&w, serie, sizeof serie) ||
        mbedtls_x509write_crt_set_validity(&w, "20260101000000", "20991231235959") ||
        mbedtls_x509write_crt_set_basic_constraints(&w, 0, -1) ||
        mbedtls_x509write_crt_pem(&w, pemC, sizeof pemC, azar, &rng) || mbedtls_pk_write_key_pem(&k, pemK, sizeof pemK)) goto fin;
#ifdef _WIN32
    _wunlink(nuevo);
    fd = _wopen(nuevo, O_CREAT | O_EXCL | O_WRONLY | O_BINARY, _S_IREAD | _S_IWRITE);
#else
    unlink(nuevo);
    fd = open(nuevo, O_CREAT | O_EXCL | O_WRONLY, 0600);
#endif
    if (fd < 0) goto fin;
    size_t a = strlen((char *)pemK), b = strlen((char *)pemC);
    if (write(fd, pemK, a) != (ssize_t)a || write(fd, pemC, b) != (ssize_t)b || fsync(fd)) goto fin;
    close(fd); fd = -1;
#ifdef _WIN32
    r = _wrename(nuevo, archivo);
#else
    r = rename(nuevo, archivo);
#endif
fin:
    if (fd >= 0) close(fd);
    memset(pemK, 0, sizeof pemK);
    mbedtls_x509write_crt_free(&w); mbedtls_pk_free(&k);
    return r;
}

int red_identidad(const red_path *archivo, char huella[RED_HUELLA]) {
    pthread_once(&una, iniciar);
    if (!listo || conIdentidad) return -1;
    /* (solo si no existe: con uno que no se puede leer no se crea otro, porque los visores ya no reconocerían a esta Mac) */
#ifdef _WIN32
    if (_waccess(archivo, 0) != 0 && (errno != ENOENT || crear(archivo))) return -1;
    FILE *f = _wfopen(archivo, L"rb");
#else
    if (access(archivo, F_OK) != 0 && (errno != ENOENT || crear(archivo))) return -1;
    FILE *f = fopen(archivo, "rb");
#endif
    if (!f) return -1;
    char pem[4096]; size_t n = fread(pem, 1, sizeof pem - 1, f); fclose(f); pem[n] = 0;
    int r = mbedtls_pk_parse_key(&clave, (unsigned char *)pem, n + 1, NULL, 0, azar, &rng) || mbedtls_x509_crt_parse(&cert, (unsigned char *)pem, n + 1)
         || mbedtls_pk_check_pair(&cert.pk, &clave, azar, &rng) || mbedtls_ssl_conf_own_cert(&confServidor, &cert, &clave);
    memset(pem, 0, sizeof pem);
    if (r) return -1;
    hex(&cert, huella);
    conIdentidad = 1;
    return 0;
}

#ifdef _WIN32
const mbedtls_ssl_config *red_config_servidor(void) { return conIdentidad ? &confServidor : NULL; }
#else
static int64_t ahora(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
/* Espera a que se pueda leer o escribir. 1 sí · 0 se acabó el tiempo · -1 error (hasta: -1, sin límite) */
static int esperar(int fd, short que, int64_t hasta) {
    for (;;) {
        int64_t falta = hasta < 0 ? -1 : hasta - ahora();
        if (hasta >= 0 && falta < 0) falta = 0;
        struct pollfd p = { fd, que, 0 };
        int r = poll(&p, 1, (int)falta);
        if (r > 0) return 1;   /* (si se cortó, lo dice el recv o el send que sigue) */
        if (r == 0) return 0;
        if (errno != EINTR) return -1;
    }
}
static int bioMandar(void *c, const unsigned char *b, size_t n) {
    ssize_t r = send(((Canal *)c)->fd, b, n, MSG_DONTWAIT | SIN_SENAL);
    if (r >= 0) return (int)r;
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? MBEDTLS_ERR_SSL_WANT_WRITE : -1;
}
static int bioRecibir(void *c, unsigned char *b, size_t n) {
    ssize_t r = recv(((Canal *)c)->fd, b, n, MSG_DONTWAIT);
    if (r >= 0) return (int)r;
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? MBEDTLS_ERR_SSL_WANT_READ : -1;
}

static Canal *canal(int fd) {
    if (fd < 0 || fd >= MAXFD) return NULL;
    pthread_mutex_lock(&trabaCanales);
    Canal *c = canales[fd];
    pthread_mutex_unlock(&trabaCanales);
    return c;
}
static void soltar(Canal *c) { mbedtls_ssl_free(&c->ssl); pthread_mutex_destroy(&c->traba); free(c); }

static int nuevo(int fd, const mbedtls_ssl_config *conf, int64_t hasta, char *huella) {
    if (fd < 0 || fd >= MAXFD) return -1;
    Canal *c = calloc(1, sizeof *c);
    if (!c) return -1;
    c->fd = fd;
    pthread_mutex_init(&c->traba, NULL);
    mbedtls_ssl_init(&c->ssl);
    /* (cada mensaje sale en bloques de TLS que terminan en un pedazo chico: juntándolos, TCP espera la respuesta del otro
     *  lado antes de mandar cada uno y en la Mac todo iba a los tirones) */
    int si = 1; setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &si, sizeof si);
#ifdef SO_NOSIGPIPE
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &si, sizeof si);
#endif
    /* (macOS no hace caso a MSG_DONTWAIT al mandar: esperaba lugar con la traba tomada, y el que recibe por la misma
     *  conexión quedaba esperando también) */
    int f = fcntl(fd, F_GETFL, 0);
    int r = f < 0 || fcntl(fd, F_SETFL, f | O_NONBLOCK) ? -1 : mbedtls_ssl_setup(&c->ssl, conf);
    if (!r) {
        mbedtls_ssl_set_bio(&c->ssl, c, bioMandar, bioRecibir, NULL);
        if (huella) r = mbedtls_ssl_set_hostname(&c->ssl, NULL);   /* (en el cliente: no se compara el nombre, sí la huella) */
    }
    while (!r) {
        int h = mbedtls_ssl_handshake(&c->ssl);
        if (!h) break;
        if (h == MBEDTLS_ERR_SSL_WANT_READ) r = esperar(fd, POLLIN, hasta) == 1 ? 0 : -1;
        else if (h == MBEDTLS_ERR_SSL_WANT_WRITE) r = esperar(fd, POLLOUT, hasta) == 1 ? 0 : -1;
        else r = h;
        if (!r && ahora() > hasta) r = -1;   /* (alguien que manda de a un byte no lo alarga) */
    }
    if (!r && huella) {
        const mbedtls_x509_crt *p = mbedtls_ssl_get_peer_cert(&c->ssl);
        if (p) hex(p, huella); else r = -1;
    }
    if (r) { soltar(c); return -1; }
    pthread_mutex_lock(&trabaCanales);
    Canal *viejo = canales[fd]; canales[fd] = c;
    pthread_mutex_unlock(&trabaCanales);
    if (viejo) soltar(viejo);
    return 0;
}

int red_atender(int fd, int esperaMs) {
    int64_t hasta = ahora() + esperaMs;
    unsigned char b;
    if (esperar(fd, POLLIN, hasta) != 1 || recv(fd, &b, 1, MSG_PEEK) != 1) return -1;
    if (b != 0x16) return 0;   /* (0x16: el saludo de TLS. Sin cifrar empieza con el largo del mensaje, que es un 0) */
    return conIdentidad && !nuevo(fd, &confServidor, hasta, NULL) ? 1 : -1;
}
int red_cifrar(int fd, int esperaMs, char huella[RED_HUELLA]) {
    pthread_once(&una, iniciar);
    return listo ? nuevo(fd, &confCliente, ahora() + esperaMs, huella) : -1;
}

ssize_t red_recibir(int fd, void *buf, size_t n, int esperaMs) {
    int64_t hasta = esperaMs < 0 ? -1 : ahora() + esperaMs;
    Canal *c = canal(fd);
    for (;;) {
        ssize_t r;
        if (c) {
            pthread_mutex_lock(&c->traba);
            r = mbedtls_ssl_read(&c->ssl, buf, n);
            pthread_mutex_unlock(&c->traba);
            if (r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return 0;
            if (r == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) continue;
            if (r >= 0) return r;
            if (r != MBEDTLS_ERR_SSL_WANT_READ) return -1;
        } else {
            r = recv(fd, buf, n, MSG_DONTWAIT);
            if (r >= 0) return r;
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) return -1;
        }
        if (esperar(fd, POLLIN, hasta) != 1) return -1;
    }
}

ssize_t red_mandar(int fd, const void *buf, size_t n, int esperaMs) {
    int64_t hasta = esperaMs < 0 ? -1 : ahora() + esperaMs;
    Canal *c = canal(fd);
    const unsigned char *p = buf;
    size_t van = 0;
    if (!n) return 0;
    if (esperaMs >= 0 && esperar(fd, POLLOUT, 0) != 1) return 0;
    while (van < n) {
        ssize_t r;
        if (c) {
            /* (la traba no se tiene mientras se espera lugar: el que recibe sigue recibiendo) */
            pthread_mutex_lock(&c->traba);
            r = mbedtls_ssl_write(&c->ssl, p + van, n - van);
            pthread_mutex_unlock(&c->traba);
            if (r > 0) { van += (size_t)r; continue; }
            if (r != MBEDTLS_ERR_SSL_WANT_WRITE) break;
        } else {
            r = send(fd, p + van, n - van, MSG_DONTWAIT | SIN_SENAL);
            if (r > 0) { van += (size_t)r; continue; }
            if (r == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) break;
        }
        if (esperar(fd, POLLOUT, hasta) != 1) break;
    }
    if (van == n) return (ssize_t)n;
    shutdown(fd, SHUT_RDWR);   /* (un mensaje a medias no se puede seguir con otro) */
    return -1;
}

int red_cifrada(int fd) { return canal(fd) != NULL; }

void red_cerrar(int fd) {
    if (fd < 0) return;
    Canal *c = NULL;
    if (fd < MAXFD) {
        pthread_mutex_lock(&trabaCanales);
        c = canales[fd]; canales[fd] = NULL;
        pthread_mutex_unlock(&trabaCanales);
    }
    if (c) {
        pthread_mutex_lock(&c->traba);
        mbedtls_ssl_close_notify(&c->ssl);
        pthread_mutex_unlock(&c->traba);
        soltar(c);
    }
    close(fd);
}

#endif
