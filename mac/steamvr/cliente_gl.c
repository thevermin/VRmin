/*
 * VRmin: el cliente de SteamVR para juegos de OpenGL (Google Earth VR), dentro de Wine en la Mac.
 *
 * El juego carga este vrclient_x64.dll (variable VR_OVERRIDE, solo para ese juego: ver jugar.sh) y este carga el de
 * verdad, el de SteamVR (VRMIN_STEAMVR). Todo lo contesta SteamVR; acá solo se arregla lo que falta en la Mac:
 *  - el contexto y los shaders viejos de OpenGL, y el wininet de Wine (../openxr/juego_gl.h)
 *  - la imagen: SteamVR abre las texturas de OpenGL con WGL_NV_DX_interop, que Wine no tiene en la Mac. En
 *    IVRCompositor::Submit se pasan a una textura de Direct3D 11, que SteamVR sí recibe, en el mismo cuadro
 *  - el tiempo libre: Earth usa el que sobra de cada cuadro (GetFrameTimeRemaining) para cargar el mapa. SteamVR no sabe
 *    lo que tarda pasar la imagen ni que las llamadas de OpenGL son más lentas en la Mac, y le ofrecía el cuadro entero
 *  - la memoria: Earth le da al mapa toda la que esté libre menos 2 GB (de 1 a 8 GB), pensando en una PC, donde la placa
 *    tiene la suya. En la Mac es una sola para todo: la llenaba y la Mac entera se congelaba dos minutos
 *  - Earth solo hace caso a los controles si el visor y los controles dicen «Rift»
 * No se cambia ningún archivo del juego ni de SteamVR. Registro: C:\questvrbridge\cliente_gl.log
 *
 * Compilar: x86_64-w64-mingw32-gcc -O2 -shared -o cliente_gl/bin/vrclient_x64.dll cliente_gl.c -ld3d11 -ldxguid -lopengl32
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/wglext.h>

static FILE *g_logf;
static void logmsg(const char *fmt, ...) {
    if (!g_logf) return;
    va_list ap; va_start(ap, fmt); vfprintf(g_logf, fmt, ap); va_end(ap);
    fputc('\n', g_logf); fflush(g_logf);
}
#include "../openxr/juego_gl.h"

/* ---- La imagen: textura de OpenGL → textura de Direct3D 11 ---- */
typedef struct { void *handle; int type, space; } Textura;          /* vr::Texture_t */
typedef struct { float uMin, vMin, uMax, vMax; } Bordes;             /* vr::VRTextureBounds_t */
enum { DIRECTX = 0, OPENGL = 1, RENDERBUFFER = 0x02, CON_POSE = 0x08 };
typedef int (*PFN_Submit)(void *self, int ojo, const Textura *t, const Bordes *b, int flags);
static PFN_Submit o_Submit;

static ID3D11Device *g_dev;
static ID3D11DeviceContext *g_ctx;
static HGLRC g_rc;   /* el contexto donde se crearon los objetos de OpenGL */
static PFNGLBLITFRAMEBUFFERPROC p_Blit;
static PFNGLFRAMEBUFFERRENDERBUFFERPROC p_FbRb;
static PFNGLGETRENDERBUFFERPARAMETERIVPROC p_RbParam;
static PFNGLBINDRENDERBUFFERPROC p_BindRb;
static PFNGLCHECKFRAMEBUFFERSTATUSPROC p_FbStatus;
static GLuint g_fbo[2];
/* Cada ojo: leyendo = la placa ya está pasando su imagen a la memoria; se la recoge cuando están los dos (así la espera es
 * una sola por cuadro y no una por ojo). t, pose y flags: lo que hay que decirle a SteamVR. */
static struct { GLuint gl, pbo; ID3D11Texture2D *dx; int w, h, leyendo, flags; struct { Textura t; float pose[12]; } sub; } g_ojo[2];

static double ms(void) { LARGE_INTEGER c, f; QueryPerformanceCounter(&c); QueryPerformanceFrequency(&f); return c.QuadPart * 1000. / f.QuadPart; }
/* Dónde se va el tiempo (cada 10 s, al registro): lo que hace el juego entre recibir la posición y mandar la imagen, y
 * cuánto de eso son las llamadas de OpenGL que pueden trabarse mientras carga */
