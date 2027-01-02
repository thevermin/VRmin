// Copyright (C) 2026 Evgeniy Varygin, https://github.com/EugeneVM
// Based on VRmin by thevermin, https://github.com/thevermin/vrmin. Licensed under GPL-3.0 (see LICENSE).
// d3dmetal_imp_patch.m — ObjC hook + D3D11Device::CreateTexture2D splice hook.
// Uses instruction-aligned saving for correct register state in trampoline.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <MetalFX/MetalFX.h>
#import <IOSurface/IOSurface.h>
#import <CoreVideo/CoreVideo.h>
#import <VideoToolbox/VideoToolbox.h>
#import <CoreMedia/CoreMedia.h>
#import <Accelerate/Accelerate.h>
#import <dispatch/dispatch.h>
#import <spawn.h>
extern char **environ;
#import <objc/message.h>
#import <objc/runtime.h>
#import <pthread.h>
#import <stdio.h>
#import <stdlib.h>
#import <sys/socket.h>
#import <sys/stat.h>
#import <sys/time.h>
#import <fcntl.h>
#import <arpa/inet.h>
#import <netinet/tcp.h>
#import <unistd.h>
#import <signal.h>
#import <time.h>
#import <dlfcn.h>
#import <mach-o/dyld.h>
#import <sys/mman.h>
#import <mach/mach.h>
#import <mach/mach_vm.h>
#import <mach/message.h>
#import <bootstrap.h>
#import <libkern/OSCacheControl.h>

static void ip_log(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap); fflush(stderr);
}

static void setup_capture(uint32_t w, uint32_t h);
static int mfx_available(void);
static void mfx_release_all(void);

typedef struct {
    int valid, eye, fps, mbps;
    int codec_hevc;
    int backend_d3dmetal;
    int encoder_real;   /* encoderMode == "real": one NAL per real game frame */
    char fov[64];
} NalConfig;
static NalConfig g_nal = { 0, 0, 0, 0, -1, 0, 0, { 0 } };
static char g_nal_path[1024] = { 0 };
static time_t g_nal_mtime = 0;
static off_t g_nal_size = 0;

static int nal_mode_active(void) {
    const char *b = getenv("VRMIN_BACKEND");
    if (b && strcmp(b, "d3dmetal") == 0) return 1;
    return g_nal.valid && g_nal.backend_d3dmetal;
}

/* "real" encodes one NAL per full eye pair; "max" keeps the pacing loop. */
static int nal_real(void) {
    return nal_mode_active() && g_nal.valid && g_nal.encoder_real;
}

static int nal_eye(void) {
    if (!nal_mode_active() || !g_nal.valid) return 0;
    return (g_nal.eye >= 256 && g_nal.eye <= 8192) ? g_nal.eye : 0;
}

static int nal_mbps(void) {
    if (!nal_mode_active() || !g_nal.valid) return 0;
    return (g_nal.mbps >= 5 && g_nal.mbps <= 400) ? g_nal.mbps : 0;
}

static int nal_codec_hevc(void) {
    if (!nal_mode_active() || !g_nal.valid) return -1;
    return g_nal.codec_hevc;
}

static const char *codec_name(int hevc) { return hevc ? "HEVC" : "H264"; }

static int nal_json_int(const char *json, const char *key) {
    const char *p = strstr(json, key);
    if (!p) return 0;
    p = strchr(p, ':');
    if (!p) return 0;
    return (int)strtol(p + 1, NULL, 10);
}

static int nal_json_str(const char *json, const char *key, char *out, size_t cap) {
    const char *p = strstr(json, key);
    if (!p) return 0;
    p = strchr(p, ':');
    if (!p) return 0;
    p = strchr(p, '"');
    if (!p) return 0;
    p++;
    size_t n = 0;
    while (*p && *p != '"' && n + 1 < cap) out[n++] = *p++;
    out[n] = 0;
    return n > 0;
}

static void reload_nal_config(void) {
    char cfg_path[1024];
    const char *qvb = getenv("QVB_DATA");
    const char *home = getenv("HOME");
    if (qvb && *qvb) snprintf(cfg_path, sizeof(cfg_path), "%s/nal_config.json", qvb);
    else snprintf(cfg_path, sizeof(cfg_path), "%s/Library/Application Support/QuestVRBridge/nal_config.json", home ? home : "");
    struct stat st;
    if (stat(cfg_path, &st) != 0) {
        if (!home || !*home) return;
        snprintf(cfg_path, sizeof(cfg_path), "%s/Library/Application Support/QuestVRBridge/nal_config.json", home);
        if (stat(cfg_path, &st) != 0) return;
    }
    if (g_nal.valid && g_nal_mtime == st.st_mtime && g_nal_size == st.st_size && strcmp(g_nal_path, cfg_path) == 0) return;
    FILE *f = fopen(cfg_path, "rb");
    if (!f) return;
    char buf[4096];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    NalConfig c = g_nal;
    c.eye = nal_json_int(buf, "\"eye\"");
    c.fps = nal_json_int(buf, "\"fps\"");
    c.mbps = nal_json_int(buf, "\"mbps\"");
    char codec[32] = { 0 }, backend[32] = { 0 }, encmode[16] = { 0 };
    if (nal_json_str(buf, "\"codec\"", codec, sizeof(codec))) {
        if (strcmp(codec, "hevc") == 0) c.codec_hevc = 1;
        else if (strcmp(codec, "h264") == 0) c.codec_hevc = 0;
    }
    if (nal_json_str(buf, "\"backend\"", backend, sizeof(backend)))
        c.backend_d3dmetal = (strcmp(backend, "d3dmetal") == 0);
    if (nal_json_str(buf, "\"encoderMode\"", encmode, sizeof(encmode)))
        c.encoder_real = (strcmp(encmode, "real") == 0);
    nal_json_str(buf, "\"fov\"", c.fov, sizeof(c.fov));
    c.valid = 1;
    g_nal = c;
    g_nal_mtime = st.st_mtime;
    g_nal_size = st.st_size;
    snprintf(g_nal_path, sizeof(g_nal_path), "%s", cfg_path);
    ip_log("[imp] nal config %s eye=%d fps=%d mbps=%d codec=%s fov=%s backend=%s mode=%s\n",
           cfg_path, c.eye, c.fps, c.mbps, c.codec_hevc < 0 ? "h264" : codec_name(c.codec_hevc),
           c.fov[0] ? c.fov : "-", c.backend_d3dmetal ? "d3dmetal" : "dxmt",
           c.encoder_real ? "real" : "max");
}

static void persist_fallback_codec_h264(void) {
    char cfg_path[1024];
    const char *path = g_nal_path[0] ? g_nal_path : cfg_path;
    if (!g_nal_path[0]) {
        const char *qvb = getenv("QVB_DATA");
        const char *home = getenv("HOME");
        if (qvb && *qvb) snprintf(cfg_path, sizeof(cfg_path), "%s/nal_config.json", qvb);
        else snprintf(cfg_path, sizeof(cfg_path), "%s/Library/Application Support/QuestVRBridge/nal_config.json", home ? home : "");
        path = cfg_path;
    }
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "{\"backend\":\"d3dmetal\",\"eye\":%d,\"fps\":%d,\"mbps\":%d,\"codec\":\"h264\",\"fov\":\"%s\"}\n",
            g_nal.valid ? g_nal.eye : 1024, g_nal.valid ? g_nal.fps : 90,
            g_nal.valid ? g_nal.mbps : 120, g_nal.fov[0] ? g_nal.fov : "0");
    fclose(f);
    g_nal_mtime = 0;
    reload_nal_config();
    ip_log("[imp] HEVC no disponible; uso H264 y actualizo %s\n", path);
}

// ---- Capture state ----
static int g_captured = 0;
static id g_rt_tex = NULL;
static int g_verbatim_blit = 0;   /* this iteration copied a bound fmt73 rect verbatim (needs channel swap after) */
static int g_blit_flip = 0;       /* packet flip of the verbatim-blitted eyes */
static id<MTLTexture> g_tmp_tex = nil;  /* own texture for the scaled verbatim copy (no game writes) */
/* MetalFX spatial upscale per eye: normalized BGRA input -> private BGRA output -> blit into SBS. */
static int g_mfx_mode = -1;             /* -1 unknown, 0 off/unsupported, 1 MetalFX */
static int g_mfx_env = -1;              /* -1 unknown, 0 VRMIN_METALFX=0, 1 enabled */
static id<MTLTexture> g_mfx_in[2] = { nil, nil };
static id<MTLTexture> g_mfx_out[2] = { nil, nil };
static id<MTLFXSpatialScaler> g_mfx_scaler[2] = { nil, nil };
static uint32_t g_mfx_in_w[2], g_mfx_in_h[2], g_mfx_out_w[2], g_mfx_out_h[2];
static int g_mfx_logged_frames = 0;
static id<MTLDevice> g_dev = nil;
static id<MTLCommandQueue> g_q = nil;
static CVMetalTextureCacheRef g_tex_cache = NULL;
static CVPixelBufferRef g_sbs_pb = NULL;     // SBS surface being written by the capture thread (2*eye_w x eye_h)
static IOSurfaceRef g_sbs_io = NULL;
static CVPixelBufferRef g_sbs_pb2 = NULL;    // second SBS surface: the encoder thread reads it while capture writes the other
static IOSurfaceRef g_sbs_io2 = NULL;
static CVPixelBufferRef g_sbs_pb3 = NULL;    // third surface: reuse comes ~3 frames after submission (VT reads early)
static IOSurfaceRef g_sbs_io3 = NULL;
static int g_surf_cur = 0;                   // index of the surface the capture loop writes this iteration
static int g_surf_busy[3] = { 0, 0, 0 };     // surface still owned by an in-flight send (until its ack arrives)
static dispatch_queue_t g_enc_queue = NULL;  // concurrent send queue (up to three frames in flight to the renderer)
static int g_enc_inflight = 0;               // jobs queued/in the encoder (backpressure: one per surface)
static int g_rt_cls_logged = 0;
static int g_tex_logged = 0;
static int g_eye_w = 1824, g_eye_h = 1920;
static int g_sbs_w = 3648, g_sbs_h = 1920;
static volatile int g_encoding = 0;
static uint64_t g_encode_start_ms = 0;
static dispatch_semaphore_t g_enc_sem = NULL;
static int g_sock = -1;

typedef struct {
    id tex;
    void *d3d11;
    uint32_t sub, x, y, w, h;
    int flip, explicit_rect;
    uint64_t displayTime;
    float fovk;
} SourceBinding;
static SourceBinding g_src_bind[2];
static uint32_t g_src_x[2], g_src_y[2], g_src_w[2], g_src_h[2], g_src_sub[2];
static int g_src_explicit[2];
static char g_source_path[1024] = { 0 };
static pthread_mutex_t g_src_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_pair_cond = PTHREAD_COND_INITIALIZER;  /* signaled on every applied pair (capture thread waits here) */
static pthread_mutex_t g_map_lock = PTHREAD_MUTEX_INITIALIZER;
static id lookup_d3d11_map(void *ptr);

static int source_bound(int eye) {
    pthread_mutex_lock(&g_src_lock);
    int r = g_src_bind[eye].tex != nil;
    pthread_mutex_unlock(&g_src_lock);
    return r;
}

static void source_eye_crop(int eye, uint32_t *x, uint32_t *y, uint32_t *w, uint32_t *h) {
    if (*x == 0 && *y == 0 && *h > 0 && *w == 2 * *h) {
        *w /= 2;
        if (eye == 1) *x = *w;
    }
}

static int set_source_internal_locked(int eye, void *d3d11_texture, uint32_t sub,
                                uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                                int flip, uint64_t displayTime, uint32_t fovk_milli) {
    if (!nal_mode_active() || (eye != 0 && eye != 1)) return 0;
    source_eye_crop(eye, &x, &y, &w, &h);
    id tex = d3d11_texture ? lookup_d3d11_map(d3d11_texture) : nil;
    SourceBinding *b = &g_src_bind[eye];
    if (!tex) {
        /* CX26: the CX PE d3d11 texture does not match the D3DMetal map key,
           so a miss is normal. Keep the binding: clearing it makes frames
           bounce between bound and fallback (flicker in the headset). */
        static unsigned long miss_n;
        if ((++miss_n % 1000) == 1)
            ip_log("[imp] set_source eye=%d unknown D3D11 texture %p, keeping binding\n", eye, d3d11_texture);
        return 0;
    }
    if (b->tex != tex) {
        if (b->tex) [b->tex release];
        b->tex = tex;
        tex = nil;
    }
    b->d3d11 = d3d11_texture;
    b->sub = sub;
    b->x = x; b->y = y; b->w = w; b->h = h;
    /* The runtime decides the flip per path: OpenXR frames arrive flipped (flip 1), OpenComposite
       images arrive upright (flip 0, see vrmin_image_source). */
    b->flip = flip ? 1 : 0;
    b->explicit_rect = (w > 0 && h > 0) ? 1 : 0;
    b->displayTime = displayTime;
    b->fovk = (fovk_milli >= 500 && fovk_milli <= 1000) ? (float)fovk_milli / 1000.0f : 1.0f;
    if (tex) [tex release];
    return 1;
}


static int set_source_texture_locked(int eye, id tex, uint32_t sub,
                                     uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                                     int flip, uint64_t displayTime) {
    if (!nal_mode_active() || (eye != 0 && eye != 1) || !tex) {
        if (tex) [tex release];
        return 0;
    }
    SourceBinding *b = &g_src_bind[eye];
    if (b->tex != tex) {
        if (b->tex) [b->tex release];
        b->tex = tex;
        tex = nil;
    }
    b->d3d11 = NULL;
    b->sub = sub;
    b->x = x; b->y = y; b->w = w; b->h = h;
    b->flip = flip ? 1 : 0;
    b->explicit_rect = (w > 0 && h > 0) ? 1 : 0;
    b->displayTime = displayTime;
    if (tex) [tex release];
    return 1;
}

static void set_source_internal(int eye, void *d3d11_texture, uint32_t sub,
                                uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                                int flip, uint64_t displayTime, uint32_t fovk_milli) {
    pthread_mutex_lock(&g_src_lock);
    set_source_internal_locked(eye, d3d11_texture, sub, x, y, w, h, flip, displayTime, fovk_milli);
    pthread_mutex_unlock(&g_src_lock);
}


void vrmin_set_source(int eye, void *d3d11_texture, uint32_t sub,
                      uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                      int flip, uint64_t displayTime) {
    set_source_internal(eye, d3d11_texture, sub, x, y, w, h, flip, displayTime, 1000);
}

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint32_t eye;
    uint64_t ptr;
    uint32_t sub, x, y, w, h, flip;
    uint64_t displayTime;
    uint32_t poseId;
    float q[4];
} VrminSourcePacket;

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint32_t seq;
    uint32_t mask;
    uint32_t fovk_milli;        /* 1000 = full FOV, 900 = 90% (GUI "Field of view" setting) */
    VrminSourcePacket p[2];
} VrminSourceFile;

#define VKSYNC_MAGIC 0x53564B56u
typedef struct {
    uint32_t magic;
    volatile int32_t status;     /* 0 unknown, 1 active, -1 unavailable */
    volatile int32_t inflight;
    uint32_t seq;
    uint32_t token;              /* VRMIN_INSTANCE, per process */
    uint32_t pad[11];
} VrminVkSync;

static VrminVkSync *g_vk_sync = NULL;
static void (*g_vk_get_mtl)(uint64_t, id *);
static int g_vk_get_mtl_tried = 0;
static int g_vk_logged = 0;
static int g_vk_sync_stale = 0;
static dev_t g_vk_stale_dev = 0;
static ino_t g_vk_stale_ino = 0;

/* Wine's Windows process id (GetCurrentProcessId), available on the Unix side from ntdll.so. */
static uint32_t wine_process_id(void) {
    static uintptr_t (*get_pid)(void);
    if (!get_pid) {
        uint32_t count = _dyld_image_count();
        for (uint32_t i = 0; i < count && !get_pid; i++) {
            const char *name = _dyld_get_image_name(i);
            if (!name || !strstr(name, "ntdll.so")) continue;
            void *handle = dlopen(name, RTLD_NOLOAD | RTLD_LOCAL);
            if (!handle) continue;
            get_pid = (uintptr_t (*)(void))dlsym(handle, "PsGetCurrentProcessId");
        }
    }
    return get_pid ? (uint32_t)get_pid() : 0;
}

static uint32_t g_src_pose[2];   /* render pose id per eye, from the runtime */
static uint64_t g_src_pose_pair; /* both ids in one store, so a snapshot cannot mix two frames */
static uint64_t g_send_pair;     /* pose pair latched at the start of the capture iteration */
static int g_frame_pending;       /* a new game frame was committed by the runtime and not captured yet */
static SourceBinding g_snap_bind[2];              /* bindings latched with g_send_pair; capture thread only */
static int g_snap_valid;                          /* capture thread only: blit from g_snap_bind while set */
static uint32_t g_src_seq;                        /* last applied source commit seq (under g_src_lock) */
static float g_pat_q[4] = { 0, 0, 0, 1 };   /* head orientation of the last frame (test pattern) */
/* Batch apply from the runtime (same process, called at freeze time): both bindings and their pose
   ids land under one lock hold, so a capture snapshot can never mix halves of two commits. */
__attribute__((ms_abi)) void vrmin_set_sources2(void *tex0, uint32_t sub0, uint32_t x0, uint32_t y0, uint32_t w0, uint32_t h0, int flip0, uint32_t pid0, const float *q0,
                        void *tex1, uint32_t sub1, uint32_t x1, uint32_t y1, uint32_t w1, uint32_t h1, int flip1, uint32_t pid1, const float *q1,
                        uint64_t displayTime, uint32_t fovk_milli) {
    pthread_mutex_lock(&g_src_lock);
    int applied = 0;
    if (set_source_internal_locked(0, tex0, sub0, x0, y0, w0, h0, flip0, displayTime, fovk_milli)) { g_src_pose[0] = pid0; applied = 1; }
    if (q0) memcpy(g_pat_q, q0, sizeof g_pat_q);
    if (set_source_internal_locked(1, tex1, sub1, x1, y1, w1, h1, flip1, displayTime, fovk_milli)) { g_src_pose[1] = pid1; applied = 1; }
    if (q1) memcpy(g_pat_q, q1, sizeof g_pat_q);
    if (applied) {
        g_src_pose_pair = ((uint64_t)g_src_pose[0] << 32) | g_src_pose[1];
        g_src_seq++;
        __atomic_store_n(&g_frame_pending, 1, __ATOMIC_RELEASE);
        pthread_cond_broadcast(&g_pair_cond);
    }
    pthread_mutex_unlock(&g_src_lock);
}

/* Natural backpressure like the shared-memory slot wait: the runtime DLL calls this on
   the game thread before freezing the next frame. At most three frames stay in flight to
   the renderer; when all three slots are busy the game waits for the next ack instead of
   running ahead of the encoder / network. */
__attribute__((ms_abi)) void vrmin_wait_frame_slot(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 1;
    pthread_mutex_lock(&g_src_lock);
    while (__atomic_load_n(&g_enc_inflight, __ATOMIC_ACQUIRE) >= 3) {
        if (pthread_cond_timedwait(&g_pair_cond, &g_src_lock, &ts) != 0) break;
    }
    pthread_mutex_unlock(&g_src_lock);
}

