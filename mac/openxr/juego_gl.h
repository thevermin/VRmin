/* Arreglos para juegos que dibujan con OpenGL (Google Earth VR) dentro de Wine en la Mac: el contexto y los shaders que
 * la Mac no acepta, y el wininet de Wine. Se incluye en el runtime OpenXR (questvrbridge_openxr.c) y en el cliente de
 * SteamVR (../steamvr/cliente_gl.c), que ponen windows.h, las cabeceras de OpenGL y logmsg. */
#pragma once

static int patch_iat(HMODULE mod, const char *dll, const char *fn, void *repl, void **orig) {
    if (!mod) return 0;
    BYTE *base = (BYTE *)mod;
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return 0;
    for (IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir.VirtualAddress); d->Name; d++) {
        if (_stricmp((const char *)(base + d->Name), dll)) continue;
        IMAGE_THUNK_DATA *names = (IMAGE_THUNK_DATA *)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        IMAGE_THUNK_DATA *iat = (IMAGE_THUNK_DATA *)(base + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, iat++) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            IMAGE_IMPORT_BY_NAME *ibn = (IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData);
            if (strcmp((const char *)ibn->Name, fn)) continue;
            DWORD old;
            if (!VirtualProtect(&iat->u1.Function, sizeof(void *), PAGE_READWRITE, &old)) return 0;
            *orig = (void *)iat->u1.Function;
            iat->u1.Function = (ULONG_PTR)repl;
            VirtualProtect(&iat->u1.Function, sizeof(void *), old, &old);
            return 1;
        }
    }
    return 0;
}