enum { T_JUEGO, T_TEXTURA, T_SHADER, T_BUFFER, T_MOSTRAR, T_PASAR, T_ESPERAR, T_STEAMVR, T_CUANTOS };
static struct { double suma[T_CUANTOS], peor[T_CUANTOS], desde, posicion; int ojos; } g_t;
static void contar(int que, double desde) { double d = ms() - desde; g_t.suma[que] += d; if (d > g_t.peor[que]) g_t.peor[que] = d; }

static int preparar(void) {
    HGLRC rc = wglGetCurrentContext();
    if (!rc || !gl_load() || !gl_load_ext()) return 0;
    if (!g_dev) {
        HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &g_dev, NULL, &g_ctx);
        if (FAILED(hr)) { logmsg("Direct3D 11 no abre: 0x%08lx", hr); g_dev = NULL; return 0; }
    }
    if (rc == g_rc) return 1;
    PROC p;
#define PEDIR(v, n) do { p = wglGetProcAddress(n); if (!p) { logmsg("OpenGL: falta %s", n); return 0; } memcpy(&v, &p, sizeof p); } while (0)
    PEDIR(p_Blit, "glBlitFramebuffer"); PEDIR(p_FbRb, "glFramebufferRenderbuffer"); PEDIR(p_BindRb, "glBindRenderbuffer");
    PEDIR(p_RbParam, "glGetRenderbufferParameteriv"); PEDIR(p_FbStatus, "glCheckFramebufferStatus");
#undef PEDIR
    gl.GenFramebuffers(2, g_fbo);
    for (int i = 0; i < 2; i++) { g_ojo[i].w = g_ojo[i].h = g_ojo[i].leyendo = 0; g_ojo[i].gl = 0; gl.GenBuffers(1, &g_ojo[i].pbo); }
    g_rc = rc;
    return 1;
}

static int textura_ojo(int o, int w, int h) {
    if (g_ojo[o].w == w && g_ojo[o].h == h) return 1;
    if (g_ojo[o].dx) { ID3D11Texture2D_Release(g_ojo[o].dx); g_ojo[o].dx = NULL; }
    if (g_ojo[o].gl) gl.DeleteTextures(1, &g_ojo[o].gl);
    g_ojo[o].w = 0;
    D3D11_TEXTURE2D_DESC d = { (UINT)w, (UINT)h, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, { 1, 0 }, D3D11_USAGE_DEFAULT,
                               D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0, 0 };
    HRESULT hr = ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &g_ojo[o].dx);
    if (FAILED(hr)) { logmsg("No se pudo crear la textura de %dx%d: 0x%08lx", w, h, hr); return 0; }
    GLint antes; gl.GetIntegerv(GL_TEXTURE_BINDING_2D, &antes);
    gl.GenTextures(1, &g_ojo[o].gl); gl.BindTexture(GL_TEXTURE_2D, g_ojo[o].gl);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    gl.BindTexture(GL_TEXTURE_2D, (GLuint)antes);
    g_ojo[o].w = w; g_ojo[o].h = h;
    return 1;
}