static void load_vk_get_mtl(void) {
    if (g_vk_get_mtl) return;
    uint32_t count = _dyld_image_count();
    for (uint32_t i = 0; i < count && !g_vk_get_mtl; i++) {
        const char *name = _dyld_get_image_name(i);
        if (!name || !strstr(name, "MoltenVK")) continue;
        void *handle = dlopen(name, RTLD_NOLOAD | RTLD_LOCAL);
        if (!handle) continue;
        g_vk_get_mtl = (void (*)(uint64_t, id *))dlsym(handle, "vkGetMTLTextureMVK");
    }
    if (!g_vk_get_mtl && !g_vk_get_mtl_tried) {
        g_vk_get_mtl_tried = 1;
        ip_log("[imp] vk source: vkGetMTLTextureMVK not loaded yet\n");
    }
}

static id lookup_vk_texture(uint64_t image) {
    if (!image) return nil;
    load_vk_get_mtl();
    if (!g_vk_get_mtl) return nil;
    id tex = nil;
    g_vk_get_mtl(image, &tex);
    if (!tex) return nil;
    if (!g_vk_logged) {
        g_vk_logged = 1;
        ip_log("[imp] vk image %llx -> MTLTexture %p %lux%lu fmt=%lu slices=%lu\n",
               (unsigned long long)image, (void *)tex,
               (unsigned long)[tex width], (unsigned long)[tex height],
               (unsigned long)[tex pixelFormat], (unsigned long)[tex arrayLength]);
    }
    return [tex retain];
}

static void vk_sync_set_inflight(void) {
    VrminVkSync *s = g_vk_sync;
    if (!s || s->magic != VKSYNC_MAGIC || s->token != wine_process_id()) return;
    __atomic_store_n(&s->inflight, __atomic_load_n(&g_enc_inflight, __ATOMIC_RELAXED), __ATOMIC_RELEASE);
}

static void vk_sync_map_once(void) {
    if (g_vk_sync) return;
    const char *wp = getenv("WINEPREFIX");
    if (!wp) return;
    char path[1024];
    snprintf(path, sizeof path, "%s/drive_c/questvrbridge/vrmin_vk_sync.bin", wp);
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size < (off_t)sizeof(VrminVkSync)) return;
    if (g_vk_sync_stale && st.st_dev == g_vk_stale_dev && st.st_ino == g_vk_stale_ino) return;
    int fd = open(path, O_RDWR);
    if (fd < 0) return;
    if (fstat(fd, &st) != 0 || st.st_size < (off_t)sizeof(VrminVkSync) ||
        (g_vk_sync_stale && st.st_dev == g_vk_stale_dev && st.st_ino == g_vk_stale_ino)) {
        close(fd);
        return;
    }
    void *m = mmap(NULL, sizeof(VrminVkSync), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (m != MAP_FAILED) {
        g_vk_sync = (VrminVkSync *)m;
        ip_log("[imp] vk sync mapped: %s\n", path);
    }
}

static void apply_vk_source(const VrminSourceFile *f) {
    id texs[2] = { nil, nil };
    for (int e = 0; e < 2; e++) {
        const VrminSourcePacket *p = &f->p[e];
        if (!(f->mask & (1u << e))) continue;
        if (p->magic != 0x564B5256u || p->eye > 1) {
            if (g_vk_sync && g_vk_sync->magic == VKSYNC_MAGIC) g_vk_sync->status = -1;
            return;
        }
        texs[p->eye & 1] = lookup_vk_texture(p->ptr);
        if (!texs[p->eye & 1]) {
            for (int q = 0; q < 2; q++) if (texs[q]) [texs[q] release];
            if (g_vk_sync && g_vk_sync->magic == VKSYNC_MAGIC) g_vk_sync->status = -1;
            static int fail_logged = 0;
            if (!fail_logged++) ip_log("[imp] vk source: could not resolve VkImage %llx; keeping CPU path\n",
                                       (unsigned long long)p->ptr);
            return;
        }
    }
    int applied = 0;
    pthread_mutex_lock(&g_src_lock);
    for (int e = 0; e < 2; e++) {
        const VrminSourcePacket *p = &f->p[e];
        if (!(f->mask & (1u << e))) continue;
        int eye = p->eye & 1;
        id tex = texs[eye];
        texs[eye] = nil;
        if (set_source_texture_locked(eye, tex, p->sub, p->x, p->y, p->w, p->h, (int)p->flip, p->displayTime)) {
            g_src_pose[eye] = p->poseId;
            applied = 1;
        }
        memcpy(g_pat_q, p->q, sizeof g_pat_q);
    }
    if (applied) {
        g_src_pose_pair = ((uint64_t)g_src_pose[0] << 32) | g_src_pose[1];
        g_src_seq = f->seq;
        __atomic_store_n(&g_frame_pending, 1, __ATOMIC_RELEASE);
        pthread_cond_broadcast(&g_pair_cond);
        if (g_vk_sync && g_vk_sync->magic == VKSYNC_MAGIC) {
            g_vk_sync->seq = f->seq;
            g_vk_sync->status = 1;
        }
    }
    pthread_mutex_unlock(&g_src_lock);
    for (int q = 0; q < 2; q++) if (texs[q]) [texs[q] release];
}

static void source_poll_loop(void) {
    uint32_t last_seq = 0, last_vk_seq = 0;
    while (1) {
        FILE *fp = fopen(g_source_path, "rb");
        if (fp) {
            VrminSourceFile f;
            size_t n = fread(&f, sizeof(f), 1, fp);
            fclose(fp);
            if (n == 1 && f.magic == 0x564D5257u && f.seq != last_seq) {
                last_seq = f.seq;
                /* Apply both eyes and their pose ids under one lock hold, and only for bindings that
                 * were really applied: the pose pair must always describe the textures a snapshot
                 * taken under the same lock will blit. */
                int applied = 0;
                pthread_mutex_lock(&g_src_lock);
                for (int e = 0; e < 2; e++) {
                    const VrminSourcePacket *p = &f.p[e];
                    if (!(f.mask & (1u << e)) || p->magic != 0x564D5256u || p->eye > 1) continue;
                    if (set_source_internal_locked((int)p->eye, (void *)(uintptr_t)p->ptr, p->sub,
                                                   p->x, p->y, p->w, p->h, (int)p->flip, p->displayTime, f.fovk_milli)) {
                        g_src_pose[p->eye & 1] = p->poseId;
                        applied = 1;
                    }
                    memcpy(g_pat_q, p->q, sizeof g_pat_q);
                }
                if (applied) {
                    g_src_pose_pair = ((uint64_t)g_src_pose[0] << 32) | g_src_pose[1];
                    g_src_seq = f.seq;
                    __atomic_store_n(&g_frame_pending, 1, __ATOMIC_RELEASE);
                    pthread_cond_broadcast(&g_pair_cond);
                }
                pthread_mutex_unlock(&g_src_lock);
            } else if (n == 1 && f.magic == 0x564B5257u && f.seq != last_vk_seq) {
                vk_sync_map_once();
                if (g_vk_sync && g_vk_sync->magic == VKSYNC_MAGIC && g_vk_sync->token == wine_process_id()) {
                    last_vk_seq = f.seq;
                    apply_vk_source(&f);
                }
            }
        }
        usleep(1000);
    }
}

static void start_source_listener(void) {
    if (!nal_mode_active() || g_source_path[0]) return;
    const char *wp = getenv("WINEPREFIX");
    if (!wp) return;
    snprintf(g_source_path, sizeof(g_source_path), "%s/drive_c/questvrbridge/vrmin_source.bin", wp);
    {   /* a sync file left by a previous run must not be paired with an old VkImage handle */
        char sp[1024];
        struct stat st;
        snprintf(sp, sizeof sp, "%s/drive_c/questvrbridge/vrmin_vk_sync.bin", wp);
        if (stat(sp, &st) == 0) { g_vk_sync_stale = 1; g_vk_stale_dev = st.st_dev; g_vk_stale_ino = st.st_ino; }
    }
    ip_log("[imp] source file %s pid=%d\n", g_source_path, getpid());
    dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_HIGH, 0), ^{ source_poll_loop(); });
}

static uint16_t interp_port(void) {
    const char *s = getenv("VRMIN_NAL_PORT");
    long p = s ? strtol(s, NULL, 10) : 9003;
    return (p > 0 && p < 65536) ? (uint16_t)p : 9003;
}

static int read_exact_timeout(int fd, void *buf, size_t len) {
    struct timeval tv = { 1, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    char *p = (char*)buf;
    size_t off = 0;
    while (off < len) {
        ssize_t n = recv(fd, p + off, len - off, 0);
        if (n <= 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

static void ensure_bridge(void) {
    if (g_sock >= 0) return;
    g_sock = socket(AF_INET, SOCK_STREAM, 0);
    if (g_sock < 0) return;
    fcntl(g_sock, F_SETFD, FD_CLOEXEC);
    int one = 1;
    setsockopt(g_sock, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    struct timeval snd_tv = { 1, 0 };
    setsockopt(g_sock, SOL_SOCKET, SO_SNDTIMEO, &snd_tv, sizeof(snd_tv));
    struct sockaddr_in sa; memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET; sa.sin_port = htons(interp_port());
    inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);
    if (connect(g_sock, (struct sockaddr*)&sa, sizeof(sa)) != 0) { close(g_sock); g_sock = -1; }
}

static VTCompressionSessionRef g_sess = NULL;
static int g_sess_w = 0, g_sess_h = 0;
static uint64_t g_pts = 0;
static uint8_t *g_nal_buf = NULL;   // NAL copied out of the VT callback (sent from capture thread)
static size_t g_nal_len = 0;

// ---- timing ----
static uint64_t now_ms(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static uint64_t g_last_blit_ms = 0;

#define MAX_CAND 1024
#define PROBE_LIMIT 256
#define PROBE_W 64
#define PROBE_H 64
#define PROBE_MAX_BPR 512
#define PROBE_MAX_SB (PROBE_MAX_BPR * PROBE_H * 2)
typedef struct {
    id tex;
    uint32_t w, h;
    NSUInteger slices, fmt;
    uint64_t hash;
    uint32_t changes;
    uint32_t mean, variance;
} Cand;
static Cand g_cands[MAX_CAND];
static int g_ncands = 0, g_capture_idx = -1, g_capture_override = -1;
static uint64_t g_first_cand_ms = 0;
static id<MTLBuffer> g_probe_buf = nil;
static id<MTLRenderPipelineState> g_copy_pipe = nil;
static id<MTLRenderPipelineState> g_copy_pipe2 = nil;
static id<MTLRenderPipelineState> g_scale_pipe = nil;
static id<MTLRenderPipelineState> g_scale_pipe2 = nil;
static int g_render_copy = 0, g_src_sbs = 0;

static NSUInteger probe_bpr(NSUInteger fmt) { return fmt == 115 ? 512 : 256; }
static int convertible_fmt(NSUInteger fmt) { return fmt == 70 || fmt == 71 || fmt == 73 || fmt == 80 || fmt == 81 || fmt == 115; }
static uint64_t cand_score(const Cand *c) { return (uint64_t)c->changes * c->w * c->h * ((uint64_t)c->variance + 16); }
static int send_all(int fd, const void *buf, size_t len) {
    const char *p = buf;
    size_t left = len;
    while (left > 0) {
        ssize_t n = send(fd, p, left, MSG_NOSIGNAL);
        if (n < 0) { if (errno == EINTR) continue; return -1; }
        p += n; left -= n;
    }
    return 0;
}

static int g_sess_hevc = 0;

static size_t append_param_set(uint8_t *cfg, size_t cfg_len, const uint8_t *sp, size_t sp_len) {
    if (!sp || !sp_len || cfg_len + 4 + sp_len > 1024) return cfg_len;
    uint32_t be = (uint32_t)sp_len;
    uint8_t len4[4] = { (uint8_t)(be >> 24), (uint8_t)(be >> 16), (uint8_t)(be >> 8), (uint8_t)be };
    memcpy(cfg + cfg_len, len4, 4); cfg_len += 4;
    memcpy(cfg + cfg_len, sp, sp_len); cfg_len += sp_len;
    return cfg_len;
}

static void vt_output_cb(void *ref, void *src, OSStatus status, VTEncodeInfoFlags flags, CMSampleBufferRef sbuf) {
    (void)ref; (void)src; (void)flags;
    if (g_nal_buf) { free(g_nal_buf); g_nal_buf = NULL; g_nal_len = 0; }
    if (status != noErr) ip_log("[imp] VT output status %d\n", (int)status);
    if (status == noErr && sbuf) {
        CMBlockBufferRef bb = CMSampleBufferGetDataBuffer(sbuf);
        size_t len = 0, off = 0; char *ptr = NULL;
        if (bb && CMBlockBufferGetDataPointer(bb, 0, &off, &len, &ptr) == kCMBlockBufferNoErr && ptr && len > 0) {
            // Keyframe? (VT keeps SPS/PPS out-of-band in the format description;
            // ALVR needs them in the stream, so prepend them to every keyframe.)
            bool is_key = true;
            CFArrayRef arr = CMSampleBufferGetSampleAttachmentsArray(sbuf, false);
            if (arr && CFArrayGetCount(arr) > 0) {
                CFDictionaryRef att = CFArrayGetValueAtIndex(arr, 0);
                if (att && CFDictionaryContainsKey(att, kCMSampleAttachmentKey_NotSync)) is_key = false;
            }
            uint8_t cfg[1024]; size_t cfg_len = 0;
            if (is_key) {
                CMFormatDescriptionRef fmt = CMSampleBufferGetFormatDescription(sbuf);
                if (fmt) {
                    if (g_sess_hevc) {
                        for (int i = 0; i < 3; i++) {
                            const uint8_t *sp = NULL; size_t sp_len = 0, sp_count = 0;
                            if (CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(
                                    fmt, i, &sp, &sp_len, &sp_count, NULL) == noErr)
                                cfg_len = append_param_set(cfg, cfg_len, sp, sp_len);
                        }
                    } else {
                        for (int i = 0; i < 2; i++) {
                            const uint8_t *sp = NULL; size_t sp_len = 0, sp_count = 0;
                            if (CMVideoFormatDescriptionGetH264ParameterSetAtIndex(
                                    fmt, i, &sp, &sp_len, &sp_count, NULL) == noErr)
                                cfg_len = append_param_set(cfg, cfg_len, sp, sp_len);
                        }
                    }
                }
                ip_log("[imp] VT %s keyframe params=%zu\n", codec_name(g_sess_hevc), cfg_len);
            }
            g_nal_len = len + cfg_len;
            g_nal_buf = malloc(g_nal_len);
            if (g_nal_buf) {
                if (cfg_len) memcpy(g_nal_buf, cfg, cfg_len);
                memcpy(g_nal_buf + cfg_len, ptr, len);
            } else {
                g_nal_len = 0;
            }
        }
    }
    dispatch_semaphore_signal(g_enc_sem);   // wake the capture thread AFTER the copy
    g_encoding = 0;                         // cleared last so no new encode while callback pending
}

static int ensure_session(int w, int h) {
    reload_nal_config();
    int hevc = nal_codec_hevc();
    const char *vc = getenv("VR_CODEC");
    if (hevc < 0) hevc = (vc && strstr(vc, "hevc") != NULL) ? 1 : 0;
    if (g_sess && g_sess_w == w && g_sess_h == h && g_sess_hevc == hevc) return 1;
    if (g_sess) { VTCompressionSessionInvalidate(g_sess); CFRelease(g_sess); g_sess = NULL; }
    CFMutableDictionaryRef encSpec = CFDictionaryCreateMutable(NULL,0,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(encSpec, kVTVideoEncoderSpecification_EnableHardwareAcceleratedVideoEncoder, kCFBooleanTrue);
    CFDictionarySetValue(encSpec, kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder, kCFBooleanTrue);
    CMVideoCodecType codec = hevc ? kCMVideoCodecType_HEVC : kCMVideoCodecType_H264;
    int tried_h264 = 0;
    OSStatus st = VTCompressionSessionCreate(NULL, w, h, codec, encSpec, NULL, NULL, NULL, NULL, &g_sess);
    if (st != 0 && hevc) {
        ip_log("[imp] VTCreate HEVC low latency err %d; reintento sin especificación\n", (int)st);
        if (g_sess) { VTCompressionSessionInvalidate(g_sess); CFRelease(g_sess); g_sess = NULL; }
        st = VTCompressionSessionCreate(NULL, w, h, codec, NULL, NULL, NULL, NULL, NULL, &g_sess);
    }
    if (st != 0 && hevc) {
        ip_log("[imp] VTCreate HEVC err %d; reintento H264\n", (int)st);
        if (g_sess) { VTCompressionSessionInvalidate(g_sess); CFRelease(g_sess); g_sess = NULL; }
        codec = kCMVideoCodecType_H264;
        tried_h264 = 1;
        st = VTCompressionSessionCreate(NULL, w, h, codec, encSpec, NULL, NULL, NULL, NULL, &g_sess);
        if (st == 0) { hevc = 0; persist_fallback_codec_h264(); }
    }
    if (st != 0 && (!hevc || tried_h264)) {
        ip_log("[imp] VTCreate H264 hardware err %d; reintento sin exigir hardware\n", (int)st);
        if (g_sess) { VTCompressionSessionInvalidate(g_sess); CFRelease(g_sess); g_sess = NULL; }
        CFDictionaryRemoveValue(encSpec, kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder);
        CFDictionaryRemoveValue(encSpec, kVTVideoEncoderSpecification_EnableHardwareAcceleratedVideoEncoder);
        codec = kCMVideoCodecType_H264;
        st = VTCompressionSessionCreate(NULL, w, h, codec, encSpec, NULL, NULL, NULL, NULL, &g_sess);
        if (st == 0) { hevc = 0; persist_fallback_codec_h264(); }
    }
    CFRelease(encSpec);
    if (st != 0) { ip_log("[imp] VTCreate %s err %d\n", codec_name(hevc), (int)st); return 0; }
    g_sess_w = w; g_sess_h = h; g_sess_hevc = hevc;
    CFTypeRef hwv = NULL;
    OSStatus hws = VTSessionCopyProperty(g_sess, kVTCompressionPropertyKey_UsingHardwareAcceleratedVideoEncoder, NULL, &hwv);
    ip_log("[imp] VT %s session %dx%d %s\n", codec_name(hevc), w, h,
           hws == noErr && hwv == kCFBooleanTrue ? "hardware" : "CPU");
    if (hwv) CFRelease(hwv);
    VTSessionSetProperty(g_sess, kVTCompressionPropertyKey_RealTime, kCFBooleanTrue);
    VTSessionSetProperty(g_sess, kVTCompressionPropertyKey_PrioritizeEncodingSpeedOverQuality, kCFBooleanTrue);
    VTSessionSetProperty(g_sess, kVTCompressionPropertyKey_MaximizePowerEfficiency, kCFBooleanFalse);
    VTSessionSetProperty(g_sess, kVTCompressionPropertyKey_ProfileLevel,
        hevc ? (CFStringRef)kVTProfileLevel_HEVC_Main_AutoLevel : (CFStringRef)kVTProfileLevel_H264_Baseline_AutoLevel);
    VTSessionSetProperty(g_sess, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse);
    int fps = g_nal.valid ? g_nal.fps : 72;
    CFNumberRef fps_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &fps);
    VTSessionSetProperty(g_sess, kVTCompressionPropertyKey_ExpectedFrameRate, fps_num);
    CFRelease(fps_num);
    int kf = fps * 2;
    CFNumberRef kfnum = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &kf);
    VTSessionSetProperty(g_sess, kVTCompressionPropertyKey_MaxKeyFrameInterval, kfnum);
    CFRelease(kfnum);
    long mbps = nal_mbps();
    if (!mbps) {
        mbps = 70;
        const char *mb = getenv("VR_MBPS");
        if (mb) { long v = strtol(mb, NULL, 10); if (v >= 5 && v <= 400) mbps = v; }
    }
    int64_t bps = mbps * 1000000LL;
    CFNumberRef br = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &bps);
    VTSessionSetProperty(g_sess, kVTCompressionPropertyKey_AverageBitRate, br);
    CFRelease(br);
    int64_t bytes_per_sec = bps / 8, window_sec = 1;
    CFNumberRef bps_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &bytes_per_sec);
    CFNumberRef win_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &window_sec);
    const void *vals[] = { bps_num, win_num };
    CFArrayRef limits = CFArrayCreate(kCFAllocatorDefault, vals, 2, &kCFTypeArrayCallBacks);
    VTSessionSetProperty(g_sess, kVTCompressionPropertyKey_DataRateLimits, limits);
    CFRelease(limits); CFRelease(bps_num); CFRelease(win_num);
    ip_log("[imp] VT %s session %dx%d %ld Mbps ready\n", codec_name(hevc), w, h, mbps);
    return 1;
}


/* Send one composited SBS surface to the renderer (mach service "vrmin.frame.sink"), which encodes it
   with its built-in async encoder. Waits for the renderer's ack (sent only after that frame's encode
   callback), so the surface is safe to reuse afterwards. Returns 1 on ack. */
static mach_port_t g_sink_port = MACH_PORT_NULL;
static pthread_mutex_t g_sink_lock = PTHREAD_MUTEX_INITIALIZER;
typedef struct {
    mach_msg_header_t header;
    mach_msg_body_t body;
    mach_msg_port_descriptor_t desc[1];
    uint32_t poseId;
    uint32_t seq;
    uint32_t blitMsX100;
} sink_msg_t;
static int send_surface_to_renderer(IOSurfaceRef io, uint64_t posePair, uint32_t seq, uint32_t blitMsX100)
{
    if (!io) return 0;
    mach_port_t sink = MACH_PORT_NULL;
    pthread_mutex_lock(&g_sink_lock);
    if (g_sink_port == MACH_PORT_NULL) {
        kern_return_t kr = BOOTSTRAP_NOT_PRIVILEGED;
        for (int i = 0; i < 100 && kr != KERN_SUCCESS; i++) {
            kr = bootstrap_look_up(bootstrap_port, "vrmin.frame.sink", &g_sink_port);
            if (kr != KERN_SUCCESS) usleep(10000);
        }
        if (kr != KERN_SUCCESS) g_sink_port = MACH_PORT_NULL;
    }
    sink = g_sink_port;
    pthread_mutex_unlock(&g_sink_lock);
    if (sink == MACH_PORT_NULL) { ip_log("[imp] frame sink lookup err\n"); return 0; }
    mach_port_t sport = IOSurfaceCreateMachPort(io);
    if (sport == MACH_PORT_NULL) return 0;
    mach_port_t reply = MACH_PORT_NULL;
    if (mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &reply) != KERN_SUCCESS) {
        mach_port_deallocate(mach_task_self(), sport);
        return 0;
    }
    sink_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.header.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE) | MACH_MSGH_BITS_COMPLEX;
    msg.header.msgh_size = sizeof(msg);
    msg.header.msgh_remote_port = sink;
    msg.header.msgh_local_port = reply;
    msg.header.msgh_id = 0x56524D33;
    msg.body.msgh_descriptor_count = 1;
    msg.desc[0].name = sport;
    msg.desc[0].disposition = MACH_MSG_TYPE_MOVE_SEND;
    msg.desc[0].type = MACH_MSG_PORT_DESCRIPTOR;
    msg.poseId = (uint32_t)(posePair >> 32) ? (uint32_t)(posePair >> 32) : (uint32_t)posePair;
    msg.seq = seq;
    msg.blitMsX100 = blitMsX100;
    kern_return_t kr = mach_msg(&msg.header, MACH_SEND_MSG, sizeof(msg), 0, MACH_PORT_NULL, MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
    if (kr != KERN_SUCCESS) {
        ip_log("[imp] frame sink send err %d\n", kr);
        mach_port_deallocate(mach_task_self(), sport);
        mach_port_mod_refs(mach_task_self(), reply, MACH_PORT_RIGHT_RECEIVE, -1);
        pthread_mutex_lock(&g_sink_lock);
        if (g_sink_port == sink) g_sink_port = MACH_PORT_NULL;
        pthread_mutex_unlock(&g_sink_lock);
        return 0;
    }
    struct { mach_msg_header_t h; char trailer[1024]; } ack;
    /* The reply port may first deliver a kernel notification (rights change) queued ahead of the
       renderer's ack; consume messages until our ack id arrives or the 5 s budget runs out. */
    int acked = 0;
    for (int w = 0; w < 50 && !acked; w++) {
        memset(&ack, 0, sizeof(ack));
        ack.h.msgh_local_port = reply;
        ack.h.msgh_size = sizeof(ack);
        kr = mach_msg(&ack.h, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(ack), reply, 100, MACH_PORT_NULL);
        if (kr == KERN_SUCCESS && ack.h.msgh_id == 0x56524D32) acked = 1;
        else if (kr != KERN_SUCCESS && kr != MACH_RCV_TIMED_OUT) break;
    }
    mach_port_mod_refs(mach_task_self(), reply, MACH_PORT_RIGHT_RECEIVE, -1);
    if (!acked) {
        ip_log("[imp] frame sink ack err %d bits=%x size=%u remote=%u local=%u voucher=%u id=%x\n", kr, ack.h.msgh_bits, ack.h.msgh_size, ack.h.msgh_remote_port, ack.h.msgh_local_port, ack.h.msgh_voucher_port, ack.h.msgh_id);
        pthread_mutex_lock(&g_sink_lock);
        if (g_sink_port == sink) g_sink_port = MACH_PORT_NULL;
        pthread_mutex_unlock(&g_sink_lock);
        return 0;
    }
    return 1;
}

