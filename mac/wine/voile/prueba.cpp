// Prueba del motor Linux de Voile: dos programas de Windows se pasan texturas de D3D11, como SteamVR y un juego.
//   x86_64-w64-mingw32-clang++ -O2 -static -o prueba.exe prueba.cpp -ld3d11 -ldxgi -ldxguid
// Sin argumentos es el que las crea; se abre a sí mismo como el otro. Devuelve cuántas cosas salieron mal.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <windows.h>

static ID3D11Device *dev;
static ID3D11DeviceContext *ctx;
static int bad;

static bool check(bool ok, const char *what, long detail = 0) {
  printf("%s  %s (0x%lx)\n", ok ? "bien" : "MAL ", what, detail);
  fflush(stdout);
  if (!ok) bad++;
  return ok;
}

static void finish_gpu() {
  D3D11_QUERY_DESC q = {D3D11_QUERY_EVENT, 0};
  ID3D11Query *e = nullptr;
  dev->CreateQuery(&q, &e);
  ctx->End(e);
  ctx->Flush();
  while (ctx->GetData(e, nullptr, 0, 0) == S_FALSE) Sleep(0);
  e->Release();
}

static DXGI_FORMAT view_of(DXGI_FORMAT f) {
  return f == DXGI_FORMAT_R8G8B8A8_TYPELESS ? DXGI_FORMAT_R8G8B8A8_UNORM : f == DXGI_FORMAT_B8G8R8A8_TYPELESS ? DXGI_FORMAT_B8G8R8A8_UNORM : f;
}

static bool paint(ID3D11Texture2D *t, float v) {
  D3D11_TEXTURE2D_DESC d;
  t->GetDesc(&d);
  D3D11_RENDER_TARGET_VIEW_DESC r = {};
  r.Format = view_of(d.Format);
  r.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
  ID3D11RenderTargetView *rtv = nullptr;
  if (FAILED(dev->CreateRenderTargetView(t, &r, &rtv))) return false;
  float c[4] = {v, v, v, 1};
  ctx->ClearRenderTargetView(rtv, c);
  rtv->Release();
  return true;
}

// El primer byte del píxel del medio
static int look(ID3D11Texture2D *t) {
  D3D11_TEXTURE2D_DESC d;
  t->GetDesc(&d);
  UINT x = d.Width / 2, y = d.Height / 2;
  d.Width = d.Height = 1;
  d.Usage = D3D11_USAGE_STAGING;
  d.BindFlags = d.MiscFlags = 0;
  d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  ID3D11Texture2D *s = nullptr;
  if (FAILED(dev->CreateTexture2D(&d, nullptr, &s))) return -1;
  D3D11_BOX b = {x, y, 0, x + 1, y + 1, 1};
  ctx->CopySubresourceRegion(s, 0, 0, 0, 0, t, 0, &b);
  D3D11_MAPPED_SUBRESOURCE m = {};
  int v = -2;
  if (SUCCEEDED(ctx->Map(s, 0, D3D11_MAP_READ, 0, &m))) {
    v = *(unsigned char *)m.pData;
    ctx->Unmap(s, 0);
  }
  s->Release();
  return v;
}

static int expected(DXGI_FORMAT f, float v) {
  if (f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) return (int)lround(255 * (1.055 * pow(v, 1 / 2.4) - 0.055));
  return (int)lround(255 * v);
}

