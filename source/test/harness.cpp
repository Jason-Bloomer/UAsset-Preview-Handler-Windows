// Test harness that drives UAssetPreview.dll the same way Explorer / prevhost do.
//   harness thumb   <dll> <asset> <size> <out.bmp>
//   harness preview <dll|com> <asset> <w> <h> <out-prefix> [stream|file|item]
//   harness cocreate               (CoCreateInstance through the registry, after regsvr32)
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <thumbcache.h>
#include <propsys.h>
#include <cstdio>
#include <string>

static const GUID CLSID_P = {0xff079f6c, 0x5650, 0x4570, {0xae, 0x8a, 0x7b, 0x22, 0x45, 0x48, 0x7b, 0x30}};
static const GUID CLSID_T = {0xa85905ad, 0x9931, 0x4dd4, {0xb7, 0x13, 0xc5, 0x71, 0xce, 0x77, 0x0e, 0x64}};
static const GUID kIID_IClassFactory = {0x00000001, 0x0000, 0x0000, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID kIID_IPreviewHandler = {0x8895b1c6, 0xb41f, 0x4c1c, {0xa5, 0x62, 0x0d, 0x56, 0x42, 0x50, 0x83, 0x6f}};
static const GUID kIID_IThumbnailProvider = {0xe357fccd, 0xa995, 0x4576, {0xb0, 0x1f, 0x23, 0x46, 0x30, 0x15, 0x4e, 0x96}};
static const GUID kIID_IInitializeWithStream = {0xb824b49d, 0x22ac, 0x4161, {0xac, 0x8a, 0x99, 0x16, 0xe8, 0xfa, 0x3f, 0x7f}};
static const GUID kIID_IInitializeWithFile = {0xb7d14566, 0x0509, 0x4cce, {0xa7, 0x1f, 0x0a, 0x55, 0x42, 0x33, 0xbd, 0x9b}};
static const GUID kIID_IInitializeWithItem = {0x7f73be3f, 0xfb79, 0x493c, {0xa6, 0xc7, 0x7e, 0xe1, 0x4e, 0x24, 0x58, 0x41}};
static const GUID kIID_IShellItem = {0x43826d1e, 0xe718, 0x42ee, {0xbc, 0x55, 0xa1, 0xe2, 0x61, 0xc3, 0x7b, 0xfe}};
static const GUID kIID_Vis = {0x196bf9a5, 0xb346, 0x4ef0, {0xaa, 0x1e, 0x5d, 0xcd, 0xb7, 0x67, 0x68, 0xb1}};

typedef HRESULT(WINAPI* GetClassObjectFn)(REFCLSID, REFIID, void**);

static IClassFactory* GetFactory(const wchar_t* dll, const GUID& clsid) {
    HMODULE h = LoadLibraryW(dll);
    if (!h) { printf("LoadLibrary failed: %lu\n", GetLastError()); return nullptr; }
    auto fn = (GetClassObjectFn)(void*)GetProcAddress(h, "DllGetClassObject");
    if (!fn) { printf("no DllGetClassObject\n"); return nullptr; }
    IClassFactory* cf = nullptr;
    HRESULT hr = fn(clsid, kIID_IClassFactory, (void**)&cf);
    if (FAILED(hr)) { printf("DllGetClassObject hr=0x%08lx\n", hr); return nullptr; }
    return cf;
}

static bool SaveBmp(const wchar_t* path, HBITMAP bmp) {
    BITMAP bm;
    if (!GetObject(bmp, sizeof(bm), &bm)) return false;
    BITMAPINFOHEADER bi = {};
    bi.biSize = sizeof(bi);
    bi.biWidth = bm.bmWidth;
    bi.biHeight = bm.bmHeight;
    bi.biPlanes = 1;
    bi.biBitCount = 32;
    bi.biCompression = BI_RGB;
    DWORD size = bm.bmWidth * bm.bmHeight * 4;
    void* px = malloc(size);
    HDC dc = GetDC(nullptr);
    GetDIBits(dc, bmp, 0, bm.bmHeight, px, (BITMAPINFO*)&bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    BITMAPFILEHEADER fh = {};
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(bi);
    fh.bfSize = fh.bfOffBits + size;
    FILE* f = _wfopen(path, L"wb");
    if (!f) { free(px); return false; }
    fwrite(&fh, sizeof(fh), 1, f);
    fwrite(&bi, sizeof(bi), 1, f);
    fwrite(px, size, 1, f);
    fclose(f);
    free(px);
    return true;
}

static void Pump(int ms) {
    DWORD end = GetTickCount() + ms;
    while ((int)(end - GetTickCount()) > 0) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(5);
    }
}

static bool Capture(HWND child, const std::wstring& path) {
    RECT rc;
    GetClientRect(child, &rc);
    HDC wdc = GetDC(child);
    HDC mdc = CreateCompatibleDC(wdc);
    HBITMAP bmp = CreateCompatibleBitmap(wdc, rc.right, rc.bottom);
    HGDIOBJ old = SelectObject(mdc, bmp);
    SendMessageW(child, WM_PRINTCLIENT, (WPARAM)mdc, PRF_CLIENT);
    SelectObject(mdc, old);
    bool ok = SaveBmp(path.c_str(), bmp);
    DeleteObject(bmp);
    DeleteDC(mdc);
    ReleaseDC(child, wdc);
    return ok;
}

int wmain(int argc, wchar_t** argv) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (argc < 2) return 2;
    std::wstring mode = argv[1];

    if (mode == L"thumb" && argc >= 6) {
        IClassFactory* cf = GetFactory(argv[2], CLSID_T);
        if (!cf) return 3;
        IThumbnailProvider* tp = nullptr;
        HRESULT hr = cf->CreateInstance(nullptr, kIID_IThumbnailProvider, (void**)&tp);
        if (FAILED(hr)) { printf("CreateInstance hr=0x%08lx\n", hr); return 4; }
        IInitializeWithStream* iws = nullptr;
        tp->QueryInterface(kIID_IInitializeWithStream, (void**)&iws);
        IStream* st = nullptr;
        hr = SHCreateStreamOnFileEx(argv[3], STGM_READ | STGM_SHARE_DENY_NONE, 0, FALSE, nullptr, &st);
        if (FAILED(hr)) { printf("stream hr=0x%08lx\n", hr); return 5; }
        hr = iws->Initialize(st, STGM_READ);
        HBITMAP bmp = nullptr;
        WTS_ALPHATYPE at;
        DWORD t0 = GetTickCount();
        hr = tp->GetThumbnail(_wtoi(argv[4]), &bmp, &at);
        BITMAP bm = {};
        if (bmp) GetObject(bmp, sizeof(bm), &bm);
        printf("GetThumbnail hr=0x%08lx size=%ldx%ld alpha=%d time=%lums\n", hr, bm.bmWidth, bm.bmHeight, (int)at, GetTickCount() - t0);
        if (SUCCEEDED(hr) && bmp) { SaveBmp(argv[5], bmp); DeleteObject(bmp); }
        st->Release(); iws->Release(); tp->Release(); cf->Release();
        return SUCCEEDED(hr) ? 0 : 1;
    }

    if (mode == L"preview" && argc >= 7) {
        int w = _wtoi(argv[4]), h = _wtoi(argv[5]);
        std::wstring prefix = argv[6];
        std::wstring how = argc >= 8 ? argv[7] : L"stream";
        IPreviewHandler* ph = nullptr;
        HRESULT hr;
        if (std::wstring(argv[2]) == L"com") {
            hr = CoCreateInstance(CLSID_P, nullptr, CLSCTX_INPROC_SERVER, kIID_IPreviewHandler, (void**)&ph);
            printf("CoCreateInstance(preview) hr=0x%08lx\n", hr);
        } else {
            IClassFactory* cf = GetFactory(argv[2], CLSID_P);
            if (!cf) return 3;
            hr = cf->CreateInstance(nullptr, kIID_IPreviewHandler, (void**)&ph);
            cf->Release();
        }
        if (FAILED(hr) || !ph) return 4;

        WNDCLASSW wc = {};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"HarnessHost";
        RegisterClassW(&wc);
        HWND host = CreateWindowW(L"HarnessHost", L"host", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, w + 40, h + 60, nullptr, nullptr,
                                  wc.hInstance, nullptr);
        IStream* st = nullptr;
        if (how == L"item") {
            IShellItem* item = nullptr;
            wchar_t full[MAX_PATH];
            GetFullPathNameW(argv[3], MAX_PATH, full, nullptr);
            hr = SHCreateItemFromParsingName(full, nullptr, kIID_IShellItem, (void**)&item);
            IInitializeWithItem* iwi = nullptr;
            hr = ph->QueryInterface(kIID_IInitializeWithItem, (void**)&iwi);
            if (SUCCEEDED(hr)) { hr = iwi->Initialize(item, STGM_READ); iwi->Release(); }
            if (item) item->Release();
            printf("InitializeWithItem hr=0x%08lx\n", hr);
        } else if (how == L"file") {
            IInitializeWithFile* iwf = nullptr;
            hr = ph->QueryInterface(kIID_IInitializeWithFile, (void**)&iwf);
            if (SUCCEEDED(hr)) { hr = iwf->Initialize(argv[3], STGM_READ); iwf->Release(); }
            printf("InitializeWithFile hr=0x%08lx\n", hr);
        } else {
            IInitializeWithStream* iws = nullptr;
            hr = ph->QueryInterface(kIID_IInitializeWithStream, (void**)&iws);
            if (FAILED(hr)) return 7;
            SHCreateStreamOnFileEx(argv[3], STGM_READ | STGM_SHARE_DENY_NONE, 0, FALSE, nullptr, &st);
            hr = iws->Initialize(st, STGM_READ);
            iws->Release();
            printf("InitializeWithStream hr=0x%08lx\n", hr);
        }
        RECT rc = {0, 0, w, h};
        hr = ph->SetWindow(host, &rc);
        DWORD t0 = GetTickCount();
        hr = ph->DoPreview();
        printf("DoPreview hr=0x%08lx (%lums)\n", hr, GetTickCount() - t0);
        Pump(150);
        HWND child = GetWindow(host, GW_CHILD);
        if (!child) { printf("no child window\n"); return 6; }
        Capture(child, prefix + L"_0dark.bmp");

        // scroll the details
        SendMessageW(child, WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)(-360)), MAKELPARAM(w / 2, h / 2));
        Pump(100);
        Capture(child, prefix + L"_1scrolled.bmp");

        // Explorer switches to a light theme and narrows the pane
        IPreviewHandlerVisuals* vis = nullptr;
        if (SUCCEEDED(ph->QueryInterface(kIID_Vis, (void**)&vis))) { vis->SetBackgroundColor(RGB(255, 255, 255)); vis->Release(); }
        RECT rc2 = {0, 0, w * 45 / 100, h};
        ph->SetRect(&rc2);
        Pump(150);
        Capture(child, prefix + L"_2narrow_light.bmp");

        hr = ph->Unload();
        printf("Unload hr=0x%08lx, child still exists=%d\n", hr, IsWindow(child));
        ULONG left = ph->Release();
        printf("Release -> %lu\n", left);
        if (st) st->Release();
        DestroyWindow(host);
        return 0;
    }

    if (mode == L"cocreate") {
        IThumbnailProvider* tp = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_T, nullptr, CLSCTX_INPROC_SERVER, kIID_IThumbnailProvider, (void**)&tp);
        printf("CoCreateInstance(thumbnail) hr=0x%08lx\n", hr);
        if (tp) tp->Release();
        IPreviewHandler* ph = nullptr;
        hr = CoCreateInstance(CLSID_P, nullptr, CLSCTX_INPROC_SERVER, kIID_IPreviewHandler, (void**)&ph);
        printf("CoCreateInstance(preview) hr=0x%08lx\n", hr);
        if (ph) ph->Release();
        return 0;
    }
    printf("bad args\n");
    return 2;
}