static struct {
    PROC (WINAPI *GetProcAddress)(LPCSTR);
    HGLRC (WINAPI *GetCurrentContext)(void);
    HDC (WINAPI *GetCurrentDC)(void);
    BOOL (WINAPI *MakeCurrent)(HDC, HGLRC);
    void (WINAPI *GenTextures)(GLsizei, GLuint *);
    void (WINAPI *DeleteTextures)(GLsizei, const GLuint *);
    void (WINAPI *BindTexture)(GLenum, GLuint);
    void (WINAPI *TexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
    void (WINAPI *TexParameteri)(GLenum, GLenum, GLint);
    void (WINAPI *PixelStorei)(GLenum, GLint);
    void (WINAPI *ReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);
    void (WINAPI *GetIntegerv)(GLenum, GLint *);
    void (WINAPI *ReadBuffer)(GLenum);
    PFNGLTEXIMAGE3DPROC TexImage3D;
    PFNGLGENFRAMEBUFFERSPROC GenFramebuffers; PFNGLDELETEFRAMEBUFFERSPROC DeleteFramebuffers;
    PFNGLBINDFRAMEBUFFERPROC BindFramebuffer; PFNGLFRAMEBUFFERTEXTURELAYERPROC FramebufferTextureLayer;
    PFNGLFRAMEBUFFERTEXTURE2DPROC FramebufferTexture2D;
    PFNGLGENBUFFERSPROC GenBuffers; PFNGLDELETEBUFFERSPROC DeleteBuffers; PFNGLBINDBUFFERPROC BindBuffer;
    PFNGLBUFFERDATAPROC BufferData; PFNGLMAPBUFFERRANGEPROC MapBufferRange; PFNGLUNMAPBUFFERPROC UnmapBuffer;
    PFNGLFENCESYNCPROC FenceSync; PFNGLCLIENTWAITSYNCPROC ClientWaitSync; PFNGLDELETESYNCPROC DeleteSync;
} gl;

static int gl_load(void) {
    static int ok = -1;
    if (ok >= 0) return ok;
    HMODULE m = LoadLibraryA("opengl32.dll");
    ok = 0;
    if (!m) { logmsg("OpenGL: no se encontró opengl32.dll"); return 0; }
#define GL1(f, n) do { FARPROC f_ = GetProcAddress(m, n); memcpy(&gl.f, &f_, sizeof f_); } while (0)
    GL1(GetProcAddress, "wglGetProcAddress"); GL1(GetCurrentContext, "wglGetCurrentContext"); GL1(GetCurrentDC, "wglGetCurrentDC");
    GL1(MakeCurrent, "wglMakeCurrent"); GL1(GenTextures, "glGenTextures"); GL1(DeleteTextures, "glDeleteTextures");
    GL1(BindTexture, "glBindTexture"); GL1(TexImage2D, "glTexImage2D"); GL1(TexParameteri, "glTexParameteri");
    GL1(PixelStorei, "glPixelStorei"); GL1(ReadPixels, "glReadPixels"); GL1(GetIntegerv, "glGetIntegerv"); GL1(ReadBuffer, "glReadBuffer");
#undef GL1
    ok = gl.GetProcAddress && gl.MakeCurrent && gl.GenTextures && gl.ReadPixels;
    if (!ok) logmsg("OpenGL: faltan funciones de opengl32.dll");
    return ok;
}
/* Las funciones nuevas (≥ 1.2) se piden con un contexto activo */
static int gl_load_ext(void) {
#define GLX(f, n) do { PROC f_ = gl.GetProcAddress(n); memcpy(&gl.f, &f_, sizeof f_); if (!gl.f) { logmsg("OpenGL: falta %s", n); return 0; } } while (0)
    GLX(TexImage3D, "glTexImage3D"); GLX(GenFramebuffers, "glGenFramebuffers"); GLX(DeleteFramebuffers, "glDeleteFramebuffers");
    GLX(BindFramebuffer, "glBindFramebuffer"); GLX(FramebufferTextureLayer, "glFramebufferTextureLayer");
    GLX(FramebufferTexture2D, "glFramebufferTexture2D"); GLX(GenBuffers, "glGenBuffers"); GLX(DeleteBuffers, "glDeleteBuffers");
    GLX(BindBuffer, "glBindBuffer"); GLX(BufferData, "glBufferData"); GLX(MapBufferRange, "glMapBufferRange");
    GLX(UnmapBuffer, "glUnmapBuffer"); GLX(FenceSync, "glFenceSync"); GLX(ClientWaitSync, "glClientWaitSync"); GLX(DeleteSync, "glDeleteSync");
#undef GLX
    return 1;
}

/* Juegos que piden un contexto OpenGL 3.2+ «de compatibilidad»: macOS solo da contextos «core», y Wine
   se niega. Se pide core (forward-compatible), que en la Mac es OpenGL 4.1. */
static PFNWGLCREATECONTEXTATTRIBSARBPROC g_origCreateCtxAttribs;
static PROC (WINAPI *g_origWglGPA)(LPCSTR);
static HGLRC WINAPI hook_wglCreateContextAttribsARB(HDC dc, HGLRC share, const int *attribs) {
    int a[64], n = 0, major = 1, minor = 0, profile = -1, flagsAt = -1;
    for (; attribs && attribs[n] && n < 60; n += 2) {
        a[n] = attribs[n]; a[n + 1] = attribs[n + 1];
        if (a[n] == WGL_CONTEXT_MAJOR_VERSION_ARB) major = a[n + 1];
        if (a[n] == WGL_CONTEXT_MINOR_VERSION_ARB) minor = a[n + 1];
        if (a[n] == WGL_CONTEXT_PROFILE_MASK_ARB) profile = n;
        if (a[n] == WGL_CONTEXT_FLAGS_ARB) flagsAt = n;
    }
    if (major * 10 + minor >= 32 && profile >= 0 && (a[profile + 1] & WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB)) {
        a[profile + 1] = WGL_CONTEXT_CORE_PROFILE_BIT_ARB;
        if (flagsAt >= 0) a[flagsAt + 1] |= WGL_CONTEXT_FORWARD_COMPATIBLE_BIT_ARB;
        else { a[n++] = WGL_CONTEXT_FLAGS_ARB; a[n++] = WGL_CONTEXT_FORWARD_COMPATIBLE_BIT_ARB; }
        logmsg("OpenGL: el juego pidió un contexto %d.%d de compatibilidad; se pide core (lo que tiene la Mac)", major, minor);
    }
    a[n] = 0;
    return g_origCreateCtxAttribs(dc, share, attribs ? a : NULL);
}
static LONG g_shOk, g_shFail;   /* (diagnóstico: shaders del juego) */
/* (diagnóstico: shaders del juego que la Mac no acepta) */
static PFNGLCOMPILESHADERPROC o_glCompileShader;
static PFNGLLINKPROGRAMPROC o_glLinkProgram;
static PFNGLGETSHADERIVPROC p_glGetShaderiv;
static PFNGLGETSHADERINFOLOGPROC p_glGetShaderInfoLog;
static PFNGLGETSHADERSOURCEPROC p_glGetShaderSource;
static PFNGLGETPROGRAMIVPROC p_glGetProgramiv;
static PFNGLGETPROGRAMINFOLOGPROC p_glGetProgramInfoLog;
static LONG g_prFail;
static void shader_loaders(void) {
    if (p_glGetShaderiv) return;
    PROC q;
    q = g_origWglGPA("glGetShaderiv"); memcpy(&p_glGetShaderiv, &q, sizeof q);
    q = g_origWglGPA("glGetShaderInfoLog"); memcpy(&p_glGetShaderInfoLog, &q, sizeof q);
    q = g_origWglGPA("glGetShaderSource"); memcpy(&p_glGetShaderSource, &q, sizeof q);
    q = g_origWglGPA("glGetProgramiv"); memcpy(&p_glGetProgramiv, &q, sizeof q);
    q = g_origWglGPA("glGetProgramInfoLog"); memcpy(&p_glGetProgramInfoLog, &q, sizeof q);
}
/* Earth (y otros juegos viejos) escriben shaders en GLSL de OpenGL ES / OpenGL 2 (#version 100–130: attribute,
 * varying, gl_FragColor, texture2D, precision…). La Mac, en el perfil moderno, solo acepta GLSL 1.50 o más nuevo:
 * se traducen al vuelo con unas definiciones al principio. */
static PFNGLSHADERSOURCEPROC o_glShaderSource;
static LONG g_shTrad;
static int es_palabra(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }
static void APIENTRY hook_glShaderSource(GLuint sh, GLsizei count, const GLchar *const *strs, const GLint *lens) {
    size_t total = 0;
    for (GLsizei i = 0; i < count; i++) total += (lens && lens[i] >= 0) ? (size_t)lens[i] : strlen(strs[i]);
    char *src = (char *)malloc(total + 1);
    if (!src) { o_glShaderSource(sh, count, strs, lens); return; }
    size_t o = 0;
    for (GLsizei i = 0; i < count; i++) { size_t l = (lens && lens[i] >= 0) ? (size_t)lens[i] : strlen(strs[i]); memcpy(src + o, strs[i], l); o += l; }
    src[o] = 0;
    /* ¿Qué versión pide? (la primera línea #version; sin ella es 110) */
    int ver = 110, es = 0;
    char *vl = strstr(src, "#version");
    if (vl) { ver = atoi(vl + 8); const char *e = vl + 8; while (*e && *e != '\n') { if (!strncmp(e, " es", 3)) es = 1; e++; } }
    if (ver >= 330 && !es) { free(src); o_glShaderSource(sh, count, strs, lens); return; }
    shader_loaders();
    GLint tipo = 0;
    if (p_glGetShaderiv) p_glGetShaderiv(sh, GL_SHADER_TYPE, &tipo);
    if (tipo != GL_VERTEX_SHADER && tipo != GL_FRAGMENT_SHADER) { free(src); o_glShaderSource(sh, count, strs, lens); return; }
    char *out = (char *)malloc(total * 2 + 4096);
    if (!out) { free(src); o_glShaderSource(sh, count, strs, lens); return; }
    size_t n = 0;
#define ADD(s) do { size_t l_ = strlen(s); memcpy(out + n, s, l_); n += l_; } while (0)
    ADD("#version 150\n");
    /* Las #extension van arriba (antes de cualquier declaración); «require» → «enable» */
    for (char *p = src; (p = strstr(p, "#extension")) != NULL; ) {
        char *fin = strchr(p, '\n'); size_t l = fin ? (size_t)(fin - p) : strlen(p);
        char *r = strstr(p, "require");
        if (r && r < p + l) { memcpy(out + n, p, (size_t)(r - p)); n += (size_t)(r - p); ADD("enable"); memcpy(out + n, r + 7, l - (size_t)(r + 7 - p)); n += l - (size_t)(r + 7 - p); }
        else { memcpy(out + n, p, l); n += l; }
        out[n++] = '\n';
        memset(p, ' ', l);   /* (en su lugar original queda vacía) */
        p += l;
    }
    if (vl) { char *fin = strchr(vl, '\n'); memset(vl, ' ', fin ? (size_t)(fin - vl) : strlen(vl)); }
    ADD("#define lowp\n#define mediump\n#define highp\n"
        "#define texture2D texture\n#define texture2DProj textureProj\n#define texture2DLod textureLod\n"
        "#define texture2DLodEXT textureLod\n#define texture2DGradEXT textureGrad\n#define textureCube texture\n"
        "#define textureCubeLod textureLod\n#define textureCubeLodEXT textureLod\n#define texture3D texture\n");
    if (tipo == GL_VERTEX_SHADER) ADD("#define attribute in\n#define varying out\n");
    else {
        ADD("#define varying in\n");
        if (strstr(src, "gl_FragData")) ADD("out vec4 vrmin_FragData[4];\n#define gl_FragData vrmin_FragData\n");
        else if (strstr(src, "gl_FragColor")) ADD("out vec4 vrmin_FragColor;\n#define gl_FragColor vrmin_FragColor\n");
    }
    ADD("#line 1\n");
    /* El resto, sin las sentencias «precision …;» (en GLSL de escritorio no hacen nada y la Mac se queja) */
    int prof = 0, esFuncion = 0;   /* (para sacar el «;» suelto después de una función: «void main() { … };») */
    for (char *p = src; *p; ) {
        if (*p == '{') {
            if (prof == 0) { size_t k = n; while (k > 0 && (out[k - 1] == ' ' || out[k - 1] == '\t' || out[k - 1] == '\n' || out[k - 1] == '\r')) k--; esFuncion = k > 0 && out[k - 1] == ')'; }
            prof++;
        } else if (*p == '}' && prof > 0 && --prof == 0 && esFuncion) {
            out[n++] = *p++;
            char *q = p; while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
            if (*q == ';') { while (p < q) out[n++] = *p++; p++; }
            continue;
        }
        if (*p == ';' && prof == 0) {   /* «MACRO(…);» suelto afuera de funciones (la macro ya arma la función) */
            size_t k = n; while (k > 0 && out[k - 1] != '\n') k--;
            size_t a = k; while (a < n && (out[a] == ' ' || out[a] == '\t')) a++;
            size_t z = n; while (z > a && (out[z - 1] == ' ' || out[z - 1] == '\t')) z--;
            size_t b = a; while (b < z && ((out[b] >= 'A' && out[b] <= 'Z') || (out[b] >= '0' && out[b] <= '9') || out[b] == '_')) b++;
            if (b > a && b < z && out[b] == '(' && out[z - 1] == ')' && out[a] >= 'A' && out[a] <= 'Z') { p++; continue; }
        }
        if (!strncmp(p, "precision", 9) && (p == src || !es_palabra(p[-1])) && (p[9] == ' ' || p[9] == '\t')) {
            char *pc = p + 9;
            while (*pc == ' ' || *pc == '\t' || es_palabra(*pc)) pc++;
            if (*pc == ';') { p = pc + 1; continue; }
        }
        out[n++] = *p++;
    }
    out[n] = 0;
#undef ADD
    const GLchar *one = out;
    o_glShaderSource(sh, 1, &one, NULL);
    free(out); free(src);
    if (InterlockedIncrement(&g_shTrad) == 1) logmsg("OpenGL: traduciendo shaders viejos del juego a GLSL 1.50 (el primero era #version %d%s)", ver, es ? " es" : "");
}

static void APIENTRY hook_glCompileShader(GLuint sh) {
    o_glCompileShader(sh);
    shader_loaders();
    if (!p_glGetShaderiv) return;
    GLint ok = 1; p_glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (ok) { InterlockedIncrement(&g_shOk); return; }
    LONG n = InterlockedIncrement(&g_shFail);
    if (n > 12) return;
    if (p_glGetShaderSource) {   /* (el shader entero, para poder ver qué no le gustó a la Mac) */
        static char todo[65536]; GLsizei l2 = 0;
        p_glGetShaderSource(sh, sizeof todo, &l2, todo);
        CreateDirectoryA("C:\\questvrbridge\\shaders", NULL);
        char nombre[64]; snprintf(nombre, sizeof nombre, "C:\\questvrbridge\\shaders\\rechazado_%ld.txt", n);
        FILE *fs = fopen(nombre, "wb");
        if (fs) { fwrite(todo, 1, (size_t)l2, fs); fclose(fs); }
    }
    char info[700] = "", src[200] = ""; GLsizei len = 0;
    if (p_glGetShaderInfoLog) p_glGetShaderInfoLog(sh, sizeof info, &len, info);
    if (p_glGetShaderSource) p_glGetShaderSource(sh, sizeof src, &len, src);
    for (char *c = src; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
    for (char *c = info; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
    logmsg("OpenGL: la Mac rechazó un shader del juego (%ld rechazados, %ld aceptados): %s · empieza: %.120s", n, g_shOk, info, src);
}
static void APIENTRY hook_glLinkProgram(GLuint pr) {
    o_glLinkProgram(pr);
    shader_loaders();
    if (!p_glGetProgramiv) return;
    GLint ok = 1; p_glGetProgramiv(pr, GL_LINK_STATUS, &ok);
    if (ok) return;
    LONG n = InterlockedIncrement(&g_prFail);
    if (n > 6) return;
    char info[500] = ""; GLsizei len = 0;
    if (p_glGetProgramInfoLog) p_glGetProgramInfoLog(pr, sizeof info, &len, info);
    for (char *c = info; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
    logmsg("OpenGL: no se pudo armar un programa del juego (%ld): %s", n, info);
}

/* Las funciones de OpenGL que pide el juego, con los arreglos de arriba (la misma si no hace falta cambiarla) */
static PROC gl_arreglar(LPCSTR name, PROC p) {
    if (!p || !name) return p;
    if (!strcmp(name, "glShaderSource")) { memcpy(&o_glShaderSource, &p, sizeof p); return (PROC)(void (*)(void))hook_glShaderSource; }
    if (!strcmp(name, "glCompileShader")) { memcpy(&o_glCompileShader, &p, sizeof p); return (PROC)(void (*)(void))hook_glCompileShader; }
    if (!strcmp(name, "glLinkProgram")) { memcpy(&o_glLinkProgram, &p, sizeof p); return (PROC)(void (*)(void))hook_glLinkProgram; }
    if (!strcmp(name, "wglCreateContextAttribsARB")) {
        g_origCreateCtxAttribs = (PFNWGLCREATECONTEXTATTRIBSARBPROC)(void (*)(void))p;
        return (PROC)(void (*)(void))hook_wglCreateContextAttribsARB;
    }
    return p;
}

/* El wininet de Wine se rompe si el juego cierra una conexión mientras sus pedidos siguen abiertos en otros
 * hilos: recorre la lista de pedidos sin protegerla (Google Earth VR se cerraba así al bajar el mapa).
 * Esos cierres se saltean: cada pedido igual se cierra solo, y la conexión queda abierta (ocupa muy poco).
 * (Wine no sabe decir de qué tipo es cada handle, así que se anotan las conexiones al crearlas.) */
typedef void *HINET;
static BOOL (WINAPI *o_InternetCloseHandle)(HINET);
static HINET (WINAPI *o_InternetOpenA)(LPCSTR, DWORD, LPCSTR, LPCSTR, DWORD);
static HINET (WINAPI *o_InternetConnectA)(HINET, LPCSTR, WORD, LPCSTR, LPCSTR, DWORD, DWORD, DWORD_PTR);
static SRWLOCK g_inetLock = SRWLOCK_INIT;
static HINET g_inetConns[16384];
static void inet_add(HINET h) {
    if (!h) return;
    AcquireSRWLockExclusive(&g_inetLock);
    for (int i = 0; i < 16384; i++) if (!g_inetConns[i]) { g_inetConns[i] = h; break; }
    ReleaseSRWLockExclusive(&g_inetLock);
}
static int inet_take(HINET h) {
    int found = 0;
    AcquireSRWLockExclusive(&g_inetLock);
    for (int i = 0; i < 16384; i++) if (g_inetConns[i] == h) { g_inetConns[i] = NULL; found = 1; break; }
    ReleaseSRWLockExclusive(&g_inetLock);
    return found;
}
static HINET WINAPI h_InternetOpenA(LPCSTR a, DWORD b, LPCSTR c, LPCSTR d, DWORD e) { HINET r = o_InternetOpenA(a, b, c, d, e); inet_add(r); return r; }
static HINET WINAPI h_InternetConnectA(HINET h, LPCSTR a, WORD b, LPCSTR c, LPCSTR d, DWORD e, DWORD f, DWORD_PTR g) {
    HINET r = o_InternetConnectA(h, a, b, c, d, e, f, g); inet_add(r); return r;
}
static BOOL WINAPI h_InternetCloseHandle(HINET h) {
    if (h && inet_take(h)) {
        static LONG avisos;
        if (InterlockedIncrement(&avisos) == 1) logmsg("Internet: cierre de conexión salteado (arreglo para el wininet de Wine)");
        return TRUE;
    }
    return o_InternetCloseHandle(h);
}
static void install_wininet_fix(void) {
    static int done;
    if (done) return;
    done = 1;
    HMODULE exe = GetModuleHandleA(NULL);
    void *a, *b, *c;
    if (!patch_iat(exe, "wininet.dll", "InternetCloseHandle", (void *)h_InternetCloseHandle, &a)) return;
    memcpy(&o_InternetCloseHandle, &a, sizeof a);
    if (patch_iat(exe, "wininet.dll", "InternetConnectA", (void *)h_InternetConnectA, &b)) memcpy(&o_InternetConnectA, &b, sizeof b);
    if (patch_iat(exe, "wininet.dll", "InternetOpenA", (void *)h_InternetOpenA, &c)) memcpy(&o_InternetOpenA, &c, sizeof c);
    logmsg("Internet: arreglo para el wininet de Wine instalado");
}
