// Unreal Engine package (.uasset / .umap) reader: just enough to pull out the editor thumbnail
// and the asset-registry tags. Portable C++17, no Windows dependencies, never throws.
//
// Supports editor packages saved by UE 4.0 through UE 5.7 (package summary versions -2 ... -9).
// Cooked / unversioned packages are recognised (they carry no thumbnail).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace ua {

// Random-access byte source (a file in memory, an IStream, ...).
struct Source {
    virtual ~Source() = default;
    virtual uint64_t Size() const = 0;
    virtual bool ReadAt(uint64_t offset, void* dst, size_t n) = 0;
};

struct MemorySource : Source {
    const uint8_t* data;
    size_t size;
    MemorySource(const void* p, size_t n) : data((const uint8_t*)p), size(n) {}
    uint64_t Size() const override { return size; }
    bool ReadAt(uint64_t off, void* dst, size_t n) override;
};

struct Thumbnail {
    std::string className;   // e.g. "StaticMesh", "Blueprint"
    std::string objectPath;  // object name inside the package
    int width = 0, height = 0;
    bool jpeg = false;       // UE5 stores JPEG (flagged by a negative height); UE4 stores PNG
    uint64_t dataOffset = 0;
    uint32_t dataSize = 0;   // 0 = the editor saved an empty thumbnail
};

struct AssetRecord {
    std::string objectPath;  // "/Game/Props/SM_Rock.SM_Rock" or just "SM_Rock"
    std::string className;   // "/Script/Engine.StaticMesh" (UE5) or "StaticMesh" (UE4)
    std::vector<std::pair<std::string, std::string>> tags;
};

struct PackageInfo {
    bool isPackage = false;       // starts with the Unreal package tag
    bool summaryParsed = false;   // the package summary was understood
    bool foundByScan = false;     // thumbnails located by signature scan (unknown newer format)
    std::string error;            // why parsing stopped, if it did

    uint64_t fileSize = 0;
    int legacyVersion = 0, ue4Version = 0, ue5Version = 0, licenseeVersion = 0;
    bool unversioned = false;     // no object versions stored: a cooked game package
    bool cooked = false;          // editor-only data stripped (no thumbnails, usually no tags)
    uint32_t packageFlags = 0;
    std::string packageName;

    int engineMajor = 0, engineMinor = 0, enginePatch = 0;
    uint32_t engineChangelist = 0;
    std::string engineBranch;

    std::vector<Thumbnail> thumbnails;
    std::vector<AssetRecord> assets;
};

// Parses everything we need. Returns true if the file is an Unreal package (even if some parts
// could not be read; check the fields). Never throws, never reads out of bounds.
bool ReadPackage(Source& src, PackageInfo& out);

// The asset this file is "about": the registry record whose object name matches the file name.
const AssetRecord* MainAsset(const PackageInfo& p, const std::string& fileStem);
// Short class of the main asset ("StaticMesh"), falling back to the thumbnail class / "World" for maps.
std::string MainClass(const PackageInfo& p, const std::string& fileStem, bool isMap);
// The thumbnail to show (non-empty, matching the main class when possible), or nullptr.
const Thumbnail* BestThumbnail(const PackageInfo& p, const std::string& mainClass);

// Decoded image, 32-bit pixels in Windows DIB byte order (B, G, R, A), top-down, opaque.
struct Image {
    int w = 0, h = 0;
    std::vector<uint32_t> px;
};
bool DecodeThumbnail(Source& src, const Thumbnail& t, Image& out, std::string& err);

// Resize with area averaging (shrink) / bilinear (enlarge) into a square or any size.
void Resample(const Image& src, int dw, int dh, Image& dst);

// ---- display helpers (UTF-8) ----
std::string ShortClassName(const std::string& cls);        // "/Script/Engine.Texture2D" -> "Texture2D"
std::string FriendlyClassName(const std::string& shortCls); // "MaterialInstanceConstant" -> "Material Instance"
uint32_t TypeColor(const std::string& shortCls);            // 0xRRGGBB, content-browser style
std::string TypeBadge(const std::string& shortCls);         // 1-3 letters for the fallback card: "BP", "SM"...
std::string EngineVersionText(const PackageInfo& p);        // "Unreal Engine 5.4.4"
std::string SourceFileFromImportData(const std::string& v); // "C:/Art/rock.fbx" from AssetImportData JSON
std::string PrettyObjectRef(const std::string& v);          // "/Script/Engine.Material'/Game/M.M'" -> "M"
// Ordered, human-readable tags for the info panel (filters editor noise, prettifies values).
std::vector<std::pair<std::string, std::string>> DisplayTags(const AssetRecord& rec);

}  // namespace ua
