/* La conexión entre la Mac y el visor, cifrada con TLS 1.3 (Mbed TLS). La usan VRmin Host (Swift) y la app del visor.
 *
 * Cada Mac tiene su clave y su certificado, hechos por ella la primera vez. El visor guarda la huella del certificado al
 * emparejarse y después solo le habla a esa Mac. Las funciones van por número de socket: uno sin cifrar (una app o un
 * Host anterior) sigue andando con las mismas, así el resto del código no cambia.
 */
#pragma once
#include <stddef.h>
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif

#define RED_HUELLA 65   /* SHA-256 en hexadecimal, con el cero del final */

#ifdef _WIN32
typedef wchar_t red_path;
#else
typedef char red_path;
#endif

/* Mac: la identidad (se lee del archivo o se crea). Devuelve 0 si salió bien, y la huella. */
int red_identidad(const red_path *archivo, char huella[RED_HUELLA]);
#ifdef _WIN32
struct mbedtls_ssl_config;
const struct mbedtls_ssl_config *red_config_servidor(void);
#else
/* Mac: una conexión que recién llega. 1: cifrada · 0: sin cifrar (una app anterior) · -1: falló (cerrarla) */
int red_atender(int fd, int esperaMs);
/* Visor: cifrar una conexión ya abierta. 0 si salió bien; la huella de la Mac se tiene que revisar antes de mandar nada. */
int red_cifrar(int fd, int esperaMs, char huella[RED_HUELLA]);

/* Como recv y send, pero lo que llega o sale va cifrado si la conexión lo está. Una puede recibir mientras otra manda.
 * red_recibir: esperaMs < 0, sin límite. red_mandar: manda todo (devuelve n) o -1; con esperaMs >= 0, devuelve 0 si no
 * había lugar ni para empezar, y corta la conexión si un mensaje queda a medias más de ese tiempo. */
ssize_t red_recibir(int fd, void *buf, size_t n, int esperaMs);
ssize_t red_mandar(int fd, const void *buf, size_t n, int esperaMs);
int red_cifrada(int fd);
void red_cerrar(int fd);   /* (en vez de close: nadie más tiene que estar usando ese socket) */

#endif
#ifdef __cplusplus
}
#endif