static int other(DXGI_FORMAT fmt, UINT misc, HANDLE h, int rounds) {
  ID3D11Texture2D *t = nullptr;
  HRESULT hr;
  if (misc & D3D11_RESOURCE_MISC_SHARED_NTHANDLE) {
    ID3D11Device1 *d1 = nullptr;
    dev->QueryInterface(__uuidof(ID3D11Device1), (void **)&d1);
    hr = d1->OpenSharedResource1(h, __uuidof(ID3D11Texture2D), (void **)&t);
    d1->Release();
  } else hr = dev->OpenSharedResource(h, __uuidof(ID3D11Texture2D), (void **)&t);
  if (!check(SUCCEEDED(hr) && t, "  el otro la abre", hr)) return 1;
  IDXGIKeyedMutex *k = nullptr;
  if (misc & D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX) check(SUCCEEDED(t->QueryInterface(__uuidof(IDXGIKeyedMutex), (void **)&k)), "  turno");
  for (int i = 0; i < rounds; i++) {
    float mine = ((i * 7) % 200 + 20) / 255.f, next = ((i * 7) % 200 + 21) / 255.f;
    if (k && (hr = k->AcquireSync(1, 5000)) != S_OK) { check(false, "  el otro espera su turno", hr); break; }
    int v = look(t), want = expected(fmt, mine);
    if (rounds == 1 || v < want - 1 || v > want + 1) if (!check(v >= want - 1 && v <= want + 1, "  el otro ve lo que pintó el primero", v)) break;
    paint(t, next);
    if (k) k->ReleaseSync(2); else finish_gpu();
  }
  if (k) k->Release();
  t->Release();
  return bad;
}

static void test(const char *name, DXGI_FORMAT fmt, UINT misc, UINT w, UINT h, int rounds) {
  printf("-- %s\n", name);
  D3D11_TEXTURE2D_DESC d = {};
  d.Width = w; d.Height = h; d.MipLevels = d.ArraySize = 1;
  d.Format = fmt; d.SampleDesc.Count = 1;
  d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
  d.MiscFlags = misc;
  ID3D11Texture2D *t = nullptr;
  HRESULT hr = dev->CreateTexture2D(&d, nullptr, &t);
  if (!check(SUCCEEDED(hr), "crearla", hr)) return;
  HANDLE share = nullptr;
  if (misc & D3D11_RESOURCE_MISC_SHARED_NTHANDLE) {
    IDXGIResource1 *r = nullptr;
    t->QueryInterface(__uuidof(IDXGIResource1), (void **)&r);
    hr = r->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &share);
    r->Release();
    SetHandleInformation(share, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
  } else {
    IDXGIResource *r = nullptr;
    t->QueryInterface(__uuidof(IDXGIResource), (void **)&r);
    hr = r->GetSharedHandle(&share);
    r->Release();
  }
  if (!check(SUCCEEDED(hr) && share, "compartirla", hr)) { t->Release(); return; }
  IDXGIKeyedMutex *k = nullptr;
  if (misc & D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX) check(SUCCEEDED(t->QueryInterface(__uuidof(IDXGIKeyedMutex), (void **)&k)), "turno");

  auto first = [&](int i) { paint(t, ((i * 7) % 200 + 20) / 255.f); };
  if (k) check(k->AcquireSync(0, 1000) == S_OK, "primer turno");
  first(0);
  if (k) k->ReleaseSync(1); else finish_gpu();

  char exe[MAX_PATH], cmd[MAX_PATH + 100];
  GetModuleFileNameA(nullptr, exe, sizeof exe);
  snprintf(cmd, sizeof cmd, "\"%s\" %u %u %llu %d", exe, (unsigned)fmt, misc, (unsigned long long)(uintptr_t)share, rounds);
  STARTUPINFOA si = {sizeof si};
  PROCESS_INFORMATION pi = {};
  LARGE_INTEGER f, a, b;
  QueryPerformanceFrequency(&f);
  if (!check(CreateProcessA(nullptr, cmd, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi), "abrir el otro")) return;
  QueryPerformanceCounter(&a);
  bool ok = true;
  for (int i = 0; k && i < rounds && ok; i++) {
    hr = k->AcquireSync(2, i ? 5000 : 30000);
    if (hr != S_OK) { check(false, "esperar al otro", hr); ok = false; break; }
    if (!i) QueryPerformanceCounter(&a);
    int v = look(t), want = expected(fmt, ((i * 7) % 200 + 21) / 255.f);
    if (v < want - 1 || v > want + 1) { check(false, "ver lo que pintó el otro", v); ok = false; }
    if (i + 1 < rounds) first(i + 1);
    k->ReleaseSync(1);
  }
  QueryPerformanceCounter(&b);
  WaitForSingleObject(pi.hProcess, 30000);
  DWORD code = 99;
  GetExitCodeProcess(pi.hProcess, &code);
  check(code == 0, "el otro terminó bien", code);
  if (!k) { int v = look(t); check(abs(v - expected(fmt, 21 / 255.f)) <= 1, "ver lo que pintó el otro", v); }
  else if (ok) check(true, "ver lo que pintó el otro");
  if (rounds > 1) printf("      %d idas y vueltas, %.2f ms cada una\n", rounds - 1, 1000. * (b.QuadPart - a.QuadPart) / f.QuadPart / (rounds - 1));
  if (misc & D3D11_RESOURCE_MISC_SHARED_NTHANDLE) CloseHandle(share);
  if (k) k->Release();
  t->Release();
}

