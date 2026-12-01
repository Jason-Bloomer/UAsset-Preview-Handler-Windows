// Unreal Asset Preview for Windows Explorer - COM shell extension.
//
//  * Thumbnail provider (IThumbnailProvider): the thumbnail the Unreal Editor saved inside each
//    .uasset / .umap, with a thin asset-type colour bar like the Content Browser. Assets without a
//    saved thumbnail get a type card ("SM  Static Mesh") instead of a blank icon.
//  * Preview handler (IPreviewHandler): the same thumbnail, large, plus asset details: type,
//    engine version, package path, and the asset-registry tags (dimensions, triangle counts,
//    parent class, blend mode, source file...).
//
// Self-registers per-user (HKCU, no admin needed) with `regsvr32 UAssetPreview.dll`; when run
// elevated it registers machine-wide as well. Structure follows ModelPreview.dll.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <windowsx.h>
#include <ole2.h>
#include <ocidl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <thumbcache.h>
#include <propsys.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include "uasset.h"

// ---------------------------------------------------------------------------------------------
// GUIDs
// ---------------------------------------------------------------------------------------------

// {FF079F6C-5650-4570-AE8A-7B2245487B30}
static const GUID CLSID_UAssetPreviewHandler = {0xff079f6c, 0x5650, 0x4570, {0xae, 0x8a, 0x7b, 0x22, 0x45, 0x48, 0x7b, 0x30}};
// {A85905AD-9931-4DD4-B713-C571CE770E64}
static const GUID CLSID_UAssetThumbnailProvider = {0xa85905ad, 0x9931, 0x4dd4, {0xb7, 0x13, 0xc5, 0x71, 0xce, 0x77, 0x0e, 0x64}};
static const wchar_t* kPreviewClsidStr = L"{FF079F6C-5650-4570-AE8A-7B2245487B30}";
static const wchar_t* kThumbClsidStr = L"{A85905AD-9931-4DD4-B713-C571CE770E64}";