/* Empieza a pasar la parte de este ojo, con la primera fila arriba (OpenGL las guarda desde abajo). Devuelve 1 si va. */
static int copiar(int o, GLuint tex, const Bordes *b, int flags) {
    GLint w = 0, h = 0, antes;
    if (flags & RENDERBUFFER) {
        gl.GetIntegerv(GL_RENDERBUFFER_BINDING, &antes); p_BindRb(GL_RENDERBUFFER, tex);
        p_RbParam(GL_RENDERBUFFER, GL_RENDERBUFFER_WIDTH, &w); p_RbParam(GL_RENDERBUFFER, GL_RENDERBUFFER_HEIGHT, &h);
        p_BindRb(GL_RENDERBUFFER, (GLuint)antes);
    } else {
        gl.GetIntegerv(GL_TEXTURE_BINDING_2D, &antes); gl.BindTexture(GL_TEXTURE_2D, tex);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w); glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
        gl.BindTexture(GL_TEXTURE_2D, (GLuint)antes);
    }
    int x0 = 0, x1 = w, y0 = 0, y1 = h;
    if (b) { x0 = (int)(b->uMin * w + .5f); x1 = (int)(b->uMax * w + .5f); y0 = (int)(b->vMin * h + .5f); y1 = (int)(b->vMax * h + .5f); }
    int cw = abs(x1 - x0), ch = abs(y1 - y0);
    if (!cw || !ch || !textura_ojo(o, cw, ch)) return 0;

    GLint rfb, dfb, pbo, unpack[4];
    static const GLenum paquete[4] = { GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH, GL_PACK_SKIP_ROWS, GL_PACK_SKIP_PIXELS };
    gl.GetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &rfb); gl.GetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &dfb);
    gl.GetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pbo);
    for (int i = 0; i < 4; i++) { gl.GetIntegerv(paquete[i], &unpack[i]); gl.PixelStorei(paquete[i], i ? 0 : 4); }
    GLboolean recorte = glIsEnabled(GL_SCISSOR_TEST), srgb = glIsEnabled(GL_FRAMEBUFFER_SRGB);
    if (recorte) glDisable(GL_SCISSOR_TEST);
    if (srgb) glDisable(GL_FRAMEBUFFER_SRGB);

    gl.BindFramebuffer(GL_READ_FRAMEBUFFER, g_fbo[0]); gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, g_fbo[1]);
    if (flags & RENDERBUFFER) p_FbRb(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, tex);
    else gl.FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    gl.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_ojo[o].gl, 0);
    int ok = p_FbStatus(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE && p_FbStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (ok) {
        p_Blit(x0, y1, x1, y0, 0, 0, cw, ch, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        gl.BindFramebuffer(GL_READ_FRAMEBUFFER, g_fbo[1]);
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER, g_ojo[o].pbo);
        gl.BufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)cw * ch * 4, NULL, GL_STREAM_READ);
        gl.ReadPixels(0, 0, cw, ch, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glFlush();   /* (que la placa empiece ya, mientras el juego sigue con el otro ojo) */
    }
    gl.BindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)pbo);
    for (int i = 0; i < 4; i++) gl.PixelStorei(paquete[i], unpack[i]);
    gl.BindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)rfb); gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)dfb);
    if (recorte) glEnable(GL_SCISSOR_TEST);
    if (srgb) glEnable(GL_FRAMEBUFFER_SRGB);
    return ok;
}

/* Recoge lo que se estaba pasando y se lo da a SteamVR. Siempre en el mismo cuadro: uno más tarde ya no correspondería a
 * la posición de la cabeza que SteamVR le dio al juego. */
static int entregar(void *self) {
    static LONG errores; static int primera;
    int peor = 0;
    for (int o = 0; o < 2; o++) if (g_ojo[o].leyendo) {
        double t0 = ms();
        GLint antes; gl.GetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &antes);
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER, g_ojo[o].pbo);
        void *px = gl.MapBufferRange(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr)g_ojo[o].w * g_ojo[o].h * 4, GL_MAP_READ_BIT);
        if (px) ID3D11DeviceContext_UpdateSubresource(g_ctx, (ID3D11Resource *)g_ojo[o].dx, 0, NULL, px, (UINT)g_ojo[o].w * 4, 0);
        gl.UnmapBuffer(GL_PIXEL_PACK_BUFFER);
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)antes);
        g_ojo[o].leyendo = 0;
        contar(T_ESPERAR, t0);
        g_ojo[o].sub.t.handle = g_ojo[o].dx; g_ojo[o].sub.t.type = DIRECTX;
        t0 = ms();
        int r = px ? o_Submit(self, o, &g_ojo[o].sub.t, NULL, g_ojo[o].flags & ~RENDERBUFFER) : 101;   /* 101: RequestFailed */
        contar(T_STEAMVR, t0);
        if (r && InterlockedIncrement(&errores) <= 5) logmsg("SteamVR no recibió la imagen del ojo %d: error %d", o, r);
        if (r) peor = r;
        if (!primera) { primera = 1; logmsg("Primera imagen: %dx%d por ojo, respuesta de SteamVR %d", g_ojo[o].w, g_ojo[o].h, r); }
        g_t.ojos++;
    }
    return peor;
}

