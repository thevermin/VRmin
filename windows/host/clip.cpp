// El portapapeles compartido con el visor (como en la Mac): lo que copiás en la PC se puede pegar en el visor, y al revés.
// Se revisa cada medio segundo con el número de cambios de Windows; lo que llega del visor no se vuelve a mandar.
#include "host.h"
#include <thread>

static std::mutex clipLock;
static DWORD g_ownSeq = 0;   // (el cambio que hizo VRmin al pegar lo del visor: no se manda de vuelta)

static std::string readClip() {
    std::string t;
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !OpenClipboard(nullptr)) return t;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (const wchar_t *w = (const wchar_t *)GlobalLock(h)) { t = utf8(w); GlobalUnlock(h); }
    }
    CloseClipboard();
    return t;
}

void clipStart() {
    std::thread([] {
        DWORD last = GetClipboardSequenceNumber();
        while (true) {
            Sleep(500);
            DWORD seq = GetClipboardSequenceNumber();
            if (seq == last) continue;
            last = seq;
            { std::lock_guard<std::mutex> g(clipLock); if (seq == g_ownSeq) continue; }
            if (!questConnected()) continue;
            std::string t = readClip();
            if (t.empty() || t.size() > 200000) continue;
            questSendText(Json::object().set("type", "clip").set("text", t).dump());
        }
    }).detach();
}

/// Lo copiado en el visor queda en el portapapeles de la PC
void clipSet(const std::string &text) {
    std::wstring w = wide(text);
    if (!OpenClipboard(nullptr)) return;
    EmptyClipboard();
    if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t))) {
        memcpy(GlobalLock(h), w.c_str(), (w.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(h);
        if (!SetClipboardData(CF_UNICODETEXT, h)) GlobalFree(h);
    }
    CloseClipboard();
    std::lock_guard<std::mutex> g(clipLock);
    g_ownSeq = GetClipboardSequenceNumber();
}
