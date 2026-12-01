// Native test tool for the portable parser (no Windows needed).
//   uasset_dump [--png DIR] [--size N] file.uasset ...    -> one JSON object per line
// With --png, writes DIR/<name>.png: the decoded thumbnail (resampled to N if given).
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../src/uasset.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#include "../src/thirdparty/stb_image_write.h"

static std::string J(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o + "\"";
}

static bool ReadFile(const char* path, std::vector<uint8_t>& out) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    out.resize(n > 0 ? (size_t)n : 0);
    size_t got = n > 0 ? fread(out.data(), 1, (size_t)n, f) : 0;
    fclose(f);
    return got == out.size();
}

int main(int argc, char** argv) {
    const char* pngDir = nullptr;
    int size = 0;
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--png") && i + 1 < argc) { pngDir = argv[++i]; continue; }
        if (!strcmp(argv[i], "--size") && i + 1 < argc) { size = atoi(argv[++i]); continue; }
        std::vector<uint8_t> data;
        if (!ReadFile(argv[i], data)) { printf("{\"file\":%s,\"error\":\"unreadable\"}\n", J(argv[i]).c_str()); rc = 1; continue; }
        ua::MemorySource src(data.data(), data.size());
        ua::PackageInfo p;
        bool isPkg = ua::ReadPackage(src, p);

        std::string path = argv[i], base = path.substr(path.find_last_of('/') + 1);
        std::string stem = base.substr(0, base.find_last_of('.'));
        bool isMap = base.size() > 5 && base.compare(base.size() - 5, 5, ".umap") == 0;
        std::string cls = ua::MainClass(p, stem, isMap);
        const ua::Thumbnail* best = ua::BestThumbnail(p, cls);

        std::string o = "{\"file\":" + J(base) + ",\"package\":" + (isPkg ? "true" : "false");
        o += ",\"summary\":" + std::string(p.summaryParsed ? "true" : "false");
        o += ",\"legacy\":" + std::to_string(p.legacyVersion) + ",\"ue4\":" + std::to_string(p.ue4Version) + ",\"ue5\":" + std::to_string(p.ue5Version);
        o += ",\"cooked\":" + std::string(p.cooked ? "true" : "false") + ",\"unversioned\":" + std::string(p.unversioned ? "true" : "false");
        o += ",\"scan\":" + std::string(p.foundByScan ? "true" : "false");
        o += ",\"engine\":" + J(ua::EngineVersionText(p)) + ",\"error\":" + J(p.error);
        o += ",\"class\":" + J(cls) + ",\"friendly\":" + J(ua::FriendlyClassName(cls)) + ",\"badge\":" + J(ua::TypeBadge(cls));
        o += ",\"thumbs\":[";
        for (size_t k = 0; k < p.thumbnails.size(); k++) {
            const ua::Thumbnail& t = p.thumbnails[k];
            if (k) o += ",";
            o += "{\"class\":" + J(t.className) + ",\"w\":" + std::to_string(t.width) + ",\"h\":" + std::to_string(t.height) +
                 ",\"jpeg\":" + (t.jpeg ? "true" : "false") + ",\"off\":" + std::to_string(t.dataOffset) + ",\"size\":" + std::to_string(t.dataSize) + "}";
        }
        o += "],\"assets\":[";
        for (size_t k = 0; k < p.assets.size(); k++) {
            if (k) o += ",";
            o += "{\"path\":" + J(p.assets[k].objectPath) + ",\"class\":" + J(p.assets[k].className) + ",\"tags\":" + std::to_string(p.assets[k].tags.size()) + "}";
        }
        o += "],\"display\":[";
        if (const ua::AssetRecord* rec = ua::MainAsset(p, stem)) {
            auto tags = ua::DisplayTags(*rec);
            for (size_t k = 0; k < tags.size(); k++) o += std::string(k ? "," : "") + "[" + J(tags[k].first) + "," + J(tags[k].second) + "]";
        }
        o += "]";
        if (best) {
            ua::Image img;
            std::string err;
            if (ua::DecodeThumbnail(src, *best, img, err)) {
                o += ",\"decoded\":[" + std::to_string(img.w) + "," + std::to_string(img.h) + "]";
                if (pngDir) {
                    ua::Image out = img;
                    if (size > 0) ua::Resample(img, size, size, out);
                    std::vector<uint8_t> rgba((size_t)out.w * out.h * 4);
                    for (size_t q = 0; q < out.px.size(); q++) {
                        uint32_t c = out.px[q];
                        rgba[q * 4] = (uint8_t)(c >> 16); rgba[q * 4 + 1] = (uint8_t)(c >> 8); rgba[q * 4 + 2] = (uint8_t)c; rgba[q * 4 + 3] = 255;
                    }
                    std::string outp = std::string(pngDir) + "/" + stem + ".png";
                    stbi_write_png(outp.c_str(), out.w, out.h, 4, rgba.data(), out.w * 4);
                }
            } else {
                o += ",\"decode_error\":" + J(err);
            }
        }
        o += "}";
        puts(o.c_str());
    }
    return rc;
}