static const GUID kIID_IPreviewHandler = {0x8895b1c6, 0xb41f, 0x4c1c, {0xa5, 0x62, 0x0d, 0x56, 0x42, 0x50, 0x83, 0x6f}};
static const GUID kIID_IPreviewHandlerFrame = {0xfec87aaf, 0x35f9, 0x447a, {0xad, 0xb7, 0x20, 0x23, 0x44, 0x91, 0x40, 0x1a}};
static const GUID kIID_IPreviewHandlerVisuals = {0x196bf9a5, 0xb346, 0x4ef0, {0xaa, 0x1e, 0x5d, 0xcd, 0xb7, 0x67, 0x68, 0xb1}};
static const GUID kIID_IThumbnailProvider = {0xe357fccd, 0xa995, 0x4576, {0xb0, 0x1f, 0x23, 0x46, 0x30, 0x15, 0x4e, 0x96}};
static const GUID kIID_IInitializeWithStream = {0xb824b49d, 0x22ac, 0x4161, {0xac, 0x8a, 0x99, 0x16, 0xe8, 0xfa, 0x3f, 0x7f}};
static const GUID kIID_IInitializeWithFile = {0xb7d14566, 0x0509, 0x4cce, {0xa7, 0x1f, 0x0a, 0x55, 0x42, 0x33, 0xbd, 0x9b}};
static const GUID kIID_IInitializeWithItem = {0x7f73be3f, 0xfb79, 0x493c, {0xa6, 0xc7, 0x7e, 0xe1, 0x4e, 0x24, 0x58, 0x41}};
static const GUID kBHID_Stream = {0x1cebb3ab, 0x7c10, 0x499a, {0xa4, 0x17, 0x92, 0xca, 0x16, 0xc4, 0xcb, 0x83}};
static const GUID kIID_IStream = {0x0000000c, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID kIID_IObjectWithSite = {0xfc4801a3, 0x2ba9, 0x11cf, {0xa2, 0x29, 0x00, 0xaa, 0x00, 0x3d, 0x73, 0x52}};
static const GUID kIID_IOleWindow = {0x00000114, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID kIID_IUnknown = {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID kIID_IClassFactory = {0x00000001, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

static const wchar_t* kShellExPreview = L"{8895b1c6-b41f-4c1c-a562-0d564250836f}";
static const wchar_t* kShellExThumb = L"{e357fccd-a995-4576-b01f-234630154e96}";
static const wchar_t* kPrevhostAppId = L"{6d2b5079-2f0b-48dd-ab7f-97cec514d30b}";
static const wchar_t* kExtensions[] = {L".uasset", L".umap"};
static const wchar_t* kPreviewName = L"Unreal Asset Preview Handler (.uasset/.umap)";
static const wchar_t* kThumbName = L"Unreal Asset Thumbnail Provider (.uasset/.umap)";

static HINSTANCE g_hInst = nullptr;
static std::atomic<long> g_dllRefs{0};
static const wchar_t* kVersion = L"1.0.0";

// ---------------------------------------------------------------------------------------------
// Diagnostic log: %LOCALAPPDATA%\UAssetPreview\log.txt (or ...\AppData\LocalLow\UAssetPreview\log.txt
// at low integrity). Kernel32 only.
// ---------------------------------------------------------------------------------------------

static void LogWrite(const std::wstring& line) {
    wchar_t base[MAX_PATH] = {}, prof[MAX_PATH] = {};
    std::wstring candidates[2];
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH)) candidates[0] = std::wstring(base) + L"\\UAssetPreview";
    if (GetEnvironmentVariableW(L"USERPROFILE", prof, MAX_PATH)) candidates[1] = std::wstring(prof) + L"\\AppData\\LocalLow\\UAssetPreview";
    int n = WideCharToMultiByte(CP_UTF8, 0, line.c_str(), (int)line.size(), nullptr, 0, nullptr, nullptr);
    std::string u((size_t)std::max(0, n), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, line.c_str(), (int)line.size(), &u[0], n, nullptr, nullptr);
    u += "\r\n";
    for (const std::wstring& dir : candidates) {
        if (dir.empty()) continue;
        CreateDirectoryW(dir.c_str(), nullptr);
        std::wstring file = dir + L"\\log.txt";
        WIN32_FILE_ATTRIBUTE_DATA fa;
        bool big = GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &fa) && (fa.nFileSizeHigh || fa.nFileSizeLow > 2u * 1024 * 1024);
        HANDLE h = CreateFileW(file.c_str(), big ? GENERIC_WRITE : FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, big ? CREATE_ALWAYS : OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;
        DWORD w = 0;
        WriteFile(h, u.data(), (DWORD)u.size(), &w, nullptr);
        CloseHandle(h);
        return;
    }
}

static void Log(const wchar_t* fmt, ...) {
    DWORD savedErr = GetLastError();
    wchar_t msg[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(msg, 2047, fmt, ap);
    va_end(ap);
    msg[2047] = 0;
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t exe[MAX_PATH] = L"?";
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const wchar_t* exeName = wcsrchr(exe, L'\\');
    exeName = exeName ? exeName + 1 : exe;
    wchar_t head[256];
    _snwprintf(head, 255, L"%04u-%02u-%02u %02u:%02u:%02u.%03u [%ls pid=%lu tid=%lu] ", t.wYear, t.wMonth, t.wDay, t.wHour,
               t.wMinute, t.wSecond, t.wMilliseconds, exeName, GetCurrentProcessId(), GetCurrentThreadId());
    head[255] = 0;
    LogWrite(std::wstring(head) + msg);
    SetLastError(savedErr);
}

static std::wstring GuidStr(REFGUID g) {
    wchar_t buf[64];
    _snwprintf(buf, 63, L"{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", (unsigned long)g.Data1, g.Data2, g.Data3,
               g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    buf[63] = 0;
    return buf;
}

static const wchar_t* IntegrityLevel() {
    HANDLE tok;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return L"?";
    BYTE buf[256];
    DWORD len = 0;
    const wchar_t* r = L"?";
    if (GetTokenInformation(tok, TokenIntegrityLevel, buf, sizeof(buf), &len)) {
        auto* til = (TOKEN_MANDATORY_LABEL*)buf;
        DWORD rid = *GetSidSubAuthority(til->Label.Sid, (DWORD)(UCHAR)(*GetSidSubAuthorityCount(til->Label.Sid) - 1));
        r = rid < 0x2000 ? L"low" : rid < 0x3000 ? L"medium" : rid < 0x4000 ? L"high" : L"system";
    }
    CloseHandle(tok);
    return r;
}

// ---------------------------------------------------------------------------------------------
// Utilities
// ---------------------------------------------------------------------------------------------

static std::wstring ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)std::max(0, n), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}
static std::string ToUtf8(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)std::max(0, n), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

static bool LooksLikeFullPath(const wchar_t* p) {
    if (!p || !p[0]) return false;
    if (p[1] == L':' && (p[2] == L'\\' || p[2] == L'/')) return true;
    if (p[0] == L'\\' && p[1] == L'\\') return true;
    return false;
}

static std::wstring FormatBytes(uint64_t n) {
    wchar_t b[64];
    if (n < 1024) swprintf(b, 64, L"%llu bytes", (unsigned long long)n);
    else if (n < 1024 * 1024) swprintf(b, 64, L"%.1f KB", n / 1024.0);
    else if (n < 1024ull * 1024 * 1024) swprintf(b, 64, L"%.1f MB", n / (1024.0 * 1024.0));
    else swprintf(b, 64, L"%.2f GB", n / (1024.0 * 1024.0 * 1024.0));
    return b;
}

typedef UINT(WINAPI* GetDpiForWindowFn)(HWND);
static UINT WindowDpi(HWND hwnd) {
    static GetDpiForWindowFn fn = (GetDpiForWindowFn)(void*)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    UINT dpi = fn ? fn(hwnd) : 0;
    if (!dpi) {
        HDC dc = GetDC(hwnd);
        dpi = (UINT)GetDeviceCaps(dc, LOGPIXELSY);
        ReleaseDC(hwnd, dc);
    }
    return dpi ? dpi : 96;
}

static DWORD ReadSettingDword(const wchar_t* name, DWORD def) {
    DWORD v = def, size = sizeof(v), type = 0;
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\UAssetPreview", 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, name, nullptr, &type, (BYTE*)&v, &size) != ERROR_SUCCESS || type != REG_DWORD) v = def;
        RegCloseKey(k);
    }
    return v;
}

// ---------------------------------------------------------------------------------------------
// Byte sources: IStream (thumbnails, preview via stream) and a file handle (preview via path).
// Only the few regions we need are read, so multi-GB assets are cheap.
// ---------------------------------------------------------------------------------------------

class StreamSource : public ua::Source {
public:
    explicit StreamSource(IStream* s) : s_(s) {
        STATSTG st = {};
        if (SUCCEEDED(s_->Stat(&st, STATFLAG_DEFAULT))) {
            size_ = st.cbSize.QuadPart;
            if (st.pwcsName) {
                name_ = st.pwcsName;
                CoTaskMemFree(st.pwcsName);
            }
        }
        if (!size_) {
            LARGE_INTEGER zero = {};
            ULARGE_INTEGER end = {};
            if (SUCCEEDED(s_->Seek(zero, STREAM_SEEK_END, &end))) size_ = end.QuadPart;
        }
    }
    uint64_t Size() const override { return size_; }
    bool ReadAt(uint64_t off, void* dst, size_t n) override {
        if (off > size_ || n > size_ - off) return false;
        LARGE_INTEGER li;
        li.QuadPart = (LONGLONG)off;
        if (FAILED(s_->Seek(li, STREAM_SEEK_SET, nullptr))) return false;
        uint8_t* p = (uint8_t*)dst;
        while (n > 0) {
            ULONG chunk = (ULONG)std::min<size_t>(n, 1u << 24), got = 0;
            HRESULT hr = s_->Read(p, chunk, &got);
            if (FAILED(hr) || got == 0) return false;
            p += got;
            n -= got;
        }
        return true;
    }
    const std::wstring& Name() const { return name_; }

private:
    IStream* s_;
    uint64_t size_ = 0;
    std::wstring name_;
};

class FileSource : public ua::Source {
public:
    explicit FileSource(const std::wstring& path) {
        h_ = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                         OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, nullptr);
        LARGE_INTEGER sz = {};
        if (h_ != INVALID_HANDLE_VALUE && GetFileSizeEx(h_, &sz)) size_ = (uint64_t)sz.QuadPart;
    }
    ~FileSource() override { if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_); }
    bool Ok() const { return h_ != INVALID_HANDLE_VALUE; }
    uint64_t Size() const override { return size_; }
    bool ReadAt(uint64_t off, void* dst, size_t n) override {
        if (off > size_ || n > size_ - off) return false;
        uint8_t* p = (uint8_t*)dst;
        while (n > 0) {
            OVERLAPPED ov = {};
            ov.Offset = (DWORD)off;
            ov.OffsetHigh = (DWORD)(off >> 32);
            DWORD chunk = (DWORD)std::min<size_t>(n, 1u << 24), got = 0;
            if (!ReadFile(h_, p, chunk, &got, &ov) || got == 0) return false;
            p += got;
            off += got;
            n -= got;
        }
        return true;
    }

private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
    uint64_t size_ = 0;
};

// ---------------------------------------------------------------------------------------------
// Loaded asset (shared by the thumbnail provider and the preview handler)
// ---------------------------------------------------------------------------------------------

struct Asset {
    bool ok = false;           // it is an Unreal package
    ua::PackageInfo info;
    std::wstring fileName;     // "SM_Rock.uasset"
    std::string stem;          // "SM_Rock"
    bool isMap = false;
    std::string cls;           // short class
    ua::Image thumb;           // decoded saved thumbnail (empty if none)
    std::string thumbError;
};

