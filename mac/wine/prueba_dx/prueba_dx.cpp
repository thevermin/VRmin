// Prueba de DirectX sin ningún juego: dibuja un triángulo, lee el resultado de la placa y mide cuadros por segundo con
// muchos dibujos chicos (lo que hacen los juegos viejos). Una línea de resultado:  DX9 32 BIEN 840 dxmt9
// Se compila una vez por versión (ver compilar.sh): -DDX=8, 9 o 10.
#include <windows.h>
#include <stdio.h>
#include <string.h>
#define DIBUJOS 10000   // (muchos: con pocos, el límite lo pone la pantalla y no se ve cuál es más rápido)
static const int W = 640, H = 480;
static HWND ventana() {
  WNDCLASSA c = {}; c.lpfnWndProc = DefWindowProcA; c.hInstance = GetModuleHandleA(0); c.lpszClassName = "prueba";
  RegisterClassA(&c);
  RECT r = {0, 0, W, H}; AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, 0);
  return CreateWindowA("prueba", "VRmin: prueba de DirectX", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 60, 60,
                       r.right - r.left, r.bottom - r.top, 0, 0, c.hInstance, 0);
}
static void mensajes() { MSG m; while (PeekMessageA(&m, 0, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); } }
static const char *quien() {   // quién dibuja de verdad
  if (GetModuleHandleA("winemetal_dxmt9.dll")) return "dxmt9";
  if (GetModuleHandleA("winemetal.dll")) return "dxmt";
  if (GetModuleHandleA("wined3d.dll")) return "wined3d";
  return "otro";
}
static int fin(const char *r, double fps = 0) {
  char exe[MAX_PATH]; GetModuleFileNameA(0, exe, MAX_PATH);
  char t[200]; snprintf(t, sizeof t, "DX%d %d %s %.0f %s\n", DX, (int)sizeof(void *) * 8, r, fps, quien());
  fputs(t, stdout); fflush(stdout);
  TerminateProcess(GetCurrentProcess(), strcmp(r, "BIEN") ? 1 : 0); return 1;
}
static bool cerca(unsigned p, int r, int g, int b) {   // p en orden BGRA
  int dr = (int)((p >> 16) & 255) - r, dg = (int)((p >> 8) & 255) - g, db = (int)(p & 255) - b;
  return dr * dr + dg * dg + db * db < 300;
}
static double ahora() { LARGE_INTEGER f, t; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t); return (double)t.QuadPart / f.QuadPart; }
#define OK(x, n) do { if (FAILED(x)) return fin("FALLA:" n); } while (0)

#if DX == 8 || DX == 9
#if DX == 8
#include <d3d8.h>
typedef IDirect3DDevice8 Disp;
#else
#include <d3d9.h>
#include <d3dcompiler.h>
typedef IDirect3DDevice9 Disp;
#endif
struct V { float x, y, z, w; DWORD c; };
static V tri[3] = {{320, 60, .5f, 1, 0xffff8000}, {580, 420, .5f, 1, 0xffff8000}, {60, 420, .5f, 1, 0xffff8000}};
int main() {
  HWND h = ventana(); mensajes();
  D3DPRESENT_PARAMETERS p = {};
  p.BackBufferWidth = W; p.BackBufferHeight = H; p.BackBufferFormat = D3DFMT_X8R8G8B8; p.BackBufferCount = 1;
  p.SwapEffect = D3DSWAPEFFECT_DISCARD; p.hDeviceWindow = h; p.Windowed = TRUE;
  p.EnableAutoDepthStencil = TRUE; p.AutoDepthStencilFormat = D3DFMT_D24S8;
  Disp *d = 0;
#if DX == 8
  p.Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;
  IDirect3D8 *o = Direct3DCreate8(D3D_SDK_VERSION); if (!o) return fin("FALLA:crear");
  OK(o->CreateDevice(0, D3DDEVTYPE_HAL, h, D3DCREATE_HARDWARE_VERTEXPROCESSING, &p, &d), "dispositivo");
  IDirect3DVertexBuffer8 *vb; BYTE *m;
  OK(d->CreateVertexBuffer(sizeof tri, 0, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, D3DPOOL_MANAGED, &vb), "vertices");
  OK(vb->Lock(0, 0, &m, 0), "vertices"); memcpy(m, tri, sizeof tri); vb->Unlock();
  d->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE); d->SetStreamSource(0, vb, sizeof(V));