static int vt_fallback_and_send(CVPixelBufferRef pb, IOSurfaceRef io, uint64_t seq, uint64_t posePair, uint64_t blitMs) {
    uint64_t t_enc_start = now_ms();
    if (g_encoding) {                         // one EncodeFrame in flight at a time
        if (now_ms() - g_encode_start_ms < 2000) return 0;
        ip_log("[imp] encode STUCK, resetting session\n");
        if (g_sess) { VTCompressionSessionInvalidate(g_sess); CFRelease(g_sess); g_sess = NULL; g_sess_w = 0; g_sess_h = 0; }
        if (g_nal_buf) { free(g_nal_buf); g_nal_buf = NULL; g_nal_len = 0; }
        while (dispatch_semaphore_wait(g_enc_sem, DISPATCH_TIME_NOW) == 0) {}
        g_encoding = 0;
    }
    reload_nal_config();
    int ne = nal_eye();
    if (ne && ne != g_eye_w) setup_capture((uint32_t)ne, (uint32_t)ne);
    if (!ensure_session(g_sbs_w, g_sbs_h)) return 0;
    g_encoding = 1;
    g_encode_start_ms = now_ms();
    uint64_t frame_no = g_pts++;
    CMTime pts = CMTimeMake(frame_no, 1000);
    VTEncodeInfoFlags f = 0;
    CFDictionaryRef props = NULL;
    if (frame_no % 30 == 0) {
        const void *keys[] = { kVTEncodeFrameOptionKey_ForceKeyFrame };
        const void *vals[] = { kCFBooleanTrue };
        props = CFDictionaryCreate(NULL, keys, vals, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    }
    OSStatus st = VTCompressionSessionEncodeFrameWithOutputHandler(g_sess, pb,
        pts, kCMTimeInvalid, props, &f, ^(OSStatus status, VTEncodeInfoFlags flags, CMSampleBufferRef sbuf) {
            vt_output_cb(NULL, NULL, status, flags, sbuf);
        });
    if (props) CFRelease(props);
    if (st != 0) { ip_log("[imp] encode err %d\n", (int)st); g_encoding = 0; return 0; }
    VTCompressionSessionCompleteFrames(g_sess, pts);
    if (dispatch_semaphore_wait(g_enc_sem, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) != 0) {
        ip_log("[imp] encode TIMEOUT frame %llu, resetting session\n", (unsigned long long)g_pts);
        if (g_sess) { VTCompressionSessionInvalidate(g_sess); CFRelease(g_sess); g_sess = NULL; g_sess_w = 0; g_sess_h = 0; }
        if (g_nal_buf) { free(g_nal_buf); g_nal_buf = NULL; g_nal_len = 0; }
        while (dispatch_semaphore_wait(g_enc_sem, DISPATCH_TIME_NOW) == 0) {}
        g_encoding = 0;
        return 0;
    }
do_send:
    if (g_nal_buf && g_nal_len > 0) {
        ensure_bridge();
        if (g_sock >= 0) {
            uint8_t hdr[32]; memset(hdr, 0, sizeof(hdr));
            hdr[0]=0x4E; hdr[1]=0x56; hdr[2]=0x41; hdr[3]=0x57;
            hdr[8]=(g_sbs_w>>0)&0xFF; hdr[9]=(g_sbs_w>>8)&0xFF;
            hdr[12]=(g_sbs_h>>0)&0xFF; hdr[13]=(g_sbs_h>>8)&0xFF;
            hdr[16]=91; hdr[17]=0; hdr[18]=0; hdr[19]=0;
            hdr[20]=(g_nal_len>>0)&0xFF; hdr[21]=(g_nal_len>>8)&0xFF;
            hdr[22]=(g_nal_len>>16)&0xFF; hdr[23]=(g_nal_len>>24)&0xFF;
            { uint32_t pz = (uint32_t)(posePair >> 32); if (!pz) pz = (uint32_t)posePair;
              hdr[4] = (pz >> 24) & 0xFF; hdr[5] = (pz >> 16) & 0xFF; hdr[6] = (pz >> 8) & 0xFF; hdr[7] = pz & 0xFF; }
            /* VRMIN2: timings for the Mac HUD, in 1/100 ms, little endian: blit (24..27), encode (28..31) */
            uint32_t blit_x100 = (uint32_t)(blitMs * 100), enc_x100 = (uint32_t)((now_ms() - t_enc_start) * 100);
            for (int b = 0; b < 4; b++) { hdr[24 + b] = (blit_x100 >> (8 * b)) & 0xFF; hdr[28 + b] = (enc_x100 >> (8 * b)) & 0xFF; }
            int send_ok = (send_all(g_sock, hdr, 32) == 0 && send_all(g_sock, g_nal_buf, g_nal_len) == 0);
            if (!send_ok) {
                ip_log("[imp] vt send FAILED\n");
                close(g_sock); g_sock = -1;
            }
        }
        free(g_nal_buf); g_nal_buf = NULL; g_nal_len = 0;
    }
    return 1;
}

static int encode_and_send_for(CVPixelBufferRef pb, IOSurfaceRef io, uint64_t seq, uint64_t posePair, uint64_t blitMs) {
    if (send_surface_to_renderer(io, posePair, (uint32_t)seq, (uint32_t)(blitMs * 100))) return 1;
    static unsigned sink_fail_log = 0;
    if (++sink_fail_log < 4 || (sink_fail_log % 500) == 0)
        ip_log("[imp] frame sink send failed (%u), falling back to VT\n", sink_fail_log);
    static pthread_mutex_t vt_lock = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&vt_lock);
    int r = vt_fallback_and_send(pb, io, seq, posePair, blitMs);
    pthread_mutex_unlock(&vt_lock);
    return r;
}

static uint32_t g_rt_w = 0, g_rt_h = 0;
static uint32_t g_cfg_w = 0, g_cfg_h = 0;   // per-eye target from bridge config (:19997)

// Ask the ALVR bridge for the per-eye target resolution. The bridge serves
// [u32 w][u32 h][f32 ipd][f32 fov_l/r/u/d] on :19997, populated from
// session.json (transcoding_view_resolution). Fall back to the defaults
// below if the bridge is unreachable.
static void query_config_from_vrmin(void) {
    if (g_cfg_w && g_cfg_h) return;
    ensure_bridge();
    if (g_sock < 0) return;
    uint8_t buf[8];
    if (read_exact_timeout(g_sock, buf, sizeof(buf)) != 0) return;
    uint32_t w = (uint32_t)buf[0] << 24 | (uint32_t)buf[1] << 16 | (uint32_t)buf[2] << 8 | (uint32_t)buf[3];
    uint32_t h = (uint32_t)buf[4] << 24 | (uint32_t)buf[5] << 16 | (uint32_t)buf[6] << 8 | (uint32_t)buf[7];
    if (w >= 256 && w <= 8192 && h >= 256 && h <= 8192) {
        g_cfg_w = w; g_cfg_h = h;
        ip_log("[imp] config from VRmin :%u: per-eye %ux%u\n", interp_port(), w, h);
    }
}

static void query_config_from_bridge(void) {
    int ne = nal_eye();
    if (ne > 0) {
        g_cfg_w = (uint32_t)ne; g_cfg_h = (uint32_t)ne;
        ip_log("[imp] config from nal runtime: per-eye %ux%u\n", g_cfg_w, g_cfg_h);
        return;
    }
    query_config_from_vrmin();
    if (g_cfg_w && g_cfg_h) return;
    const char *ew = getenv("VRMIN_EYE_W"), *eh = getenv("VRMIN_EYE_H");
    if (ew && eh) {
        long w = strtol(ew, NULL, 10), h = strtol(eh, NULL, 10);
        if (w >= 256 && w <= 8192 && h >= 256 && h <= 8192) {
            g_cfg_w = (uint32_t)w; g_cfg_h = (uint32_t)h;
            ip_log("[imp] config from env: per-eye %ux%u\n", g_cfg_w, g_cfg_h);
            return;
        }
    }
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return;
    struct timeval tv = { 1, 0 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    struct sockaddr_in sa; memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET; sa.sin_port = htons(19997);
    inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);
    if (connect(s, (struct sockaddr*)&sa, sizeof(sa)) != 0) { close(s); return; }
    uint8_t buf[28];
    int off = 0;
    while (off < (int)sizeof(buf)) {
        ssize_t r = recv(s, buf + off, sizeof(buf) - off, 0);
        if (r <= 0) break;
        off += (int)r;
    }
    if (off >= 8) {
        uint32_t w, h;
        memcpy(&w, buf, 4); memcpy(&h, buf + 4, 4);
        if (w >= 640 && w <= 8192 && h >= 640 && h <= 8192) {
            g_cfg_w = w; g_cfg_h = h;
            ip_log("[imp] config from bridge :19997: per-eye %ux%u\n", w, h);
        }
    }
    close(s);
}

static void setup_capture(uint32_t w, uint32_t h) {
    reload_nal_config();
    mfx_release_all();
    g_dev = MTLCreateSystemDefaultDevice();
    g_q = [g_dev newCommandQueue];
    CVReturn cache_err = CVMetalTextureCacheCreate(NULL, NULL, g_dev, NULL, &g_tex_cache);
    ip_log("[imp] setup_capture cache err=%d\n", cache_err);
    g_enc_sem = dispatch_semaphore_create(0);
    if (!g_enc_queue) g_enc_queue = dispatch_queue_create("vrmin.enc", DISPATCH_QUEUE_CONCURRENT);
    g_probe_buf = [g_dev newBufferWithLength:PROBE_MAX_SB options:MTLResourceStorageModeShared];
    {
        NSError *err = nil;
        NSString *src = @"#include <metal_stdlib>\n"
            "using namespace metal;\n"
            "struct V { float4 pos [[position]]; float2 uv; };\n"
            "vertex V v(uint vid [[vertex_id]]) {\n"
            "  float2 p = float2(float((vid << 1) & 2), float(vid & 2));\n"
            "  V o; o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0); o.uv = float2(p.x, 1.0 - p.y); return o;\n"
            "}\n"
            "fragment float4 f(V in [[stage_in]], texture2d_array<float, access::sample> tex [[texture(0)]], constant uint &slice [[buffer(0)]]) {\n"
            "  constexpr sampler s(filter::linear, address::clamp_to_edge);\n"
            "  return tex.sample(s, in.uv, slice);\n"
            "}\n"
            "fragment float4 f2(V in [[stage_in]], texture2d<float, access::sample> tex [[texture(0)]]) {\n"
            "  constexpr sampler s(filter::linear, address::clamp_to_edge);\n"
            "  return tex.sample(s, in.uv);\n"
            "}\n"
            "struct SP { float4 rect; uint flip; };\n"
             "vertex V sv(uint vid [[vertex_id]], constant SP &u [[buffer(0)]]) {\n"
             "  float2 p = float2(float((vid << 1) & 2), float(vid & 2));\n"
             "  float2 q = p;\n"
             "  V o; o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0);\n"
             "  o.uv = u.rect.xy + q * u.rect.zw;\n"
             "  if (u.flip == 0u) o.uv.y = u.rect.y + (1.0 - q.y) * u.rect.w;\n"
             "  return o;\n"
             "}\n"
            "fragment float4 sf(V in [[stage_in]], texture2d_array<float, access::sample> tex [[texture(0)]], constant uint &slice [[buffer(0)]]) {\n"
            "  constexpr sampler s(filter::linear, address::clamp_to_edge);\n"
            "  return tex.sample(s, in.uv, slice);\n"
            "}\n"
            "fragment float4 sf2(V in [[stage_in]], texture2d<float, access::sample> tex [[texture(0)]]) {\n"
            "  constexpr sampler s(filter::linear, address::clamp_to_edge);\n"
            "  return tex.sample(s, in.uv);\n"
            "}\n"
            "fragment float4 sfu(V in [[stage_in]], texture2d<uint, access::read> tex [[texture(0)]]) {\n"
            "  uint2 sz = uint2(tex.get_width(), tex.get_height());\n"
            "  uint2 c = uint2(clamp(in.uv, float2(0.0), float2(1.0)) * float2(sz));\n"
            "  c = min(c, sz - uint2(1u, 1u));\n"
            "  return float4(tex.read(c)) / 255.0;\n"
            "}\n";
        id<MTLLibrary> lib = [g_dev newLibraryWithSource:src options:nil error:&err];
        if (lib) {
            MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new];
            pd.vertexFunction = [lib newFunctionWithName:@"v"];
            pd.fragmentFunction = [lib newFunctionWithName:@"f"];
            pd.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
            g_copy_pipe = [g_dev newRenderPipelineStateWithDescriptor:pd error:&err];
            if (!g_copy_pipe) ip_log("[imp] copy pipeline array error: %s\n", [[err localizedDescription] UTF8String]);
            pd.fragmentFunction = [lib newFunctionWithName:@"f2"];
            g_copy_pipe2 = [g_dev newRenderPipelineStateWithDescriptor:pd error:&err];
            if (!g_copy_pipe2) ip_log("[imp] copy pipeline 2d error: %s\n", [[err localizedDescription] UTF8String]);
            if (nal_mode_active()) {
                pd.vertexFunction = [lib newFunctionWithName:@"sv"];
                pd.fragmentFunction = [lib newFunctionWithName:@"sf"];
                g_scale_pipe = [g_dev newRenderPipelineStateWithDescriptor:pd error:&err];
                if (!g_scale_pipe) ip_log("[imp] scale pipeline array error: %s\n", [[err localizedDescription] UTF8String]);
                pd.fragmentFunction = [lib newFunctionWithName:@"sf2"];
                g_scale_pipe2 = [g_dev newRenderPipelineStateWithDescriptor:pd error:&err];
                if (!g_scale_pipe2) ip_log("[imp] scale pipeline 2d error: %s\n", [[err localizedDescription] UTF8String]);
            }
        } else {
            ip_log("[imp] shader error: %s\n", [[err localizedDescription] UTF8String]);
        }
    }
    g_rt_w = w; g_rt_h = h;
    int eye = nal_eye();
    if (eye) { g_eye_w = eye; g_eye_h = eye; }
    else { g_eye_w = (int)w; g_eye_h = (int)h; }
    g_sbs_w = g_eye_w * 2; g_sbs_h = g_eye_h;
    NSDictionary *opts = @{
        (id)kCVPixelBufferWidthKey:@(g_sbs_w), (id)kCVPixelBufferHeightKey:@(g_sbs_h),
        (id)kCVPixelBufferPixelFormatTypeKey:@(kCVPixelFormatType_32BGRA),
        (id)kCVPixelBufferMetalCompatibilityKey:@YES,
        (id)kCVPixelBufferIOSurfacePropertiesKey:@{} };
    for (int si = 0; si < 3; si++) {
        CVPixelBufferRef pb = NULL;
        if (CVPixelBufferCreate(NULL, g_sbs_w, g_sbs_h, kCVPixelFormatType_32BGRA, (__bridge CFDictionaryRef)opts, &pb) == 0 && pb) {
            CFRetain(pb);
            CVPixelBufferRelease(pb);
            IOSurfaceRef io = CVPixelBufferGetIOSurface(pb);
            if (io) CFRetain(io);
            if (si == 0) { g_sbs_pb = pb; g_sbs_io = io; }
            else if (si == 1) { g_sbs_pb2 = pb; g_sbs_io2 = io; }
            else { g_sbs_pb3 = pb; g_sbs_io3 = io; }
            if (si == 0)
                ip_log("[imp] setup_capture SBS io=%p %ux%u bpr=%zu pf=%x id=%u\n",
                       io, IOSurfaceGetWidth(io), IOSurfaceGetHeight(io),
                       IOSurfaceGetBytesPerRow(io), IOSurfaceGetPixelFormat(io),
                       IOSurfaceGetID(io));
        } else {
            ip_log("[imp] setup_capture FAILED CVPixelBufferCreate\n");
        }
    }
    g_captured = 1;
    mfx_available();
    ip_log("[imp] CAPTURED RT %ux%u -> SBS %ux%u\n", w, h, g_sbs_w, g_sbs_h);
}

