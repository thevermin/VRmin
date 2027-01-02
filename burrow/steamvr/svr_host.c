// Valve's ARM64 SteamVR server (vrserver, for Linux) in a Mac process.
//
//   svr_host --libdir DIR <vrserver> [its arguments]
//
// The loader is the one of burrow/alyx: Klepton with VeRantyx's glibc layer. A program differs from the libraries it
// loads in two things: it starts at its own entry point, and it has its thread variables at fixed distances from the
// thread pointer. And SteamVR's processes find each other with things only Linux has, which are answered in linux.c.
// The driver is in this same program (driver.cpp), so the folder of the driver has an empty driver_vrmin.so.
#include <errno.h>
#include <libkern/OSCacheControl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "klepton.h"
#include "kl_fault.h"
#include "kl_glibc.h"
#include "kl_tls.h"
#include "kl_x18.h"
#include "linux.h"

extern void *HmdDriverFactory(const char *name, int *error);
static void *driver_symbol(const char *name) { return strcmp(name, "HmdDriverFactory") ? NULL : (void *)HmdDriverFactory; }

typedef struct { uint32_t p_type, p_flags; uint64_t p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align; } phdr;
static char **g_argv;
static int g_argc;
extern char **environ;

// Its thread variables: the linker left «movz x,#0,lsl 16; movk x,#distance; nop; nop» with Linux's distances (they start
// at 16). In a Mac process that is Darwin's own, so they go to the ones Klepton keeps for this.
static void move_thread_variables(kl_image *img) {
    unsigned count = 0;
    const phdr *ph = kl_phdrs(img, &count);
    for (unsigned i = 0; i < count; i++) {
        if (ph[i].p_type != 1 || !(ph[i].p_flags & 1)) continue;
        uint32_t *w = (uint32_t *)((char *)kl_base(img) + ph[i].p_vaddr);
        unsigned moved = 0;
        for (size_t k = 0; k + 3 < ph[i].p_filesz / 4; k++) {
            uint32_t rd = w[k] & 31, far = (w[k + 1] >> 5) & 0xffff;
            if ((w[k] & ~31u) != 0xd2a00000 || (w[k + 1] & 0xffe0001f) != (0xf2800000 | rd) || w[k + 2] != 0xd503201f || w[k + 3] != 0xd503201f || far < 16 || far >= 16 + KL_TLS_FIXED_SLOTS * 8) continue;
            uintptr_t page = (uintptr_t)(w + k + 1) & ~(uintptr_t)0x3fff;
            if (mprotect((void *)page, 0x4000, PROT_READ | PROT_WRITE) != 0) { perror("mprotect"); exit(1); }
            w[k + 1] = 0xf2800000 | (uint32_t)(KL_TLS_FIXED_SLOT * 8 + far - 16) << 5 | rd;
            mprotect((void *)page, 0x4000, PROT_READ | PROT_EXEC);
            sys_icache_invalidate(w + k + 1, 4);
            moved++;
        }
        if (moved) fprintf(stderr, "  [svr] %u places that use its thread variables\n", moved);
    }
}

static void on_image(const char *path, kl_image *img) {
    fprintf(stderr, "  [image] %p %s\n", kl_base(img), path);
    const char *name = strrchr(g_argv[0], '/') + 1;
    if (!strcmp(path, g_argv[0]) || !strcmp(path, name)) move_thread_variables(img);
}

// (its constructors already ran: Klepton runs every image's)
static int start_main(int (*main_)(int, char **, char **), int argc, char **argv) { exit(main_(argc, argv, environ)); }
static void *extra(const char *name) { return strcmp(name, "__libc_start_main") ? NULL : (void *)start_main; }

static __attribute__((noreturn)) void enter(void *entry) {
    // What the kernel leaves on the stack for a program: argc, argv, environment
    int vars = 0;
    while (environ[vars]) vars++;
    uintptr_t block[g_argc + vars + 8] __attribute__((aligned(16)));
    memset(block, 0, sizeof block);
    block[0] = (uintptr_t)g_argc;
    for (int i = 0; i < g_argc; i++) block[1 + i] = (uintptr_t)g_argv[i];
    for (int i = 0; i < vars; i++) block[2 + g_argc + i] = (uintptr_t)environ[i];
    __asm__ volatile("mov x0, #0\n mov x29, #0\n mov x30, #0\n mov x9, %1\n mov sp, %0\n br x9" :: "r"(block), "r"(entry) : "x0", "x9");
    __builtin_unreachable();
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    if (argc < 4 || strcmp(argv[1], "--libdir")) { fprintf(stderr, "svr_host --libdir DIR <vrserver> [arguments]\n"); return 2; }
    static char libs[PATH_MAX], exe[PATH_MAX];
    if (!realpath(argv[2], libs) || !realpath(argv[3], exe)) { perror(argv[3]); return 2; }
    g_argv = argv + 3; g_argc = argc - 3; g_argv[0] = exe;
    setenv("KL_TLS_REWRITE_FORCE", "1", 0);
    kl_glibc_install(exe);
    linux_install(libs, extra);
    kl_glibc_set_exe_path(exe);
    kl_glibc_set_cmdline(g_argc, g_argv);
    kl_set_library_path(libs);
    kl_thread_init();
    kl_fault_install();
    kl_fault_add_reporter(kl_x18_report);
    kl_image_loaded_hook = on_image;
    kl_dl_add_host_module("/driver_vrmin.so", driver_symbol);
    kl_image *img = kl_load_recursive(exe);
    if (!img) { fprintf(stderr, "%s: %s\n", exe, kl_error()); return 1; }
    linux_report(img);
    enter((char *)kl_base(img) + *(uint64_t *)((char *)kl_base(img) + 24));
}
