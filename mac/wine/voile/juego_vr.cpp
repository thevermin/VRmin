// Un juego de VR mínimo para probar SteamVR en el motor Linux de Voile: 20 segundos de ojo izquierdo rojo y derecho azul.
//   x86_64-w64-mingw32-clang++ -O2 -static -I<openvr>/headers -o juego_vr.exe juego_vr.cpp -ld3d11 -ldxgi
// (carga openvr_api.dll, que va al lado)
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <openvr.h>
#include <vector>
#include <windows.h>

// «pesado»: como uno de Unity entrando a un mundo. Dibuja los dos ojos juntos con 4 muestras y un shader caro, los resuelve,
// los copia a uno por ojo, los muestra también en una ventana, y mientras tanto cuatro hilos cargan texturas y mallas
static ID3D11Device *dev;
static std::atomic<int> beat{0};
static std::atomic<bool> over{false};
static DWORD WINAPI loader(void *seed) {
  unsigned r = (unsigned)(uintptr_t)seed * 7919 + 1;
  std::vector<uint32_t> px(2048 * 2048);
  std::vector<ID3D11Resource *> kept;
  for (int n = 0; !over; n++) {
    r = r * 1664525 + 1013904223;
    const UINT size = 64u << (r >> 20) % 6;
    for (size_t i = 0; i < px.size(); i += 997) px[i] = r ^ (uint32_t)i;
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = d.Height = size; d.ArraySize = 1; d.SampleDesc.Count = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    D3D11_SUBRESOURCE_DATA mips[12];
    for (UINT m = size; m; m /= 2) mips[d.MipLevels++] = {px.data(), m * 4, 0};
    ID3D11Texture2D *t = nullptr;
    ID3D11ShaderResourceView *v = nullptr;
    if (FAILED(dev->CreateTexture2D(&d, mips, &t))) { printf("carga: textura\n"); continue; }
    dev->CreateShaderResourceView(t, nullptr, &v);
    D3D11_BUFFER_DESC b = {size * 256, D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    ID3D11Buffer *vb = nullptr;
    dev->CreateBuffer(&b, mips, &vb);
    if (vb) vb->Release();
    if (v) v->Release();
    kept.push_back(t);
    if (kept.size() > 24) { kept[0]->Release(); kept.erase(kept.begin()); }
    if (n % 16 == 0) Sleep(1);
  }
  return 0;
}
static DWORD WINAPI watch(void *) {
  for (int last = -1, still = 0; !over; Sleep(1000)) {
    const int now = beat;
    still = now == last ? still + 1 : 0;
    last = now;
    if (still == 8) { printf("COLGADO en el cuadro %d, paso %d\n", now / 10, now % 10); fflush(stdout); Sleep(25000); TerminateProcess(GetCurrentProcess(), 7); }
  }
  return 0;
}
static int heavy(vr::IVRCompositor *comp, UINT w, UINT h, bool handoff, ULONGLONG length) {
  auto compile = (HRESULT(WINAPI *)(const void *, SIZE_T, const char *, const void *, void *, const char *, const char *, UINT, UINT, ID3DBlob **, ID3DBlob **))
      GetProcAddress(LoadLibraryA("d3dcompiler_47.dll"), "D3DCompile");
  static const char code[] = R"(cbuffer C : register(b0) { float4 k; };
float4 vs(uint i : SV_VertexID) : SV_Position { float2 q = float2((i << 1) & 2, i & 2); return float4(q * float2(2, -2) + float2(-1, 1), 0, 1); }
float4 ps(float4 p : SV_Position) : SV_Target { float a = 0; if (k.w != 7) return float4(0, 1, 0, 1); for (int i = 0; i < (int)k.x; i++) a += sin(a + p.y * .01 + i); return float4(p.x < k.y ? 1 : 0, a * .0001, p.x < k.y ? 0 : 1, 1); })";
  ID3DBlob *bv = nullptr, *bp = nullptr;
  if (!compile || FAILED(compile(code, sizeof code - 1, "", nullptr, nullptr, "vs", "vs_5_0", 0, 0, &bv, nullptr)) ||
      FAILED(compile(code, sizeof code - 1, "", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &bp, nullptr))) { printf("sin compilador\n"); return 20; }
  WNDCLASSA wc = {};
  wc.lpfnWndProc = DefWindowProcA; wc.lpszClassName = "juego";
  RegisterClassA(&wc);
  HWND win = CreateWindowA("juego", "juego", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 50, 50, 854, 480, nullptr, nullptr, nullptr, nullptr);
  DXGI_SWAP_CHAIN_DESC sd = {};
  sd.BufferDesc = {854, 480, {0, 1}, DXGI_FORMAT_R8G8B8A8_UNORM}; sd.SampleDesc.Count = 1;
  sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.BufferCount = 2; sd.OutputWindow = win; sd.Windowed = TRUE;
  sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
  IDXGISwapChain *chain = nullptr;
  ID3D11DeviceContext *ctx = nullptr;
  if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &sd, &chain, &dev, nullptr, &ctx))) return 21;
  ID3D11VertexShader *vs; ID3D11PixelShader *ps; ID3D11Buffer *cb;
  dev->CreateVertexShader(bv->GetBufferPointer(), bv->GetBufferSize(), nullptr, &vs);
  dev->CreatePixelShader(bp->GetBufferPointer(), bp->GetBufferSize(), nullptr, &ps);
  D3D11_BUFFER_DESC bd = {16, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
  dev->CreateBuffer(&bd, nullptr, &cb);
  D3D11_TEXTURE2D_DESC d = {};
  d.Width = w * 2; d.Height = h; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1;
  d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
  ID3D11Texture2D *flat, *ms = nullptr, *eye[2], *back;
  dev->CreateTexture2D(&d, nullptr, &flat);
  d.Width = w;
  for (auto &e : eye) dev->CreateTexture2D(&d, nullptr, &e);
  d.Width = w * 2; d.SampleDesc.Count = 4; d.BindFlags = D3D11_BIND_RENDER_TARGET;
  if (FAILED(dev->CreateTexture2D(&d, nullptr, &ms))) return 22;
  ID3D11RenderTargetView *rt, *brt;
  dev->CreateRenderTargetView(ms, nullptr, &rt);
  chain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&back);
  dev->CreateRenderTargetView(back, nullptr, &brt);
  CreateThread(nullptr, 0, watch, nullptr, 0, nullptr);
  int frames = 0, failed = 0;
  for (ULONGLONG start = GetTickCount64(), t; (t = GetTickCount64() - start) < length; frames++) {
    if (frames == 100) for (int i = 0; i < 4; i++) CreateThread(nullptr, 0, loader, (void *)(uintptr_t)(i + 1), 0, nullptr);
    MSG m;
    while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
    beat = frames * 10 + 8;
    vr::TrackedDevicePose_t pose[vr::k_unMaxTrackedDeviceCount];
    beat = frames * 10 + 1;
    comp->WaitGetPoses(pose, vr::k_unMaxTrackedDeviceCount, nullptr, 0);
    beat = frames * 10 + 2;
    D3D11_MAPPED_SUBRESOURCE map;
    ctx->Map(cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &map);
    // (de a ratos, cuadros que no llegan a tiempo, y alguno larguísimo)
    const float k[4] = {frames % 400 == 399 ? 9000.f : t / 5000 % 2 ? 300.f : 40.f, (float)w, 0, 7};
    memcpy(map.pData, k, 16);
    ctx->Unmap(cb, 0);
    D3D11_VIEWPORT vp = {0, 0, w * 2.f, (float)h, 0, 1};
    ctx->RSSetViewports(1, &vp);
    ctx->OMSetRenderTargets(1, &rt, nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs, nullptr, 0); ctx->PSSetShader(ps, nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, &cb);
    ctx->Draw(3, 0);
    ctx->ResolveSubresource(flat, 0, ms, 0, d.Format);
    for (UINT i = 0; i < 2; i++) {
      D3D11_BOX b = {i * w, 0, 0, i * w + w, h, 1};
      ctx->CopySubresourceRegion(eye[i], 0, 0, 0, 0, flat, 0, &b);
      vr::Texture_t x = {eye[i], vr::TextureType_DirectX, vr::ColorSpace_Gamma};
      beat = frames * 10 + 3 + i;
      if (comp->Submit((vr::EVREye)i, &x)) failed++;
    }
    const float grey[4] = {.2f, .2f, .2f, 1};
    ctx->ClearRenderTargetView(brt, grey);
    beat = frames * 10 + 5;
    chain->Present(0, 0);
    beat = frames * 10 + 6;
    if (handoff) comp->PostPresentHandoff();
    beat = frames * 10 + 7;
  }
  over = true;
  printf("pesado: %d cuadros, %d que SteamVR no aceptó\n", frames, failed); fflush(stdout);
  return 0;
}