static uint64_t hash_bytes(const uint8_t *p, size_t n) {
    uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; }
    return h;
}

static int add_candidate(id tex, uint32_t w, uint32_t h, NSUInteger slices, NSUInteger fmt) {
    for (int i = 0; i < g_ncands; i++) if (g_cands[i].tex == tex) return i;
    if (g_ncands >= MAX_CAND) return -1;
    Cand *c = &g_cands[g_ncands];
    c->tex = [tex retain]; c->w = w; c->h = h; c->slices = slices; c->fmt = fmt; c->hash = 0; c->changes = 0; c->mean = 0; c->variance = 0;
    if (!g_first_cand_ms) g_first_cand_ms = now_ms();
    ip_log("[imp] CAND %d %p %ux%u slices=%lu fmt=%lu\n", g_ncands, (void *)tex, w, h,
           (unsigned long)slices, (unsigned long)fmt);
    return g_ncands++;
}

static uint64_t probe_candidate(Cand *c) {
    if (!g_probe_buf) {
        g_probe_buf = [g_dev newBufferWithLength:PROBE_MAX_SB options:MTLResourceStorageModeShared];
        if (!g_probe_buf) return 0;
    }
    NSUInteger bpr = probe_bpr(c->fmt), sb = bpr * PROBE_H;
    @autoreleasepool {
        id<MTLCommandBuffer> cb = [g_q commandBuffer];
        id<MTLBlitCommandEncoder> be = [cb blitCommandEncoder];
        for (int e = 0; e < 2; e++) {
            NSUInteger slice = c->slices > 1 ? (NSUInteger)e : 0;
            [be copyFromTexture:(id<MTLTexture>)c->tex sourceSlice:slice sourceLevel:0
                   sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(PROBE_W, PROBE_H, 1)
                     toBuffer:g_probe_buf destinationOffset:(NSUInteger)e * sb
                   destinationBytesPerRow:bpr destinationBytesPerImage:sb];
        }
        [be endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
        if (cb.status != MTLCommandBufferStatusCompleted) return 0;
        const uint8_t *p = (const uint8_t *)[g_probe_buf contents];
        uint64_t hash = hash_bytes(p, sb * 2);
        NSUInteger step = (c->fmt == 115 || c->fmt == 113) ? 8 : (c->fmt == 1 ? 1 : 4);
        uint64_t sum = 0, sum2 = 0; uint32_t n = 0;
        for (int e = 0; e < 2; e++) {
            for (int y = 0; y < PROBE_H; y += 4) {
                for (int x = 0; x < PROBE_W; x += 4) {
                    const uint8_t *q = p + (NSUInteger)e * sb + (NSUInteger)y * bpr + (NSUInteger)x * step;
                    uint32_t lum = (step >= 3) ? ((uint32_t)q[0] + q[1] + q[2]) / 3 : q[0];
                    sum += lum; sum2 += (uint64_t)lum * lum; n++;
                }
            }
        }
        if (n) {
            uint32_t mean = (uint32_t)(sum / n);
            uint64_t var = (sum2 / n) - (uint64_t)mean * mean;
            c->mean = mean; c->variance = (uint32_t)(var > 0xFFFFFFFFULL ? 0xFFFFFFFFULL : var);
        }
        return hash;
    }
}


static uint64_t g_last_cand_ms = 0, g_last_cand_log_ms = 0;
static void choose_candidate(void) {
    if (g_ncands < 2) return;
    if (nal_mode_active() && g_captured) return;
    int forced = -1;
    if (g_capture_override >= 0 && g_capture_override < g_ncands) {
        Cand *c = &g_cands[g_capture_override];
        forced = g_capture_override;
        uint32_t ew = 0, eh = 0;
        const char *sew = getenv("VRMIN_EYE_W"), *seh = getenv("VRMIN_EYE_H");
        if (sew && seh) { ew = (uint32_t)strtoul(sew, NULL, 10); eh = (uint32_t)strtoul(seh, NULL, 10); }
        if (nal_mode_active()) {
            int ne = nal_eye();
            if (ne) { ew = (uint32_t)ne; eh = (uint32_t)ne; }
        }
        if (!g_q) setup_capture(ew > 0 ? ew : c->w, eh > 0 ? eh : c->h);
        if (!g_q) return;
        if (g_capture_idx != forced || !g_rt_tex) {
            ip_log("[imp] FORCE CAND %d %p %ux%u slices=%lu fmt=%lu\n", forced,
                   (void *)c->tex, c->w, c->h, (unsigned long)c->slices, (unsigned long)c->fmt);
            g_src_sbs = ew > 0 && eh > 0 && c->w == ew * 2 && c->h == eh;
            ip_log("[imp] FORCE layout %s eye=%ux%u src=%ux%u\n", g_src_sbs ? "SBS" : "EYE", ew, eh, c->w, c->h);
            g_rt_tex = c->tex;
            g_capture_idx = forced;
            g_render_copy = 0;
            if (!g_captured) {
                if (ew > 0 && eh > 0) setup_capture(ew, eh);
                else setup_capture(c->w, c->h);
            }
            g_rt_w = c->w; g_rt_h = c->h;
        }
        if (nal_mode_active()) {
            for (int e = 0; e < 2; e++) {
                if (g_src_sbs) {
                    uint32_t half = c->w / 2;
                    g_src_x[e] = e ? half : 0;
                    g_src_y[e] = 0;
                    g_src_w[e] = half;
                    g_src_h[e] = c->h;
                } else {
                    g_src_x[e] = 0;
                    g_src_y[e] = 0;
                    g_src_w[e] = c->w;
                    g_src_h[e] = c->h;
                }
                g_src_sub[e] = 0;
                g_src_explicit[e] = 0;
            }
        }
    }
    uint64_t now = now_ms();
    if (now - g_last_cand_ms < 100) return;
    g_last_cand_ms = now;
    int best = -1;
    int probe_limit = PROBE_LIMIT;
    for (int i = 0; i < g_ncands; i++) {
        if (i >= probe_limit && i != g_capture_override) continue;
        uint64_t h = probe_candidate(&g_cands[i]);
        if (h && g_cands[i].hash && h != g_cands[i].hash) g_cands[i].changes++;
        if (h) g_cands[i].hash = h;
        if (convertible_fmt(g_cands[i].fmt) && (best < 0 || cand_score(&g_cands[i]) > cand_score(&g_cands[best]))) best = i;
    }
    if (forced < 0 && best >= 0 && g_capture_idx >= 0 && best != g_capture_idx && cand_score(&g_cands[best]) > cand_score(&g_cands[g_capture_idx])) {
        ip_log("[imp] SWITCH CAND %d -> %d %p %ux%u slices=%lu fmt=%lu changes=%u/%u\n", g_capture_idx, best,
               (void *)g_cands[best].tex, g_cands[best].w, g_cands[best].h,
               (unsigned long)g_cands[best].slices, (unsigned long)g_cands[best].fmt,
               g_cands[best].changes, g_cands[g_capture_idx].changes);
        g_rt_tex = g_cands[best].tex;
        g_capture_idx = best;
        g_render_copy = 0;
    }
    if (now - g_last_cand_log_ms >= 10000) {
        g_last_cand_log_ms = now;
        ip_log("[imp] CAND changes idx=%d", g_capture_idx);
        for (int i = 0; i < g_ncands; i++) if (i < probe_limit || i == g_capture_override)
            ip_log(" %d:%u/%u/%u", i, g_cands[i].changes, g_cands[i].mean, g_cands[i].variance);
        ip_log("\n");
    }
}

static void copy_eye_render(id<MTLTexture> src, id<MTLTexture> dst, int eye) {
    id<MTLRenderPipelineState> pipe = ([src arrayLength] > 1) ? g_copy_pipe : g_copy_pipe2;
    if (!pipe) { ip_log("[imp] render copy sin pipeline array=%lu\n", (unsigned long)[src arrayLength]); return; }
    @autoreleasepool {
        MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor new];
        rp.colorAttachments[0].texture = dst;
        rp.colorAttachments[0].loadAction = MTLLoadActionLoad;
        rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLCommandBuffer> cb = [g_q commandBuffer];
        id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
        [enc setRenderPipelineState:pipe];
        MTLViewport vp = { (double)(eye * g_eye_w), 0.0, (double)g_eye_w, (double)g_eye_h, 0.0, 1.0 };
        [enc setViewport:vp];
        uint32_t slice = (uint32_t)eye;
        [enc setFragmentBytes:&slice length:sizeof(slice) atIndex:0];
        [enc setFragmentTexture:src atIndex:0];
        [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        [enc endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
        if (cb.status != MTLCommandBufferStatusCompleted) ip_log("[imp] render eye=%d GPU status=%ld\n", eye, (long)cb.status);
    }
}

typedef struct __attribute__((aligned(16))) { float x, y, z, w; uint32_t flip; } ScaleParams;

/* The game's eye textures are often sRGB (DXGI 29 / MTLPixelFormatRGBA8Unorm_sRGB).
   Sampling such a texture in a shader decodes sRGB to linear, which would darken
   the encoded video by ~2x when written to a plain BGRA8Unorm target. The original
   renderer avoids this with a non-sRGB format view; do the same here. */
static id<MTLTexture> plain_view(id<MTLTexture> src) {
    MTLPixelFormat f = [src pixelFormat];
    MTLPixelFormat v;
    if (f == MTLPixelFormatRGBA8Unorm_sRGB) v = MTLPixelFormatRGBA8Unorm;
    else if (f == MTLPixelFormatBGRA8Unorm_sRGB) v = MTLPixelFormatBGRA8Unorm;
    else if (f == MTLPixelFormatRGBA8Uint) v = MTLPixelFormatRGBA8Unorm;   /* OpenComposite direct-eye texture */
    else return nil;
    static id<MTLTexture> cached_src = nil, cached_view = nil;
    if (cached_src != src) {
        [cached_view release]; [cached_src release];
        cached_src = [src retain];
        cached_view = [src newTextureViewWithPixelFormat:v];
        ip_log("[imp] plain view fmt=%lu -> %lu %s\n", (unsigned long)f, (unsigned long)v,
               cached_view ? "ok" : "FAILED");
    }
    return cached_view;
}

/* Target rectangle for an eye inside its full cell: full cell when fovk == 1, centered crop when < 1
   (same placement as Foveator.eyeRects in the DXMT renderer). */
static void target_rect(const SourceBinding *b, uint32_t *tx, uint32_t *ty, uint32_t *tw, uint32_t *th) {
    float k = b ? b->fovk : 1.0f;
    if (!(k >= 0.5f && k <= 1.0f)) k = 1.0f;
    uint32_t w = (uint32_t)((float)g_eye_w * k + 0.5f);
    uint32_t h = (uint32_t)((float)g_eye_h * k + 0.5f);
    if (w < 16) w = 16;
    if (h < 16) h = 16;
    if (w > (uint32_t)g_eye_w) w = (uint32_t)g_eye_w;
    if (h > (uint32_t)g_eye_h) h = (uint32_t)g_eye_h;
    *tw = w; *th = h;
    *tx = ((uint32_t)g_eye_w - w) / 2;
    *ty = ((uint32_t)g_eye_h - h) / 2;
}

static void render_scale_eye_cb(id<MTLTexture> src, id<MTLTexture> dst, int eye, const SourceBinding *b, id<MTLCommandBuffer> ext) {
    id<MTLRenderPipelineState> pipe = ([src arrayLength] > 1) ? g_scale_pipe : g_scale_pipe2;
    if (!pipe) { ip_log("[imp] scale copy no pipeline array=%lu\n", (unsigned long)[src arrayLength]); return; }
    uint32_t iw = (uint32_t)[src width], ih = (uint32_t)[src height];
    uint32_t sx = b ? b->x : g_src_x[eye];
    uint32_t sy = b ? b->y : g_src_y[eye];
    uint32_t sw = b ? b->w : g_src_w[eye];
    uint32_t sh = b ? b->h : g_src_h[eye];
    if (!iw || !ih || !sw || !sh || sx >= iw || sy >= ih) {
        ip_log("[imp] scale eye=%d bad rect %u,%u,%ux%u src=%ux%u\n", eye, sx, sy, sw, sh, iw, ih);
        return;
    }
    if (sx + sw > iw) sw = iw - sx;
    if (sy + sh > ih) sh = ih - sy;
    uint32_t tx, ty, ow, oh;
    target_rect(b, &tx, &ty, &ow, &oh);
    ScaleParams p;
    memset(&p, 0, sizeof(p));
    p.x = (float)sx / (float)iw; p.y = (float)sy / (float)ih;
    p.z = (float)sw / (float)iw; p.w = (float)sh / (float)ih;
    p.flip = b ? (uint32_t)b->flip : 0;
    uint32_t slice = ([src arrayLength] > 1) ? (b ? b->sub : (g_src_sbs ? (uint32_t)eye : 0)) : 0;
    @autoreleasepool {
        MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor new];
        rp.colorAttachments[0].texture = dst;
        rp.colorAttachments[0].loadAction = MTLLoadActionLoad;
        rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLCommandBuffer> cb = ext ?: [g_q commandBuffer];
        id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
        [enc setRenderPipelineState:pipe];
        MTLViewport vp = { (double)(eye * g_eye_w + (int)tx), (double)ty, (double)ow, (double)oh, 0.0, 1.0 };
        [enc setViewport:vp];
        [enc setVertexBytes:&p length:sizeof(p) atIndex:0];
        if ([src arrayLength] > 1) [enc setFragmentBytes:&slice length:sizeof(slice) atIndex:0];
        [enc setFragmentTexture:(plain_view(src) ?: src) atIndex:0];
        [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        [enc endEncoding];
        if (!ext) {
            [cb commit];
            [cb waitUntilCompleted];
            if (cb.status != MTLCommandBufferStatusCompleted) ip_log("[imp] scale eye=%d GPU status=%ld\n", eye, (long)cb.status);
            static int scale_log = 0;
            if (scale_log < 4) {
                scale_log++;
                ip_log("[imp] SCALE eye=%d rect=%u,%u,%ux%u src=%lux%lu dst=%lux%lu pipe2=%d vp=%.0f,%.0f status=%ld\n",
                       eye, sx, sy, sw, sh, (unsigned long)[src width], (unsigned long)[src height],
                       (unsigned long)[dst width], (unsigned long)[dst height], pipe == g_scale_pipe2,
                       (double)(eye * g_eye_w + (int)tx), (double)ow, (long)cb.status);
            }
        }
    }
}
static int mfx_env_enabled(void) {
    if (g_mfx_env < 0) {
        const char *v = getenv("VRMIN_METALFX");
        g_mfx_env = !(v && v[0] == '0' && v[1] == 0);
    }
    return g_mfx_env;
}

static int mfx_available(void) {
    if (g_mfx_mode < 0) {
        if (!mfx_env_enabled()) {
            g_mfx_mode = 0;
            ip_log("[imp] MetalFX off (VRMIN_METALFX=0)\n");
        } else if (!g_dev) {
            g_mfx_mode = 0;
        } else {
            BOOL sup = [MTLFXSpatialScalerDescriptor supportsDevice:g_dev];
            g_mfx_mode = sup ? 1 : 0;
            ip_log("[imp] MetalFX %s\n", sup ? "available" : "not supported by device");
        }
    }
    return g_mfx_mode == 1;
}

static void mfx_release_eye(int eye) {
    [g_mfx_scaler[eye] release]; g_mfx_scaler[eye] = nil;
    [g_mfx_in[eye] release]; g_mfx_in[eye] = nil;
    [g_mfx_out[eye] release]; g_mfx_out[eye] = nil;
    g_mfx_in_w[eye] = g_mfx_in_h[eye] = g_mfx_out_w[eye] = g_mfx_out_h[eye] = 0;
}

static void mfx_release_all(void) {
    mfx_release_eye(0);
    mfx_release_eye(1);
    g_mfx_mode = -1;
    g_mfx_logged_frames = 0;
}

static int mfx_ensure(int eye, uint32_t sw, uint32_t sh, uint32_t ow, uint32_t oh) {
    if (!mfx_available()) return 0;
    if (g_mfx_scaler[eye] && g_mfx_in_w[eye] == sw && g_mfx_in_h[eye] == sh &&
        g_mfx_out_w[eye] == ow && g_mfx_out_h[eye] == oh) return 1;
    @autoreleasepool {
        mfx_release_eye(eye);
        MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                      width:sw height:sh mipmapped:NO];
        td.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
        td.storageMode = MTLStorageModePrivate;
        id<MTLTexture> inTex = [g_dev newTextureWithDescriptor:td];
        MTLFXSpatialScalerDescriptor *d = [MTLFXSpatialScalerDescriptor new];
        d.inputWidth = sw; d.inputHeight = sh;
        d.outputWidth = ow; d.outputHeight = oh;
        d.colorTextureFormat = MTLPixelFormatBGRA8Unorm;
        d.outputTextureFormat = MTLPixelFormatBGRA8Unorm;
        d.colorProcessingMode = MTLFXSpatialScalerColorProcessingModePerceptual;
        id<MTLFXSpatialScaler> sc = [d newSpatialScalerWithDevice:g_dev];
        [d release];
        if (!inTex || !sc) {
            [inTex release]; [sc release];
            ip_log("[imp] MetalFX unavailable for %ux%u -> %ux%u; using shader\n", sw, sh, ow, oh);
            g_mfx_mode = 0;
            return 0;
        }
        MTLTextureDescriptor *od = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                      width:ow height:oh mipmapped:NO];
        od.usage = sc.outputTextureUsage | MTLTextureUsageShaderRead;
        od.storageMode = MTLStorageModePrivate;
        id<MTLTexture> outTex = [g_dev newTextureWithDescriptor:od];
        if (!outTex) {
            [inTex release]; [sc release];
            ip_log("[imp] MetalFX output texture failed %ux%u; using shader\n", ow, oh);
            g_mfx_mode = 0;
            return 0;
        }
        g_mfx_in[eye] = inTex; g_mfx_out[eye] = outTex; g_mfx_scaler[eye] = sc;
        g_mfx_in_w[eye] = sw; g_mfx_in_h[eye] = sh; g_mfx_out_w[eye] = ow; g_mfx_out_h[eye] = oh;
        ip_log("[imp] MetalFX scaler eye=%d %ux%u -> %ux%u BGRA8Unorm\n", eye, sw, sh, ow, oh);
    }
    return 1;
}

