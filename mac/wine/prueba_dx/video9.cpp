// Cómo dibujan sus videos los juegos de DirectX 9 (Bink): tres imágenes de un canal (brillo, y dos de color a la mitad
// de tamaño) que un shader junta. Prueba las cuatro formas de mandarle cada cuadro a la placa, y lee lo que llegó.
// Una línea por forma:  VIDEO dinamica-descartar ps_2_0 BIEN   o lo que llegó de cada capa (128, 77 y 179 es lo correcto)
#include <windows.h>
#include <d3d9.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <string.h>
struct V { float x, y, z, w, u, v; };
int main() {
  WNDCLASSA c = {}; c.lpfnWndProc = DefWindowProcA; c.lpszClassName = "v"; RegisterClassA(&c);
  HWND h = CreateWindowA("v", "VRmin: prueba de video", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 60, 60, 660, 520, 0, 0, 0, 0);
  D3DPRESENT_PARAMETERS p = {}; p.BackBufferWidth = 640; p.BackBufferHeight = 480; p.BackBufferFormat = D3DFMT_X8R8G8B8;
  p.SwapEffect = D3DSWAPEFFECT_DISCARD; p.hDeviceWindow = h; p.Windowed = TRUE;
  IDirect3D9 *o = Direct3DCreate9(D3D_SDK_VERSION); IDirect3DDevice9 *d;
  if (!o || FAILED(o->CreateDevice(0, D3DDEVTYPE_HAL, h, D3DCREATE_HARDWARE_VERTEXPROCESSING, &p, &d))) { puts("VIDEO sin dispositivo"); return 1; }
  const char *ps = "sampler2D t[3]:register(s0);float4 main(float2 u:TEXCOORD0):COLOR{return float4(tex2D(t[0],u).a,tex2D(t[1],u).a,tex2D(t[2],u).a,1);}";
  const char *vs = "void main(float4 p:POSITION,float2 u:TEXCOORD0,out float4 q:POSITION,out float2 w:TEXCOORD0){q=p;w=u;}";
  const char *modelos[2][2] = {{"ps_2_0", "vs_2_0"}, {"ps_3_0", "vs_3_0"}};
  const char *formas[4] = {"dinamica-descartar", "dinamica", "administrada", "de-memoria"};
  static V cuad[4] = {{-1, 1, 0, 1, 0, 0}, {1, 1, 0, 1, 1, 0}, {-1, -1, 0, 1, 0, 1}, {1, -1, 0, 1, 1, 1}};
  D3DVERTEXELEMENT9 el[] = {{0, 0, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_POSITION, 0}, {0, 16, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0}, D3DDECL_END()};
  IDirect3DVertexDeclaration9 *decl; d->CreateVertexDeclaration(el, &decl);
  IDirect3DSurface9 *s, *bb; d->CreateOffscreenPlainSurface(640, 480, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &s, 0);
  const int valor[3] = {128, 77, 179};   // brillo, cr, cb
  for (int m = 0; m < 2; m++) {
    ID3DBlob *bp = 0, *bv = 0; IDirect3DPixelShader9 *P; IDirect3DVertexShader9 *X;
    if (FAILED(D3DCompile(ps, strlen(ps), 0, 0, 0, "main", modelos[m][0], 0, 0, &bp, 0)) || FAILED(D3DCompile(vs, strlen(vs), 0, 0, 0, "main", modelos[m][1], 0, 0, &bv, 0))) { puts("VIDEO sin compilador"); return 1; }
    d->CreatePixelShader((DWORD *)bp->GetBufferPointer(), &P); d->CreateVertexShader((DWORD *)bv->GetBufferPointer(), &X);
    for (int f = 0; f < 4; f++) {
      IDirect3DTexture9 *t[3] = {}, *orig[3] = {}; bool creadas = true;
      for (int i = 0; i < 3; i++) {
        int w = i ? 640 : 1280, a = i ? 360 : 720;
        creadas &= SUCCEEDED(d->CreateTexture(w, a, 1, f < 2 ? D3DUSAGE_DYNAMIC : 0, D3DFMT_A8, f == 2 ? D3DPOOL_MANAGED : D3DPOOL_DEFAULT, &t[i], 0));
        if (f == 3) creadas &= SUCCEEDED(d->CreateTexture(w, a, 1, 0, D3DFMT_A8, D3DPOOL_SYSTEMMEM, &orig[i], 0));
      }
      if (!creadas) { printf("VIDEO %s %s NO CREA LAS IMAGENES\n", formas[f], modelos[m][0]); continue; }
      unsigned px = 0;
      for (int n = 0; n < 6; n++) {
        // (como Bink: las tres tomadas a la vez, y después escribe todas)
        D3DLOCKED_RECT r[3];
        for (int i = 0; i < 3; i++) (f == 3 ? orig[i] : t[i])->LockRect(0, &r[i], 0, f == 0 ? D3DLOCK_DISCARD : 0);
        for (int i = 0; i < 3; i++) for (int y = 0; y < (i ? 360 : 720); y++) memset((BYTE *)r[i].pBits + y * r[i].Pitch, n < 5 ? 20 * n : valor[i], i ? 640 : 1280);
        for (int i = 0; i < 3; i++) { (f == 3 ? orig[i] : t[i])->UnlockRect(0); if (f == 3) d->UpdateTexture(orig[i], t[i]); }
        d->Clear(0, 0, D3DCLEAR_TARGET, 0, 1, 0); d->BeginScene();
        d->SetVertexDeclaration(decl); d->SetPixelShader(P); d->SetVertexShader(X); d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE); d->SetRenderState(D3DRS_ZENABLE, FALSE);
        for (int i = 0; i < 3; i++) { d->SetTexture(i, t[i]); d->SetSamplerState(i, D3DSAMP_MINFILTER, D3DTEXF_LINEAR); d->SetSamplerState(i, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR); }
        d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, cuad, sizeof(V)); d->EndScene();
        if (n == 5) {
          D3DLOCKED_RECT q; d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb); d->GetRenderTargetData(bb, s); bb->Release();
          s->LockRect(&q, 0, D3DLOCK_READONLY); px = *(unsigned *)((BYTE *)q.pBits + 200 * q.Pitch + 800); s->UnlockRect();
        }
        d->Present(0, 0, 0, 0);
      }
      int R = px >> 16 & 255, G = px >> 8 & 255, B = px & 255;
      bool bien = abs(R - valor[0]) < 3 && abs(G - valor[1]) < 3 && abs(B - valor[2]) < 3;
      if (bien) printf("VIDEO %s %s BIEN\n", formas[f], modelos[m][0]); else printf("VIDEO %s %s MAL: %d %d %d\n", formas[f], modelos[m][0], R, G, B);
      fflush(stdout);
      for (int i = 0; i < 3; i++) { d->SetTexture(i, 0); t[i]->Release(); if (orig[i]) orig[i]->Release(); }
    }
  }
  // Como Alan Wake y otros con Bink: dos juegos de imágenes que se alternan. El que se va a mostrar se toma «solo para
  // leer», y el video se escribe justo en ese: en Windows llega igual a la placa, al dibujarlo.
  {
    ID3DBlob *bp = 0, *bv = 0; IDirect3DPixelShader9 *P; IDirect3DVertexShader9 *X; IDirect3DTexture9 *t[2][3]; D3DLOCKED_RECT r[2][3]; unsigned px = 0;
    D3DCompile(ps, strlen(ps), 0, 0, 0, "main", "ps_2_0", 0, 0, &bp, 0); D3DCompile(vs, strlen(vs), 0, 0, 0, "main", "vs_2_0", 0, 0, &bv, 0);
    d->CreatePixelShader((DWORD *)bp->GetBufferPointer(), &P); d->CreateVertexShader((DWORD *)bv->GetBufferPointer(), &X);
    for (int k = 0; k < 2; k++) for (int i = 0; i < 3; i++) {
      if (FAILED(d->CreateTexture(i ? 640 : 1280, i ? 360 : 720, 1, 0, D3DFMT_A8, D3DPOOL_MANAGED, &t[k][i], 0))) { puts("VIDEO alternadas NO CREA"); TerminateProcess(GetCurrentProcess(), 1); }
      t[k][i]->LockRect(0, &r[k][i], 0, 0); t[k][i]->UnlockRect(0);
    }
    for (int n = 0, cual = 0; n < 7; n++) {
      int nueva = 1 - cual;
      for (int k = 0; k < 2; k++) for (int i = 0; i < 3; i++) t[k][i]->LockRect(0, &r[k][i], 0, k == cual ? 0 : D3DLOCK_READONLY);
      for (int i = 0; i < 3; i++) for (int y = 0; y < (i ? 360 : 720); y++) memset((BYTE *)r[nueva][i].pBits + y * r[nueva][i].Pitch, n < 6 ? 20 * n + 5 : valor[i], i ? 640 : 1280);
      for (int k = 0; k < 2; k++) for (int i = 0; i < 3; i++) t[k][i]->UnlockRect(0);
      cual = nueva;
      d->Clear(0, 0, D3DCLEAR_TARGET, 0, 1, 0); d->BeginScene(); d->SetVertexDeclaration(decl); d->SetPixelShader(P); d->SetVertexShader(X);
      for (int i = 0; i < 3; i++) d->SetTexture(i, t[cual][i]);
      d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, cuad, sizeof(V)); d->EndScene();
      if (n == 6) {
        D3DLOCKED_RECT q; d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb); d->GetRenderTargetData(bb, s); bb->Release();
        s->LockRect(&q, 0, D3DLOCK_READONLY); px = *(unsigned *)((BYTE *)q.pBits + 200 * q.Pitch + 800); s->UnlockRect();
      }
      d->Present(0, 0, 0, 0);
    }
    int R = px >> 16 & 255, G = px >> 8 & 255, B = px & 255;
    if (abs(R - valor[0]) < 3 && abs(G - valor[1]) < 3 && abs(B - valor[2]) < 3) puts("VIDEO alternadas BIEN"); else printf("VIDEO alternadas MAL: %d %d %d\n", R, G, B);
    fflush(stdout);
  }
  TerminateProcess(GetCurrentProcess(), 0);
}