static void LoadAsset(ua::Source& src, const std::wstring& nameHint, Asset& a) {
    a = Asset();
    const wchar_t* base = nameHint.empty() ? L"" : PathFindFileNameW(nameHint.c_str());
    a.fileName = base;
    std::wstring stem = a.fileName;
    size_t dot = stem.find_last_of(L'.');
    if (dot != std::wstring::npos) {
        a.isMap = _wcsicmp(stem.c_str() + dot, L".umap") == 0;
        stem.resize(dot);
    }
    a.stem = ToUtf8(stem);
    a.ok = ua::ReadPackage(src, a.info);
    if (!a.ok) return;
    a.cls = ua::MainClass(a.info, a.stem, a.isMap);
    if (const ua::Thumbnail* t = ua::BestThumbnail(a.info, a.cls)) {
        if (!ua::DecodeThumbnail(src, *t, a.thumb, a.thumbError)) a.thumb = ua::Image();
    }
}

// ---------------------------------------------------------------------------------------------
// Drawing: thumbnail + type bar, or a type card when the asset has no saved thumbnail.
// Renders into a 32-bit top-down DIB section (B,G,R,A); alpha is set opaque.
// ---------------------------------------------------------------------------------------------

struct Dib {
    HDC dc = nullptr;
    HBITMAP bmp = nullptr, old = nullptr;
    uint32_t* px = nullptr;
    int w = 0, h = 0;
    bool Create(int width, int height) {
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = width;
        bi.bmiHeader.biHeight = -height;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bmp || !bits) return false;
        px = (uint32_t*)bits;
        w = width;
        h = height;
        dc = CreateCompatibleDC(nullptr);
        if (!dc) return false;
        old = (HBITMAP)SelectObject(dc, bmp);
        return true;
    }
    HBITMAP Detach() {  // keep the bitmap, drop the DC
        if (dc) { SelectObject(dc, old); DeleteDC(dc); dc = nullptr; }
        HBITMAP b = bmp;
        bmp = nullptr;
        return b;
    }
    ~Dib() {
        if (dc) { SelectObject(dc, old); DeleteDC(dc); }
        if (bmp) DeleteObject(bmp);
    }
};

static uint32_t ToBgra(uint32_t rgb) {  // 0xRRGGBB -> DIB pixel (bytes B,G,R,A = 0xAARRGGBB as uint32)
    return 0xFF000000u | (rgb & 0xFFFFFFu);
}
static COLORREF ToColorref(uint32_t rgb) { return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF); }

static void FillPx(Dib& d, int x0, int y0, int x1, int y1, uint32_t bgra) {
    x0 = std::max(0, x0); y0 = std::max(0, y0); x1 = std::min(d.w, x1); y1 = std::min(d.h, y1);
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) d.px[(size_t)y * d.w + x] = bgra;
}

static HFONT MakeFont(int pixelHeight, int weight) {
    return CreateFontW(-std::max(6, pixelHeight), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

// Fits `text` on one line inside `width` by shrinking the font down to `minPx`, then ellipsis.
static void DrawFittedText(HDC dc, const std::wstring& text, RECT r, int startPx, int minPx, int weight, COLORREF color) {
    int px = startPx;
    HFONT f = nullptr;
    for (;; px = px * 9 / 10) {
        if (f) DeleteObject(f);
        f = MakeFont(px, weight);
        HGDIOBJ o = SelectObject(dc, f);
        SIZE sz = {};
        GetTextExtentPoint32W(dc, text.c_str(), (int)text.size(), &sz);
        SelectObject(dc, o);
        if (sz.cx <= r.right - r.left || px <= minPx) break;
    }
    HGDIOBJ o = SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    ::SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), (int)text.size(), &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, o);
    DeleteObject(f);
}

static void ForceOpaque(Dib& d) {
    for (size_t i = 0, n = (size_t)d.w * d.h; i < n; i++) d.px[i] |= 0xFF000000u;
}

// Draws the asset image (saved thumbnail or type card) into a size x size DIB.
static bool RenderTile(const Asset& a, int size, bool typeBar, Dib& d) {
    if (!d.Create(size, size)) return false;
    const uint32_t color = ua::TypeColor(a.cls);
    const int bar = typeBar ? std::max(2, std::min(8, (size * 7 + 99) / 200)) : 0;
    if (a.thumb.w > 0) {
        // letterbox non-square thumbnails on the editor's dark background
        FillPx(d, 0, 0, size, size, 0xFF151515u);
        int avail = size - bar;
        int tw = size, th = avail;
        if ((double)a.thumb.w / a.thumb.h > (double)tw / th) th = std::max(1, (int)((double)tw * a.thumb.h / a.thumb.w));
        else tw = std::max(1, (int)((double)th * a.thumb.w / a.thumb.h));
        ua::Image scaled;
        ua::Resample(a.thumb, tw, th, scaled);
        int ox = (size - tw) / 2, oy = (avail - th) / 2;
        for (int y = 0; y < th; y++)
            memcpy(d.px + (size_t)(oy + y) * size + ox, scaled.px.data() + (size_t)y * tw, (size_t)tw * 4);
    } else {
        // type card: vertical gradient, big badge, type name
        for (int y = 0; y < size; y++) {
            float t = (float)y / std::max(1, size - 1);
            int c = (int)(52 - 22 * t);
            FillPx(d, 0, y, size, y + 1, 0xFF000000u | (uint32_t)(c | (c << 8) | ((c + 1) << 16)));
        }
        std::wstring badge = ToWide(ua::TypeBadge(a.cls));
        std::wstring name = ToWide(a.cls.empty() ? std::string("Unreal Asset") : ua::FriendlyClassName(a.cls));
        RECT rb = {size / 12, size / 10, size - size / 12, size * 62 / 100};
        int badgePx = badge.size() <= 1 ? size * 44 / 100 : badge.size() == 2 ? size * 36 / 100 : size * 27 / 100;
        DrawFittedText(d.dc, badge, rb, badgePx, 6, FW_BOLD, ToColorref(color));
        if (size >= 48) {
            RECT rn = {size / 16, size * 62 / 100, size - size / 16, size * 80 / 100};
            DrawFittedText(d.dc, name, rn, std::max(7, size / 11), std::max(6, size / 18), FW_SEMIBOLD, RGB(214, 216, 220));
            std::wstring sub;
            if (a.info.cooked) sub = L"cooked";
            else if (!a.ok) sub = L"unreadable";
            if (!sub.empty()) {
                RECT rs = {size / 16, size * 79 / 100, size - size / 16, size * 92 / 100};
                DrawFittedText(d.dc, sub, rs, std::max(7, size / 14), 6, FW_NORMAL, RGB(150, 152, 158));
            }
        }
        GdiFlush();
    }
    if (bar) FillPx(d, 0, size - bar, size, size, ToBgra(color));
    ForceOpaque(d);
    return true;
}

// ---------------------------------------------------------------------------------------------
// Preview handler
// ---------------------------------------------------------------------------------------------

static const wchar_t* kWndClass = L"UAssetPreviewHandlerWindow_1";

