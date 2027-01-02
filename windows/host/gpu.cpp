#include "gpu.h"
#include <thread>
#include <d3d10.h>
#include <d3dcompiler.h>
#include <cstring>

// Read both eyes directly from SteamVR. Padding is outside the visible eye bounds.
// NV12 uses separate luma and chroma views of the same encoder input texture.
static const char shader[]=R"(
Texture2D<float4> eyes : register(t0);
SamplerState linearClamp : register(s0);
cbuffer Layout : register(b0) {
    float4 dims;
    float4 allocation;
    float4 warp[1024];
};
float4 vertex(uint id : SV_VertexID) : SV_Position {
    return float4(id==2 ? 3 : -1, id==1 ? 3 : -1, 0, 1);
}
float3 pixel(float2 p) {
    float2 uv=p/dims.xy;
    uint eye=uv.x>=0.5 ? 1 : 0;
    float2 idx=saturate(float2(uv.x*2-eye,uv.y))*1023;
    uint2 i=min(uint2(idx),uint2(1022,1022));
    float2 a=float2(warp[i.x][eye],warp[i.y].z);
    float2 b=float2(warp[i.x+1][eye],warp[i.y+1].z);
    float2 src=clamp(lerp(a,b,idx-i)*dims.zw,0.5,dims.zw-0.5);
    src.x+=eye*dims.z;
    return eyes.SampleLevel(linearClamp,src/allocation.xy,0).rgb;
}
float y709(float3 rgb) { return dot(rgb,float3(.2126,.7152,.0722)); }
float luma(float4 p:SV_Position):SV_Target {
    return (16+219*y709(pixel(p.xy)))/255;
}
float2 chroma(float4 p:SV_Position):SV_Target {
    float2 q=p.xy*2;
    float3 rgb=(pixel(q-.5)+pixel(q+.5)+pixel(q+float2(.5,-.5))+pixel(q+float2(-.5,.5)))*.25;
    return (128+224*(rgb.br-y709(rgb))/float2(1.8556,1.5748))/255;
}
)";
#define DX(call) do { HRESULT result=(call); if(FAILED(result)){logmsg("[GPU] %s failed (0x%08lx)",#call,(unsigned long)result);return false;} }while(0)

bool GameGpu::open(const uint8_t* b) {
    width=2*(b[5]*256+b[6]); height=b[7]*256+b[8];
    if (!width || !height || width>8192 || height>4096 || b[9]>1) return false;
    D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
    DX(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT|D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
        &level,1,D3D11_SDK_VERSION,&device,nullptr,&ctx));
    DxPtr<ID3D10Multithread> mt;
    DX(ctx.As(&mt));
    mt->SetMultithreadProtected(TRUE);
    for(int i=0;i<3;i++) {
        uint64_t handle;
        memcpy(&handle,b+10+8*i,8);
        DxPtr<ID3D11Texture2D> tex;
        DX(device->OpenSharedResource((HANDLE)(uintptr_t)handle,IID_PPV_ARGS(&tex)));
        D3D11_TEXTURE2D_DESC d{};
        tex->GetDesc(&d);
        if(d.Width!=UINT(width)||d.Height!=UINT(height)||d.SampleDesc.Count!=1||d.ArraySize!=1||
           d.Format!=(b[9]?DXGI_FORMAT_R8G8B8A8_TYPELESS:DXGI_FORMAT_B8G8R8A8_TYPELESS)) return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
        view.Format=b[9]?DXGI_FORMAT_R8G8B8A8_UNORM:DXGI_FORMAT_B8G8R8A8_UNORM;
        view.Texture2D.MipLevels=1;
        DX(device->CreateShaderResourceView(tex.Get(),&view,&eyes[i]));
    }
    const char* entries[]={"vertex","luma","chroma"};
    for(int i=0;i<3;i++) {
        DxPtr<ID3DBlob> code,error;
        HRESULT hr=D3DCompile(shader,strlen(shader),nullptr,nullptr,nullptr,entries[i],
            i?"ps_5_0":"vs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
        if(FAILED(hr) && error) logmsg("[GPU] %s",(char*)error->GetBufferPointer());
        DX(hr);
        if(!i) DX(device->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&vs));
        else DX(device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&ps[i-1]));
    }
    D3D11_SAMPLER_DESC sd{};
    sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc=D3D11_COMPARISON_NEVER;
    sd.MaxAnisotropy=1;
    DX(device->CreateSamplerState(&sd,&sampler));
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth=sizeof(Layout); bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    DX(device->CreateBuffer(&bd,nullptr,&constants));
    D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};
    DX(device->CreateQuery(&q,&done));
    if(SUCCEEDED(ctx.As(&events))) completed=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs.Get(),nullptr,0);
    ctx->PSSetSamplers(0,1,sampler.GetAddressOf());
    ctx->PSSetConstantBuffers(0,1,constants.GetAddressOf());
    return true;
}