/* Normalize the source eye (rect, slice, flip, plain non-sRGB) into a private BGRA8Unorm texture. */
static int mfx_prepare_input(id<MTLTexture> src, const SourceBinding *b, id<MTLTexture> inTex,
                             uint32_t sx, uint32_t sy, uint32_t sw, uint32_t sh, id<MTLCommandBuffer> cb) {
    uint32_t tw = (uint32_t)[src width], th = (uint32_t)[src height];
    id<MTLRenderPipelineState> pipe = ([src arrayLength] > 1) ? g_scale_pipe : g_scale_pipe2;
    if (!pipe) return 0;
    if ([src arrayLength] == 1 && [src pixelFormat] == MTLPixelFormatBGRA8Unorm && (!b || !b->flip)) {
        id<MTLBlitCommandEncoder> be = [cb blitCommandEncoder];
        [be copyFromTexture:src sourceSlice:0 sourceLevel:0
               sourceOrigin:MTLOriginMake(sx, sy, 0) sourceSize:MTLSizeMake(sw, sh, 1)
                toTexture:inTex destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
        [be endEncoding];
        return 1;
    }
    ScaleParams p;
    memset(&p, 0, sizeof(p));
    p.x = (float)sx / (float)tw; p.y = (float)sy / (float)th;
    p.z = (float)sw / (float)tw; p.w = (float)sh / (float)th;
    p.flip = b ? (uint32_t)b->flip : 0;
    uint32_t slice = ([src arrayLength] > 1) ? (b ? b->sub : 0) : 0;
    @autoreleasepool {
        MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor new];
        rp.colorAttachments[0].texture = inTex;
        rp.colorAttachments[0].loadAction = MTLLoadActionDontCare;
        rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
        [enc setRenderPipelineState:pipe];
        MTLViewport vp = { 0.0, 0.0, (double)sw, (double)sh, 0.0, 1.0 };
        [enc setViewport:vp];
        [enc setVertexBytes:&p length:sizeof(p) atIndex:0];
        if ([src arrayLength] > 1) [enc setFragmentBytes:&slice length:sizeof(slice) atIndex:0];
        [enc setFragmentTexture:(plain_view(src) ?: src) atIndex:0];
        [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        [enc endEncoding];
        [rp release];
    }
    return 1;
}

static int mfx_try_eye(id<MTLTexture> src, const SourceBinding *b, int eye, id<MTLTexture> dst, id<MTLCommandBuffer> cb) {
    if (!src || !b || !cb || eye < 0 || eye > 1) return 0;
    uint32_t tw = (uint32_t)[src width], th = (uint32_t)[src height];
    uint32_t sx = b->x, sy = b->y, sw = b->w, sh = b->h;
    if (!tw || !th || !sw || !sh || sx >= tw || sy >= th) return 0;
    if (sx + sw > tw) sw = tw - sx;
    if (sy + sh > th) sh = th - sy;
    uint32_t tx, ty, ow, oh;
    target_rect(b, &tx, &ty, &ow, &oh);
    if (!ow || !oh || !(ow > sw + 8 || oh > sh + 8)) return 0;
    if (!mfx_ensure(eye, sw, sh, ow, oh)) return 0;
    if (!mfx_prepare_input(src, b, g_mfx_in[eye], sx, sy, sw, sh, cb)) return 0;
    id<MTLFXSpatialScaler> sc = g_mfx_scaler[eye];
    sc.colorTexture = g_mfx_in[eye];
    sc.inputContentWidth = sw;
    sc.inputContentHeight = sh;
    sc.outputTexture = g_mfx_out[eye];
    [sc encodeToCommandBuffer:cb];
    id<MTLBlitCommandEncoder> be = [cb blitCommandEncoder];
    [be copyFromTexture:g_mfx_out[eye] sourceSlice:0 sourceLevel:0
           sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(ow, oh, 1)
            toTexture:dst destinationSlice:0 destinationLevel:0
      destinationOrigin:MTLOriginMake(eye * g_eye_w + (int)tx, (int)ty, 0)];
    [be endEncoding];
    if (g_mfx_logged_frames < 8) {
        g_mfx_logged_frames++;
        ip_log("[imp] MetalFX eye=%d rect=%u,%u,%ux%u -> %ux%u at %u,%u\n", eye, sx, sy, sw, sh, ow, oh, tx, ty);
    }
    return 1;
}

static void render_scale_eye(id<MTLTexture> src, id<MTLTexture> dst, int eye, const SourceBinding *b) {
    render_scale_eye_cb(src, dst, eye, b, nil);
}

static int source_both_bound(void) {
    pthread_mutex_lock(&g_src_lock);
    int ok = g_src_bind[0].tex != nil && g_src_bind[1].tex != nil;
    pthread_mutex_unlock(&g_src_lock);
    return ok;
}

static void blit_eye(id<MTLCommandBuffer> ext_cb, int eye) {
    if (!g_sbs_pb || !g_q) return;
    @autoreleasepool {
        SourceBinding sb; memset(&sb, 0, sizeof(sb));
        id bound_tex = nil;
        if (nal_mode_active() && g_snap_valid) {
            /* Blit the bindings latched together with g_send_pair, not whatever the poll thread
             * has bound since: image and pose id must stay paired. */
            sb = g_snap_bind[eye];
            bound_tex = sb.tex ? [sb.tex retain] : nil;
        } else if (nal_mode_active()) {
            pthread_mutex_lock(&g_src_lock);
            if (g_src_bind[eye].tex) { sb = g_src_bind[eye]; bound_tex = [sb.tex retain]; }
            pthread_mutex_unlock(&g_src_lock);
        }
        if (nal_mode_active() && !bound_tex) return;   /* NAL: never fall back to the captured RT (a 2D texture) */
        if (!g_rt_tex && !bound_tex) { if (bound_tex) [bound_tex release]; return; }
        id<MTLTexture> src = bound_tex ? (id<MTLTexture>)bound_tex : (id<MTLTexture>)g_rt_tex;
        if (g_rt_cls_logged < 2) {
            ip_log("[imp] blit src=%p isa=%s %ux%u slices=%lu fmt=%lu usage=%lu\n", src,
                   class_getName(object_getClass(src)), (unsigned long)[src width],
                   (unsigned long)[src height], (unsigned long)[src arrayLength],
                   (unsigned long)[src pixelFormat], (unsigned long)[src usage]);
            g_rt_cls_logged++;
        }
        CVMetalTextureRef cvr = NULL;
        CVReturn cvr_err = CVMetalTextureCacheCreateTextureFromImage(NULL, g_tex_cache,
            g_sbs_pb, NULL, MTLPixelFormatBGRA8Unorm,
            g_sbs_w, g_sbs_h, 0, &cvr);
        if (cvr_err != kCVReturnSuccess) {
            ip_log("[imp] blit eye=%d cache err %d\n", eye, cvr_err);
            if (bound_tex) [bound_tex release];
            return;
        }
        id<MTLTexture> dst = (id<MTLTexture>)CVMetalTextureGetTexture(cvr);
        if (!dst) {
            CFRelease(cvr); ip_log("[imp] blit eye=%d no dst\n", eye);
            if (bound_tex) [bound_tex release];
            return;
        }
        if (bound_tex) {
            if ([src pixelFormat] == MTLPixelFormatRGBA8Uint) {
                /* fmt73 (OpenComposite direct-eye textures): a shader read of the game
                   texture gives black/flickering frames (Dec16 probes); a verbatim GPU
                   blit of the packet rect works. Channels are swapped after both eyes
                   (swap_rb_sbs), and the flip is applied there too (flip_v_sbs). */
                uint32_t sw = sb.w ? sb.w : (uint32_t)g_eye_w;
                uint32_t sh = sb.h ? sb.h : (uint32_t)g_eye_h;
                uint32_t slice = ([src arrayLength] > 1) ? sb.sub : 0;
                uint32_t tx, ty, ow, oh;
                target_rect(&sb, &tx, &ty, &ow, &oh);
                if (sw == ow && sh == oh) {
                    id<MTLCommandBuffer> cb = ext_cb ?: [g_q commandBuffer];
                    id<MTLBlitCommandEncoder> be = [cb blitCommandEncoder];
                    [be copyFromTexture:src sourceSlice:slice sourceLevel:0
                           sourceOrigin:MTLOriginMake(sb.x, sb.y, 0)
                             sourceSize:MTLSizeMake(sw, sh, 1)
                            toTexture:dst destinationSlice:0 destinationLevel:0
                  destinationOrigin:MTLOriginMake(eye * g_eye_w + (int)tx, (int)ty, 0)];
                    [be endEncoding];
                    if (!ext_cb) {
                        [cb commit]; [cb waitUntilCompleted];
                        if (cb.status != MTLCommandBufferStatusCompleted)
                            ip_log("[imp] verbatim blit eye=%d GPU status=%ld\n", eye, (long)cb.status);
                    }
                    g_verbatim_blit = 1; g_blit_flip = sb.flip;
                } else {
                    /* Scaling needed: copy the rect verbatim into our own texture first
                       (the game never writes it), then scale from there with the shader. */
                    if (!g_tmp_tex || [g_tmp_tex width] < sw || [g_tmp_tex height] < sh) {
                        [g_tmp_tex release];
                        MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Uint
                                                                                                        width:sw height:sh mipmapped:NO];
                        td.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
                        g_tmp_tex = [[g_dev newTextureWithDescriptor:td] retain];
                    }
                    if (g_tmp_tex) {
                        id<MTLCommandBuffer> cb = ext_cb ?: [g_q commandBuffer];
                        id<MTLBlitCommandEncoder> be = [cb blitCommandEncoder];
                        [be copyFromTexture:src sourceSlice:slice sourceLevel:0
                               sourceOrigin:MTLOriginMake(sb.x, sb.y, 0)
                                 sourceSize:MTLSizeMake(sw, sh, 1)
                                toTexture:g_tmp_tex destinationSlice:0 destinationLevel:0
                      destinationOrigin:MTLOriginMake(0, 0, 0)];
                        [be endEncoding];
                        if (!ext_cb) {
                            [cb commit]; [cb waitUntilCompleted];
                            if (cb.status != MTLCommandBufferStatusCompleted)
                                ip_log("[imp] temp copy eye=%d GPU status=%ld\n", eye, (long)cb.status);
                        }
                        SourceBinding tb = sb; tb.x = 0; tb.y = 0; tb.w = sw; tb.h = sh;
                        if (mfx_try_eye(g_tmp_tex, &tb, eye, dst, ext_cb)) {
                            CFRelease(cvr);
                            [bound_tex release];
                            return;
                        }
                        render_scale_eye_cb(g_tmp_tex, dst, eye, &tb, ext_cb);
                    } else {
                        render_scale_eye_cb(src, dst, eye, &sb, ext_cb);
                    }
                }
                CFRelease(cvr);
                [bound_tex release];
                return;
            }
            if (mfx_try_eye(src, &sb, eye, dst, ext_cb)) {
                CFRelease(cvr);
                [bound_tex release];
                return;
            }
            render_scale_eye_cb(src, dst, eye, &sb, ext_cb);
            CFRelease(cvr);
            [bound_tex release];
            return;
        }
        if (g_render_copy && !nal_mode_active()) {
            copy_eye_render(src, dst, eye);
            CFRelease(cvr);
            return;
        }
        if (nal_mode_active()) {
            uint32_t sw = g_src_w[eye] ? g_src_w[eye] : (g_src_sbs ? (uint32_t)g_eye_w : (uint32_t)[src width]);
            uint32_t sh = g_src_h[eye] ? g_src_h[eye] : (uint32_t)[src height];
            if (g_src_explicit[eye] || sw != (uint32_t)g_eye_w || sh != (uint32_t)g_eye_h) {
                render_scale_eye(src, dst, eye, NULL);
                CFRelease(cvr);
                return;
            }
        }
        id<MTLCommandBuffer> cb = ext_cb ?: [g_q commandBuffer];
        id<MTLBlitCommandEncoder> enc = [cb blitCommandEncoder];
        uint32_t crop_x = g_src_sbs ? eye * g_eye_w : ((g_rt_w > g_eye_w) ? (g_rt_w - g_eye_w) / 2 : 0);
        uint32_t src_w = g_eye_w < g_rt_w ? g_eye_w : g_rt_w;
        uint32_t src_slice = g_src_sbs ? 0 : (([src arrayLength] > 1) ? (uint32_t)eye : 0);
        [enc copyFromTexture:src sourceSlice:src_slice sourceLevel:0
                 sourceOrigin:MTLOriginMake(crop_x,0,0) sourceSize:MTLSizeMake(src_w,g_eye_h,1)
                   toTexture:dst destinationSlice:0 destinationLevel:0
         destinationOrigin:MTLOriginMake(eye * g_eye_w, 0, 0)];
        [enc endEncoding];
        if (!ext_cb) {
            [cb commit];
            [cb waitUntilCompleted];
            if (cb.status != MTLCommandBufferStatusCompleted)
                ip_log("[imp] blit eye=%d GPU status=%ld\n", eye, (long)cb.status);
        }
        CFRelease(cvr);
    }
}

static NSUInteger source_fmt_for_rb(void) {
    if (nal_mode_active()) {
        pthread_mutex_lock(&g_src_lock);
        id t = g_src_bind[0].tex;
        NSUInteger fmt = t ? [t pixelFormat] : 0;
        pthread_mutex_unlock(&g_src_lock);
        if (fmt) return fmt;
    }
    return g_rt_tex ? [g_rt_tex pixelFormat] : 0;
}

/* After a verbatim blit of an RGBA8Uint rect into the BGRA SBS surface, the
   bytes are R,G,B,A in a B,G,R,A texture: swap R and B on the CPU (063 path). */
static void swap_rb_sbs(void) {
    if (!g_sbs_pb || !g_verbatim_blit || source_fmt_for_rb() != 73) return;
    if (CVPixelBufferLockBaseAddress(g_sbs_pb, 0) != kCVReturnSuccess) return;
    size_t w = CVPixelBufferGetWidth(g_sbs_pb), h = CVPixelBufferGetHeight(g_sbs_pb);
    size_t bpr = CVPixelBufferGetBytesPerRow(g_sbs_pb);
    uint8_t *base = (uint8_t *)CVPixelBufferGetBaseAddress(g_sbs_pb);
    if (base) {
        vImage_Buffer buf = { base, h, w, bpr };
        uint8_t map[4] = { 2, 1, 0, 3 };
        vImagePermuteChannels_ARGB8888(&buf, &buf, map, kvImageNoFlags);
    }
    CVPixelBufferUnlockBaseAddress(g_sbs_pb, 0);
}

/* Vertical flip of the whole SBS surface (packet flip=1 paths) after verbatim blits. */
static void flip_v_sbs(void) {
    if (!g_blit_flip || !g_sbs_pb) return;
    if (CVPixelBufferLockBaseAddress(g_sbs_pb, 0) != kCVReturnSuccess) return;
    size_t h = CVPixelBufferGetHeight(g_sbs_pb), bpr = CVPixelBufferGetBytesPerRow(g_sbs_pb);
    uint8_t *base = (uint8_t *)CVPixelBufferGetBaseAddress(g_sbs_pb);
    if (base) {
        uint8_t *tmp = malloc(bpr);
        if (tmp) {
            for (size_t y = 0; y < h / 2; y++) {
                uint8_t *a = base + y * bpr, *b = base + (h - 1 - y) * bpr;
                memcpy(tmp, a, bpr); memcpy(a, b, bpr); memcpy(b, tmp, bpr);
            }
            free(tmp);
        }
    }
    CVPixelBufferUnlockBaseAddress(g_sbs_pb, 0);
}



/* ---- VRMIN2: floating panels (menu/HUD) composited on the GPU into the SBS
   frame. Source: vrmin_quads.bin written by the D3D11 runtime (small UI
   textures only; the eye frame is never in this file). Seqlock: the writer
   alternates two buffers and bumps seq last. Panel textures are backed by
   MTLBuffer on purpose: the device-level newTextureWithDescriptor: is hooked
   above and would register our panels as capture candidates. */
#define V2Q_BUF (8u * 1024u * 1024u)
typedef struct { uint32_t magic, seq, nq, used, buf, pad[11]; } V2QHdrI;
typedef struct { uint32_t w, h, flags, pad; float c[2][4][4]; } V2QQuadI;
typedef struct { float pos[4]; float uv[2]; float pad[2]; } V2QVertI;
static const uint8_t *g_v2q_base = NULL;
static uint64_t g_v2q_retry_ms = 0;
static id<MTLRenderPipelineState> g_quad_pipe = nil;
static id<MTLBuffer> g_quad_buf[8];
static id<MTLTexture> g_quad_tex[8];
static uint32_t g_quad_bw[8], g_quad_bh[8];
static uint64_t g_quad_frames = 0, g_quad_drawn_total = 0, g_quad_log_ms = 0;