int main(int argc, char **argv) {
  HMODULE m = LoadLibraryA("openvr_api.dll");
  auto init = (uint32_t (*)(vr::EVRInitError *, vr::EVRApplicationType, const char *))GetProcAddress(m, "VR_InitInternal2");
  auto get = (void *(*)(const char *, vr::EVRInitError *))GetProcAddress(m, "VR_GetGenericInterface");
  auto text = (const char *(*)(vr::EVRInitError))GetProcAddress(m, "VR_GetVRInitErrorAsSymbol");
  auto end = (void (*)())GetProcAddress(m, "VR_ShutdownInternal");
  vr::EVRInitError e = vr::VRInitError_None;
  for (int i = 0; i < 20; i++) {   // (SteamVR puede estar abriéndose)
    init(&e, vr::VRApplication_Scene, nullptr);
    if (e == vr::VRInitError_None) break;
    printf("VR_Init: %s\n", text(e)); fflush(stdout);
    Sleep(2000);
  }
  if (e != vr::VRInitError_None) return 1;
  auto sys = (vr::IVRSystem *)get(vr::IVRSystem_Version, &e);
  auto comp = (vr::IVRCompositor *)get(vr::IVRCompositor_Version, &e);
  printf("compositor: %p %s\n", (void *)comp, text(e)); fflush(stdout);
  if (!sys || !comp) return 2;
  if (argc > 1) {
    uint32_t w, h;
    sys->GetRecommendedRenderTargetSize(&w, &h);
    const int r = heavy(comp, w, h, !strcmp(argv[1], "entrega"), argc > 2 ? atoi(argv[2]) * 1000 : 60000);
    end();
    return r;
  }
  ID3D11DeviceContext *ctx;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) return 3;
  uint32_t w, h;
  sys->GetRecommendedRenderTargetSize(&w, &h);
  printf("tamaño por ojo: %ux%u\n", w, h); fflush(stdout);
  D3D11_TEXTURE2D_DESC d = {};
  d.Width = w; d.Height = h; d.MipLevels = d.ArraySize = 1;
  d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1;
  d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
  ID3D11Texture2D *t[2];
  ID3D11RenderTargetView *v[2];
  for (int i = 0; i < 2; i++)
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &t[i])) || FAILED(dev->CreateRenderTargetView(t[i], nullptr, &v[i]))) return 4;
  int frames = 0, last = -1, failed = 0;
  for (ULONGLONG start = GetTickCount64(); GetTickCount64() - start < 20000; frames++) {
    vr::TrackedDevicePose_t pose[vr::k_unMaxTrackedDeviceCount];
    int p = comp->WaitGetPoses(pose, vr::k_unMaxTrackedDeviceCount, nullptr, 0);
    float red[4] = {1, 0, 0, 1}, blue[4] = {0, 0, 1, 1};
    ctx->ClearRenderTargetView(v[0], red);
    ctx->ClearRenderTargetView(v[1], blue);
    int s = 0;
    for (int i = 0; i < 2; i++) {
      vr::Texture_t x = {t[i], vr::TextureType_DirectX, vr::ColorSpace_Gamma};
      int r = comp->Submit((vr::EVREye)i, &x);
      if (r) s = r;
    }
    if (s) failed++;
    if (s * 1000 + p != last) { last = s * 1000 + p; printf("cuadro %d: WaitGetPoses %d, Submit %d\n", frames, p, s); fflush(stdout); }
  }
  printf("%d cuadros en 20 s, %d que SteamVR no aceptó\n", frames, failed); fflush(stdout);
  end();
  return failed > frames / 2 ? 5 : 0;
}