bool GameGpu::convert(int slot,int ew,int eh,const Stream& st,GpuFrame& f) {
    if(slot<0||slot>=3||ew<1||eh<1||ew*2>width||eh>height||st.W%4||st.H%2) return false;
    auto& v=st.fov;
    float dims[]={float(st.W),float(st.H),float(ew),float(eh)};
    if(memcmp(layout.dims,dims,sizeof dims)||last.level!=v.level||last.size!=v.size||
        last.cx[0]!=v.cx[0]||last.cx[1]!=v.cx[1]||last.cy!=v.cy) {
        memcpy(layout.dims,dims,sizeof dims);
        layout.allocation[0]=float(width); layout.allocation[1]=float(height);
        for(int c=0;c<3;c++) {
            auto map=v.on()?v.forward(c==2?v.cy:v.cx[c]):std::vector<float>{};
            if(v.on() && map.size()!=1024) return false;
            for(int i=0;i<1024;i++) layout.map[i][c]=v.on()?map[i]:i/1023.f;
        }
        ctx->UpdateSubresource(constants.Get(),0,nullptr,&layout,0,0);
        last=v;
    }
    f.device=device; f.rejected=rejected;
    D3D11_TEXTURE2D_DESC d{};
    d.Width=st.W; d.Height=st.H; d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
    d.Format=DXGI_FORMAT_NV12; d.BindFlags=D3D11_BIND_RENDER_TARGET;
    DX(device->CreateTexture2D(&d,nullptr,&f.tex));
    DxPtr<ID3D11RenderTargetView> planes[2];
    for(int i=0;i<2;i++) {
        D3D11_RENDER_TARGET_VIEW_DESC rt{};
        rt.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;
        rt.Format=i?DXGI_FORMAT_R8G8_UNORM:DXGI_FORMAT_R8_UNORM;
        DX(device->CreateRenderTargetView(f.tex.Get(),&rt,&planes[i]));
    }
    ctx->PSSetShaderResources(0,1,eyes[slot].GetAddressOf());
    for(int i=0;i<2;i++) {
        D3D11_VIEWPORT vp{0,0,float(st.W>>i),float(st.H>>i),0,1};
        ctx->RSSetViewports(1,&vp);
        ctx->OMSetRenderTargets(1,planes[i].GetAddressOf(),nullptr);
        ctx->PSSetShader(ps[i].Get(),nullptr,0);
        ctx->Draw(3,0);
    }
    ID3D11ShaderResourceView* empty=nullptr;
    ctx->PSSetShaderResources(0,1,&empty);
    ctx->OMSetRenderTargets(0,nullptr,nullptr);
    // The producer can reuse a shared slot only after both reads have completed.
    if(completed) {
        events->Flush1(D3D11_CONTEXT_TYPE_ALL,completed);
        if(WaitForSingleObject(completed,250)!=WAIT_OBJECT_0) {
            logmsg("[GPU] Frame completion event timed out");
            stuck=true;
            return false;
        }
        DX(device->GetDeviceRemovedReason());
        return true;
    }
    ctx->End(done.Get()); ctx->Flush();
    auto start=nowNs();
    HRESULT hr;
    while((hr=ctx->GetData(done.Get(),nullptr,0,D3D11_ASYNC_GETDATA_DONOTFLUSH))==S_FALSE) {
        if(nowNs()-start>250000000ull) {logmsg("[GPU] Frame fence timed out");stuck=true;return false;}
        SwitchToThread();
    }
    DX(hr);
    return true;
}

