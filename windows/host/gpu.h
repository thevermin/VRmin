#pragma once
#include "host.h"
#include <d3d11_3.h>
#include <wrl/client.h>

template<class T> using DxPtr = Microsoft::WRL::ComPtr<T>;
struct GpuFrame {
    DxPtr<ID3D11Texture2D> tex;
    DxPtr<ID3D11Device> device;
    std::shared_ptr<std::atomic<bool>> rejected;
};

struct GameGpu {
    DxPtr<ID3D11Device> device;
    DxPtr<ID3D11DeviceContext> ctx;
    DxPtr<ID3D11ShaderResourceView> eyes[3];
    DxPtr<ID3D11VertexShader> vs;
    DxPtr<ID3D11PixelShader> ps[2];
    DxPtr<ID3D11SamplerState> sampler;
    DxPtr<ID3D11Buffer> constants;
    DxPtr<ID3D11Query> done;
    DxPtr<ID3D11DeviceContext3> events;
    HANDLE completed=nullptr;
    ~GameGpu() { if(completed) CloseHandle(completed); }
    GameGpu()=default;
    GameGpu(const GameGpu&)=delete;
    GameGpu& operator=(const GameGpu&)=delete;
    std::shared_ptr<std::atomic<bool>> rejected=std::make_shared<std::atomic<bool>>(false);
    struct Layout {
        float dims[4], allocation[4], map[1024][4];
    } layout{};
    Fovea last{"0"};
    int width=0,height=0;
    bool stuck=false;   // the GPU never finished reading a slot
    bool open(const uint8_t* offer);
    bool convert(int slot,int ew,int eh,const Stream& st,GpuFrame& frame);
};
