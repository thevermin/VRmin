// VRmin: juegos de 32 bits rápidos. Los juegos viejos hacen sus cuentas con decimales en x87, que Rosetta traduce
// lentísimo. x87sidecar (github.com/athei/x87sidecar, MIT) las traduce bien, desde un programa aparte que el proceso
// del juego deja entrar. Esto hace las dos partes que le tocan a Wine, sin cambiar Wine:
//  1) cuando Wine va a abrir un programa de Windows de 32 bits, lo abre a través de x87sidecar (VRMIN_X87: su ruta);
//  2) ya en el programa nuevo, le pasa a x87sidecar el permiso para entrar y espera a que termine de prepararse.
// Si algo falla, el programa sigue como siempre, solo que lento. El protocolo es el de coop_proto.h de x87sidecar.
#ifdef __x86_64__   // solo Wine (Intel por Rosetta)
#include <libkern/OSCacheControl.h>
#include <mach/mach.h>
#include <servers/bootstrap.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define VARIABLE "X87_SIDECAR_BOOTSTRAP"
#define PEDIDO 0x78383721   // 'x87!'

typedef struct {
  mach_msg_header_t header; mach_msg_body_t body;
  mach_msg_port_descriptor_t task, thread;
} pedido_t;
typedef struct { mach_msg_header_t header; uint64_t dir[2], largo[2]; } respuesta_t;

// Steam, SteamVR y sus ayudantes no lo necesitan, y abrirían más lento. Los juegos de Steam están en «steamapps»
static int es_de_steam(const char *programa) {
  return programa && ((strcasestr(programa, "\\Steam\\") && !strcasestr(programa, "steamapps")) || strcasestr(programa, "\\SteamVR\\"));
}
static int vrmin_execv(const char *ruta, char *const argv[]) {
  const char *x87 = getenv("VRMIN_X87"), *lugar = getenv("WINEPRELOADRESERVE"), *nombre = strrchr(ruta, '/');
  unsigned long long desde = 0, hasta = 0;
  // (Wine prueba primero con un «wine» de 32 bits, que no existe, y si falla sigue con el que sí: a ese no se lo toca)
  // (Wine dice ahí en qué direcciones va el programa: por debajo de los 4 GB, es de 32 bits. Los propios de Wine dicen 0)
  if (x87 && *x87 && nombre && !strcmp(nombre, "/wine") && lugar && sscanf(lugar, "%llx-%llx", &desde, &hasta) == 2 &&
      hasta && hasta < 0x100000000ull && !access(x87, X_OK) && !access(ruta, X_OK) &&
      !es_de_steam(argv[0] ? argv[1] : 0)) {
    int n = 0; while (argv[n]) n++;
    char **nuevos = calloc(n + 3, sizeof *nuevos);
    if (nuevos) {
      nuevos[0] = (char *)x87; nuevos[1] = "--cooperative"; nuevos[2] = (char *)ruta;
      for (int i = 1; i < n; i++) nuevos[i + 2] = argv[i];
      execv(x87, nuevos);
      free(nuevos);
    }
  }
  return execv(ruta, argv);
}
__attribute__((used)) static struct { const void *r, *o; } _interpose_execv
  __attribute__((section("__DATA,__interpose"))) = { (const void *)&vrmin_execv, (const void *)&execv };

__attribute__((constructor)) static void dejar_entrar(void) {
  const char *nombre = getenv(VARIABLE), *punto = nombre ? strrchr(nombre, '.') : 0;
  // (el nombre lleva el número del proceso: otro que solo heredó la variable no tiene que hacer nada)
  if (!punto || atoi(punto + 1) != (int)getpid()) return;
  mach_port_t arranque = MACH_PORT_NULL, servicio = MACH_PORT_NULL, vuelta = MACH_PORT_NULL;
  if (task_get_bootstrap_port(mach_task_self(), &arranque) || bootstrap_look_up(arranque, (char *)nombre, &servicio) ||
      mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &vuelta)) return;
  pedido_t p = {0};
  p.header.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE) | MACH_MSGH_BITS_COMPLEX;
  p.header.msgh_size = sizeof p;
  p.header.msgh_remote_port = servicio;
  p.header.msgh_local_port = vuelta;
  p.header.msgh_id = PEDIDO;
  p.body.msgh_descriptor_count = 2;
  p.task.name = mach_task_self(); p.task.disposition = MACH_MSG_TYPE_COPY_SEND; p.task.type = MACH_MSG_PORT_DESCRIPTOR;
  p.thread.name = mach_thread_self(); p.thread.disposition = MACH_MSG_TYPE_COPY_SEND; p.thread.type = MACH_MSG_PORT_DESCRIPTOR;
  if (mach_msg(&p.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof p, 0, MACH_PORT_NULL, 5000, MACH_PORT_NULL)) return;
  struct { respuesta_t r; mach_msg_trailer_t cola; char sobra[64]; } v = {0};
  if (!mach_msg(&v.r.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof v, vuelta, 30000, MACH_PORT_NULL) &&
      v.r.header.msgh_id == PEDIDO + 1 && v.r.header.msgh_size == sizeof(respuesta_t)) {
    // (lo que x87sidecar cambió se vuelve a leer desde este mismo hilo, que es el que lo va a usar)
    for (int i = 0; i < 2; i++) if (v.r.largo[i]) sys_icache_invalidate((void *)(uintptr_t)v.r.dir[i], (size_t)v.r.largo[i]);
    fprintf(stderr, "[VRmin] x87 acelerado en el proceso %d\n", (int)getpid());
  }
  mach_port_mod_refs(mach_task_self(), vuelta, MACH_PORT_RIGHT_RECEIVE, -1);
  unsetenv(VARIABLE);
}
#endif