static const uint8_t *v2q_base(void) {
    if (g_v2q_base) return g_v2q_base;
    uint64_t now = now_ms();
    if (now < g_v2q_retry_ms) return NULL;
    g_v2q_retry_ms = now + 500;
    const char *wp = getenv("WINEPREFIX");
    if (!wp) return NULL;
    char path[1024];
    snprintf(path, sizeof path, "%s/drive_c/questvrbridge/vrmin_quads.bin", wp);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    size_t len = 64 + 2 * (size_t)V2Q_BUF;
    struct stat st;
    if (fstat(fd, &st) != 0 || (size_t)st.st_size < len) { close(fd); return NULL; }
    void *m = mmap(NULL, len, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (m == MAP_FAILED) return NULL;
    g_v2q_base = (const uint8_t *)m;
    ip_log("[imp] quads channel mapped: %s\n", path);
    return g_v2q_base;
}

static void build_quad_pipe(void) {
    NSError *err = nil;
    NSString *src = @"#include <metal_stdlib>\n"
        "using namespace metal;\n"
        "struct QV { float4 pos; float2 uv; float2 pad; };\n"
        "struct FC { float4 pos [[position]]; float2 uv; };\n"
        "vertex FC qvert(uint vid [[vertex_id]], constant QV *v [[buffer(0)]]) {\n"
        "  FC o; o.pos = v[vid].pos; o.uv = v[vid].uv; return o;\n"
        "}\n"
        "fragment float4 fquad(FC in [[stage_in]], texture2d<float> src [[texture(0)]], constant uint &fl [[buffer(0)]]) {\n"
        "  constexpr sampler smp(filter::linear, address::clamp_to_edge);\n"
        "  float4 c = src.sample(smp, in.uv);\n"
        "  if ((fl & 1u) == 0u) return float4(c.rgb, 1.0);\n"
        "  if ((fl & 2u) == 0u) c.rgb *= c.a;\n"
        "  return c;\n"
        "}\n";
    id<MTLLibrary> lib = [g_dev newLibraryWithSource:src options:nil error:&err];
    if (!lib) { ip_log("[imp] quad shader error: %s\n", [[err localizedDescription] UTF8String]); return; }
    MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new];
    pd.vertexFunction = [lib newFunctionWithName:@"qvert"];
    pd.fragmentFunction = [lib newFunctionWithName:@"fquad"];
    MTLRenderPipelineColorAttachmentDescriptor *ca = pd.colorAttachments[0];
    ca.pixelFormat = MTLPixelFormatBGRA8Unorm;
    ca.blendingEnabled = YES;
    ca.sourceRGBBlendFactor = MTLBlendFactorOne;
    ca.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    ca.sourceAlphaBlendFactor = MTLBlendFactorOne;
    ca.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    g_quad_pipe = [g_dev newRenderPipelineStateWithDescriptor:pd error:&err];
    if (!g_quad_pipe) ip_log("[imp] quad pipeline error: %s\n", [[err localizedDescription] UTF8String]);
}

static void composite_quads(void) {
    if (!g_sbs_pb || !g_q || !g_dev || !g_tex_cache) return;
    const uint8_t *base = v2q_base();
    if (!base) return;
    const V2QHdrI *h = (const V2QHdrI *)base;
    if (h->magic != 0x44415551u) return;
    uint32_t seq1 = h->seq;
    uint32_t nq = h->nq, used = h->used, buf = h->buf & 1u;
    if (!nq || !used || used > V2Q_BUF) return;
    static uint8_t *local = NULL;
    static size_t lcap = 0;
    if (lcap < used) {
        free(local);
        local = (uint8_t *)malloc(used);
        lcap = local ? used : 0;
        if (!local) return;
    }
    memcpy(local, base + 64 + (size_t)buf * V2Q_BUF, used);
    __sync_synchronize();
    if (h->seq != seq1) return;   /* the writer published meanwhile: skip this frame's panels */
    if (!g_quad_pipe) build_quad_pipe();
    if (!g_quad_pipe) return;
    @autoreleasepool {
        CVMetalTextureRef cvr = NULL;
        if (CVMetalTextureCacheCreateTextureFromImage(NULL, g_tex_cache, g_sbs_pb, NULL,
                MTLPixelFormatBGRA8Unorm, g_sbs_w, g_sbs_h, 0, &cvr) != kCVReturnSuccess || !cvr) return;
        id<MTLTexture> dst = CVMetalTextureGetTexture(cvr);
        if (!dst) { CFRelease(cvr); return; }
        MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
        rp.colorAttachments[0].texture = dst;
        rp.colorAttachments[0].loadAction = MTLLoadActionLoad;
        rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLCommandBuffer> cb = [g_q commandBuffer];
        id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
        [enc setRenderPipelineState:g_quad_pipe];
        size_t off = 0;
        uint32_t drawn = 0;
        for (uint32_t i = 0; i < nq && i < 8; i++) {
            if (off + sizeof(V2QQuadI) > used) break;
            V2QQuadI q;
            memcpy(&q, local + off, sizeof q);
            off += sizeof q;
            if (!q.w || !q.h || q.w > 4096 || q.h > 4096) break;
            size_t px = (size_t)q.w * q.h * 4;
            if (off + px > used) break;
            const uint8_t *pix = local + off;
            off += px;
            MTLPixelFormat fmt = (q.flags & 8) ? MTLPixelFormatRGBA8Unorm : MTLPixelFormatBGRA8Unorm;
            NSUInteger bpr = (NSUInteger)(((q.w * 4) + 255) & ~255u);
            if (!g_quad_tex[i] || g_quad_bw[i] != q.w || g_quad_bh[i] != q.h || [g_quad_tex[i] pixelFormat] != fmt) {
                if (g_quad_tex[i]) { [g_quad_tex[i] release]; g_quad_tex[i] = nil; }
                if (g_quad_buf[i]) { [g_quad_buf[i] release]; g_quad_buf[i] = nil; }
                g_quad_buf[i] = [g_dev newBufferWithLength:bpr * q.h options:MTLResourceStorageModeShared];
                if (!g_quad_buf[i]) continue;
                MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:fmt
                                                                                               width:q.w height:q.h mipmapped:NO];
                td.usage = MTLTextureUsageShaderRead;
                g_quad_tex[i] = [g_quad_buf[i] newTextureWithDescriptor:td offset:0 bytesPerRow:bpr];
                g_quad_bw[i] = q.w; g_quad_bh[i] = q.h;
                if (!g_quad_tex[i]) continue;
            }
            uint8_t *dstb = (uint8_t *)[g_quad_buf[i] contents];
            for (uint32_t y = 0; y < q.h; y++) memcpy(dstb + (size_t)y * bpr, pix + (size_t)y * q.w * 4, (size_t)q.w * 4);
            uint32_t fl = q.flags;
            static const float uu[4] = { 0, 1, 0, 1 };
            float v0 = (q.flags & 4) ? 0.0f : 1.0f, v1 = 1.0f - v0;
            for (int e = 0; e < 2; e++) {
                int ok = 1;
                for (int k = 0; k < 4; k++) if (!(q.c[e][k][3] > 1e-3f)) ok = 0;   /* (a corner behind the eye) */
                if (!ok) continue;
                V2QVertI vs[4];
                for (int k = 0; k < 4; k++) {
                    memcpy(vs[k].pos, q.c[e][k], sizeof vs[k].pos);
                    vs[k].uv[0] = uu[k];
                    vs[k].uv[1] = (k < 2) ? v0 : v1;
                    vs[k].pad[0] = vs[k].pad[1] = 0;
                }
                MTLViewport vp = { (double)(e * g_eye_w), 0.0, (double)g_eye_w, (double)g_eye_h, 0.0, 1.0 };
                [enc setViewport:vp];
                [enc setVertexBytes:vs length:sizeof vs atIndex:0];
                [enc setFragmentBytes:&fl length:sizeof fl atIndex:0];
                [enc setFragmentTexture:g_quad_tex[i] atIndex:0];
                [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
            }
            drawn++;
        }
        [enc endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
        CFRelease(cvr);
        g_quad_frames++;
        g_quad_drawn_total += drawn;
        if (now_ms() - g_quad_log_ms > 2000) {
            g_quad_log_ms = now_ms();
            ip_log("[imp] QUADS nq=%u drawn=%u frames=%llu drawn_total=%llu\n", nq, drawn,
                   (unsigned long long)g_quad_frames, (unsigned long long)g_quad_drawn_total);
        }
    }
}

/* VRMIN2 test pattern (VRMIN2_TEST_PATTERN=1): replaces the SBS frame with a
   GPU-drawn grid, a red marker in the top-left corner of each eye, a yellow
   grid and a colour gradient, to see where geometry, flip and stretch go wrong. */

static void clear_sbs_black(id<MTLCommandBuffer> cb) {
    if (!g_sbs_pb || !g_tex_cache || !cb) return;
    @autoreleasepool {
        CVMetalTextureRef cvr = NULL;
        if (CVMetalTextureCacheCreateTextureFromImage(NULL, g_tex_cache, g_sbs_pb, NULL,
                MTLPixelFormatBGRA8Unorm, g_sbs_w, g_sbs_h, 0, &cvr) != kCVReturnSuccess || !cvr) return;
        id<MTLTexture> dst = (id<MTLTexture>)CVMetalTextureGetTexture(cvr);
        if (dst) {
            MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor new];
            rp.colorAttachments[0].texture = dst;
            rp.colorAttachments[0].loadAction = MTLLoadActionClear;
            rp.colorAttachments[0].storeAction = MTLStoreActionStore;
            rp.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
            id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
            [enc endEncoding];
            [rp release];
        }
        CFRelease(cvr);
    }
}

static __thread int g_tl_capture = 0;   /* set on the capture loop's thread: its own command buffers are not the game's */
static void capture_loop(void) {
    g_tl_capture = 1;
    while (1) {
        uint64_t loop_t0 = 0;
        if (nal_mode_active() && !g_captured && (source_bound(0) || source_bound(1))) {
            SourceBinding sb; id bound = nil;
            pthread_mutex_lock(&g_src_lock);
            sb = g_src_bind[0].tex ? g_src_bind[0] : g_src_bind[1];
            if (sb.tex) bound = [sb.tex retain];
            pthread_mutex_unlock(&g_src_lock);
            if (bound) {
                uint32_t w = sb.w ? sb.w : (uint32_t)[bound width];
                uint32_t h = sb.h ? sb.h : (uint32_t)[bound height];
                [bound release];
                setup_capture(w, h);
            }
        }
        if (g_ncands >= 2) choose_candidate();
        if (!g_captured && g_first_cand_ms && now_ms() - g_first_cand_ms > 3000) {
            int best = -1; uint64_t best_score = 0;
            for (int i = 0; i < g_ncands; i++) {
                Cand *c = &g_cands[i];
                if (!convertible_fmt(c->fmt)) continue;
                if (c->slices < 2 && (c->h < c->w || c->w > 2048 || c->h > 2048)) continue;
                uint64_t score = cand_score(c);
                if (score > best_score) { best_score = score; best = i; }
            }
            if (best >= 0 && best_score > 0) {
                Cand *c = &g_cands[best];
                ip_log("[imp] AUTO CAPTURE %d %p %ux%u slices=%lu fmt=%lu\n",
                       best, (void *)c->tex, c->w, c->h, (unsigned long)c->slices, (unsigned long)c->fmt);
                g_rt_tex = c->tex;
                g_capture_idx = best;
                if (nal_mode_active()) {
                    int ne = nal_eye();
                    g_src_sbs = ne > 0 && c->w == (uint32_t)ne * 2 && c->h == (uint32_t)ne;
                    for (int e = 0; e < 2; e++) {
                        g_src_x[e] = (g_src_sbs && e) ? (uint32_t)ne : 0;
                        g_src_y[e] = 0;
                        g_src_w[e] = g_src_sbs ? (uint32_t)ne : c->w;
                        g_src_h[e] = g_src_sbs ? (uint32_t)ne : c->h;
                        g_src_sub[e] = 0;
                        g_src_explicit[e] = 0;
                    }
                    if (ne) setup_capture((uint32_t)ne, (uint32_t)ne);
                    else setup_capture(c->w, c->h);
                } else {
                    setup_capture(c->w, c->h);
                }
            }
        }
        int pick = -1;
        for (int k = 1; k <= 3; k++) {
            int c = (g_surf_cur + k) % 3;
            if (!__atomic_load_n(&g_surf_busy[c], __ATOMIC_ACQUIRE)) { pick = c; break; }
        }
        if (g_captured && (!nal_mode_active() || source_both_bound())
                   && (!nal_real() || __atomic_load_n(&g_frame_pending, __ATOMIC_ACQUIRE))
                   && __atomic_load_n(&g_enc_inflight, __ATOMIC_RELAXED) < 3
                   && pick >= 0) {
            /* Latch the pose pair with the textures: do_send runs ~14 ms later,
               after the encoder, so reading the live g_src_pose there could stamp
               the next game frame's pose onto this frame's image. */
            /* In "real" mode encode one NAL per full eye pair. Latch at decision
               time, never on send_ok, or a failed send would re-encode the frame. */
            loop_t0 = now_ms();
            g_verbatim_blit = 0; g_blit_flip = 0;
            /* Rotate through the three SBS surfaces: the encoder reads a previous surface
               while this loop blits the next frame into this one. */
            g_surf_cur = pick;
            __atomic_store_n(&g_surf_busy[pick], 1, __ATOMIC_RELEASE);
            g_sbs_pb = g_surf_cur == 0 ? g_sbs_pb : (g_surf_cur == 1 ? g_sbs_pb2 : g_sbs_pb3);
            g_sbs_io = g_surf_cur == 0 ? g_sbs_io : (g_surf_cur == 1 ? g_sbs_io2 : g_sbs_io3);
            CVPixelBufferRef jobPb = g_sbs_pb; IOSurfaceRef jobIo = g_sbs_io;
            CFRetain(jobPb); if (jobIo) CFRetain(jobIo);
            /* Latch bindings + pose pair atomically under g_src_lock, so both eyes are blitted
             * from the same source commit the pose ids came from. Snapshot textures are retained
             * here and released after the blits below. */
            pthread_mutex_lock(&g_src_lock);
            for (int e = 0; e < 2; e++) {
                if (g_snap_bind[e].tex) { [g_snap_bind[e].tex release]; g_snap_bind[e].tex = nil; }
                g_snap_bind[e] = g_src_bind[e];
                if (g_snap_bind[e].tex) [g_snap_bind[e].tex retain];
            }
            g_snap_valid = g_snap_bind[0].tex && g_snap_bind[1].tex;
            g_send_pair = g_src_pose_pair;
            __atomic_store_n(&g_frame_pending, 0, __ATOMIC_RELEASE);
            pthread_mutex_unlock(&g_src_lock);
            @autoreleasepool {
                id<MTLCommandBuffer> blitCb = [g_q commandBuffer];
                uint32_t ctx, cty, ctw, cth;
                target_rect(g_snap_bind[0].tex ? &g_snap_bind[0] : NULL, &ctx, &cty, &ctw, &cth);
                if (ctw < (uint32_t)g_eye_w || cth < (uint32_t)g_eye_h) clear_sbs_black(blitCb);
                blit_eye(blitCb, 0);
                blit_eye(blitCb, 1);
                [blitCb commit];
                [blitCb waitUntilCompleted];
            }
            swap_rb_sbs();
            flip_v_sbs();
            composite_quads();
            for (int e = 0; e < 2; e++)
                if (g_snap_bind[e].tex) { [g_snap_bind[e].tex release]; g_snap_bind[e].tex = nil; }
            g_snap_valid = 0;
            uint64_t t1 = now_ms();
            g_last_blit_ms = t1 - loop_t0;
            {
                uint64_t seq = g_pts++;
                uint64_t pair = g_send_pair;
                uint64_t blitMs = g_last_blit_ms;
                int jobSurf = pick;
                __atomic_add_fetch(&g_enc_inflight, 1, __ATOMIC_RELAXED);
                vk_sync_set_inflight();
                dispatch_async(g_enc_queue, ^{
                    encode_and_send_for(jobPb, jobIo, seq, pair, blitMs);
                    __atomic_store_n(&g_surf_busy[jobSurf], 0, __ATOMIC_RELEASE);
                    __atomic_sub_fetch(&g_enc_inflight, 1, __ATOMIC_RELAXED);
                    vk_sync_set_inflight();
                    /* Wake the capture loop at once so it can submit the next game frame and
                       keep three frames in the renderer's encoder instead of sleeping until the
                       next game tick. */
                    pthread_mutex_lock(&g_src_lock);
                    pthread_cond_broadcast(&g_pair_cond);
                    pthread_mutex_unlock(&g_src_lock);
                    CFRelease(jobPb); if (jobIo) CFRelease(jobIo);
                });
            }
        }
        /* VRMIN2: deadline pacing instead of a fixed 1 ms sleep.
           Period comes from nal_config (72 Hz = 13 ms); no sleep when the
           frame work already exceeded the deadline. In real mode the loop instead
           waits for the next pair signal, so delivery cadence follows the game
           frames instead of a free-running 13 ms grid. */
        uint64_t fps = (g_nal.valid && g_nal.fps > 0) ? (uint64_t)g_nal.fps : 72;
        uint64_t period = 1000 / fps;
        if (nal_real()) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += (long)period * 1000000;
            if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
            pthread_mutex_lock(&g_src_lock);
            pthread_cond_timedwait(&g_pair_cond, &g_src_lock, &ts);
            pthread_mutex_unlock(&g_src_lock);
        } else if (loop_t0) {
            uint64_t elapsed = now_ms() - loop_t0;
            if (elapsed < period) usleep((period - elapsed) * 1000);
        } else usleep(1000);   /* no new eye pair yet: don't spin */
    }
}

