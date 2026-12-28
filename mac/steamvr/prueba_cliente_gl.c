/* Prueba de cliente_gl.c: un juego de OpenGL y un SteamVR de mentira (el mismo archivo hace de los dos).
 *   x86_64-w64-mingw32-gcc -DSTEAMVR -shared -o falso/bin/vrclient_x64.dll prueba_cliente_gl.c -ld3d11 -ldxguid
 *   x86_64-w64-mingw32-gcc -o Earth.exe prueba_cliente_gl.c -lopengl32 -lgdi32
 *   VRMIN_STEAMVR='C:\falso' VR_OVERRIDE=x wine Earth.exe cliente_gl/bin/vrclient_x64.dll */
#define COBJMACROS
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
typedef struct { void *handle; int type, space; } Textura;
typedef struct { float uMin, vMin, uMax, vMax; } Bordes;
#ifdef STEAMVR
#include <d3d11.h>
/* contesta: 1000 si no es de Direct3D; si no, revisa los cuatro rincones (abajo/arriba · izquierda/derecha) */
static int submit(void *s, int ojo, const Textura *t, const Bordes *b, int fl) {
    (void)s;
    if (t->type != 0 || b || (fl & 2)) return 1000;
    ID3D11Texture2D *x = t->handle, *c; ID3D11Device *d; ID3D11DeviceContext *k; D3D11_TEXTURE2D_DESC q; D3D11_MAPPED_SUBRESOURCE m;
    ID3D11Texture2D_GetDevice(x, &d); ID3D11Device_GetImmediateContext(d, &k); ID3D11Texture2D_GetDesc(x, &q);
    q.Usage = D3D11_USAGE_STAGING; q.BindFlags = 0; q.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(ID3D11Device_CreateTexture2D(d, &q, NULL, &c))) return 1001;
    ID3D11DeviceContext_CopyResource(k, (ID3D11Resource *)c, (ID3D11Resource *)x);
    if (FAILED(ID3D11DeviceContext_Map(k, (ID3D11Resource *)c, 0, D3D11_MAP_READ, 0, &m))) return 1002;
    uint8_t *a = m.pData, *z = a + (q.Height - 1) * m.RowPitch;
    printf("  ojo %d: %ux%u arriba izq %d,%d,%d · abajo izq %d,%d,%d\n", ojo, q.Width, q.Height, a[0], a[1], a[2], z[0], z[1], z[2]); fflush(stdout);
    /* arriba verde, abajo rojo; el azul dice qué ojo es */
    int azul = ojo ? 255 : 0, ok = q.Width == 100 && q.Height == 80 && a[1] == 255 && a[0] == 0 && z[0] == 255 && z[1] == 0 && a[2] == azul && z[2] == azul
        && a[99 * 4 + 1] == 255 && a[99 * 4 + 2] == azul;
    ID3D11DeviceContext_Unmap(k, (ID3D11Resource *)c, 0);
    return ok ? 0 : 1003;
}
static int posiciones(void *s, void *a, uint32_t n, void *b, uint32_t m) { (void)s; (void)a; (void)b; printf("  posiciones\n"); fflush(stdout); return n + m; }
static float libre(void *s) { static int k; (void)s; return k++ ? .001f : .0163f; }
static uint32_t texto(void *s, uint32_t d, int prop, char *v, uint32_t n, int *e) {
    (void)s; const char *m = prop != 1001 ? "otra" : d == 0 ? "VRmin" : d == 1 ? "Oculus Quest2 (Left Controller)" : "Oculus Quest2 (Right Controller)";
    uint32_t l = strlen(m) + 1; if (v && n >= l) { memcpy(v, m, l); if (e) *e = 0; } else if (e) *e = 3; return l;
}
static void *vc[43], *vs[45], *vk[7], *oc[1] = { vc }, *os[1] = { vs }, *ok[1] = { vk };
static void *interfaz(void *s, const char *n, int *e) { (void)s; if (e) *e = 0; return !strcmp(n, "IVRCompositor_021") ? oc : !strcmp(n, "IVRSystem_017") ? (void *)os : NULL; }
__declspec(dllexport) void *VRClientCoreFactory(const char *n, int *c) {
    (void)n; char x[99]; vc[2] = posiciones; vc[5] = submit; vc[10] = libre; vs[27] = texto; vk[3] = interfaz; if (c) *c = 0;
    return GetEnvironmentVariableA("VR_OVERRIDE", x, 99) ? NULL : ok;
}
#else
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/wglext.h>
static int malas;
#define VER(c) do { int k_ = !!(c); printf("%s  %s\n", k_ ? "bien" : "MAL ", #c); fflush(stdout); malas += !k_; } while (0)
#define GL(t, n) t n = (t)(void *)wglGetProcAddress(#n)
int main(int argc, char **argv) {
    (void)argc;
    HMODULE m = LoadLibraryA(argv[1]);
    void *(*fab)(const char *, int *) = (void *)GetProcAddress(m, "VRClientCoreFactory");
    int e = -1; void *core = fab("IVRClientCore_003", &e); VER(core && e == 0); if (!core) return 1;
    void *(*pedir)(void *, const char *, int *) = (*(void ***)core)[3];
    void *comp = pedir(core, "IVRCompositor_021", &e), *sis = pedir(core, "IVRSystem_017", &e);
    comp = pedir(core, "IVRCompositor_021", &e);   /* (dos veces: no se tiene que cambiar de nuevo) */
    HWND w = CreateWindowA("STATIC", "", WS_POPUP, 0, 0, 64, 64, 0, 0, 0, 0); HDC dc = GetDC(w);
    PIXELFORMATDESCRIPTOR pf = { sizeof pf, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, 0, 32 }; SetPixelFormat(dc, ChoosePixelFormat(dc, &pf), &pf);
    HGLRC v = wglCreateContext(dc); wglMakeCurrent(dc, v);
    GL(PFNWGLCREATECONTEXTATTRIBSARBPROC, wglCreateContextAttribsARB);
    int at[] = { WGL_CONTEXT_MAJOR_VERSION_ARB, 3, WGL_CONTEXT_MINOR_VERSION_ARB, 2, WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB, 0 };
    HGLRC rc = wglCreateContextAttribsARB(dc, 0, at); VER(rc && wglMakeCurrent(dc, rc));
    GLint perfil = 0; glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &perfil); VER(perfil & GL_CONTEXT_CORE_PROFILE_BIT);
    GL(PFNGLCREATESHADERPROC, glCreateShader); GL(PFNGLSHADERSOURCEPROC, glShaderSource); GL(PFNGLCOMPILESHADERPROC, glCompileShader); GL(PFNGLGETSHADERIVPROC, glGetShaderiv);
    const char *fs = "#version 100\nprecision mediump float;\nvarying vec2 u;\nuniform sampler2D t;\nvoid main() { gl_FragColor = texture2D(t, u); }\n";
    GLuint s = glCreateShader(GL_FRAGMENT_SHADER); GLint ok = 0, l = 0; glShaderSource(s, 1, &fs, NULL); glCompileShader(s); glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    glGetShaderiv(s, GL_SHADER_SOURCE_LENGTH, &l); VER(ok && l > (int)strlen(fs) + 50);

    /* los dos ojos en una sola textura de 200x80: abajo rojo, arriba verde; el derecho con azul */
    static uint8_t px[80][200][4]; GLuint tx, fb;
    for (int y = 0; y < 80; y++) for (int x = 0; x < 200; x++) { px[y][x][0] = y < 40 ? 255 : 0; px[y][x][1] = y < 40 ? 0 : 255; px[y][x][2] = x < 100 ? 0 : 255; px[y][x][3] = 255; }
    GL(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers); GL(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer);
    int (*submit)(void *, int, Textura *, Bordes *, int) = (*(void ***)comp)[5];
    int (*posiciones)(void *, void *, uint32_t, void *, uint32_t) = (*(void ***)comp)[2]; float (*libre)(void *) = (*(void ***)comp)[10];
    MEMORYSTATUSEX mem = { sizeof mem }; VER(GlobalMemoryStatusEx(&mem));   /* (el mapa de Earth: a lo sumo 4 GB, y nunca más de un octavo del total si pasa de 1 GB) */
    unsigned long long mapa = mem.ullAvailPhys / 1048576, octavo = mem.ullTotalPhys / 1048576 / 8; VER(mapa <= 2000 + (octavo < 1000 ? 1000 : octavo > 4000 ? 4000 : octavo));
    VER(libre(comp) == .005f); VER(libre(comp) == .001f);
    for (int srgb = 0; srgb < 2; srgb++) {
        glGenTextures(1, &tx); glBindTexture(GL_TEXTURE_2D, tx);
        glTexImage2D(GL_TEXTURE_2D, 0, srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, 200, 80, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
        glGenFramebuffers(1, &fb); glBindFramebuffer(GL_FRAMEBUFFER, fb); glEnable(GL_SCISSOR_TEST); glScissor(0, 0, 1, 1); glEnable(GL_FRAMEBUFFER_SRGB); glPixelStorei(GL_PACK_ROW_LENGTH, 7);
        while (glGetError()) {}
        Textura t = { (void *)(uintptr_t)tx, 1, 0 }; Bordes bi = { 0, 0, .5f, 1 }, bd = { .5f, 0, 1, 1 };
        for (int k = 0; k < 3; k++) { VER(submit(comp, 0, &t, &bi, 0) == 0); VER(submit(comp, 1, &t, &bd, 0) == 0); }
        VER(submit(comp, 1, &t, &bd, 0) == 0); VER(submit(comp, 0, &t, &bi, 0) == 0);   /* (al revés) */
        VER(submit(comp, 0, &t, &bi, 0) == 0); VER(posiciones(comp, NULL, 3, NULL, 4) == 7);   /* (uno solo: sale antes de pedir la posición) */
        GLint a, b, c, d; glGetIntegerv(GL_FRAMEBUFFER_BINDING, &a); glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &b); glGetIntegerv(GL_PACK_ROW_LENGTH, &c); glGetIntegerv(GL_TEXTURE_BINDING_2D, &d);
        VER(a == (int)fb && b == (int)fb && c == 7 && d == (int)tx && glIsEnabled(GL_SCISSOR_TEST) && glIsEnabled(GL_FRAMEBUFFER_SRGB)); VER(glGetError() == 0);
    }
    uint32_t (*texto)(void *, uint32_t, int, char *, uint32_t, int *) = (*(void ***)sis)[27]; char n[99] = "";
    uint32_t tam = texto(sis, 0, 1001, NULL, 0, &e); VER(tam == 16 && e == 3);
    texto(sis, 0, 1001, n, 99, &e); VER(!strcmp(n, "Oculus Rift CV1") && e == 0);
    texto(sis, 1, 1001, n, 99, &e); VER(!strcmp(n, "Oculus Rift (Left Controller)"));
    texto(sis, 1, 1005, n, 99, &e); VER(!strcmp(n, "otra"));
    FreeLibrary(m); VER(submit == (void *)(*(void ***)comp)[5] && !IsBadCodePtr((FARPROC)submit));
    printf(malas ? "%d MAL\n" : "todo bien\n", malas); return malas;
}
#endif
