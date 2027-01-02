#pragma once
// Native WebView2 File objects only. Never accept a filesystem path from JavaScript.
struct FileDrop final : ICoreWebView2WebMessageReceivedEventHandler {
    std::atomic<ULONG> refs{1};
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG n=--refs;
        if(!n) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out) override {
        static constexpr GUID handler{0x57213f19,0x00e6,0x49fa,{0x8e,0x07,0x89,0x8e,0xa0,0x1e,0xcb,0xd2}};
        if(!out) return E_POINTER;
        *out=nullptr;
        if(id!=IID_IUnknown && id!=handler) return E_NOINTERFACE;
        *out=static_cast<ICoreWebView2WebMessageReceivedEventHandler*>(this);
        AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender,ICoreWebView2WebMessageReceivedEventArgs* args) override {
        using Microsoft::WRL::ComPtr;
        // Interface IDs from the pinned SDK (MinGW lacks the uuidof specializations).
        static constexpr GUID extra{0x06fc7ab7,0xc90c,0x4297,{0x93,0x89,0x33,0xca,0x01,0xcf,0x6d,0x5e}};
        static constexpr GUID file{0xf2c19559,0x6bc1,0x4583,{0xa7,0x57,0x90,0x02,0x1b,0xe9,0xaf,0xec}};
        ComPtr<ICoreWebView2WebMessageReceivedEventArgs2> details;
        ComPtr<ICoreWebView2ObjectCollectionView> objects;
        UINT32 count=0;
        if(FAILED(args->QueryInterface(extra,(void**)details.GetAddressOf())) ||
           FAILED(details->get_AdditionalObjects(&objects)) || !objects ||
           FAILED(objects->get_Count(&count)) || !count) return S_OK;
        LPWSTR origin=nullptr;
        if(FAILED(args->get_Source(&origin)) || !origin) return S_OK;
        bool local=wcscmp(origin,L"about:blank")==0;
        CoTaskMemFree(origin);
        if(!local) return S_OK;
        auto session=questSession();
        std::vector<std::wstring> paths;
        for(UINT32 i=0;session && count<=16 && i<count;i++) {
            ComPtr<IUnknown> item;
            ComPtr<ICoreWebView2File> f;
            LPWSTR path=nullptr;
            if(FAILED(objects->GetValueAtIndex(i,&item)) || !item ||
               FAILED(item->QueryInterface(file,(void**)f.GetAddressOf())) ||
               FAILED(f->get_Path(&path)) || !path) break;
            paths.emplace_back(path);
            CoTaskMemFree(path);
        }
        bool ok=paths.size()==count && sendFiles(paths,session);
        sender->PostWebMessageAsString(ok?L"files-offered":L"files-error");
        return S_OK;
    }
};
