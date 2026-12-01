// Unreal Engine package reader. See uasset.h.
//
// Package summary layout follows FPackageFileSummary as serialized by UE 4.0 - 5.7, cross-checked
// against the open-source UAssetAPI and CUE4Parse readers. Every field is bounds-checked; anything
// unexpected stops parsing of that section instead of guessing.
#include "uasset.h"

#include <algorithm>
#include <climits>
#include <cstring>

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 8192
#include "thirdparty/stb_image.h"

namespace ua {

static const uint32_t kPackageTag = 0x9E2A83C1u;
static const uint32_t PKG_Cooked = 0x00000200u;
static const uint32_t PKG_FilterEditorOnly = 0x80000000u;

// Object version thresholds (EUnrealEngineObjectUE4Version / EUnrealEngineObjectUE5Version).
enum : int {
    VER_UE4_WORLD_LEVEL_INFO = 224,
    VER_UE4_ADDED_CHUNKID_TO_ASSETDATA_AND_UPACKAGE = 278,
    VER_UE4_CHANGED_CHUNKID_TO_BE_AN_ARRAY_OF_CHUNKIDS = 326,
    VER_UE4_ENGINE_VERSION_OBJECT = 336,
    VER_UE4_ADD_STRING_ASSET_REFERENCES_MAP = 384,
    VER_UE4_PACKAGE_SUMMARY_HAS_COMPATIBLE_ENGINE_VERSION = 444,
    VER_UE4_SERIALIZE_TEXT_IN_PACKAGES = 459,
    VER_UE4_PRELOAD_DEPENDENCIES_IN_COOKED_EXPORTS = 507,
    VER_UE4_ADDED_SEARCHABLE_NAMES = 510,
    VER_UE4_ADDED_PACKAGE_SUMMARY_LOCALIZATION_ID = 516,
    VER_UE4_ADDED_PACKAGE_OWNER = 518,
    VER_UE4_NON_OUTER_PACKAGE_IMPORT = 520,
    VER_UE4_ASSETREGISTRY_DEPENDENCYFLAGS = 521,
    VER_UE5_ADD_SOFTOBJECTPATH_LIST = 1008,
    VER_UE5_METADATA_SERIALIZATION_OFFSET = 1014,
    VER_UE5_VERSE_CELLS = 1015,
    VER_UE5_PACKAGE_SAVED_HASH = 1016,
    VER_UE5_IMPORT_TYPE_HIERARCHIES = 1018,
};

bool MemorySource::ReadAt(uint64_t off, void* dst, size_t n) {
    if (off > size || n > size - off) return false;
    memcpy(dst, data + off, n);
    return true;
}

// ---------------------------------------------------------------------------------------------
// Bounds-checked little-endian reader over a buffer. Any overrun sets ok = false; reads then
// return zero/empty, so callers check ok once at the end of a section.
// ---------------------------------------------------------------------------------------------

static void AppendUtf8(std::string& s, uint32_t cp) {
    if (cp < 0x80) s += (char)cp;
    else if (cp < 0x800) { s += (char)(0xC0 | (cp >> 6)); s += (char)(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { s += (char)(0xE0 | (cp >> 12)); s += (char)(0x80 | ((cp >> 6) & 0x3F)); s += (char)(0x80 | (cp & 0x3F)); }
    else { s += (char)(0xF0 | (cp >> 18)); s += (char)(0x80 | ((cp >> 12) & 0x3F)); s += (char)(0x80 | ((cp >> 6) & 0x3F)); s += (char)(0x80 | (cp & 0x3F)); }
}

struct Reader {
    const uint8_t* p;
    size_t n, pos = 0;
    bool ok = true;
    Reader(const uint8_t* data, size_t size) : p(data), n(size) {}

    bool Need(size_t k) {
        if (!ok || k > n - pos) { ok = false; return false; }
        return true;
    }
    void Skip(size_t k) { if (Need(k)) pos += k; }
    uint16_t U16() { if (!Need(2)) return 0; uint16_t v; memcpy(&v, p + pos, 2); pos += 2; return v; }
    int32_t I32() { if (!Need(4)) return 0; int32_t v; memcpy(&v, p + pos, 4); pos += 4; return v; }
    uint32_t U32() { return (uint32_t)I32(); }
    int64_t I64() { if (!Need(8)) return 0; int64_t v; memcpy(&v, p + pos, 8); pos += 8; return v; }

    // FString: int32 length incl. terminator; > 0 = 8-bit chars, < 0 = UTF-16 code units.
    // Keeps at most `keep` bytes of output (the rest is skipped), so huge values cost nothing.
    std::string FStr(size_t keep = 4096, bool* truncated = nullptr) {
        std::string s;
        if (truncated) *truncated = false;
        int32_t len = I32();
        if (!ok || len == 0) return s;
        if (len > 0) {
            if (!Need((size_t)len)) return s;
            const uint8_t* c = p + pos;
            size_t cnt = (size_t)len;
            while (cnt > 0 && c[cnt - 1] == 0) cnt--;
            for (size_t i = 0; i < cnt; i++) {
                if (s.size() >= keep) { if (truncated) *truncated = true; break; }
                AppendUtf8(s, c[i]);  // Latin-1 -> UTF-8
            }
            pos += (size_t)len;
        } else {
            if (len == INT32_MIN) { ok = false; return s; }
            size_t units = (size_t)(-(int64_t)len);
            if (units > (SIZE_MAX / 2) || !Need(units * 2)) { ok = false; return s; }
            const uint8_t* c = p + pos;
            for (size_t i = 0; i < units; i++) {
                uint32_t u = (uint32_t)c[i * 2] | ((uint32_t)c[i * 2 + 1] << 8);
                if (u == 0) break;
                if (u >= 0xD800 && u < 0xDC00 && i + 1 < units) {
                    uint32_t lo = (uint32_t)c[i * 2 + 2] | ((uint32_t)c[i * 2 + 3] << 8);
                    if (lo >= 0xDC00 && lo < 0xE000) { u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00); i++; }
                }
                if (s.size() >= keep) { if (truncated) *truncated = true; break; }
                AppendUtf8(s, u);
            }
            pos += units * 2;
        }
        return s;
    }
};

static bool ReadBlock(Source& src, uint64_t off, size_t want, std::vector<uint8_t>& buf) {
    uint64_t size = src.Size();
    if (off >= size) return false;
    size_t n = (size_t)std::min<uint64_t>(want, size - off);
    buf.resize(n);
    return src.ReadAt(off, buf.data(), n);
}

// ---------------------------------------------------------------------------------------------
// Package summary
// ---------------------------------------------------------------------------------------------

struct SummaryOffsets {
    int64_t thumbnailTable = 0, assetRegistry = 0;
};

static bool ParseSummary(const std::vector<uint8_t>& head, PackageInfo& info, SummaryOffsets& offs) {
    Reader r(head.data(), head.size());
    if (r.U32() != kPackageTag) { info.error = "Not an Unreal package"; return false; }
    info.isPackage = true;

    const int legacy = r.I32();
    info.legacyVersion = legacy;
    if (legacy >= 0 || legacy < -32) { info.error = "Unsupported package version"; return false; }
    if (legacy != -4) r.I32();  // LegacyUE3Version
    const int ue4 = r.I32();
    int ue5 = 0;
    if (legacy <= -8) ue5 = r.I32();
    info.licenseeVersion = r.I32();
    info.ue4Version = ue4;
    info.ue5Version = ue5;
    if (!r.ok) { info.error = "Truncated package summary"; return false; }

    if (ue4 == 0 && ue5 == 0) {
        // Unversioned: the layout depends on engine versions that are not stored. These are
        // cooked game packages, which never contain editor thumbnails.
        info.unversioned = info.cooked = true;
        info.error = "Cooked (unversioned) package";
        return false;
    }

    if (ue5 >= VER_UE5_PACKAGE_SAVED_HASH) { r.Skip(20); r.I32(); }  // SavedHash, TotalHeaderSize

    if (legacy <= -2) {  // custom version container
        const int count = r.I32();
        if (count < 0 || count > 10000) { info.error = "Bad custom version table"; return false; }
        for (int i = 0; i < count && r.ok; i++) {
            if (legacy > -3) r.Skip(8);                  // enum tag + version
            else if (legacy > -6) { r.Skip(20); r.FStr(256); }  // guid + version + friendly name
            else r.Skip(20);                             // guid + version
        }
    }
    if (ue5 < VER_UE5_PACKAGE_SAVED_HASH) r.I32();  // TotalHeaderSize

    info.packageName = r.FStr(1024);
    info.packageFlags = r.U32();
    const bool editorData = !(info.packageFlags & PKG_FilterEditorOnly);
    info.cooked = !editorData || (info.packageFlags & PKG_Cooked);

    r.I32(); r.I32();                                         // NameCount, NameOffset
    if (ue5 >= VER_UE5_ADD_SOFTOBJECTPATH_LIST) { r.I32(); r.I32(); }
    if (editorData && ue4 >= VER_UE4_ADDED_PACKAGE_SUMMARY_LOCALIZATION_ID) r.FStr(256);
    if (ue4 >= VER_UE4_SERIALIZE_TEXT_IN_PACKAGES) { r.I32(); r.I32(); }
    r.I32(); r.I32(); r.I32(); r.I32();                       // Export/Import count+offset
    if (ue5 >= VER_UE5_VERSE_CELLS) r.Skip(16);               // cell exports/imports
    if (ue5 >= VER_UE5_METADATA_SERIALIZATION_OFFSET) r.I32();
    r.I32();                                                  // DependsOffset
    if (ue4 >= VER_UE4_ADD_STRING_ASSET_REFERENCES_MAP) { r.I32(); r.I32(); }
    if (ue4 >= VER_UE4_ADDED_SEARCHABLE_NAMES) r.I32();
    offs.thumbnailTable = r.I32();
    if (!r.ok) { info.error = "Truncated package summary"; return false; }

    // Everything below is only needed for the engine version and the asset registry offset.
    if (ue5 >= VER_UE5_IMPORT_TYPE_HIERARCHIES) { r.I32(); r.I32(); }
    if (ue5 < VER_UE5_PACKAGE_SAVED_HASH) r.Skip(16);         // PackageGuid
    if (editorData) {
        if (ue4 >= VER_UE4_ADDED_PACKAGE_OWNER) r.Skip(16);   // PersistentGuid
        if (ue4 >= VER_UE4_ADDED_PACKAGE_OWNER && ue4 < VER_UE4_NON_OUTER_PACKAGE_IMPORT) r.Skip(16);
    }
    const int generations = r.I32();
    if (generations < 0 || generations > 100000) { info.summaryParsed = true; return true; }
    r.Skip((size_t)generations * 8);
    if (ue4 >= VER_UE4_ENGINE_VERSION_OBJECT) {
        info.engineMajor = r.U16();
        info.engineMinor = r.U16();
        info.enginePatch = r.U16();
        info.engineChangelist = r.U32();
        info.engineBranch = r.FStr(256);
    } else {
        info.engineChangelist = r.U32();
    }
    if (ue4 >= VER_UE4_PACKAGE_SUMMARY_HAS_COMPATIBLE_ENGINE_VERSION) { r.Skip(10); r.FStr(256); }
    r.U32();                                                  // CompressionFlags
    const int chunks = r.I32();
    if (chunks != 0) { info.summaryParsed = r.ok; return true; }  // ancient compressed package
    r.U32();                                                  // PackageSource
    const int cookList = r.I32();
    if (cookList < 0 || cookList > 10000) { info.summaryParsed = true; return true; }
    for (int i = 0; i < cookList && r.ok; i++) r.FStr(1024);
    if (legacy > -7) r.I32();                                 // texture allocation info
    const int ar = r.I32();
    if (r.ok) offs.assetRegistry = ar;
    if (!r.ok) {
        // We still have a valid thumbnail offset; only the version/registry part is missing.
        info.engineMajor = info.engineMinor = info.enginePatch = 0;
        info.engineBranch.clear();
    }
    info.summaryParsed = true;
    return true;
}

// ---------------------------------------------------------------------------------------------
// Thumbnail table
// ---------------------------------------------------------------------------------------------

static bool ReadThumbHeader(Source& src, uint64_t off, Thumbnail& t) {
    uint8_t h[12];
    if (!src.ReadAt(off, h, 12)) return false;
    int32_t w, hh, n;
    memcpy(&w, h, 4); memcpy(&hh, h + 4, 4); memcpy(&n, h + 8, 4);
    if (w < 0 || w > 8192 || hh < -8192 || hh > 8192 || n < 0) return false;
    t.width = w;
    t.height = hh < 0 ? -hh : hh;
    t.jpeg = hh < 0;
    t.dataOffset = off + 12;
    uint64_t size = src.Size();
    if ((uint64_t)n > size - std::min(size, t.dataOffset)) return false;
    t.dataSize = (w == 0 || hh == 0) ? 0 : (uint32_t)n;
    if (t.dataSize >= 8) {
        uint8_t m[3];
        if (src.ReadAt(t.dataOffset, m, 3)) {
            if (m[0] == 0x89 && m[1] == 'P') t.jpeg = false;
            else if (m[0] == 0xFF && m[1] == 0xD8) t.jpeg = true;
        }
    }
    return true;
}

static bool ParseThumbnailTable(Source& src, uint64_t off, PackageInfo& info) {
    std::vector<uint8_t> buf;
    if (!ReadBlock(src, off, 256 * 1024, buf)) return false;
    Reader r(buf.data(), buf.size());
    const int count = r.I32();
    if (!r.ok || count < 0 || count > 4096) return false;
    std::vector<Thumbnail> out;
    for (int i = 0; i < count; i++) {
        Thumbnail t;
        t.className = r.FStr(512);
        t.objectPath = r.FStr(1024);
        const int32_t at = r.I32();
        if (!r.ok) return false;
        if (at <= 0 || (uint64_t)at >= src.Size()) return false;
        if (!ReadThumbHeader(src, (uint64_t)at, t)) return false;
        out.push_back(std::move(t));
    }
    info.thumbnails = std::move(out);
    return true;
}

// Fallback for package versions we don't know yet: look for FObjectThumbnail records directly.
// A record is int32 width, int32 height (negative = JPEG), int32 size, then PNG/JPEG bytes, and for
// PNG the IHDR dimensions must match - this does not match texture source data or other payloads.
static void ScanForThumbnails(Source& src, PackageInfo& info) {
    const uint64_t size = src.Size();
    const uint64_t limit = std::min<uint64_t>(size, 96ull << 20);
    const size_t chunk = 1 << 20;
    std::vector<uint8_t> buf;
    for (uint64_t base = 0; base < limit && info.thumbnails.size() < 8; base += chunk) {
        if (!ReadBlock(src, base, chunk + 32, buf)) break;
        for (size_t i = 12; i + 24 < buf.size() && i < chunk + 12; i++) {
            const bool png = buf[i] == 0x89 && buf[i + 1] == 'P' && buf[i + 2] == 'N' && buf[i + 3] == 'G' &&
                             buf[i + 4] == 0x0D && buf[i + 5] == 0x0A;
            const bool jpg = buf[i] == 0xFF && buf[i + 1] == 0xD8 && buf[i + 2] == 0xFF;
            if (!png && !jpg) continue;
            int32_t w, h, n;
            memcpy(&w, &buf[i - 12], 4); memcpy(&h, &buf[i - 8], 4); memcpy(&n, &buf[i - 4], 4);
            if (w < 16 || w > 4096 || n < 64 || (uint64_t)n > size - (base + i)) continue;
            if (png) {
                if (h < 16 || h > 4096) continue;
                uint32_t iw = ((uint32_t)buf[i + 16] << 24) | ((uint32_t)buf[i + 17] << 16) | ((uint32_t)buf[i + 18] << 8) | buf[i + 19];
                uint32_t ih = ((uint32_t)buf[i + 20] << 24) | ((uint32_t)buf[i + 21] << 16) | ((uint32_t)buf[i + 22] << 8) | buf[i + 23];
                if ((int)iw != w || (int)ih != h) continue;
            } else if (h > -16 || h < -4096) {
                continue;  // UE writes JPEG thumbnails with a negative height
            }
            Thumbnail t;
            t.className = "";
            t.width = w;
            t.height = h < 0 ? -h : h;
            t.jpeg = jpg;
            t.dataOffset = base + i;
            t.dataSize = (uint32_t)n;
            info.thumbnails.push_back(t);
            i += (size_t)std::min<int32_t>(n, (int32_t)chunk);
        }
    }
    info.foundByScan = !info.thumbnails.empty();
}

// ---------------------------------------------------------------------------------------------
// Asset registry data
// ---------------------------------------------------------------------------------------------

static void ParseAssetRegistry(Source& src, uint64_t off, PackageInfo& info) {
    std::vector<uint8_t> buf;
    if (!ReadBlock(src, off, 24u << 20, buf)) return;
    Reader r(buf.data(), buf.size());
    const bool preDependencyFormat = info.cooked || info.ue4Version < VER_UE4_ASSETREGISTRY_DEPENDENCYFLAGS;
    if (!preDependencyFormat) r.I64();
    const int count = r.I32();
    if (!r.ok || count < 0 || count > 4096) return;
    for (int i = 0; i < count; i++) {
        AssetRecord rec;
        rec.objectPath = r.FStr(1024);
        rec.className = r.FStr(512);
        const int tags = r.I32();
        if (!r.ok || tags < 0 || tags > 100000) break;
        for (int k = 0; k < tags; k++) {
            std::string key = r.FStr(256);
            bool cut = false;
            std::string val = r.FStr(8192, &cut);
            if (!r.ok) break;
            if (cut) val += "\xE2\x80\xA6";  // "..."
            rec.tags.emplace_back(std::move(key), std::move(val));
        }
        if (!r.ok) {
            if (!rec.className.empty()) info.assets.push_back(std::move(rec));  // keep what we got
            break;
        }
        info.assets.push_back(std::move(rec));
    }
}

bool ReadPackage(Source& src, PackageInfo& info) {
    info = PackageInfo();
    info.fileSize = src.Size();
    std::vector<uint8_t> head;
    if (!ReadBlock(src, 0, 256 * 1024, head) || head.size() < 32) {
        info.error = "File too small";
        return false;
    }
    SummaryOffsets offs;
    const bool parsed = ParseSummary(head, info, offs);
    if (!info.isPackage) return false;
    if (info.unversioned) return true;

    bool tableOk = false;
    if (parsed && offs.thumbnailTable > 0 && (uint64_t)offs.thumbnailTable < info.fileSize)
        tableOk = ParseThumbnailTable(src, (uint64_t)offs.thumbnailTable, info);
    if (parsed && offs.thumbnailTable == 0) tableOk = true;  // genuinely no thumbnail table
    if (!tableOk && !info.cooked) {
        info.thumbnails.clear();
        ScanForThumbnails(src, info);
        if (info.error.empty()) info.error = "Unrecognised package layout; thumbnail found by scanning";
    }
    if (parsed && offs.assetRegistry > 0 && (uint64_t)offs.assetRegistry < info.fileSize)
        ParseAssetRegistry(src, (uint64_t)offs.assetRegistry, info);
    return true;
}

// ---------------------------------------------------------------------------------------------
// Picking the main asset / thumbnail
// ---------------------------------------------------------------------------------------------

static bool IEquals(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
    return true;
}

static std::string LastSegment(const std::string& path) {
    size_t a = path.find_last_of("./:");
    return a == std::string::npos ? path : path.substr(a + 1);
}

const AssetRecord* MainAsset(const PackageInfo& p, const std::string& stem) {
    if (p.assets.empty()) return nullptr;
    for (const AssetRecord& r : p.assets)
        if (IEquals(LastSegment(r.objectPath), stem)) return &r;
    return &p.assets[0];
}

std::string MainClass(const PackageInfo& p, const std::string& stem, bool isMap) {
    if (const AssetRecord* r = MainAsset(p, stem)) {
        std::string c = ShortClassName(r->className);
        if (!c.empty()) return c;
    }
    for (const Thumbnail& t : p.thumbnails)
        if (!t.className.empty()) return t.className;
    return isMap ? "World" : "";
}

const Thumbnail* BestThumbnail(const PackageInfo& p, const std::string& mainClass) {
    const Thumbnail* first = nullptr;
    const Thumbnail* notGenerated = nullptr;
    for (const Thumbnail& t : p.thumbnails) {
        if (!t.dataSize) continue;
        if (!mainClass.empty() && t.className == mainClass) return &t;
        if (!first) first = &t;
        if (!notGenerated && t.className.find("GeneratedClass") == std::string::npos) notGenerated = &t;
    }
    return notGenerated ? notGenerated : first;
}

// ---------------------------------------------------------------------------------------------
// Decoding
// ---------------------------------------------------------------------------------------------

bool DecodeThumbnail(Source& src, const Thumbnail& t, Image& out, std::string& err) {
    out = Image();
    if (!t.dataSize) { err = "Empty thumbnail"; return false; }
    std::vector<uint8_t> data(t.dataSize);
    if (!src.ReadAt(t.dataOffset, data.data(), data.size())) { err = "Could not read thumbnail"; return false; }
    int w = 0, h = 0, comp = 0;
    stbi_uc* px = stbi_load_from_memory(data.data(), (int)data.size(), &w, &h, &comp, 4);
    if (!px) { err = stbi_failure_reason() ? stbi_failure_reason() : "Could not decode thumbnail"; return false; }
    out.w = w;
    out.h = h;
    out.px.resize((size_t)w * h);
    // The engine hands its BGRA (FColor) pixels to the encoder as if they were RGBA, so the file's
    // "R, G, B" bytes are really B, G, R: exactly Windows DIB byte order. The alpha channel is
    // render-target leftovers, so the result is forced opaque.
    for (size_t i = 0; i < out.px.size(); i++) {
        const stbi_uc* s = px + i * 4;
        out.px[i] = (uint32_t)s[0] | ((uint32_t)s[1] << 8) | ((uint32_t)s[2] << 16) | 0xFF000000u;
    }
    stbi_image_free(px);
    return true;
}

void Resample(const Image& src, int dw, int dh, Image& dst) {
    dst.w = dw;
    dst.h = dh;
    dst.px.assign((size_t)std::max(0, dw) * std::max(0, dh), 0xFF000000u);
    if (src.w <= 0 || src.h <= 0 || dw <= 0 || dh <= 0) return;
    const bool shrinkX = dw < src.w, shrinkY = dh < src.h;
    if (shrinkX || shrinkY) {
        // area average (box filter with exact coverage)
        const double sx = (double)src.w / dw, sy = (double)src.h / dh;
        for (int y = 0; y < dh; y++) {
            double y0 = y * sy, y1 = y0 + sy;
            for (int x = 0; x < dw; x++) {
                double x0 = x * sx, x1 = x0 + sx;
                double acc[3] = {0, 0, 0}, wsum = 0;
                for (int yy = (int)y0; yy < (int)ceil(y1) && yy < src.h; yy++) {
                    double wy = std::min(y1, (double)yy + 1) - std::max(y0, (double)yy);
                    if (wy <= 0) continue;
                    for (int xx = (int)x0; xx < (int)ceil(x1) && xx < src.w; xx++) {
                        double wx = std::min(x1, (double)xx + 1) - std::max(x0, (double)xx);
                        if (wx <= 0) continue;
                        uint32_t c = src.px[(size_t)yy * src.w + xx];
                        double wgt = wx * wy;
                        acc[0] += (c & 0xFF) * wgt;
                        acc[1] += ((c >> 8) & 0xFF) * wgt;
                        acc[2] += ((c >> 16) & 0xFF) * wgt;
                        wsum += wgt;
                    }
                }
                if (wsum <= 0) wsum = 1;
                uint32_t b = (uint32_t)(acc[0] / wsum + 0.5), g = (uint32_t)(acc[1] / wsum + 0.5), r = (uint32_t)(acc[2] / wsum + 0.5);
                dst.px[(size_t)y * dw + x] = b | (g << 8) | (r << 16) | 0xFF000000u;
            }
        }
        return;
    }
    // bilinear enlarge
    for (int y = 0; y < dh; y++) {
        double fy = (y + 0.5) * src.h / dh - 0.5;
        int y0 = (int)floor(fy);
        double ty = fy - y0;
        int ya = std::max(0, std::min(src.h - 1, y0)), yb = std::max(0, std::min(src.h - 1, y0 + 1));
        for (int x = 0; x < dw; x++) {
            double fx = (x + 0.5) * src.w / dw - 0.5;
            int x0 = (int)floor(fx);
            double tx = fx - x0;
            int xa = std::max(0, std::min(src.w - 1, x0)), xb = std::max(0, std::min(src.w - 1, x0 + 1));
            uint32_t c00 = src.px[(size_t)ya * src.w + xa], c10 = src.px[(size_t)ya * src.w + xb];
            uint32_t c01 = src.px[(size_t)yb * src.w + xa], c11 = src.px[(size_t)yb * src.w + xb];
            uint32_t out = 0xFF000000u;
            for (int sh = 0; sh < 24; sh += 8) {
                double a = ((c00 >> sh) & 0xFF) * (1 - tx) + ((c10 >> sh) & 0xFF) * tx;
                double b = ((c01 >> sh) & 0xFF) * (1 - tx) + ((c11 >> sh) & 0xFF) * tx;
                out |= (uint32_t)(a * (1 - ty) + b * ty + 0.5) << sh;
            }
            dst.px[(size_t)y * dw + x] = out;
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Display helpers
// ---------------------------------------------------------------------------------------------

std::string ShortClassName(const std::string& cls) {
    std::string s = cls;
    // "Class'/Script/Engine.Actor'" or "/Script/CoreUObject.Class'/Script/Engine.Actor'"
    size_t q = s.find('\'');
    if (q != std::string::npos) {
        size_t q2 = s.find('\'', q + 1);
        s = s.substr(q + 1, q2 == std::string::npos ? std::string::npos : q2 - q - 1);
    }
    size_t d = s.find_last_of("./");
    if (d != std::string::npos) s = s.substr(d + 1);
    return s;
}

static std::string SplitCamel(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c == '_') { if (!o.empty() && o.back() != ' ') o += ' '; continue; }
        if (i > 0 && isupper((unsigned char)c) && islower((unsigned char)s[i - 1])) o += ' ';
        else if (i > 0 && isupper((unsigned char)c) && i + 1 < s.size() && islower((unsigned char)s[i + 1]) && isupper((unsigned char)s[i - 1]))
            o += ' ';
        o += c;
    }
    return o;
}

struct ClassInfo { const char* cls; const char* name; uint32_t color; const char* badge; };
// Colours follow the spirit of the Content Browser's per-type colours (Blueprint blue, Material
// green, Texture red, Static Mesh cyan, Skeletal Mesh pink, Level orange ...).
static const ClassInfo kClasses[] = {
    {"Blueprint", "Blueprint Class", 0x3F7EFF, "BP"},
    {"BlueprintGeneratedClass", "Blueprint Class", 0x3F7EFF, "BP"},
    {"WidgetBlueprint", "Widget Blueprint", 0x2C59B4, "WBP"},
    {"AnimBlueprint", "Animation Blueprint", 0xC87400, "ABP"},
    {"EditorUtilityBlueprint", "Editor Utility Blueprint", 0x3F7EFF, "EUB"},
    {"EditorUtilityWidgetBlueprint", "Editor Utility Widget", 0x2C59B4, "EUW"},
    {"BlueprintFunctionLibrary", "Blueprint Function Library", 0x3F7EFF, "BFL"},
    {"BlueprintInterface", "Blueprint Interface", 0x3F7EFF, "BPI"},
    {"Material", "Material", 0x40C040, "M"},
    {"MaterialInstanceConstant", "Material Instance", 0x008000, "MI"},
    {"MaterialFunction", "Material Function", 0x00AFAF, "MF"},
    {"MaterialParameterCollection", "Material Parameter Collection", 0x40C040, "MPC"},
    {"Texture2D", "Texture", 0xC04040, "T"},
    {"TextureCube", "Texture Cube", 0xC04040, "TC"},
    {"TextureRenderTarget2D", "Render Target", 0xC04040, "RT"},
    {"Texture2DArray", "Texture Array", 0xC04040, "TA"},
    {"VolumeTexture", "Volume Texture", 0xC04040, "VT"},
    {"MediaTexture", "Media Texture", 0xC04040, "MT"},
    {"StaticMesh", "Static Mesh", 0x00C8C8, "SM"},
    {"SkeletalMesh", "Skeletal Mesh", 0xFF00FF, "SK"},
    {"Skeleton", "Skeleton", 0x69B5CD, "SKEL"},
    {"PhysicsAsset", "Physics Asset", 0xFFC080, "PHYS"},
    {"PhysicalMaterial", "Physical Material", 0xC8C880, "PM"},
    {"AnimSequence", "Animation Sequence", 0x507B48, "A"},
    {"AnimMontage", "Animation Montage", 0x6464FF, "AM"},
    {"BlendSpace", "Blend Space", 0xFFB400, "BS"},
    {"BlendSpace1D", "Blend Space 1D", 0xFFB400, "BS"},
    {"AimOffsetBlendSpace", "Aim Offset", 0xFFB400, "AO"},
    {"PoseAsset", "Pose Asset", 0x507B48, "PA"},
    {"SoundWave", "Sound Wave", 0x6155D4, "SW"},
    {"SoundCue", "Sound Cue", 0x00AFFF, "SC"},
    {"SoundAttenuation", "Sound Attenuation", 0x6155D4, "ATT"},
    {"SoundClass", "Sound Class", 0x6155D4, "SCL"},
    {"SoundMix", "Sound Mix", 0x6155D4, "MIX"},
    {"MetaSoundSource", "MetaSound Source", 0x6155D4, "MS"},
    {"World", "Level", 0xFF9C00, "MAP"},
    {"ParticleSystem", "Cascade Particle System", 0xE8E8E8, "PS"},
    {"NiagaraSystem", "Niagara System", 0xFF7B00, "NS"},
    {"NiagaraEmitter", "Niagara Emitter", 0xFF7B00, "NE"},
    {"CurveFloat", "Float Curve", 0x4E28A5, "C"},
    {"CurveVector", "Vector Curve", 0x4E28A5, "C"},
    {"CurveLinearColor", "Color Curve", 0x4E28A5, "C"},
    {"CurveTable", "Curve Table", 0x4E28A5, "CT"},
    {"DataTable", "Data Table", 0x3E8C23, "DT"},
    {"DataAsset", "Data Asset", 0x8F8F8F, "DA"},
    {"PrimaryDataAsset", "Primary Data Asset", 0x8F8F8F, "DA"},
    {"UserDefinedStruct", "Structure", 0x673147, "S"},
    {"UserDefinedEnum", "Enumeration", 0xC8C864, "E"},
    {"Font", "Font", 0x808040, "F"},
    {"FontFace", "Font Face", 0x808040, "FF"},
    {"ObjectRedirector", "Redirector", 0x808080, "R"},
    {"LevelSequence", "Level Sequence", 0xC81E1E, "LS"},
    {"InputAction", "Input Action", 0x7FC8FF, "IA"},
    {"InputMappingContext", "Input Mapping Context", 0x7FC8FF, "IMC"},
    {"BehaviorTree", "Behavior Tree", 0x952C81, "BT"},
    {"BlackboardData", "Blackboard", 0x952C81, "BB"},
    {"PaperSprite", "Sprite", 0x00C8C8, "SPR"},
    {"PaperFlipbook", "Flipbook", 0x00C8C8, "FB"},
    {"FoliageType_InstancedStaticMesh", "Foliage Type", 0x40C040, "FT"},
    {"LandscapeGrassType", "Landscape Grass Type", 0x40C040, "LG"},
    {"SubsurfaceProfile", "Subsurface Profile", 0xC8A080, "SSP"},
    {"HapticFeedbackEffect_Curve", "Haptic Feedback", 0x7F7FFF, "HF"},
    {"GeometryCollection", "Geometry Collection", 0x00C8C8, "GC"},
    {"ControlRigBlueprint", "Control Rig", 0xC87400, "CR"},
    {"IKRigDefinition", "IK Rig", 0xC87400, "IK"},
};

static const ClassInfo* FindClass(const std::string& c) {
    for (const ClassInfo& ci : kClasses)
        if (c == ci.cls) return &ci;
    return nullptr;
}

std::string FriendlyClassName(const std::string& c) {
    if (c.empty()) return "Unreal asset";
    if (const ClassInfo* ci = FindClass(c)) return ci->name;
    return SplitCamel(c);
}

uint32_t TypeColor(const std::string& c) {
    if (const ClassInfo* ci = FindClass(c)) return ci->color;
    if (c.find("Blueprint") != std::string::npos) return 0x3F7EFF;
    if (c.find("Texture") != std::string::npos) return 0xC04040;
    if (c.find("Material") != std::string::npos) return 0x40C040;
    if (c.find("Sound") != std::string::npos) return 0x6155D4;
    if (c.find("Anim") != std::string::npos) return 0x507B48;
    if (c.find("Curve") != std::string::npos) return 0x4E28A5;
    if (c.find("Niagara") != std::string::npos) return 0xFF7B00;
    return 0x8F8F8F;
}

std::string TypeBadge(const std::string& c) {
    if (const ClassInfo* ci = FindClass(c)) return ci->badge;
    std::string b;
    for (char ch : c)
        if (isupper((unsigned char)ch) && b.size() < 3) b += ch;
    return b.empty() ? "?" : b;
}

std::string EngineVersionText(const PackageInfo& p) {
    char buf[96];
    if (p.engineMajor > 0) {
        snprintf(buf, sizeof buf, "Unreal Engine %d.%d.%d", p.engineMajor, p.engineMinor, p.enginePatch);
        return buf;
    }
    if (p.unversioned) return "Cooked (unversioned)";
    if (p.ue5Version > 0) { snprintf(buf, sizeof buf, "Unreal Engine 5 (object version %d)", p.ue5Version); return buf; }
    if (p.ue4Version > 0) { snprintf(buf, sizeof buf, "Unreal Engine 4 (object version %d)", p.ue4Version); return buf; }
    return "Unreal Engine";
}

std::string PrettyObjectRef(const std::string& v) {
    std::string s = v;
    size_t q = s.find('\'');
    if (q != std::string::npos) {
        size_t q2 = s.find('\'', q + 1);
        s = s.substr(q + 1, q2 == std::string::npos ? std::string::npos : q2 - q - 1);
    }
    if (!s.empty() && s.back() == '"') s.pop_back();
    size_t d = s.find_last_of("./:");
    if (d != std::string::npos) s = s.substr(d + 1);
    if (s.size() > 2 && s.compare(s.size() - 2, 2, "_C") == 0) s.resize(s.size() - 2);
    return s;
}

std::string SourceFileFromImportData(const std::string& v) {
    size_t k = v.find("\"RelativeFilename\"");
    if (k == std::string::npos) return std::string();
    size_t q = v.find('"', v.find(':', k + 18) + 1);
    if (q == std::string::npos) return std::string();
    std::string out;
    for (size_t i = q + 1; i < v.size(); i++) {
        char c = v[i];
        if (c == '\\' && i + 1 < v.size()) { char n = v[++i]; out += (n == '\\' || n == '/' || n == '"') ? n : n; continue; }
        if (c == '"') break;
        out += c;
    }
    return out;
}

static bool IsAllUpperPrefix(const std::string& s, size_t us) {
    if (us == 0 || us > 14) return false;
    for (size_t i = 0; i < us; i++)
        if (!(isupper((unsigned char)s[i]) || isdigit((unsigned char)s[i]))) return false;
    return true;
}

static std::string PrettyValue(const std::string& key, const std::string& v) {
    if (v == "True" || v == "true") return "Yes";
    if (v == "False" || v == "false") return "No";
    if (v.find('\'') != std::string::npos && v.find('/') != std::string::npos && v.size() < 600) {
        std::string r = PrettyObjectRef(v);
        if (!r.empty()) return r;
    }
    // "BLEND_Opaque" -> "Opaque", "MSM_DefaultLit" -> "Default Lit", "PF_DXT5" -> "DXT5"
    size_t us = v.find('_');
    if (us != std::string::npos && IsAllUpperPrefix(v, us) && us + 1 < v.size() && v.find(' ') == std::string::npos)
        return SplitCamel(v.substr(us + 1));
    // "2048x2048" / "100x100x100"
    if (key == "Dimensions" || key == "ApproxSize") {
        std::string o;
        for (char c : v) { if (c == 'x') o += " \xC3\x97 "; else o += c; }
        return o;
    }
    // thousands separators for plain integers
    bool digits = !v.empty() && v.size() <= 15;
    for (char c : v) if (!isdigit((unsigned char)c)) { digits = false; break; }
    if (digits && v.size() > 4) {
        std::string o;
        int n = 0;
        for (int i = (int)v.size() - 1; i >= 0; i--) {
            o.insert(o.begin(), v[i]);
            if (++n % 3 == 0 && i > 0) o.insert(o.begin(), ',');
        }
        return o;
    }
    return v;
}

static std::string PrettyKey(const std::string& k) {
    if (k == "ApproxSize") return "Approx. size (cm)";
    if (k == "LODs") return "LODs";
    if (k == "UVChannels") return "UV channels";
    if (k == "NumReplicatedProperties") return "Replicated properties";
    if (k == "SRGB") return "sRGB";
    if (k == "LODGroup") return "LOD group";
    std::string s = SplitCamel(k);
    // "Num Frames" -> "Frames"
    if (s.compare(0, 4, "Num ") == 0) s = s.substr(4);
    if (!s.empty()) {
        for (size_t i = 1; i < s.size(); i++)
            if (isupper((unsigned char)s[i]) && s[i - 1] == ' ' && i + 1 < s.size() && islower((unsigned char)s[i + 1]))
                s[i] = (char)tolower((unsigned char)s[i]);
    }
    return s;
}

std::vector<std::pair<std::string, std::string>> DisplayTags(const AssetRecord& rec) {
    static const char* kSkip[] = {"FiBData", "AssetImportData", "BlueprintPath", "GeneratedClass", "NativeParentClass",
                                  "Guid", "PackageLocalizationNamespace", "ImportedNamespaces", "BlueprintNamespace",
                                  "ClassFlags", "IsDataOnly", "ResourceSize", "BlueprintDescription", "BlueprintCategory",
                                  "BlueprintDisplayName", "PaletteCategory", "ModuleName", "ModuleRelativePath",
                                  "AssetBundleData", "PrimaryAssetType", "PrimaryAssetName",
                                  "ImplementedInterfaces", "UnresolvedAssetName", "ActorMetaData", "ActorMetaDataClass",
                                  "IsSourceValid", "Availability"};
    static const char* kFirst[] = {"Dimensions", "Format", "CompressionSettings", "SRGB", "HasAlphaChannel",
                                   "Triangles", "Vertices", "LODs", "Materials", "MaterialSlots", "ApproxSize", "UVChannels",
                                   "CollisionPrims", "NaniteEnabled", "Bones", "MorphTargets",
                                   "MaterialDomain", "BlendMode", "ShadingModel", "Parent",
                                   "ParentClass", "BlueprintType", "Duration", "SequenceLength", "NumFrames",
                                   "SampleRate", "Channels", "NumberOfFrames", "RowStructure"};
    std::vector<std::pair<std::string, std::string>> first, rest;
    std::string source;
    for (const auto& kv : rec.tags) {
        const std::string& k = kv.first;
        const std::string& v = kv.second;
        if (k == "AssetImportData") { source = SourceFileFromImportData(v); continue; }
        bool skip = v.empty() || v == "()" || v == "[]" || v == "None" || v.size() > 400;
        for (const char* s : kSkip) if (k == s) skip = true;
        if (skip) continue;
        std::pair<std::string, std::string> item(PrettyKey(k), PrettyValue(k, v));
        int rank = -1;
        for (int i = 0; i < (int)(sizeof kFirst / sizeof kFirst[0]); i++) if (k == kFirst[i]) { rank = i; break; }
        if (rank >= 0) first.emplace_back(std::to_string(1000 + rank) + "\x01" + item.first, item.second);
        else rest.push_back(item);
    }
    std::sort(first.begin(), first.end());
    for (auto& f : first) f.first = f.first.substr(f.first.find('\x01') + 1);
    std::sort(rest.begin(), rest.end());
    std::vector<std::pair<std::string, std::string>> out = first;
    out.insert(out.end(), rest.begin(), rest.end());
    if (!source.empty()) out.emplace_back("Source file", source);
    return out;
}

}  // namespace ua