// Secciones chicas, como las de SteamVR, mientras se crean hilos (cada uno ocupa memoria de tamaños sueltos alrededor)
static DWORD WINAPI nap(void *) { Sleep(20000); return 0; }
static void sections() {
  int failed = 0;
  DWORD error = 0;
  for (int i = 0; i < 1500; i++) {
    if (i % 12 == 0) CloseHandle(CreateThread(nullptr, 65536 + i % 7 * 4096, nap, nullptr, 0, nullptr));
    HANDLE map = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, i % 3 ? 24 : 2800, nullptr);
    if (!MapViewOfFile(map, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0)) { failed++; error = GetLastError(); }
  }
  printf("      %d de 1500 secciones sin lugar\n", failed);
  check(!failed, "memoria compartida chica", error);
}

int main(int argc, char **argv) {
  HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
  if (!check(SUCCEEDED(hr), argc > 1 ? "  otro programa con D3D11" : "D3D11", hr)) return 50;
  if (argc > 4) return other((DXGI_FORMAT)atoi(argv[1]), atoi(argv[2]), (HANDLE)(uintptr_t)strtoull(argv[3], nullptr, 10), atoi(argv[4]));

  // Lo que hace el compositor de SteamVR al medir la placa: pide 8 muestras aunque no las haya, y sigue
  UINT levels = 0;
  dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 8, &levels);
  D3D11_TEXTURE2D_DESC d = {};
  d.Width = d.Height = 256; d.MipLevels = d.ArraySize = 1;
  d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 8;
  d.BindFlags = D3D11_BIND_RENDER_TARGET;
  ID3D11Texture2D *ms = nullptr;
  hr = dev->CreateTexture2D(&d, nullptr, &ms);
  check(SUCCEEDED(hr) == (levels > 0), "8 muestras: contesta si puede", hr);
  if (ms) ms->Release();

  // SteamVR mira si el juego cambió de dispositivo comparando los punteros
  d.SampleDesc.Count = 1;
  ID3D11Texture2D *plain = nullptr;
  dev->CreateTexture2D(&d, nullptr, &plain);
  ID3D11Device *a1 = nullptr, *a2 = nullptr, *a3 = nullptr;
  plain->GetDevice(&a1);
  plain->GetDevice(&a2);
  ctx->GetDevice(&a3);
  check(a1 == dev && a2 == dev && a3 == dev, "GetDevice: siempre el mismo");

  sections();

  const UINT S = D3D11_RESOURCE_MISC_SHARED, K = D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX, N = D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
  test("RGBA", DXGI_FORMAT_R8G8B8A8_UNORM, S, 1152, 1232, 1);
  test("BGRA", DXGI_FORMAT_B8G8R8A8_UNORM, S, 1152, 1232, 1);
  test("RGBA sin tipo", DXGI_FORMAT_R8G8B8A8_TYPELESS, S, 1152, 1232, 1);
  test("RGBA sRGB", DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, S, 1000, 777, 1);
  test("RGBA con turnos", DXGI_FORMAT_R8G8B8A8_UNORM, K, 1152, 1232, 1);
  test("RGBA con turnos, handle de NT", DXGI_FORMAT_R8G8B8A8_UNORM, K | N, 1152, 1232, 1);
  test("300 idas y vueltas", DXGI_FORMAT_R8G8B8A8_UNORM, K, 2304, 1232, 301);
  printf("%d con problemas\n", bad);
  return bad;
}