// ---- x86_64 instruction length decoder (for trampoline) ----
// Returns the length of the instruction at code[0], or -1 if unknown.
static int x86_64_inst_len(const uint8_t *code) {
    // Primary opcode table
    uint8_t b = code[0];
    // REX prefix (0x40-0x4F) — skip it, decode next byte
    if ((b & 0xF0) == 0x40) {
        int len = x86_64_inst_len(code + 1);
        return len > 0 ? len + 1 : -1;
    }
    // Two-byte opcode (0x0F)
    if (b == 0x0F) return 2; // simplified: most 0F XX are 2 bytes
    // 0xE9 = jmp rel32 (5 bytes)
    if (b == 0xE8 || b == 0xE9) return 5;
    // 0xEB = jmp rel8 (2 bytes)
    if (b == 0xEB) return 2;
    // 0xCC = int3 (1 byte)
    if (b == 0xCC || b == 0xC3 || b == 0xC9 || b == 0xCB || b == 0xCF || b == 0xCA || b == 0xCB)
        return 1;
    // 0xC2 = ret near imm16 (3 bytes)
    if (b == 0xC2) return 3;
    // ModRM-based instructions:
    // 0x00-0x3F: ALU operations with ModRM
    // 0x50-0x5F: push/pop (1 byte each)
    if (b >= 0x50 && b <= 0x5F) return 1;
    // 0x60-0x6F: various
    if (b == 0x60 || b == 0x61) return 1; // pusha/popa
    // 0x68-0x6F: push/pop with imm
    if (b == 0x68 || b == 0x6A) return b == 0x68 ? 5 : 2; // push imm32/imm8
    // 0x70-0x7F: conditional jumps rel8 (2 bytes)
    if (b >= 0x70 && b <= 0x7F) return 2;
    // 0x80-0x83: ALU with imm, needs ModRM
    if (b >= 0x80 && b <= 0x83) {
        uint8_t modrm = code[1];
        int mod = (modrm >> 6) & 3;
        int rm = modrm & 7;
        int len = 2; // opcode + modrm
        if (mod == 1) len += 1; // disp8
        else if (mod == 2) len += 4; // disp32
        else if (mod == 0 && rm == 5) len += 4; // disp32 with [rip+disp32]
        if (b >= 0x80 && b <= 0x81) len += (b == 0x80 ? 1 : 4); // imm8/imm32
        else if (b == 0x83) len += 1; // sign-extended imm8
        return len;
    }
    // 0x84-0x8B: test/mov with ModRM
    if (b >= 0x84 && b <= 0x8B) {
        uint8_t modrm = code[1];
        int mod = (modrm >> 6) & 3;
        int rm = modrm & 7;
        int len = 2;
        if (mod == 1) len += 1;
        else if (mod == 2) len += 4;
        else if (mod == 0 && rm == 5) len += 4;
        return len;
    }
    // 0x8C-0x8F: mov with ModRM
    if (b >= 0x8C && b <= 0x8F) {
        uint8_t modrm = code[1];
        int mod = (modrm >> 6) & 3;
        int rm = modrm & 7;
        int len = 2;
        if (mod == 1) len += 1;
        else if (mod == 2) len += 4;
        else if (mod == 0 && rm == 5) len += 4;
        return len;
    }
    // 0x90 = nop (1 byte)
    if (b == 0x90) return 1;
    // 0x9C-0x9F: pushf/popf etc (1 byte)
    if (b >= 0x9C && b <= 0x9F) return 1;
    // 0xA0-0xA7: mov with absolute address
    if (b >= 0xA0 && b <= 0xA7) return 2;
    // 0xA8-0xAF: test/ stos/ lods/ scas
    if (b >= 0xA8 && b <= 0xAF) return 1;
    // 0xB0-0xBF: mov r8/16/32/64, imm
    if (b >= 0xB0 && b <= 0xB7) return 2; // mov r8, imm8
    if (b >= 0xB8 && b <= 0xBF) return 5; // mov r16/32, imm16/32 (or imm64 with REX.W)
    // 0xC0-0xC1: shift with imm8, ModRM
    if (b == 0xC0 || b == 0xC1) {
        uint8_t modrm = code[1];
        int mod = (modrm >> 6) & 3;
        int rm = modrm & 7;
        int len = 3; // opcode + modrm + imm8
        if (mod == 1) len += 1;
        else if (mod == 2) len += 4;
        else if (mod == 0 && rm == 5) len += 4;
        return len;
    }
    // 0xC4-0xC5: les/lds (not used in 64-bit mode) or VEX 3-byte/2-byte
    if (b == 0xC4 || b == 0xC5) {
        // Could be VEX prefix: C4 followed by 2 bytes, C5 followed by 1 byte
        // For simplicity, treat C4 as len=3, C5 as len=2
        return (b == 0xC4) ? 4 : 3; // VEX prefixes
    }
    // 0xC6-0xC7: mov with imm, ModRM
    if (b == 0xC6 || b == 0xC7) {
        uint8_t modrm = code[1];
        int mod = (modrm >> 6) & 3;
        int rm = modrm & 7;
        int len = 2;
        if (mod == 1) len += 1;
        else if (mod == 2) len += 4;
        else if (mod == 0 && rm == 5) len += 4;
        len += (b == 0xC6) ? 1 : 4; // imm8 for C6, imm16/32 for C7
        return len;
    }
    // 0xD0-0xD3: shift by 1/cl, ModRM
    if (b >= 0xD0 && b <= 0xD3) {
        uint8_t modrm = code[1];
        int mod = (modrm >> 6) & 3;
        int rm = modrm & 7;
        int len = 2;
        if (mod == 1) len += 1;
        else if (mod == 2) len += 4;
        else if (mod == 0 && rm == 5) len += 4;
        return len;
    }
    // 0xD6 = (undocumented) 1 byte
    if (b == 0xD6) return 1;
    // 0xD7 = xlat (1 byte)
    if (b == 0xD7) return 1;
    // 0xD8-0xDF: FPU escape
    if (b >= 0xD8 && b <= 0xDF) {
        // FPU ops are typically 2 bytes (opcode + ModRM)
        uint8_t modrm = code[1];
        int mod = (modrm >> 6) & 3;
        int rm = modrm & 7;
        int len = 2;
        if (mod == 1) len += 1;
        else if (mod == 2) len += 4;
        else if (mod == 0 && rm == 5) len += 4;
        return len;
    }
    // 0xE0-0xE3: loop instructions (2 bytes)
    if (b >= 0xE0 && b <= 0xE3) return 2;
    // 0xE4-0xE7: in/out imm8 (2 bytes)
    if (b == 0xE4 || b == 0xE5 || b == 0xE6 || b == 0xE7) return 2;
    // 0xE8-0xE9: call/jmp rel32 (5 bytes) — already handled above
    // 0xEA-0xEB: jmp far/rel8 — EA is far jmp (7 bytes: 2+4+segment)
    if (b == 0xEA) return 7;
    // 0xEC-0xEF: in/out dx (1 byte)
    if (b >= 0xEC && b <= 0xEF) return 1;
    // 0xF0-0xF3: lock/rep prefixes (1 byte each, followed by real instruction)
    if (b == 0xF0 || b == 0xF2 || b == 0xF3) {
        int len = x86_64_inst_len(code + 1);
        return len > 0 ? len + 1 : -1;
    }
    // 0xF4 = hlt, 0xF5 = cmc (1 byte)
    if (b == 0xF4 || b == 0xF5) return 1;
    // 0xF6-0xF7: test/not/neg/mul/div with ModRM
    if (b == 0xF6 || b == 0xF7) {
        uint8_t modrm = code[1];
        int mod = (modrm >> 6) & 3;
        int rm = modrm & 7;
        int reg = (modrm >> 3) & 7;
        int len = 2;
        if (mod == 1) len += 1;
        else if (mod == 2) len += 4;
        else if (mod == 0 && rm == 5) len += 4;
        // reg=0 (test) has imm: 1 byte for F6, 4 for F7
        if (reg == 0) len += (b == 0xF6) ? 1 : 4;
        return len;
    }
    // 0xF8-0xFD: flag operations (1 byte)
    if (b >= 0xF8 && b <= 0xFD) return 1;
    // 0xFE-0xFF: inc/dec/call/jmp with ModRM
    if (b == 0xFE || b == 0xFF) {
        uint8_t modrm = code[1];
        int mod = (modrm >> 6) & 3;
        int rm = modrm & 7;
        int len = 2;
        if (mod == 1) len += 1;
        else if (mod == 2) len += 4;
        else if (mod == 0 && rm == 5) len += 4;
        return len;
    }
    // Default for 1-byte opcodes without ModRM
    return 1;
}

// ---- state ----
static int g_hooked_func = 0;

typedef uint32_t (*CreateTexture2DFn)(void *device, const void *desc, const void *data, void **tex);
typedef uint32_t (*CreateTexture2DFn_ms)(void *device, const void *desc, const void *data, void **tex) __attribute__((ms_abi));

// ---- CreateTexture2D hook: prologue hook via mach_vm_protect + cache flush + trampoline ----
// We patch the C++ method D3D11Device::CreateTexture2D in D3DMetal.
static void *g_tex2d_target = NULL;
static void *g_tex2d_trampoline = NULL;
static int g_tex2d_saved = 0;
static void *g_tex2d_page_copy = NULL;
typedef uint32_t (*PresentFn_ms)(void *self, uint32_t sync, uint32_t flags) __attribute__((ms_abi));
typedef id (*StagingBackbufferFn_ms)(void *self) __attribute__((ms_abi));
static void *g_present_target = NULL;
static void *g_present_trampoline = NULL;
static int g_present_saved = 0;
static void *g_present_page_copy = NULL;
static StagingBackbufferFn_ms g_staging_bb = NULL;

// Trampoline for calling original CreateTexture2D
static void setup_tex2d_trampoline(void) {
    if (g_tex2d_trampoline) return;
    int total = g_tex2d_saved;
    size_t tramp_size = total + 16;
    mach_vm_allocate(mach_task_self(), (mach_vm_offset_t*)&g_tex2d_trampoline, tramp_size, VM_FLAGS_ANYWHERE);
    mach_vm_protect(mach_task_self(), (mach_vm_address_t)g_tex2d_trampoline, tramp_size, 0,
        VM_PROT_READ | VM_PROT_WRITE | VM_PROT_EXECUTE);
    // Copy saved prologue bytes (from page_copy, offset within page)
    size_t page = getpagesize();
    int off_in_page = (uintptr_t)g_tex2d_target & (page-1);
    memcpy(g_tex2d_trampoline, (uint8_t*)g_tex2d_page_copy + off_in_page, total);
    // jmp rel32 to target+total
    void *target_rest = (uint8_t*)g_tex2d_target + total;
    void *tramp_after = (uint8_t*)g_tex2d_trampoline + total;
    int32_t jmp_off = (int32_t)((uintptr_t)target_rest - (uintptr_t)tramp_after - 5);
    uint8_t *jmp_pos = (uint8_t*)tramp_after;
    jmp_pos[0] = 0xE9;
    memcpy(jmp_pos + 1, &jmp_off, 4);
    sys_icache_invalidate(g_tex2d_trampoline, tramp_size);
    ip_log("[imp] tex2d trampoline at %p (%d bytes + jmp to %p)\n", g_tex2d_trampoline, total, target_rest);
}

// Given a D3DMetal ID3D11Texture2D COM object, try to find the internal MTLTexture id.
// Crash-safe approach: pre-collect known MTLTexture subclasses and match the candidate's
// isa pointer against them, using mach_vm_read_overwrite for untrusted reads.
#define MAX_TEX_CLASSES 256
static Class g_tex_classes[MAX_TEX_CLASSES];
static int g_ntex_classes = 0;

static void collect_texture_classes(void) {
    g_ntex_classes = 0;
    unsigned int count = 0;
    Class *list = objc_copyClassList(&count);
    for (unsigned int i = 0; i < count && g_ntex_classes < MAX_TEX_CLASSES; i++) {
        Class c = list[i];
        const char *name = class_getName(c);
        if (name && strstr(name, "Texture")) {
            g_tex_classes[g_ntex_classes++] = c;
        }
    }
    free(list);
}

static int is_known_texture_isa(void *isa) {
    for (int i = 0; i < g_ntex_classes; i++)
        if ((void*)g_tex_classes[i] == isa) return 1;
    return 0;
}

// Scan a memory region (bounded, readable) for a field whose isa matches a known MTLTexture class.
// max_bytes is the span to scan from base. All reads go through mach_vm_read_overwrite for safety.
static id scan_for_mtl(void *base, int max_bytes, int depth, const char *tag) {
    if (!base) return nil;
    for (int off = 0; off <= max_bytes; off += 8) {
        void *candidate = NULL;
        mach_vm_size_t os1 = 0;
        kern_return_t kr1 = mach_vm_read_overwrite(mach_task_self(),
            (mach_vm_address_t)((uint8_t*)base + off), sizeof(void*), (mach_vm_address_t)&candidate, &os1);
        if (kr1 != KERN_SUCCESS) continue;
        if (!candidate) continue;
        if ((uintptr_t)candidate & 1) continue; // tagged
        void *isa = NULL;
        mach_vm_size_t outsize = 0;
        kern_return_t kr = mach_vm_read_overwrite(mach_task_self(),
            (mach_vm_address_t)candidate, sizeof(void*), (mach_vm_address_t)&isa, &outsize);
        if (kr != KERN_SUCCESS) continue;
        if (!isa || ((uintptr_t)isa & 1)) continue;
        if (is_known_texture_isa(isa)) {
            id obj = (__bridge id)candidate;
            uint32_t w = (uint32_t)[obj width], h = (uint32_t)[obj height];
            ip_log("[imp] MTL tex %s off=%d ptr=%p isa=%s %ux%u\n", tag, off, candidate,
                   class_getName((Class)isa), w, h);
            if (w >= 128 && w < 8192 && h >= 128) return obj;
        }
    }
    if (depth > 0) {
        // Recurse one level into pointer fields that look like heap memory
        int probes = 0;
        for (int off = 0; off <= max_bytes && probes < 16; off += 8, probes++) {
            void *candidate = NULL;
            mach_vm_size_t os1 = 0;
            kern_return_t kr1 = mach_vm_read_overwrite(mach_task_self(),
                (mach_vm_address_t)((uint8_t*)base + off), sizeof(void*), (mach_vm_address_t)&candidate, &os1);
            if (kr1 != KERN_SUCCESS) continue;
            if (!candidate) continue;
            if ((uintptr_t)candidate & 1) continue;
            if ((uintptr_t)candidate < 0x100000000ULL) continue; // must be high heap addr
            // Avoid pointing back into our own COM object region
            if ((uintptr_t)candidate >= (uintptr_t)base &&
                (uintptr_t)candidate < (uintptr_t)base + max_bytes + 0x10000) continue;
            id r = scan_for_mtl(candidate, 128, depth - 1, "L2");
            if (r) return r;
        }
    }
    return nil;
}

static id find_mtl_tex(void *com_obj) {
    if (!com_obj) return nil;
    collect_texture_classes(); // refresh - AGX texture classes appear lazily
    id direct = scan_for_mtl(com_obj, 256, 0, "C0");
    if (direct) return direct;
    return scan_for_mtl(com_obj, 128, 2, "L1");
}

// ---- D3DMTexture::CreateTexture hook (SysV convention, returns struct {id<MTLTexture>, fmt} in rax:rdx) ----
// The original returns TWO values: rax = MTLTexture, rdx = a pointer-sized second value
// (callers store it at +0x198, e.g. a format/global). We must preserve both.
typedef struct { uint64_t tex; uint64_t fmt; } CTResult;
typedef CTResult (*CreateTextureFn)(void *device, id desc, uint32_t fmt, uint8_t flag);

#define MAX_RECENT 128
static struct { id tex; uint32_t w, h, fmt; uint64_t seq; } g_recent[MAX_RECENT];
static int g_recent_head = 0;
static uint64_t g_tex_seq = 0;

#define MAX_D3D11_MAP 8192
static struct { void *d3d; id tex; } g_d3d11_map[MAX_D3D11_MAP];
static int g_d3d11_map_head = 0;

static void add_d3d11_map(void *d3d, id tex) {
    if (!nal_mode_active() || !d3d || !tex) return;
    pthread_mutex_lock(&g_map_lock);
    int i = g_d3d11_map_head % MAX_D3D11_MAP;
    if (g_d3d11_map[i].tex) [g_d3d11_map[i].tex release];
    g_d3d11_map[i].d3d = d3d;
    g_d3d11_map[i].tex = [tex retain];
    g_d3d11_map_head++;
    pthread_mutex_unlock(&g_map_lock);
}

static id lookup_d3d11_map(void *ptr) {
    if (!ptr) return nil;
    pthread_mutex_lock(&g_map_lock);
    id r = nil;
    int n = g_d3d11_map_head > MAX_D3D11_MAP ? MAX_D3D11_MAP : g_d3d11_map_head;
    for (int i = 1; i <= n; i++) {
        int idx = (g_d3d11_map_head - i + MAX_D3D11_MAP) % MAX_D3D11_MAP;
        if (g_d3d11_map[idx].d3d == ptr) { r = [g_d3d11_map[idx].tex retain]; break; }
    }
    pthread_mutex_unlock(&g_map_lock);
    return r;
}

static void *g_ct_target = NULL;
static void *g_ct_trampoline = NULL;
static int g_ct_saved = 0;
static void *g_ct_page_copy = NULL;

static void setup_ct_trampoline(void) {
    if (g_ct_trampoline) return;
    int total = g_ct_saved;
    size_t tramp_size = total + 16;
    mach_vm_allocate(mach_task_self(), (mach_vm_offset_t*)&g_ct_trampoline, tramp_size, VM_FLAGS_ANYWHERE);
    mach_vm_protect(mach_task_self(), (mach_vm_address_t)g_ct_trampoline, tramp_size, 0,
        VM_PROT_READ | VM_PROT_WRITE | VM_PROT_EXECUTE);
    size_t page = getpagesize();
    int off_in_page = (uintptr_t)g_ct_target & (page-1);
    memcpy(g_ct_trampoline, (uint8_t*)g_ct_page_copy + off_in_page, total);
    void *target_rest = (uint8_t*)g_ct_target + total;
    void *tramp_after = (uint8_t*)g_ct_trampoline + total;
    int32_t jmp_off = (int32_t)((uintptr_t)target_rest - (uintptr_t)tramp_after - 5);
    uint8_t *jmp_pos = (uint8_t*)tramp_after;
    jmp_pos[0] = 0xE9;
    memcpy(jmp_pos + 1, &jmp_off, 4);
    sys_icache_invalidate(g_ct_trampoline, tramp_size);
    ip_log("[imp] CTCreate trampoline at %p\n", g_ct_trampoline);
}

static CTResult my_CreateTexture(void *device, id desc, uint32_t fmt, uint8_t flag) {
    setup_ct_trampoline();
    CTResult r = ((CreateTextureFn)g_ct_trampoline)(device, desc, fmt, flag);
    if (r.tex) {
        id tex = (__bridge id)(void*)(uintptr_t)r.tex;
        uint32_t w = (uint32_t)[tex width], h = (uint32_t)[tex height];
        g_recent[g_recent_head % MAX_RECENT].tex = tex;
        g_recent[g_recent_head % MAX_RECENT].w = w;
        g_recent[g_recent_head % MAX_RECENT].h = h;
        g_recent[g_recent_head % MAX_RECENT].fmt = fmt;
        g_recent[g_recent_head % MAX_RECENT].seq = ++g_tex_seq;
        g_recent_head++;
        if (w >= 1024 && h >= 1024) {
            ip_log("[imp] CTCreate %p %ux%u fmt=%x isa=%s\n", tex, w, h, fmt,
                   class_getName(object_getClass(tex)));
        }
    }
    return r;
}

static id lookup_recent(uint32_t w, uint32_t h) {
    int n = g_recent_head > MAX_RECENT ? MAX_RECENT : g_recent_head;
    for (int i = 1; i <= n; i++) {
        int idx = (g_recent_head - i + MAX_RECENT) % MAX_RECENT;
        if (g_recent[idx].tex && g_recent[idx].w == w && g_recent[idx].h == h)
            return g_recent[idx].tex;
    }
    return nil;
}