static int h_Submit(void *self, int ojo, const Textura *t, const Bordes *b, int flags) {
    if (!t || t->type != OPENGL || ojo < 0 || ojo > 1) return o_Submit(self, ojo, t, b, flags);
    static LONG fallas;
    double t0 = ms();
    if (g_t.posicion) { contar(T_JUEGO, g_t.posicion); g_t.posicion = 0; }
    int listo = preparar(), r = 0;
    if (listo && g_ojo[ojo].leyendo) r = entregar(self);   /* (el juego mandó dos veces el mismo ojo) */
    if (!listo || !copiar(ojo, (GLuint)(uintptr_t)t->handle, b, flags)) {
        if (InterlockedIncrement(&fallas) <= 5) logmsg("No se pudo pasar la imagen del ojo %d (textura %u, opciones 0x%x)", ojo, (unsigned)(uintptr_t)t->handle, flags);
        return o_Submit(self, ojo, t, b, flags);
    }
    memcpy(&g_ojo[ojo].sub, t, flags & CON_POSE ? sizeof g_ojo[ojo].sub : sizeof *t);   /* (con Submit_TextureWithPose, la pose sigue a la textura) */
    g_ojo[ojo].flags = flags; g_ojo[ojo].leyendo = 1;
    contar(T_PASAR, t0);
    if (g_ojo[!ojo].leyendo) r = entregar(self);
    if (!g_t.desde) g_t.desde = t0;
    else if (t0 - g_t.desde > 10000) {
        double c = g_t.ojos > 1 ? g_t.ojos / 2. : 1;
        logmsg("Imágenes: %.1f cuadros/s · ms por cuadro (y la vez más larga): juego %.1f (%.0f) · de eso, texturas %.1f (%.0f), shaders %.1f (%.0f), buffers %.1f (%.0f) · "
               "mostrar %.1f (%.0f) · pasar %.1f (%.0f) · esperar a la placa %.1f (%.0f) · SteamVR %.1f (%.0f)", c * 1000 / (t0 - g_t.desde),
#define T(q) g_t.suma[q] / c, g_t.peor[q]
               T(T_JUEGO), T(T_TEXTURA), T(T_SHADER), T(T_BUFFER), T(T_MOSTRAR), T(T_PASAR), T(T_ESPERAR), T(T_STEAMVR));
#undef T
        memset(&g_t, 0, sizeof g_t); g_t.desde = t0;
    }
    return r;
}

typedef int (*PFN_Posiciones)(void *self, void *a, uint32_t na, void *b, uint32_t nb);
static PFN_Posiciones o_Posiciones;
static int h_Posiciones(void *self, void *a, uint32_t na, void *b, uint32_t nb) {
    if (g_rc && g_rc == wglGetCurrentContext()) entregar(self);   /* (si mandó un solo ojo) */
    int r = o_Posiciones(self, a, na, b, nb);
    g_t.posicion = ms();
    return r;
}
/* El tiempo libre de este cuadro, en segundos. 5 ms: lo que Earth puede cargar por cuadro en la Mac sin perder el ritmo. */
typedef float (*PFN_Libre)(void *self);
static PFN_Libre o_Libre;
static float h_Libre(void *self) { float f = o_Libre(self); return f < .005f ? f : .005f; }

