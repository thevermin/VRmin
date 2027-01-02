// See linux.h. Everything of a session is in the folder VRMIN_SVR_TMP, which has to be short (a socket's path: 104 letters).
#include "linux.h"
#include <errno.h>
#include <fcntl.h>
#include <libproc.h>
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static void *(*g_below)(const char *), *(*g_extra)(const char *);
static _Thread_local int g_lower;
// What is below us for a name (the layers ask from the top: while this is on, we don't answer)
static void *below(const char *name) { g_lower++; void *p = kl_shim_lookup(name); g_lower--; return p; }
#define BELOW(result, name, ...) static result (*real)(__VA_ARGS__); if (!real) real = (result (*)(__VA_ARGS__))below(name)

static const char *folder(void) { const char *t = getenv("VRMIN_SVR_TMP"); return t && *t ? t : "/tmp"; }
static void inside(char *out, size_t n, const char *kind, const char *name, size_t length) {
    int at = snprintf(out, n, "%s/%s", folder(), kind);
    for (size_t i = 0; i < length && name[i] && at + 1 < (int)n; i++) out[at++] = name[i] == '/' ? '_' : name[i];
    out[at] = 0;
}

// ---- sockets with a name and no file («abstract»): here they have one ----
static int local_address(struct sockaddr_un *to, const uint8_t *from, unsigned length) {
    if (!from || length < 3 || from[0] != AF_UNIX || from[1]) return 0;
    memset(to, 0, sizeof *to);
    to->sun_family = AF_UNIX; to->sun_len = sizeof *to;
    const char *name = (const char *)from + 2;
    if (*name) snprintf(to->sun_path, sizeof to->sun_path, "%.*s", (int)(length - 2), name);
    else inside(to->sun_path, sizeof to->sun_path, "s", name + 1, length - 3);
    return 1;
}
// (it asks for protocol 1, that Linux takes as 0)
static int l_socket(int family, int type, int protocol) {
    if (family != 1) { BELOW(int, "socket", int, int, int); return real(family, type, protocol); }
    int s = socket(AF_UNIX, type & 15, 0), one = 1;
    if (s < 0) return s;
    if (type & 0x80000) fcntl(s, F_SETFD, FD_CLOEXEC);
    if (type & 0x800) fcntl(s, F_SETFL, O_NONBLOCK);
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
    return s;
}
static int l_connect(int fd, const void *a, unsigned n) {
    struct sockaddr_un u;
    if (!local_address(&u, a, n)) { BELOW(int, "connect", int, const void *, unsigned); return real(fd, a, n); }
    int r = connect(fd, (struct sockaddr *)&u, sizeof u);
    if (r != 0) errno = 111;   // (Linux's «refused»: nobody has that name yet)
    return r;
}
static int l_bind(int fd, const void *a, unsigned n) {
    struct sockaddr_un u;
    if (!local_address(&u, a, n)) { BELOW(int, "bind", int, const void *, unsigned); return real(fd, a, n); }
    // (Linux forgets the name with its process; a file stays)
    int s = socket(AF_UNIX, SOCK_STREAM, 0), busy = connect(s, (struct sockaddr *)&u, sizeof u) == 0;
    close(s);
    if (busy) { errno = 98; return -1; }
    unlink(u.sun_path);
    return bind(fd, (struct sockaddr *)&u, sizeof u);
}
// Who is at the other end: SO_PEERCRED gives pid, uid and gid
static int l_getsockopt(int fd, int level, int option, void *value, unsigned *n) {
    if (level != 1 || option != 17) { BELOW(int, "getsockopt", int, int, int, void *, unsigned *); return real(fd, level, option, value, n); }
    int pid = 0;
    socklen_t size = sizeof pid;
    if (getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &pid, &size) != 0) return -1;
    uint32_t who[3] = {(uint32_t)pid, getuid(), getgid()};
    memcpy(value, who, sizeof who);
    *n = sizeof who;
    return 0;
}

// ---- shared memory: files (the Mac's shm_open takes names of 31 letters, and only one size) ----
static int l_shm_open(const char *name, int flags, int mode) {
    char path[PATH_MAX];
    inside(path, sizeof path, "m", name, strlen(name));
    BELOW(int, "open", const char *, int, int);
    return real(path, flags, mode);
}
static int l_shm_unlink(const char *name) {
    char path[PATH_MAX];
    inside(path, sizeof path, "m", name, strlen(name));
    return unlink(path);
}