// Our CreateTexture2D hook - D3DMetal uses MS x64 (COM convention, prologue saves rdi/rsi)
__attribute__((ms_abi))
static uint32_t my_CreateTexture2D_vtable(void *device, const void *desc, const void *data, void **tex) {
    write(STDERR_FILENO, "[imp] CreateTexture2D called\n", 29);
    setup_tex2d_trampoline();
    write(STDERR_FILENO, "[imp] calling trampoline...\n", 28);
    uint32_t hr = ((CreateTexture2DFn_ms)g_tex2d_trampoline)(device, desc, data, tex);
    char dbg[128]; int dbgl = snprintf(dbg, sizeof(dbg), "[imp] hr=0x%x tex=%p *tex=%p\n", hr, tex, tex ? *tex : 0);
    write(STDERR_FILENO, dbg, dbgl);
    if ((hr & 0x80000000) == 0 && tex && *tex) {
        uint32_t w = *(const uint32_t*)desc;
        uint32_t h = *(const uint32_t*)((const uint8_t*)desc + 4);
        if (w >= 128 && h >= 128) {
            ip_log("[imp] CreateTexture2D tex=%p %ux%u flags=%x\n", *tex, w, h,
                   *(const uint32_t*)((const uint8_t*)desc + 24));
            // Primary: match MTLTexture captured by the D3DMTexture::CreateTexture hook
            id mtlTex = lookup_recent(w, h);
            if (!mtlTex) {
                // Fallback: scan the COM object structure
                mtlTex = find_mtl_tex(*tex);
            }
            if (mtlTex) {
                ip_log("[imp] Found MTLTexture=%p\n", mtlTex);
                add_d3d11_map(*tex, mtlTex);
                int cand = add_candidate(mtlTex, (uint32_t)[mtlTex width], (uint32_t)[mtlTex height],
                                         [mtlTex arrayLength] ?: 1, [mtlTex pixelFormat]);
                if (cand >= 0) ip_log("[imp] CAND via CreateTexture2D %d %p %ux%u slices=%lu fmt=%lu\n",
                                      cand, (void *)mtlTex, (unsigned long)[mtlTex width],
                                      (unsigned long)[mtlTex height], (unsigned long)[mtlTex arrayLength],
                                      (unsigned long)[mtlTex pixelFormat]);
    uint32_t tw = g_cfg_w ? g_cfg_w : 1824;
    uint32_t th = g_cfg_h ? g_cfg_h : 1920;
    if (!g_captured && h == th && w >= tw - 16 && w <= tw + 16) {

                    ip_log("[imp] MATCH! Render target texture!\n");
                    g_rt_tex = mtlTex;
                    g_capture_idx = add_candidate(mtlTex, (uint32_t)[mtlTex width], (uint32_t)[mtlTex height],
                                                   [mtlTex arrayLength] ?: 1, [mtlTex pixelFormat]);
                    if (nal_mode_active()) {
                        int ne = nal_eye();
                        g_src_sbs = ne > 0 && w == (uint32_t)ne * 2 && h == (uint32_t)ne;
                        for (int e = 0; e < 2; e++) {
                            g_src_x[e] = (g_src_sbs && e) ? (uint32_t)ne : 0;
                            g_src_y[e] = 0;
                            g_src_w[e] = g_src_sbs ? (uint32_t)ne : w;
                            g_src_h[e] = g_src_sbs ? (uint32_t)ne : h;
                            g_src_sub[e] = 0;
                            g_src_explicit[e] = 0;
                        }
                    }
                    setup_capture(w, h);
                }
            }
        }
    }
    return hr;
}

static void setup_present_trampoline(void) {
    if (g_present_trampoline) return;
    int total = g_present_saved;
    size_t tramp_size = (size_t)total + 16;
    mach_vm_allocate(mach_task_self(), (mach_vm_offset_t*)&g_present_trampoline, tramp_size, VM_FLAGS_ANYWHERE);
    mach_vm_protect(mach_task_self(), (mach_vm_address_t)g_present_trampoline, tramp_size, 0,
        VM_PROT_READ | VM_PROT_WRITE | VM_PROT_EXECUTE);
    size_t page = getpagesize();
    int off_in_page = (uintptr_t)g_present_target & (page - 1);
    memcpy(g_present_trampoline, (uint8_t*)g_present_page_copy + off_in_page, (size_t)total);
    void *target_rest = (uint8_t*)g_present_target + total;
    void *tramp_after = (uint8_t*)g_present_trampoline + total;
    int32_t jmp_off = (int32_t)((uintptr_t)target_rest - (uintptr_t)tramp_after - 5);
    uint8_t *jmp = (uint8_t*)tramp_after;
    jmp[0] = 0xE9;
    memcpy(jmp + 1, &jmp_off, 4);
    sys_icache_invalidate(g_present_trampoline, tramp_size);
    ip_log("[imp] Present trampoline at %p (%d bytes)\n", g_present_trampoline, total);
}

__attribute__((ms_abi))
static uint32_t my_DXGIPresent(void *self, uint32_t sync, uint32_t flags) {
    setup_present_trampoline();
    uint32_t hr = ((PresentFn_ms)g_present_trampoline)(self, sync, flags);
    if (!g_staging_bb) return hr;
    id tex = g_staging_bb(self);
    if (!tex) return hr;
    uint32_t w = (uint32_t)[tex width], h = (uint32_t)[tex height];
    int idx = add_candidate(tex, w, h, [tex arrayLength] ?: 1, [tex pixelFormat]);
    if (idx >= 0) {
        ip_log("[imp] PRESENT BB %d %p %ux%u slices=%lu fmt=%lu\n", idx, (void *)tex, w, h,
               (unsigned long)[tex arrayLength], (unsigned long)[tex pixelFormat]);
        g_rt_tex = tex;
        g_capture_idx = idx;
        g_render_copy = 0;
        if (!g_captured) setup_capture(w, h);
    }
    return hr;
}

// ---- Install CreateTexture2D prologue hook ----
static void install_hook(void) {
    if (g_hooked_func || g_tex2d_target) return;
    uint32_t count = _dyld_image_count();
    for (uint32_t i = 0; i < count; i++) {
        const char *name = _dyld_get_image_name(i);
        if (!name || !strstr(name, "D3DMetal")) continue;
        void *handle = dlopen(name, RTLD_NOLOAD | RTLD_LOCAL);
        if (!handle) continue;
        void *target = dlsym(handle, "_ZN11D3D11Device15CreateTexture2DEPK20D3D11_TEXTURE2D_DESCPK22D3D11_SUBRESOURCE_DATAPP15ID3D11Texture2D");
        void *ctarget = dlsym(handle, "_ZN11D3DMTexture13CreateTextureEP10D3DMDeviceP20MTLTextureDescriptor11DXGI_FORMATb");
        void *csrtarget = dlsym(handle, "_ZN18D3D11DeviceContext21CopySubresourceRegionEP14ID3D11ResourcejjjjS1_jPK9D3D11_BOX");
        if (!target) continue;

        if (csrtarget) {
            const uint8_t *cb = (const uint8_t*)csrtarget;
            ip_log("[imp] CSR target=%p prologue=%02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x\n",
                   csrtarget, cb[0], cb[1], cb[2], cb[3], cb[4], cb[5], cb[6], cb[7],
                   cb[8], cb[9], cb[10], cb[11], cb[12], cb[13], cb[14], cb[15]);
        }
        ip_log("[imp] Found CreateTexture2D at %p\n", target);
        g_tex2d_target = target;
        g_hooked_func = 1;

        if (ctarget) {
            ip_log("[imp] Found D3DMTexture::CreateTexture at %p\n", ctarget);
            g_ct_target = ctarget;
        }

        // Decode prologue (>= 12 bytes for mov rax,imm64; jmp rax)
        const uint8_t *code = (const uint8_t*)target;
        int total = 0;
        while (total < 12) {
            int len = x86_64_inst_len(code + total);
            if (len < 1 || len > 15 || total + len > 32) return;
            total += len;
        }
        g_tex2d_saved = total;
        ip_log("[imp] Saved %d bytes of prologue\n", total);

        // Build hook code
        uint8_t hook_code[32];
        uint64_t addr = (uintptr_t)my_CreateTexture2D_vtable;
        memset(hook_code, 0x90, sizeof(hook_code));
        hook_code[0] = 0x48; hook_code[1] = 0xB8;
        memcpy(hook_code + 2, &addr, 8);
        hook_code[10] = 0xFF; hook_code[11] = 0xE0;

        // Save page and install hook
        size_t page = getpagesize();
        void *vpage = (void*)((uintptr_t)target & ~(page-1));
        mach_vm_allocate(mach_task_self(), (mach_vm_offset_t*)&g_tex2d_page_copy, page, VM_FLAGS_ANYWHERE);
        memcpy(g_tex2d_page_copy, vpage, page);

        mach_vm_protect(mach_task_self(), (mach_vm_address_t)vpage, page, 0,
            VM_PROT_READ | VM_PROT_WRITE | VM_PROT_EXECUTE);
        memcpy(target, hook_code, total);
        sys_icache_invalidate(target, total);
        mach_vm_protect(mach_task_self(), (mach_vm_address_t)vpage, page, 0,
            VM_PROT_READ | VM_PROT_EXECUTE);

        ip_log("[imp] CreateTexture2D hook installed\n");

        if (g_ct_target) {
            // Install the D3DMTexture::CreateTexture hook the same way
            const uint8_t *ccode = (const uint8_t*)g_ct_target;
            int ctotal = 0;
            while (ctotal < 12) {
                int len = x86_64_inst_len(ccode + ctotal);
                if (len < 1 || len > 15 || ctotal + len > 32) return;
                ctotal += len;
            }
            g_ct_saved = ctotal;
            ip_log("[imp] CTCreate saved %d bytes of prologue\n", ctotal);

            uint8_t chook[32];
            uint64_t caddr = (uintptr_t)my_CreateTexture;
            memset(chook, 0x90, sizeof(chook));
            chook[0] = 0x48; chook[1] = 0xB8;
            memcpy(chook + 2, &caddr, 8);
            chook[10] = 0xFF; chook[11] = 0xE0;

            void *cvpage = (void*)((uintptr_t)g_ct_target & ~(page-1));
            mach_vm_allocate(mach_task_self(), (mach_vm_offset_t*)&g_ct_page_copy, page, VM_FLAGS_ANYWHERE);
            memcpy(g_ct_page_copy, cvpage, page);

            mach_vm_protect(mach_task_self(), (mach_vm_address_t)cvpage, page, 0,
                VM_PROT_READ | VM_PROT_WRITE | VM_PROT_EXECUTE);
            memcpy(g_ct_target, chook, ctotal);
            sys_icache_invalidate(g_ct_target, ctotal);
            mach_vm_protect(mach_task_self(), (mach_vm_address_t)cvpage, page, 0,
                VM_PROT_READ | VM_PROT_EXECUTE);

            ip_log("[imp] D3DMTexture::CreateTexture hook installed\n");
        }

        if (0 && csrtarget) {
            void *present_target = dlsym(handle, "_ZN13DXGISwapChain7PresentEjj");
            void *staging = dlsym(handle, "_ZN13DXGISwapChain20GetStagingBackbufferEv");
            if (present_target && staging) {
                ip_log("[imp] Found DXGISwapChain::Present at %p\n", present_target);
                ip_log("[imp] Found GetStagingBackbuffer at %p\n", staging);
                g_staging_bb = (StagingBackbufferFn_ms)staging;
                g_present_target = present_target;
                const uint8_t *pcode = (const uint8_t*)g_present_target;
                int ptotal = 0;
                while (ptotal < 12) {
                    int len = x86_64_inst_len(pcode + ptotal);
                    if (len < 1 || len > 15 || ptotal + len > 32) return;
                    ptotal += len;
                }
                g_present_saved = ptotal;
                uint8_t phook[32];
                uint64_t paddr = (uintptr_t)my_DXGIPresent;
                memset(phook, 0x90, sizeof(phook));
                phook[0] = 0x48; phook[1] = 0xB8;
                memcpy(phook + 2, &paddr, 8);
                phook[10] = 0xFF; phook[11] = 0xE0;
                void *pvpage = (void*)((uintptr_t)g_present_target & ~(page-1));
                mach_vm_allocate(mach_task_self(), (mach_vm_offset_t*)&g_present_page_copy, page, VM_FLAGS_ANYWHERE);
                memcpy(g_present_page_copy, pvpage, page);
                mach_vm_protect(mach_task_self(), (mach_vm_address_t)pvpage, page, 0,
                    VM_PROT_READ | VM_PROT_WRITE | VM_PROT_EXECUTE);
                memcpy(g_present_target, phook, ptotal);
                sys_icache_invalidate(g_present_target, ptotal);
                mach_vm_protect(mach_task_self(), (mach_vm_address_t)pvpage, page, 0,
                    VM_PROT_READ | VM_PROT_EXECUTE);
                ip_log("[imp] DXGISwapChain::Present hook installed\n");
            }
        }
        return;
    }
}

// ---- dyld callback ----
static void image_handler(const struct mach_header *mh, intptr_t slide) {
    if (g_hooked_func) return;
    install_hook();
}

// ---- Initial setup ----
static void setup_hooks(void) {
    install_hook();
    _dyld_register_func_for_add_image(image_handler);
}

// ---- ObjC hooks ----
#define MAX_HOOKS 16
static struct { Class cls; id (*orig)(id, SEL, ...); SEL sel; } g_hooks[MAX_HOOKS];
static int g_nhooks = 0;

static void* find_orig(Class c, SEL s) {
    for (int i = 0; i < g_nhooks; i++)
        if (g_hooks[i].cls == c && g_hooks[i].sel == s) return g_hooks[i].orig;
    return NULL;
}

static id imp_newTexDesc(id self, SEL _cmd, id desc) {
    void *orig = find_orig(object_getClass(self), _cmd);
    if (!orig) return nil;
    id (*fn)(id, SEL, id) = orig;
    id tex = fn(self, _cmd, desc);
    if (!tex) return nil;
    uint32_t w = (uint32_t)[tex width], h = (uint32_t)[tex height];
    if (g_tex_logged < 120 && w >= 512 && h >= 512) {
        g_tex_logged++;
        ip_log("[imp] TEX %ux%u slices=%lu fmt=%lu usage=%llu type=%lu sample=%lu opts=%llu\n",
               w, h, (unsigned long)[tex arrayLength], (unsigned long)[tex pixelFormat],
               (unsigned long long)[tex usage], (unsigned long)[tex textureType],
               (unsigned long)[tex sampleCount], (unsigned long long)[desc usage]);
    }
    uint32_t tw = g_cfg_w ? g_cfg_w : 1024;
    uint32_t th = g_cfg_h ? g_cfg_h : 1024;
    NSUInteger slices = (NSUInteger)[tex arrayLength];
    NSUInteger fmt = (NSUInteger)[tex pixelFormat];
    BOOL color = (fmt == 70 || fmt == 71 || fmt == 80 || fmt == 81 || fmt == 115 || fmt == 25 || fmt == 54);
    BOOL eye_array = (slices >= 2 && h == th && w >= tw - 16 && w <= tw + 16);
    BOOL single_color = (slices == 1 && convertible_fmt(fmt));
    if (color && w >= 512 && h >= 512 && (eye_array || single_color)) {
        add_candidate(tex, w, h, slices, fmt);
        if (!g_captured && eye_array) {
            IOSurfaceID io_id = 0;
            if ([tex respondsToSelector:@selector(iosurface)]) {
                IOSurfaceRef io = (__bridge IOSurfaceRef)[tex performSelector:@selector(iosurface)];
                if (io) io_id = (uint32_t)IOSurfaceGetID(io);
            }
            ip_log("[imp] RT %ux%u slices=%lu fmt=%lu usage=%llu type=%lu io=%u cls=%s\n",
                   w, h, (unsigned long)slices, (unsigned long)fmt,
                   (unsigned long long)[tex usage], (unsigned long)[tex textureType],
                   io_id, class_getName(object_getClass(self)));
            g_rt_tex = tex;
            g_capture_idx = g_ncands - 1;
            if (nal_mode_active()) {
                int ne = nal_eye();
                g_src_sbs = ne > 0 && w == (uint32_t)ne * 2 && h == (uint32_t)ne;
                for (int e = 0; e < 2; e++) {
                    g_src_x[e] = (g_src_sbs && e) ? (uint32_t)ne : 0;
                    g_src_y[e] = 0;
                    g_src_w[e] = g_src_sbs ? (uint32_t)ne : w;
                    g_src_h[e] = g_src_sbs ? (uint32_t)ne : h;
                    g_src_sub[e] = 0;
                    g_src_explicit[e] = 0;
                }
            }
            setup_capture(w, h);
        }
    }
    return tex;
}

static void patch_chain(Class c, SEL sel, IMP impl) {
    while (c) {
        Method m = class_getInstanceMethod(c, sel);
        if (!m) { c = class_getSuperclass(c); continue; }
        if (g_nhooks < MAX_HOOKS && !find_orig(c, sel)) {
            g_hooks[g_nhooks].cls = c;
            g_hooks[g_nhooks].sel = sel;
            g_hooks[g_nhooks].orig = (id(*)(id,SEL,...))method_getImplementation(m);
            class_replaceMethod(c, sel, impl, method_getTypeEncoding(m));
            ip_log("[imp] hooked %s on %s\n", sel_getName(sel), class_getName(c));
            g_nhooks++;
        }
        c = class_getSuperclass(c);
    }
}

// ---- Constructor ----
__attribute__((constructor))
static void imp_init(void) {
    /* wineserver inherits the environment of wine but never renders: it stays out */
    if (strcmp(getprogname(), "wineserver") == 0) return;
    { /* Publish our direct-apply address for the runtime DLL (same process, PE side reads it). */
        const char *wp = getenv("WINEPREFIX");
        if (wp) {
            char path[1024];
            snprintf(path, sizeof(path), "%s/drive_c/questvrbridge/vrmin_direct.txt", wp);
            FILE *af = fopen(path, "wb");
            if (af) { fprintf(af, "%llx\n%llx\nvk\n", (unsigned long long)(uintptr_t)&vrmin_set_sources2, (unsigned long long)(uintptr_t)&vrmin_wait_frame_slot); fclose(af); }
        }
    }
    ip_log("[imp] LOADED imp-patch interposer v2(CreateTexture2D)\n");
    reload_nal_config();
    ip_log("[imp] NAL mode %s\n", nal_mode_active() ? "on" : "off");
    start_source_listener();
    g_capture_override = -1;
    id<MTLDevice> d = MTLCreateSystemDefaultDevice();
    if (!d) return;
    Class realCls = object_getClass(d);
    ip_log("[imp] device class = %s\n", class_getName(realCls));
    patch_chain(realCls, @selector(newTextureWithDescriptor:), (IMP)imp_newTexDesc);
    ip_log("[imp] hooked %d method(s)\n", g_nhooks);
    collect_texture_classes();
    // Install hook immediately (page-remap avoids Rosetta code-page issues).
    setup_hooks();
    query_config_from_bridge();
    dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_HIGH, 0), ^{ capture_loop(); });
    ip_log("[imp] init done\n");
}