/* Las llamadas de OpenGL del juego, medidas */
#define MEDIR(que, nombre, params, args) \
    static void (APIENTRY *m_##nombre) params; \
    static void APIENTRY h_##nombre params { double t0 = ms(); m_##nombre args; contar(que, t0); }
MEDIR(T_TEXTURA, glTexImage2D, (GLenum a, GLint b, GLint c, GLsizei d, GLsizei e, GLint f, GLenum g, GLenum h, const void *i), (a, b, c, d, e, f, g, h, i))
MEDIR(T_TEXTURA, glTexSubImage2D, (GLenum a, GLint b, GLint c, GLint d, GLsizei e, GLsizei f, GLenum g, GLenum h, const void *i), (a, b, c, d, e, f, g, h, i))
MEDIR(T_TEXTURA, glCompressedTexImage2D, (GLenum a, GLint b, GLenum c, GLsizei d, GLsizei e, GLint f, GLsizei g, const void *h), (a, b, c, d, e, f, g, h))
MEDIR(T_TEXTURA, glCompressedTexSubImage2D, (GLenum a, GLint b, GLint c, GLint d, GLsizei e, GLsizei f, GLenum g, GLsizei h, const void *i), (a, b, c, d, e, f, g, h, i))
MEDIR(T_TEXTURA, glGenerateMipmap, (GLenum a), (a))
MEDIR(T_BUFFER, glBufferData, (GLenum a, GLsizeiptr b, const void *c, GLenum d), (a, b, c, d))
MEDIR(T_BUFFER, glBufferSubData, (GLenum a, GLintptr b, GLsizeiptr c, const void *d), (a, b, c, d))
MEDIR(T_SHADER, glCompileShader, (GLuint a), (a))
MEDIR(T_SHADER, glLinkProgram, (GLuint a), (a))
#undef MEDIR
static BOOL (WINAPI *m_SwapBuffers)(HDC);
static BOOL WINAPI h_SwapBuffers(HDC dc) { double t0 = ms(); BOOL r = m_SwapBuffers(dc); contar(T_MOSTRAR, t0); return r; }
static PROC medir(LPCSTR nombre, PROC p) {
    if (!p || !nombre) return p;
#define UNA(n) if (!strcmp(nombre, #n)) { memcpy(&m_##n, &p, sizeof p); return (PROC)(void (*)(void))h_##n; }
    UNA(glCompressedTexImage2D) UNA(glCompressedTexSubImage2D) UNA(glGenerateMipmap) UNA(glBufferData) UNA(glBufferSubData) UNA(glCompileShader) UNA(glLinkProgram)
#undef UNA
    return p;
}

/* ---- Earth: cuánta memoria usa el mapa ---- */
static BOOL (WINAPI *o_Memoria)(MEMORYSTATUSEX *);
static BOOL WINAPI h_Memoria(MEMORYSTATUSEX *m) {
    static LONG dicho;
    if (!o_Memoria(m)) return FALSE;
    const DWORDLONG MB = 1 << 20, total = m->ullTotalPhys / MB, libre = m->ullAvailPhys / MB;
    DWORDLONG mapa = total / 8;   /* (8 GB: 1 para el mapa, lo mínimo de Earth · 16 GB: 2 · 32 GB: 4) */
    if (mapa < 1000) mapa = 1000;
    if (mapa > 4000) mapa = 4000;
    if (libre > mapa + 2000) m->ullAvailPhys = (mapa + 2000) * MB;   /* (Earth le resta 2000) */
    if (!InterlockedExchange(&dicho, 1)) logmsg("Memoria: %u MB en total, %u libres; el mapa usa hasta %u", (unsigned)total, (unsigned)libre, (unsigned)mapa);
    return TRUE;
}

/* ---- Earth: el visor y los controles, como «Rift» ---- */
typedef uint32_t (*PFN_TextoProp)(void *self, uint32_t disp, int prop, char *val, uint32_t tam, int *err);
static PFN_TextoProp o_TextoProp;
static uint32_t h_TextoProp(void *self, uint32_t disp, int prop, char *val, uint32_t tam, int *err) {
    if (prop != 1001) return o_TextoProp(self, disp, prop, val, tam, err);   /* 1001: Prop_ModelNumber_String */
    char m[256] = ""; int e = 0;
    o_TextoProp(self, disp, prop, m, sizeof m, &e);
    if (disp == 0) snprintf(m, sizeof m, "Oculus Rift CV1");
    else if (!e && strstr(m, "Left Controller")) snprintf(m, sizeof m, "Oculus Rift (Left Controller)");
    else if (!e && strstr(m, "Right Controller")) snprintf(m, sizeof m, "Oculus Rift (Right Controller)");
    else return o_TextoProp(self, disp, prop, val, tam, err);
    uint32_t l = (uint32_t)strlen(m) + 1;
    int cabe = val && tam >= l;
    if (cabe) memcpy(val, m, l);
    if (err) *err = cabe ? 0 : 3;   /* 3: TrackedProp_BufferTooSmall */
    return l;
}

/* ---- El cliente de verdad ---- */
static void *cambiar(void *obj, int lugar, void *nueva) {
    void **v = *(void ***)obj, *antes = v[lugar];
    DWORD p;
    if (antes == nueva || !VirtualProtect(&v[lugar], sizeof *v, PAGE_READWRITE, &p)) return NULL;
    v[lugar] = nueva;
    VirtualProtect(&v[lugar], sizeof *v, p, &p);
    return antes;
}
/* El lugar de cada función en su interfaz (openvr.h de cada versión). Solo las que se miraron. */
static const struct { const char *nombre; int lugar; } COMPOSITOR[] = { { "IVRCompositor_020", 5 }, { "IVRCompositor_021", 5 }, { "IVRCompositor_022", 5 } };

typedef void *(*PFN_Interfaz)(void *self, const char *nombre, int *err);
static PFN_Interfaz o_Interfaz;
static void *h_Interfaz(void *self, const char *nombre, int *err) {
    void *obj = o_Interfaz(self, nombre, err), *f;
    if (!obj || !nombre) return obj;
    for (size_t i = 0; i < sizeof COMPOSITOR / sizeof *COMPOSITOR; i++)
        if (!strcmp(nombre, COMPOSITOR[i].nombre) && (f = cambiar(obj, COMPOSITOR[i].lugar, (void *)h_Submit))) { memcpy(&o_Submit, &f, sizeof f); logmsg("%s: listo", nombre); }
    if (!strcmp(nombre, "IVRCompositor_021")) {
        if ((f = cambiar(obj, 2, (void *)h_Posiciones))) memcpy(&o_Posiciones, &f, sizeof f);
        if ((f = cambiar(obj, 10, (void *)h_Libre))) memcpy(&o_Libre, &f, sizeof f);
    }
    char exe[MAX_PATH] = ""; GetModuleFileNameA(NULL, exe, sizeof exe);
    size_t l = strlen(exe);
    if (l > 9 && !_stricmp(exe + l - 9, "Earth.exe") && !strcmp(nombre, "IVRSystem_017") && (f = cambiar(obj, 27, (void *)h_TextoProp))) { memcpy(&o_TextoProp, &f, sizeof f); logmsg("%s: listo", nombre); }
    return obj;
}

static PROC WINAPI h_wglGetProcAddress(LPCSTR nombre) { return medir(nombre, gl_arreglar(nombre, g_origWglGPA(nombre))); }

__declspec(dllexport) void *VRClientCoreFactory(const char *nombre, int *codigo) {
    static void *(*fabrica)(const char *, int *);
    if (!fabrica) {
        char ruta[MAX_PATH] = "";
        HMODULE yo, m; void *f;
        g_logf = fopen("C:\\questvrbridge\\cliente_gl.log", "w");
        /* (el juego puede soltar esta DLL y seguir usando lo que quedó cambiado) */
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)(void *)VRClientCoreFactory, &yo);
        GetEnvironmentVariableA("VRMIN_STEAMVR", ruta, sizeof ruta - 32);
        SetEnvironmentVariableA("VR_OVERRIDE", NULL);   /* (el de verdad busca su carpeta en openvrpaths.vrpath) */
        strcat(ruta, "\\bin\\vrclient_x64.dll");
        m = LoadLibraryExA(ruta, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!m) { logmsg("No se pudo abrir %s: error %lu", ruta, GetLastError()); if (codigo) *codigo = 102; return NULL; }
        FARPROC p = GetProcAddress(m, "VRClientCoreFactory");
        memcpy(&fabrica, &p, sizeof p);
        if (!fabrica) { if (codigo) *codigo = 104; return NULL; }
        if (patch_iat(GetModuleHandleA(NULL), "opengl32.dll", "wglGetProcAddress", (void *)h_wglGetProcAddress, &f)) memcpy(&g_origWglGPA, &f, sizeof f);
        else logmsg("El juego no usa wglGetProcAddress");
        HMODULE exe = GetModuleHandleA(NULL);
        if (patch_iat(exe, "opengl32.dll", "glTexImage2D", (void *)h_glTexImage2D, &f)) memcpy(&m_glTexImage2D, &f, sizeof f);
        if (patch_iat(exe, "opengl32.dll", "glTexSubImage2D", (void *)h_glTexSubImage2D, &f)) memcpy(&m_glTexSubImage2D, &f, sizeof f);
        if (patch_iat(exe, "gdi32.dll", "SwapBuffers", (void *)h_SwapBuffers, &f)) memcpy(&m_SwapBuffers, &f, sizeof f);
        char nombre_exe[MAX_PATH] = ""; GetModuleFileNameA(NULL, nombre_exe, sizeof nombre_exe);
        size_t largo = strlen(nombre_exe);
        if (largo > 9 && !_stricmp(nombre_exe + largo - 9, "Earth.exe") &&
            patch_iat(exe, "kernel32.dll", "GlobalMemoryStatusEx", (void *)h_Memoria, &f)) memcpy(&o_Memoria, &f, sizeof f);
        install_wininet_fix();
        logmsg("SteamVR: %s", ruta);
    }
    void *core = fabrica(nombre, codigo), *f;
    if (core && (f = cambiar(core, 3, (void *)h_Interfaz))) memcpy(&o_Interfaz, &f, sizeof f);
    return core;
}