class PreviewHandler : public IPreviewHandler,
                       public IInitializeWithStream,
                       public IInitializeWithFile,
                       public IInitializeWithItem,
                       public IObjectWithSite,
                       public IOleWindow,
                       public IPreviewHandlerVisuals {
public:
    PreviewHandler() { g_dllRefs++; }
    virtual ~PreviewHandler() {
        Cleanup();
        if (site_) site_->Release();
        if (frame_) frame_->Release();
        g_dllRefs--;
    }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualIID(riid, kIID_IUnknown) || IsEqualIID(riid, kIID_IPreviewHandler)) *ppv = static_cast<IPreviewHandler*>(this);
        else if (IsEqualIID(riid, kIID_IInitializeWithStream)) *ppv = static_cast<IInitializeWithStream*>(this);
        else if (IsEqualIID(riid, kIID_IInitializeWithFile)) *ppv = static_cast<IInitializeWithFile*>(this);
        else if (IsEqualIID(riid, kIID_IInitializeWithItem)) *ppv = static_cast<IInitializeWithItem*>(this);
        else if (IsEqualIID(riid, kIID_IObjectWithSite)) *ppv = static_cast<IObjectWithSite*>(this);
        else if (IsEqualIID(riid, kIID_IOleWindow)) *ppv = static_cast<IOleWindow*>(this);
        else if (IsEqualIID(riid, kIID_IPreviewHandlerVisuals)) *ppv = static_cast<IPreviewHandlerVisuals*>(this);
        if (!*ppv) return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    IFACEMETHODIMP_(ULONG) Release() override {
        long r = --refs_;
        if (r == 0) delete this;
        return (ULONG)r;
    }

    IFACEMETHODIMP Initialize(IStream* stream, DWORD) override {
        Log(L"Preview: IInitializeWithStream::Initialize");
        if (!stream) return E_INVALIDARG;
        if (stream_ || !path_.empty()) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        stream_ = stream;
        stream_->AddRef();
        return S_OK;
    }
    IFACEMETHODIMP Initialize(IShellItem* item, DWORD) override {
        Log(L"Preview: IInitializeWithItem::Initialize");
        if (!item) return E_INVALIDARG;
        if (stream_ || !path_.empty()) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        PWSTR p = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) {
            path_ = p;
            CoTaskMemFree(p);
            return S_OK;
        }
        if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &p)) && p) {
            nameHint_ = p;
            CoTaskMemFree(p);
        }
        return item->BindToHandler(nullptr, kBHID_Stream, kIID_IStream, (void**)&stream_);
    }
    IFACEMETHODIMP Initialize(LPCWSTR path, DWORD) override {
        Log(L"Preview: IInitializeWithFile::Initialize(%ls)", path ? path : L"(null)");
        if (!path) return E_INVALIDARG;
        if (stream_ || !path_.empty()) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        path_ = path;
        return S_OK;
    }

    IFACEMETHODIMP SetSite(IUnknown* site) override {
        if (site_) { site_->Release(); site_ = nullptr; }
        if (frame_) { frame_->Release(); frame_ = nullptr; }
        site_ = site;
        if (site_) {
            site_->AddRef();
            site_->QueryInterface(kIID_IPreviewHandlerFrame, (void**)&frame_);
        }
        return S_OK;
    }
    IFACEMETHODIMP GetSite(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        return site_ ? site_->QueryInterface(riid, ppv) : E_FAIL;
    }

    IFACEMETHODIMP GetWindow(HWND* phwnd) override {
        if (!phwnd) return E_INVALIDARG;
        *phwnd = parent_;
        return S_OK;
    }
    IFACEMETHODIMP ContextSensitiveHelp(BOOL) override { return E_NOTIMPL; }

    IFACEMETHODIMP SetBackgroundColor(COLORREF c) override {
        int lum = (GetRValue(c) * 30 + GetGValue(c) * 59 + GetBValue(c) * 11) / 100;
        bool dark = lum < 128;
        if (dark != dark_) { dark_ = dark; if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE); }
        return S_OK;
    }
    IFACEMETHODIMP SetFont(const LOGFONTW*) override { return S_OK; }
    IFACEMETHODIMP SetTextColor(COLORREF) override { return S_OK; }

    IFACEMETHODIMP SetWindow(HWND hwnd, const RECT* prc) override {
        if (!hwnd || !prc) return E_INVALIDARG;
        parent_ = hwnd;
        rc_ = *prc;
        if (hwnd_) {
            ::SetParent(hwnd_, parent_);
            ::SetWindowPos(hwnd_, nullptr, rc_.left, rc_.top, rc_.right - rc_.left, rc_.bottom - rc_.top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return S_OK;
    }
    IFACEMETHODIMP SetRect(const RECT* prc) override {
        if (!prc) return E_INVALIDARG;
        rc_ = *prc;
        if (hwnd_) ::SetWindowPos(hwnd_, nullptr, rc_.left, rc_.top, rc_.right - rc_.left, rc_.bottom - rc_.top, SWP_NOZORDER | SWP_NOACTIVATE);
        return S_OK;
    }
    IFACEMETHODIMP DoPreview() override {
        Log(L"Preview: DoPreview (path=%ls, stream=%p)", path_.c_str(), (void*)stream_);
        if (hwnd_) return S_OK;
        if (!parent_) return E_FAIL;
        try {
            Load();
        } catch (...) {
            asset_ = Asset();
            error_ = L"Unexpected error while reading the asset.";
        }
        RegisterWndClass();
        hwnd_ = CreateWindowExW(0, kWndClass, L"Unreal Asset Preview", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
                                rc_.left, rc_.top, rc_.right - rc_.left, rc_.bottom - rc_.top, parent_, nullptr, g_hInst, this);
        if (!hwnd_) {
            DWORD e = GetLastError();
            Log(L"Preview: CreateWindowEx FAILED, error %lu", e);
            return HRESULT_FROM_WIN32(e ? e : ERROR_GEN_FAILURE);
        }
        return S_OK;
    }
    IFACEMETHODIMP Unload() override {
        Cleanup();
        return S_OK;
    }
    IFACEMETHODIMP SetFocus() override {
        if (hwnd_) ::SetFocus(hwnd_);
        return S_OK;
    }
    IFACEMETHODIMP QueryFocus(HWND* phwnd) override {
        if (!phwnd) return E_INVALIDARG;
        *phwnd = ::GetFocus();
        return *phwnd ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    }
    IFACEMETHODIMP TranslateAccelerator(MSG* pmsg) override {
        if (frame_) return frame_->TranslateAccelerator(pmsg);
        return S_FALSE;
    }

private:
    std::atomic<long> refs_{1};
    IStream* stream_ = nullptr;
    std::wstring path_, nameHint_, error_;
    IUnknown* site_ = nullptr;
    IPreviewHandlerFrame* frame_ = nullptr;
    HWND parent_ = nullptr, hwnd_ = nullptr;
    RECT rc_ = {};
    bool dark_ = true;

    Asset asset_;
    std::vector<std::pair<std::wstring, std::wstring>> details_;  // label, value
    std::vector<std::pair<std::wstring, std::wstring>> tags_;
    int scroll_ = 0, contentH_ = 0, textTop_ = 0, textBottom_ = 0;

    // cached tile (thumbnail or card) at the current display size
    std::unique_ptr<Dib> tile_;
    int tileSize_ = 0;

    void Cleanup() {
        if (hwnd_) {
            SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
        }
        if (stream_) { stream_->Release(); stream_ = nullptr; }
        path_.clear();
        tile_.reset();
        tileSize_ = 0;
        asset_ = Asset();
    }

    void Load() {
        std::wstring hint = path_;
        if (!path_.empty()) {
            FileSource fs(path_);
            if (!fs.Ok()) { error_ = L"Could not open the file."; return; }
            LoadAsset(fs, hint, asset_);
        } else if (stream_) {
            StreamSource ss(stream_);
            if (LooksLikeFullPath(ss.Name().c_str())) hint = ss.Name();
            else if (!nameHint_.empty()) hint = nameHint_;
            else hint = ss.Name();
            LoadAsset(ss, hint, asset_);
        } else {
            error_ = L"Nothing to preview.";
            return;
        }
        if (!asset_.ok) {
            error_ = asset_.info.error.empty() ? L"This is not an Unreal Engine package." : ToWide(asset_.info.error);
            Log(L"Preview: not readable: %ls", error_.c_str());
            return;
        }
        const ua::PackageInfo& p = asset_.info;
        details_.clear();
        tags_.clear();
        details_.emplace_back(L"Type", ToWide(asset_.cls.empty() ? std::string("Unknown") : ua::FriendlyClassName(asset_.cls)));
        details_.emplace_back(L"Saved with", ToWide(ua::EngineVersionText(p)));
        if (!p.packageName.empty() && p.packageName != "None") details_.emplace_back(L"Package", ToWide(p.packageName));
        else if (const ua::AssetRecord* r = ua::MainAsset(p, asset_.stem)) {
            std::string path = r->objectPath;
            size_t dot = path.rfind('.');
            if (path.find('/') != std::string::npos && dot != std::string::npos) path.resize(dot);
            if (path.find('/') != std::string::npos) details_.emplace_back(L"Package", ToWide(path));
        }
        details_.emplace_back(L"File size", FormatBytes(p.fileSize));
        if (p.cooked) details_.emplace_back(L"Note", L"Cooked package: editor data and thumbnail were stripped.");
        else if (asset_.thumb.w == 0) details_.emplace_back(L"Note", L"No thumbnail saved in this asset.");
        if (p.foundByScan) details_.emplace_back(L"Note", L"Newer package format: thumbnail located by scanning.");
        if (const ua::AssetRecord* r = ua::MainAsset(p, asset_.stem))
            for (auto& kv : ua::DisplayTags(*r)) tags_.emplace_back(ToWide(kv.first), ToWide(kv.second));
        Log(L"Preview: %ls class=%ls thumb=%dx%d tags=%zu", asset_.fileName.c_str(), ToWide(asset_.cls).c_str(), asset_.thumb.w,
            asset_.thumb.h, tags_.size());
    }

    static void RegisterWndClass() {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        if (GetClassInfoExW(g_hInst, kWndClass, &wc)) return;
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = &PreviewHandler::WndProc;
        wc.hInstance = g_hInst;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.lpszClassName = kWndClass;
        RegisterClassExW(&wc);
    }

    COLORREF Bg() const { return dark_ ? RGB(32, 33, 36) : RGB(249, 249, 250); }
    COLORREF Fg() const { return dark_ ? RGB(236, 238, 241) : RGB(24, 26, 30); }
    COLORREF Dim() const { return dark_ ? RGB(150, 154, 162) : RGB(104, 108, 116); }
    COLORREF Line() const { return dark_ ? RGB(62, 64, 70) : RGB(222, 224, 228); }

    void Paint(HDC target) {
        RECT cr;
        GetClientRect(hwnd_, &cr);
        const int w = cr.right, h = cr.bottom;
        if (w <= 0 || h <= 0) return;
        const int dpi = (int)WindowDpi(hwnd_);
        auto S = [dpi](int v) { return MulDiv(v, dpi, 96); };

        HDC mem = CreateCompatibleDC(target);
        HBITMAP bmp = CreateCompatibleBitmap(target, w, h);
        HGDIOBJ oldBmp = SelectObject(mem, bmp);
        HBRUSH bg = CreateSolidBrush(Bg());
        FillRect(mem, &cr, bg);
        DeleteObject(bg);
        SetBkMode(mem, TRANSPARENT);

        HFONT fTitle = MakeFont(S(19), FW_SEMIBOLD), fBody = MakeFont(S(12), FW_NORMAL), fBold = MakeFont(S(12), FW_SEMIBOLD),
              fSmall = MakeFont(S(11), FW_NORMAL);
        const int pad = S(14);

        if (!asset_.ok) {
            SelectObject(mem, fTitle);
            ::SetTextColor(mem, Fg());
            RECT r = {pad, pad, w - pad, pad + S(28)};
            std::wstring t = asset_.fileName.empty() ? L"Unreal asset" : asset_.fileName;
            DrawTextW(mem, t.c_str(), -1, &r, DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            SelectObject(mem, fBody);
            ::SetTextColor(mem, Dim());
            r = {pad, pad + S(34), w - pad, h - pad};
            std::wstring e = error_.empty() ? L"Unable to preview this file." : error_;
            DrawTextW(mem, e.c_str(), -1, &r, DT_WORDBREAK | DT_NOPREFIX);
        } else {
            // Layout: image left + text right when the pane is wide, otherwise image above text.
            const bool wide = w >= h * 13 / 10 && w >= S(460);
            int img, ix, iy, tx, ty, tw;
            if (wide) {
                img = std::max(S(64), std::min(h - 2 * pad, (w - 3 * pad) * 55 / 100));
                ix = pad; iy = pad;
                tx = ix + img + pad; ty = pad; tw = w - tx - pad;
            } else {
                img = std::max(S(64), std::min(w - 2 * pad, (h - 2 * pad) * 58 / 100));
                ix = (w - img) / 2; iy = pad;
                tx = pad; ty = iy + img + S(12); tw = w - 2 * pad;
            }
            if (!tile_ || tileSize_ != img) {
                tile_.reset(new Dib());
                if (!RenderTile(asset_, img, true, *tile_)) tile_.reset();
                tileSize_ = img;
            }
            if (tile_) BitBlt(mem, ix, iy, img, img, tile_->dc, 0, 0, SRCCOPY);

            // text block (scrollable)
            HRGN clip = CreateRectRgn(tx, ty, tx + tw, h);
            SelectClipRgn(mem, clip);
            int y = ty - scroll_;
            textTop_ = ty;
            textBottom_ = h;
            SelectObject(mem, fTitle);
            ::SetTextColor(mem, Fg());
            std::wstring title = ToWide(asset_.stem.empty() ? std::string("Unreal asset") : asset_.stem);
            RECT r = {tx, y, tx + tw, y + S(26)};
            DrawTextW(mem, title.c_str(), -1, &r, DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            y += S(28);
            // type line with a colour chip
            const uint32_t tc = ua::TypeColor(asset_.cls);
            HBRUSH chip = CreateSolidBrush(ToColorref(tc));
            RECT cr2 = {tx, y + S(4), tx + S(10), y + S(14)};
            FillRect(mem, &cr2, chip);
            DeleteObject(chip);
            SelectObject(mem, fBold);
            ::SetTextColor(mem, Fg());
            std::wstring typeLine = details_.empty() ? L"" : details_[0].second;
            r = {tx + S(16), y, tx + tw, y + S(18)};
            DrawTextW(mem, typeLine.c_str(), -1, &r, DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            y += S(24);

            auto row = [&](const std::wstring& k, const std::wstring& v, HFONT vf) {
                const int kw = std::min(S(132), tw * 42 / 100);
                SelectObject(mem, fSmall);
                ::SetTextColor(mem, Dim());
                RECT rk = {tx, y + S(1), tx + kw - S(8), y + S(18)};
                DrawTextW(mem, k.c_str(), -1, &rk, DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                SelectObject(mem, vf);
                ::SetTextColor(mem, Fg());
                RECT rv = {tx + kw, y, tx + tw, y + S(400)};
                RECT calc = rv;
                DrawTextW(mem, v.c_str(), -1, &calc, DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT | DT_EDITCONTROL);
                int hh = std::max(S(18), std::min<int>(calc.bottom - calc.top, S(54)));
                rv.bottom = rv.top + hh;
                DrawTextW(mem, v.c_str(), -1, &rv, DT_WORDBREAK | DT_NOPREFIX | DT_END_ELLIPSIS | DT_EDITCONTROL);
                y += hh + S(3);
            };
            for (size_t i = 1; i < details_.size(); i++) row(details_[i].first, details_[i].second, fBody);
            if (!tags_.empty()) {
                y += S(6);
                HPEN pen = CreatePen(PS_SOLID, 1, Line());
                HGDIOBJ op = SelectObject(mem, pen);
                MoveToEx(mem, tx, y, nullptr);
                LineTo(mem, tx + tw, y);
                SelectObject(mem, op);
                DeleteObject(pen);
                y += S(8);
                for (auto& kv : tags_) row(kv.first, kv.second, fBody);
            }
            contentH_ = y + scroll_ - ty;
            SelectClipRgn(mem, nullptr);
            DeleteObject(clip);
            // scroll hint
            if (contentH_ > h - ty && scroll_ + (h - ty) < contentH_) {
                SelectObject(mem, fSmall);
                ::SetTextColor(mem, Dim());
                RECT rh = {tx, h - S(16), tx + tw, h - S(2)};
                DrawTextW(mem, L"scroll for more \x2193", -1, &rh, DT_SINGLELINE | DT_RIGHT | DT_NOPREFIX);
            }
        }
        DeleteObject(fTitle); DeleteObject(fBody); DeleteObject(fBold); DeleteObject(fSmall);
        BitBlt(target, 0, 0, w, h, mem, 0, 0, SRCCOPY);
        SelectObject(mem, oldBmp);
        DeleteObject(bmp);
        DeleteDC(mem);
    }

    LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case WM_ERASEBKGND: return 1;
            case WM_PAINT: {
                PAINTSTRUCT ps;
                HDC dc = BeginPaint(hwnd_, &ps);
                Paint(dc);
                EndPaint(hwnd_, &ps);
                return 0;
            }
            case WM_PRINTCLIENT: Paint((HDC)wp); return 0;
            case WM_SIZE: scroll_ = 0; InvalidateRect(hwnd_, nullptr, FALSE); return 0;
            case WM_LBUTTONDOWN: ::SetFocus(hwnd_); return 0;
            case WM_MOUSEWHEEL: {
                int visible = textBottom_ - textTop_;
                int maxScroll = std::max(0, contentH_ - visible + MulDiv(20, (int)WindowDpi(hwnd_), 96));
                scroll_ -= GET_WHEEL_DELTA_WPARAM(wp) * MulDiv(40, (int)WindowDpi(hwnd_), 96) / WHEEL_DELTA;
                scroll_ = std::max(0, std::min(maxScroll, scroll_));
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            case WM_KEYDOWN:
                if (wp == VK_HOME) { scroll_ = 0; InvalidateRect(hwnd_, nullptr, FALSE); return 0; }
                break;
        }
        return DefWindowProcW(hwnd_, msg, wp, lp);
    }

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            auto* cs = (CREATESTRUCTW*)lp;
            auto* self = (PreviewHandler*)cs->lpCreateParams;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
            self->hwnd_ = hwnd;
        }
        auto* self = (PreviewHandler*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        if (self && self->hwnd_ == hwnd) {
            try {
                return self->OnMessage(msg, wp, lp);
            } catch (...) {
                return DefWindowProcW(hwnd, msg, wp, lp);
            }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
};

// ---------------------------------------------------------------------------------------------
// Thumbnail provider
// ---------------------------------------------------------------------------------------------

class ThumbnailProvider : public IThumbnailProvider, public IInitializeWithStream {
public:
    ThumbnailProvider() { g_dllRefs++; }
    virtual ~ThumbnailProvider() {
        if (stream_) stream_->Release();
        g_dllRefs--;
    }
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualIID(riid, kIID_IUnknown) || IsEqualIID(riid, kIID_IThumbnailProvider)) *ppv = static_cast<IThumbnailProvider*>(this);
        else if (IsEqualIID(riid, kIID_IInitializeWithStream)) *ppv = static_cast<IInitializeWithStream*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    IFACEMETHODIMP_(ULONG) Release() override {
        long r = --refs_;
        if (r == 0) delete this;
        return (ULONG)r;
    }
    IFACEMETHODIMP Initialize(IStream* stream, DWORD) override {
        if (!stream) return E_INVALIDARG;
        if (stream_) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        stream_ = stream;
        stream_->AddRef();
        return S_OK;
    }
    IFACEMETHODIMP GetThumbnail(UINT cx, HBITMAP* phbmp, WTS_ALPHATYPE* pdwAlpha) override {
        if (!phbmp || !pdwAlpha) return E_INVALIDARG;
        *phbmp = nullptr;
        *pdwAlpha = WTSAT_RGB;
        if (!stream_) return E_UNEXPECTED;
        try {
            StreamSource src(stream_);
            Asset a;
            LoadAsset(src, src.Name(), a);
            if (!a.ok) {
                Log(L"Thumbnail: %ls is not an Unreal package (%ls)", a.fileName.c_str(), ToWide(a.info.error).c_str());
                return E_FAIL;  // let Explorer show its default icon
            }
            const bool cardsForAll = ReadSettingDword(L"Cards", 1) != 0;
            if (a.thumb.w == 0 && !cardsForAll) return E_FAIL;
            int size = (int)std::max(16u, std::min(cx, 1024u));
            Dib d;
            if (!RenderTile(a, size, ReadSettingDword(L"TypeBar", 1) != 0, d)) return E_OUTOFMEMORY;
            *phbmp = d.Detach();
            *pdwAlpha = WTSAT_RGB;
            Log(L"Thumbnail: %ls %ls %u px (%ls)", a.fileName.c_str(), ToWide(a.cls).c_str(), cx,
                a.thumb.w ? L"saved thumbnail" : L"type card");
            return S_OK;
        } catch (const std::bad_alloc&) {
            return E_OUTOFMEMORY;
        } catch (...) {
            return E_FAIL;
        }
    }

private:
    std::atomic<long> refs_{1};
    IStream* stream_ = nullptr;
};

// ---------------------------------------------------------------------------------------------
// Class factory & DLL exports
// ---------------------------------------------------------------------------------------------

template <class T>
class ClassFactory : public IClassFactory {
public:
    ClassFactory() { g_dllRefs++; }
    virtual ~ClassFactory() { g_dllRefs--; }
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, kIID_IUnknown) || IsEqualIID(riid, kIID_IClassFactory)) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    IFACEMETHODIMP_(ULONG) Release() override {
        long r = --refs_;
        if (r == 0) delete this;
        return (ULONG)r;
    }
    IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        T* obj = new (std::nothrow) T();
        if (!obj) return E_OUTOFMEMORY;
        HRESULT hr = obj->QueryInterface(riid, ppv);
        obj->Release();
        return hr;
    }
    IFACEMETHODIMP LockServer(BOOL lock) override {
        if (lock) g_dllRefs++; else g_dllRefs--;
        return S_OK;
    }

private:
    std::atomic<long> refs_{1};
};

extern "C" BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_hInst = hinst;
        DisableThreadLibraryCalls(hinst);
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID* ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    IClassFactory* cf = nullptr;
    if (IsEqualCLSID(rclsid, CLSID_UAssetPreviewHandler)) cf = new (std::nothrow) ClassFactory<PreviewHandler>();
    else if (IsEqualCLSID(rclsid, CLSID_UAssetThumbnailProvider)) cf = new (std::nothrow) ClassFactory<ThumbnailProvider>();
    else return CLASS_E_CLASSNOTAVAILABLE;
    if (!cf) return E_OUTOFMEMORY;
    HRESULT hr = cf->QueryInterface(riid, ppv);
    cf->Release();
    return hr;
}