// On-demand check. No desktop capture, SteamVR, network or headset needed.
static std::atomic<int> checkResult{0};
static bool checkTransfer(const Stream& st) {
    DxPtr<ID3D11Device> producer;
    DxPtr<ID3D11DeviceContext> context;
    DX(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        nullptr,0,D3D11_SDK_VERSION,&producer,nullptr,&context));
    D3D11_TEXTURE2D_DESC d{};
    d.Width=256; d.Height=128; d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
    d.Format=DXGI_FORMAT_B8G8R8A8_TYPELESS;
    d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    d.MiscFlags=D3D11_RESOURCE_MISC_SHARED;
    std::vector<uint32_t> pixels(d.Width*d.Height);
    for(UINT i=0;i<pixels.size();i++) pixels[i]=(i%256<128)?0xffff0000:0xff0000ff;
    D3D11_SUBRESOURCE_DATA data{pixels.data(),256*4,0};
    DxPtr<ID3D11Texture2D> source[3];
    uint8_t offer[34]={15,0,0,0,1,0,128,0,128,0};
    for(int i=0;i<3;i++) {
        DX(producer->CreateTexture2D(&d,&data,&source[i]));
        DxPtr<IDXGIResource> resource;
        DX(source[i].As(&resource));
        HANDLE h=nullptr;
        DX(resource->GetSharedHandle(&h));
        uint64_t handle=(uintptr_t)h;
        memcpy(offer+10+i*8,&handle,8);
    }
    context->Flush();
    GameGpu importer;
    if(!importer.open(offer)) return false;
    checkResult=2;
    auto f=std::make_shared<GpuFrame>();
    if(!importer.convert(1,128,128,st,*f)) return false;
    // Only the diagnostic reads pixels back. Check limited-range BT.709 Y, U and V.
    f->tex->GetDesc(&d);
    d.BindFlags=0; d.Usage=D3D11_USAGE_STAGING; d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    DxPtr<ID3D11Texture2D> read;
    DX(importer.device->CreateTexture2D(&d,nullptr,&read));
    importer.ctx->CopyResource(read.Get(),f->tex.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    DX(importer.ctx->Map(read.Get(),0,D3D11_MAP_READ,0,&m));
    auto y=(const uint8_t*)m.pData+m.RowPitch*(d.Height/2);
    auto uv=(const uint8_t*)m.pData+m.RowPitch*(d.Height+d.Height/4);
    int left=(d.Width/4)&~1u,right=(3*d.Width/4)&~1u;
    bool ok=abs(y[left]-63)<=2 && abs(y[right]-32)<=2 &&
        abs(uv[left]-102)<=2 && abs(uv[left+1]-240)<=2 &&
        abs(uv[right]-240)<=2 && abs(uv[right+1]-118)<=2;
    logmsg("[GPU test] L %d %d %d R %d %d %d",y[left],uv[left],uv[left+1],y[right],uv[right],uv[right+1]);
    importer.ctx->Unmap(read.Get(),0);
    if(!ok) return false;
    checkResult=3;
    std::atomic<bool> output{false};
    VideoEncoder test("GPU test",[&](const uint8_t*,size_t n,bool,uint64_t){if(n) output=true;});
    for(int i=0;i<200 && !output && !*f->rejected;i++) {
        if(!test.busy()) test.encode(nullptr,st.W,st.H,st.fps,st.bitrate,st.hevc,i==0,i+1,f);
        Sleep(20);
    }
    return output.load();
}

void startGpuTest() {
    if(gameActive() || gamesBusy()) return;
    int old=checkResult;
    if((old>0 && old<4) || !checkResult.compare_exchange_strong(old,1)) return;
    std::thread([]{
        auto st=currentStream();
        logmsg("[GPU test] %d x %d, %d Hz, %s",st.W,st.H,st.fps,st.hevc?"HEVC":"H.264");
        bool ok=checkTransfer(st);
        checkResult=ok?4:-checkResult.load();
        logmsg("[GPU test] Result %d",checkResult.load());
    }).detach();
}
int gpuTestState() { return checkResult.load(); }