#else
  p.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
  IDirect3D9 *o = Direct3DCreate9(D3D_SDK_VERSION); if (!o) return fin("FALLA:crear");
  OK(o->CreateDevice(0, D3DDEVTYPE_HAL, h, D3DCREATE_HARDWARE_VERTEXPROCESSING, &p, &d), "dispositivo");
  IDirect3DVertexBuffer9 *vb; void *m;
  OK(d->CreateVertexBuffer(sizeof tri, 0, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, D3DPOOL_MANAGED, &vb, 0), "vertices");
  OK(vb->Lock(0, 0, &m, 0), "vertices"); memcpy(m, tri, sizeof tri); vb->Unlock();
  d->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE); d->SetStreamSource(0, vb, 0, sizeof(V));
  // (también un shader, como los juegos de DirectX 9 de verdad: el color sale del vértice por una constante)
  const char *src = "float4 k:register(c0); float4 main(float4 c:COLOR0):COLOR0{return c*k;}";
  ID3DBlob *b = 0; IDirect3DPixelShader9 *ps;
  OK(D3DCompile(src, strlen(src), 0, 0, 0, "main", "ps_2_0", 0, 0, &b, 0), "compilador");
  OK(d->CreatePixelShader((DWORD *)b->GetBufferPointer(), &ps), "shader");
  float k[4] = {1, 1, 1, 1}; d->SetPixelShader(ps); d->SetPixelShaderConstantF(0, k, 1);
#endif
  d->SetRenderState(D3DRS_LIGHTING, FALSE); d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
  d->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
  double t0 = 0; int n = -30; unsigned medio = 0, borde = 0;   // (30 cuadros de calentamiento)
  for (;; n++) {
    if (n == 0) {
      // Se lee lo dibujado antes de presentarlo
      D3DLOCKED_RECT r;
      d->Clear(0, 0, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff2040a0, 1, 0);
      d->BeginScene(); d->DrawPrimitive(D3DPT_TRIANGLELIST, 0, 1); d->EndScene();
#if DX == 8
      IDirect3DSurface8 *bb; OK(d->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb), "leer");
      IDirect3DSurface8 *s; OK(d->CreateImageSurface(W, H, D3DFMT_X8R8G8B8, &s), "leer");
      OK(d->CopyRects(bb, 0, 0, s, 0), "leer");
#else
      IDirect3DSurface9 *bb; OK(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb), "leer");
      IDirect3DSurface9 *s; OK(d->CreateOffscreenPlainSurface(W, H, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &s, 0), "leer");
      OK(d->GetRenderTargetData(bb, s), "leer");