STDAPI DllCanUnloadNow() {
    if (g_dllRefs.load() != 0) return S_FALSE;
    UnregisterClassW(kWndClass, g_hInst);
    return S_OK;
}

// ---------------------------------------------------------------------------------------------
// Registration (same scheme as ModelPreview.dll)
//
// Always registers for the current user (HKCU\Software\Classes). When run elevated it also
// registers machine-wide. Handlers are mapped on the extension key, SystemFileAssociations\<ext>
// and on every ProgID that currently owns the extension (Explorer ignores <ext>\ShellEx when a
// ProgID exists). Handlers another program had registered are backed up and restored on removal.
// ---------------------------------------------------------------------------------------------

static const wchar_t* kAppKey = L"Software\\UAssetPreview";
static const wchar_t* kBackupKey = L"Software\\UAssetPreview\\Backup";
static const wchar_t* kTargetsKey = L"Software\\UAssetPreview\\Targets";

static bool SetStr(HKEY root, const std::wstring& key, const wchar_t* name, const std::wstring& value) {
    HKEY k;
    LONG r = RegCreateKeyExW(root, key.c_str(), 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &k, nullptr);
    if (r != ERROR_SUCCESS) {
        Log(L"  registry write FAILED (%ld): %ls\\%ls", r, root == HKEY_LOCAL_MACHINE ? L"HKLM" : L"HKCU", key.c_str());
        return false;
    }
    r = RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)value.c_str(), (DWORD)((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}
static bool GetStr(HKEY root, const std::wstring& key, const wchar_t* name, std::wstring& out) {
    out.clear();
    HKEY k;
    if (RegOpenKeyExW(root, key.c_str(), 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &k) != ERROR_SUCCESS) return false;
    wchar_t buf[1024];
    DWORD type = 0, size = sizeof(buf) - sizeof(wchar_t);
    LONG r = RegQueryValueExW(k, name, nullptr, &type, (BYTE*)buf, &size);
    RegCloseKey(k);
    if (r != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) return false;
    buf[size / sizeof(wchar_t)] = 0;
    out = buf;
    return true;
}
static void DeleteTree(HKEY root, const std::wstring& key) {
    RegDeleteTreeW(root, key.c_str());
    RegDeleteKeyExW(root, key.c_str(), KEY_WOW64_64KEY, 0);
}
static void DeleteValue(HKEY root, const std::wstring& key, const wchar_t* name) {
    HKEY k;
    if (RegOpenKeyExW(root, key.c_str(), 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &k) == ERROR_SUCCESS) {
        RegDeleteValueW(k, name);
        RegCloseKey(k);
    }
}
static void DeleteIfEmpty(HKEY root, const std::wstring& key) {
    HKEY k;
    if (RegOpenKeyExW(root, key.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &k) != ERROR_SUCCESS) return;
    DWORD subkeys = 1, values = 1;
    LONG r = RegQueryInfoKeyW(k, nullptr, nullptr, nullptr, &subkeys, nullptr, nullptr, &values, nullptr, nullptr, nullptr, nullptr);
    RegCloseKey(k);
    if (r == ERROR_SUCCESS && subkeys == 0 && values == 0) RegDeleteKeyExW(root, key.c_str(), KEY_WOW64_64KEY, 0);
}

static void SetHandler(HKEY root, const std::wstring& sub, const wchar_t* iid, const wchar_t* clsid) {
    std::wstring key = L"Software\\Classes\\" + sub + L"\\ShellEx\\" + iid;
    std::wstring prev;
    if (GetStr(root, key, nullptr, prev) && _wcsicmp(prev.c_str(), clsid) != 0) {
        std::wstring dummy;
        if (!GetStr(root, kBackupKey, key.c_str(), dummy)) SetStr(root, kBackupKey, key.c_str(), prev);
        Log(L"  replacing existing handler %ls on %ls (backed up)", prev.c_str(), sub.c_str());
    }
    SetStr(root, key, nullptr, clsid);
}
static void RemoveHandler(HKEY root, const std::wstring& sub, const wchar_t* iid, const wchar_t* clsid) {
    std::wstring key = L"Software\\Classes\\" + sub + L"\\ShellEx\\" + iid;
    std::wstring cur;
    if (!GetStr(root, key, nullptr, cur) || _wcsicmp(cur.c_str(), clsid) != 0) return;
    std::wstring prev, prevPath;
    bool prevExists = GetStr(root, kBackupKey, key.c_str(), prev) &&
                      (GetStr(HKEY_CLASSES_ROOT, L"CLSID\\" + prev + L"\\InprocServer32", nullptr, prevPath) ||
                       GetStr(HKEY_CLASSES_ROOT, L"CLSID\\" + prev + L"\\LocalServer32", nullptr, prevPath));
    if (prevExists) {
        SetStr(root, key, nullptr, prev);
    } else {
        DeleteValue(root, key, nullptr);
        DeleteIfEmpty(root, key);
        DeleteIfEmpty(root, L"Software\\Classes\\" + sub + L"\\ShellEx");
        DeleteIfEmpty(root, L"Software\\Classes\\" + sub);
    }
}

static std::vector<std::wstring> HandlerTargets(const wchar_t* ext) {
    std::vector<std::wstring> t;
    t.push_back(ext);
    t.push_back(std::wstring(L"SystemFileAssociations\\") + ext);
    auto add = [&](const std::wstring& progid) {
        if (progid.empty() || progid.size() > 200) return;
        for (auto& s : t) if (_wcsicmp(s.c_str(), progid.c_str()) == 0) return;
        t.push_back(progid);
    };
    std::wstring progid;
    std::wstring cls = std::wstring(L"Software\\Classes\\") + ext;
    if (GetStr(HKEY_CURRENT_USER, cls, nullptr, progid)) add(progid);
    if (GetStr(HKEY_LOCAL_MACHINE, cls, nullptr, progid)) add(progid);
    if (GetStr(HKEY_CLASSES_ROOT, ext, nullptr, progid)) add(progid);
    std::wstring fe = std::wstring(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\") + ext;
    if (GetStr(HKEY_CURRENT_USER, fe + L"\\UserChoice", L"ProgId", progid)) add(progid);
    if (GetStr(HKEY_CURRENT_USER, fe + L"\\UserChoiceLatest", L"ProgId", progid)) add(progid);
    if (GetStr(HKEY_CURRENT_USER, fe + L"\\UserChoiceLatest\\ProgId", L"ProgId", progid)) add(progid);
    return t;
}

static bool RegisterRoot(HKEY root, const std::wstring& dllPath) {
    const wchar_t* rn = root == HKEY_LOCAL_MACHINE ? L"HKLM" : L"HKCU";
    Log(L"Registering in %ls for %ls", rn, dllPath.c_str());
    std::wstring clsP = std::wstring(L"Software\\Classes\\CLSID\\") + kPreviewClsidStr;
    std::wstring clsT = std::wstring(L"Software\\Classes\\CLSID\\") + kThumbClsidStr;
    bool ok = true;
    ok &= SetStr(root, clsP, nullptr, kPreviewName);
    ok &= SetStr(root, clsP, L"DisplayName", kPreviewName);
    ok &= SetStr(root, clsP, L"AppID", kPrevhostAppId);
    DeleteValue(root, clsP, L"DisableLowILProcessIsolation");
    ok &= SetStr(root, clsP + L"\\InprocServer32", nullptr, dllPath);
    ok &= SetStr(root, clsP + L"\\InprocServer32", L"ThreadingModel", L"Apartment");
    ok &= SetStr(root, clsT, nullptr, kThumbName);
    ok &= SetStr(root, clsT + L"\\InprocServer32", nullptr, dllPath);
    ok &= SetStr(root, clsT + L"\\InprocServer32", L"ThreadingModel", L"Apartment");
    if (!ok) { Log(L"  %ls: CLSID registration failed", rn); return false; }

    for (const wchar_t* ext : kExtensions) {
        for (const std::wstring& target : HandlerTargets(ext)) {
            SetHandler(root, target, kShellExPreview, kPreviewClsidStr);
            SetHandler(root, target, kShellExThumb, kThumbClsidStr);
            SetStr(root, kTargetsKey, (target + L"|").c_str(), L"1");
            Log(L"  %ls: handlers set on %ls", rn, target.c_str());
        }
    }
    SetStr(root, L"Software\\Microsoft\\Windows\\CurrentVersion\\PreviewHandlers", kPreviewClsidStr, kPreviewName);
    if (root == HKEY_LOCAL_MACHINE) {
        const wchar_t* approved = L"Software\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Approved";
        SetStr(root, approved, kPreviewClsidStr, kPreviewName);
        SetStr(root, approved, kThumbClsidStr, kThumbName);
    }
    SetStr(root, kAppKey, L"Version", kVersion);
    SetStr(root, kAppKey, L"Path", dllPath);
    return true;
}

static void UnregisterRoot(HKEY root) {
    std::vector<std::wstring> targets;
    HKEY k;
    if (RegOpenKeyExW(root, kTargetsKey, 0, KEY_READ | KEY_WOW64_64KEY, &k) == ERROR_SUCCESS) {
        wchar_t name[1024];
        for (DWORD i = 0;; i++) {
            DWORD len = 1023;
            if (RegEnumValueW(k, i, name, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            std::wstring s(name, len);
            if (!s.empty() && s.back() == L'|') s.pop_back();
            targets.push_back(s);
        }
        RegCloseKey(k);
    }
    for (const wchar_t* ext : kExtensions)
        for (const std::wstring& t : HandlerTargets(ext)) targets.push_back(t);
    for (const std::wstring& t : targets) {
        RemoveHandler(root, t, kShellExPreview, kPreviewClsidStr);
        RemoveHandler(root, t, kShellExThumb, kThumbClsidStr);
    }
    DeleteTree(root, std::wstring(L"Software\\Classes\\CLSID\\") + kPreviewClsidStr);
    DeleteTree(root, std::wstring(L"Software\\Classes\\CLSID\\") + kThumbClsidStr);
    DeleteValue(root, L"Software\\Microsoft\\Windows\\CurrentVersion\\PreviewHandlers", kPreviewClsidStr);
    if (root == HKEY_LOCAL_MACHINE) {
        const wchar_t* approved = L"Software\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Approved";
        DeleteValue(root, approved, kPreviewClsidStr);
        DeleteValue(root, approved, kThumbClsidStr);
    }
    // keep user settings (TypeBar, Cards); drop registration bookkeeping
    DeleteTree(root, kTargetsKey);
    DeleteTree(root, kBackupKey);
    DeleteValue(root, kAppKey, L"Version");
    DeleteValue(root, kAppKey, L"Path");
    DeleteIfEmpty(root, kAppKey);
}

static void PurgeShellExtCache(const std::vector<std::wstring>& clsids) {
    const wchar_t* key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Cached";
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, key, 0, KEY_READ | KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
    std::vector<std::wstring> doomed;
    wchar_t name[1024];
    for (DWORD i = 0;; i++) {
        DWORD len = 1023;
        if (RegEnumValueW(k, i, name, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        for (const std::wstring& c : clsids)
            if (StrStrIW(name, c.c_str())) { doomed.push_back(name); break; }
    }
    for (const std::wstring& d : doomed) RegDeleteValueW(k, d.c_str());
    RegCloseKey(k);
}

static bool CanWriteMachine() {
    HKEY k;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kAppKey, 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &k, nullptr) != ERROR_SUCCESS)
        return false;
    RegCloseKey(k);
    return true;
}

STDAPI DllRegisterServer() {
    wchar_t path[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(g_hInst, path, (DWORD)(sizeof(path) / sizeof(path[0])));
    if (!n || n >= sizeof(path) / sizeof(path[0])) return E_FAIL;
    Log(L"DllRegisterServer v%ls (integrity: %ls)", kVersion, IntegrityLevel());
    bool user = RegisterRoot(HKEY_CURRENT_USER, path);
    bool machine = false;
    if (CanWriteMachine()) machine = RegisterRoot(HKEY_LOCAL_MACHINE, path);
    else Log(L"  HKLM not writable (not elevated): per-user registration only");
    PurgeShellExtCache({L"FF079F6C-5650-4570-AE8A-7B2245487B30", L"A85905AD-9931-4DD4-B713-C571CE770E64"});
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    Log(L"DllRegisterServer done: user=%d machine=%d", (int)user, (int)machine);
    return (user || machine) ? S_OK : E_ACCESSDENIED;
}

STDAPI DllUnregisterServer() {
    Log(L"DllUnregisterServer (integrity: %ls)", IntegrityLevel());
    UnregisterRoot(HKEY_CURRENT_USER);
    if (CanWriteMachine()) UnregisterRoot(HKEY_LOCAL_MACHINE);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return S_OK;
}