// ---- what is known of other processes ----
static void *l_fopen(const char *path, const char *mode) {
    int pid = 0;
    char what[16] = "", text[256], name[2 * MAXCOMLEN] = "";
    if (path && sscanf(path, "/proc/%d/%15s", &pid, what) == 2 && pid > 0 && (!strcmp(what, "comm") || !strcmp(what, "stat"))) {
        struct proc_bsdinfo info;
        if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &info, sizeof info) != sizeof info) { errno = 2; return NULL; }
        snprintf(name, sizeof name, "%.15s", info.pbi_name[0] ? info.pbi_name : info.pbi_comm);
        if (*what == 'c') snprintf(text, sizeof text, "%s\n", name);
        else snprintf(text, sizeof text, "%d (%s) S %u %u 0 0 -1 0 0 0 0 0 0 0 0 0 20 0 1 0 %llu 0 0\n", pid, name, info.pbi_ppid, info.pbi_pgid,
                      (unsigned long long)info.pbi_start_tvsec * 100);
        FILE *f = tmpfile();
        if (f) { fputs(text, f); rewind(f); }
        return f;
    }
    BELOW(void *, "fopen", const char *, const char *);
    return real(path, mode);
}

// ---- programs for Linux that it would open (its compositor, its monitor, scripts): none here ----
static int l_fork(void) {
    static int said;
    if (!said++) fprintf(stderr, "  [svr] it wanted to open another program\n");
    errno = 11;
    return -1;
}
static void *l_popen(const char *command, const char *mode) { (void)mode; fprintf(stderr, "  [svr] popen(%s)\n", command); errno = 12; return NULL; }

// Sound, windows, D-Bus: what this server does with them has no use here
static long nothing(const char *name) { (void)name; return 0; }

static long l_getdelim(char **line, size_t *n, int end, void *f) { return getdelim(line, n, end, kl_host_file(f)); }

static void *lookup(const char *name) {
    // (the glibc layer also asks for what is below it, and then it answers nothing: nor do we)
    if (!g_lower && g_below("gettid")) {
        void *p = g_extra ? g_extra(name) : NULL;
        if (p) return p;
        static const struct { const char *name; void *fn; } table[] = {
            {"socket", (void *)l_socket}, {"connect", (void *)l_connect}, {"bind", (void *)l_bind}, {"getsockopt", (void *)l_getsockopt}, {"shm_open", (void *)l_shm_open},
            {"shm_unlink", (void *)l_shm_unlink}, {"fopen", (void *)l_fopen}, {"fopen64", (void *)l_fopen}, {"fork", (void *)l_fork}, {"popen", (void *)l_popen},
            {"getdelim", (void *)l_getdelim}, {"mkdtemp", (void *)mkdtemp}, {"floorf", (void *)floorf}, {"ceilf", (void *)ceilf}};
        for (size_t i = 0; i < sizeof table / sizeof *table; i++) if (!strcmp(name, table[i].name)) return table[i].fn;
        static const char *const none[] = {"SDL_", "pa_", "sd_", "dbus_", "XOpen", "XClose", "XFree", "XGet", "XIntern", "glX", "egl", "gl"};
        for (size_t i = 0; i < sizeof none / sizeof *none; i++)
            if (!strncmp(name, none[i], strlen(none[i])) && !(name[0] == 'g' && name[1] == 'l' && !(name[2] >= 'A' && name[2] <= 'Z')))
                return kl_named_stub(strdup(name), (void *)nothing);
    }
    return g_below ? g_below(name) : NULL;
}
void linux_install(void *(*extra)(const char *)) { g_extra = extra; g_below = kl_shim_override; kl_shim_override = lookup; }
void linux_remove(void) { kl_shim_override = g_below; }

void linux_report(kl_image *img) {
    unsigned n = 0;
    const char *const *missing = kl_missing_imports(img, &n);
    for (unsigned i = 0; i < n; i++) fprintf(stderr, "  [svr] nobody answers %s\n", missing[i]);
}