#endif
      OK(s->LockRect(&r, 0, D3DLOCK_READONLY), "leer");
      medio = *(unsigned *)((BYTE *)r.pBits + 300 * r.Pitch + 320 * 4); borde = *(unsigned *)((BYTE *)r.pBits + 10 * r.Pitch + 40);
      s->UnlockRect(); s->Release(); bb->Release();
      if (!cerca(medio, 255, 128, 0) || !cerca(borde, 32, 64, 160)) { printf("colores %08x %08x\n", medio, borde); return fin("COLORES"); }
      t0 = ahora();
    }
    d->Clear(0, 0, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff2040a0, 1, 0);
    d->BeginScene();
    for (int i = 0; i < DIBUJOS; i++) {
#if DX == 9
      k[3] = i * 1e-4f; d->SetPixelShaderConstantF(0, k, 1);
#else
      d->SetRenderState(D3DRS_TEXTUREFACTOR, i);
#endif
      d->DrawPrimitive(D3DPT_TRIANGLELIST, 0, 1);
    }
    d->EndScene(); d->Present(0, 0, 0, 0); mensajes();
    if (n > 0 && ahora() - t0 > 5) return fin("BIEN", n / (ahora() - t0));
  }
}
#else
#include <d3d10.h>
#include <d3dcompiler.h>
int main() {
  HWND h = ventana(); mensajes();
  DXGI_SWAP_CHAIN_DESC c = {}; c.BufferDesc.Width = W; c.BufferDesc.Height = H; c.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  c.SampleDesc.Count = 1; c.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; c.BufferCount = 1; c.OutputWindow = h; c.Windowed = TRUE;
  ID3D10Device *d; IDXGISwapChain *s;
  OK(D3D10CreateDeviceAndSwapChain(0, D3D10_DRIVER_TYPE_HARDWARE, 0, D3D10_CREATE_DEVICE_BGRA_SUPPORT, D3D10_SDK_VERSION, &c, &s, &d), "dispositivo");
  const char *vs = "float4 main(uint i:SV_VertexID):SV_Position{float2 p[3]={float2(0,.75),float2(.8,-.75),float2(-.8,-.75)};return float4(p[i],.5,1);}";
  const char *ps = "cbuffer C{float4 k;};float4 main():SV_Target{return float4(1,128/255.,0,1)*k;}";
  ID3DBlob *bv = 0, *bp = 0; ID3D10VertexShader *v; ID3D10PixelShader *f;
  OK(D3DCompile(vs, strlen(vs), 0, 0, 0, "main", "vs_4_0", 0, 0, &bv, 0), "compilador");
  OK(D3DCompile(ps, strlen(ps), 0, 0, 0, "main", "ps_4_0", 0, 0, &bp, 0), "compilador");
  OK(d->CreateVertexShader(bv->GetBufferPointer(), bv->GetBufferSize(), &v), "shader");
  OK(d->CreatePixelShader(bp->GetBufferPointer(), bp->GetBufferSize(), &f), "shader");
  ID3D10Texture2D *bb, *l; ID3D10RenderTargetView *rt;
  OK(s->GetBuffer(0, __uuidof(ID3D10Texture2D), (void **)&bb), "imagen"); OK(d->CreateRenderTargetView(bb, 0, &rt), "imagen");
  D3D10_TEXTURE2D_DESC td; bb->GetDesc(&td); td.Usage = D3D10_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D10_CPU_ACCESS_READ; td.MiscFlags = 0;
  OK(d->CreateTexture2D(&td, 0, &l), "imagen");
  D3D10_BUFFER_DESC bd = {16, D3D10_USAGE_DEFAULT, D3D10_BIND_CONSTANT_BUFFER, 0, 0}; ID3D10Buffer *cb; OK(d->CreateBuffer(&bd, 0, &cb), "constantes");
  D3D10_VIEWPORT vp = {0, 0, (UINT)W, (UINT)H, 0, 1}; float azul[4] = {32 / 255.f, 64 / 255.f, 160 / 255.f, 1}, k[4] = {1, 1, 1, 1};
  double t0 = 0;
  for (int n = -30;; n++) {
    d->OMSetRenderTargets(1, &rt, 0); d->RSSetViewports(1, &vp); d->VSSetShader(v); d->PSSetShader(f); d->PSSetConstantBuffers(0, 1, &cb);
    d->IASetPrimitiveTopology(D3D10_PRIMITIVE_TOPOLOGY_TRIANGLELIST); d->ClearRenderTargetView(rt, azul);
    for (int i = 0; i < DIBUJOS; i++) { k[3] = i * 1e-4f; d->UpdateSubresource(cb, 0, 0, k, 0, 0); d->Draw(3, 0); }
    if (n == 0) {
      D3D10_MAPPED_TEXTURE2D m; d->CopyResource(l, bb); OK(l->Map(0, D3D10_MAP_READ, 0, &m), "leer");
      unsigned medio = *(unsigned *)((BYTE *)m.pData + 300 * m.RowPitch + 320 * 4), borde = *(unsigned *)((BYTE *)m.pData + 10 * m.RowPitch + 40); l->Unmap(0);
      if (!cerca(medio, 255, 128, 0) || !cerca(borde, 32, 64, 160)) { printf("colores %08x %08x\n", medio, borde); return fin("COLORES"); }
      t0 = ahora();
    }
    HRESULT r = s->Present(0, 0); if (FAILED(r)) return fin("FALLA:presentar"); mensajes();
    if (n > 0 && ahora() - t0 > 5) return fin("BIEN", n / (ahora() - t0));
  }
}
#endif
