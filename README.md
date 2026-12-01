# Unreal Asset Preview for Windows Explorer

Thumbnails and a preview pane for Unreal Engine `.uasset` and `.umap` files, right in Explorer. You can browse a project's `Content` folder, a Fab/Marketplace vault cache or a backup the same way you would in the Content Browser, without opening the editor.

![Thumbnails in Explorer](docs/thumbnails.png)

![Preview pane](docs/preview_mesh.png)

## What it shows

**Thumbnails.** The Unreal Editor saves a small thumbnail inside every asset it renders one for (meshes, materials, textures, Blueprints with a viewport, curves...). This extension reads that saved image directly from the file; nothing is rendered and no engine is needed. Each thumbnail gets a thin colour bar for its asset type, like the Content Browser (Blueprint blue, Material green, Texture red, Static Mesh cyan, Level orange...).

Assets saved **without** a thumbnail (most data-only Blueprints, structs, enums, curves never opened) get a **type card** instead of a blank icon: a badge such as **BP**, **S** or **C** plus the type name.

**Preview pane** (Alt+P). The same image, large, plus details:

- asset type and the **engine version it was saved with** (e.g. *Unreal Engine 5.4.4*)
- package path and file size
- the asset's registry tags, cleaned up for reading, for example:
  - Textures: dimensions, compression format, compression settings, sRGB, LOD group
  - Static meshes: triangles, vertices, LODs, materials, approximate size, collision primitives
  - Materials: domain, blend mode, shading model; material instances show their parent
  - Blueprints: parent class, Blueprint type, component counts
  - the **source file** the asset was imported from, when the editor recorded one

The pane follows Explorer's light/dark background, puts the image beside or above the text depending on the pane's shape, and scrolls with the mouse wheel when there are a lot of tags.

![Texture details](docs/preview_texture.png)

## Install

1. Download or clone this repository.
2. Run **`install.cmd`**. It installs machine-wide, asking for admin rights. If you decline, it installs for your user only, which needs no admin rights.
3. Let it restart Explorer. That also clears the thumbnail cache, so `.uasset` files get fresh thumbnails.

Then open a `Content` folder, switch to **Large icons**, and press **Alt+P** for the preview pane.

To remove it, run **`uninstall.cmd`**. Any handler another program had registered for these file types is restored.

Manual install: `regsvr32 UAssetPreview.dll` registers it per-user, or machine-wide when run as administrator. `regsvr32 /u UAssetPreview.dll` removes it.

### Options

Optional `DWORD` values under `HKCU\Software\UAssetPreview`:

| Value | Default | Effect |
|---|---|---|
| `TypeBar` | 1 | 0 = no asset-type colour bar on thumbnails |
| `Cards` | 1 | 0 = no type cards; assets without a saved thumbnail keep the default icon |

Explorer caches thumbnails, so clear the cache (Disk Cleanup → Thumbnails) after changing these.

## Compatibility

- **Editor packages from UE 4.0 to UE 5.7.** This covers the package summary formats `-2` to `-9`. It was tested on assets saved by UE 4.9, 4.10, 4.11, 4.13, 4.14, 4.15, 4.16, 4.17, 4.18, 4.22, 4.24, 4.25, 4.26, 4.27, 5.0, 5.1, 5.3, 5.4, 5.6 and 5.7. Real thumbnails were decoded from 16 of those versions; the rest were assets saved without one.
- **Both thumbnail encodings:** PNG (UE4) and JPEG (UE5).
- **Future engine versions:** if a package's layout isn't recognised, the extension scans the file for the thumbnail record itself. The record has a recognisable shape (width, height, size, then a PNG or JPEG whose own header must match), so it still works on versions newer than this build. The preview pane says when that happened.
- **Cooked game packages** contain no editor thumbnail or tags. They show a type card marked *cooked*.
- Only the parts of the file it needs are read (header, thumbnail, tags), so multi-gigabyte assets cost a few kilobytes of disk I/O.

Unreal thumbnails are 256 × 256, so they look soft when enlarged to fill a big preview pane.

A detail for anyone reading these files themselves: the editor hands its BGRA pixels to the PNG/JPEG encoder labelled as RGBA, so every saved thumbnail has red and blue swapped. This extension corrects for that. You can see it on normal maps, which come out lavender instead of orange.

## Troubleshooting

- **No thumbnails after installing:** restart Explorer, or sign out and in. Then clear the thumbnail cache (Disk Cleanup → Thumbnails).
- **Preview pane says the file can't be previewed:** make sure "Show preview handlers in preview pane" is ticked in Folder Options → View.
- A log is written to `%LOCALAPPDATA%\UAssetPreview\log.txt`. The preview handler runs at low integrity, so its log may be under `%USERPROFILE%\AppData\LocalLow\UAssetPreview\`.

## Building

Cross-compiles from Linux or WSL with MinGW-w64 (`sudo apt install mingw-w64`):

```
cd source
./build.sh          # build/win/UAssetPreview.dll, build/win/harness.exe, build/native/uasset_dump
./build.sh test     # also downloads public sample assets and runs the parser tests
```

- `src/uasset.cpp` is a portable, bounds-checked reader for the package summary, thumbnail table and asset-registry tags. It has no Windows dependencies.
- `src/shellext.cpp` holds the COM thumbnail provider, the preview handler and registration. It follows the same scheme as [3D-Preview-Handler-Windows](https://github.com/Jason-Bloomer/3D-Preview-Handler-Windows).
- Tests (`test/`):
  - `run_tests.py` cross-checks every sample against an independent Python parser (`reference_parser.py`), verifies the colour correction on normal maps, the scanning fallback and cooked-package handling.
  - `fuzz.py` throws thousands of truncated and corrupted files at an AddressSanitizer build.
  - `harness.exe` drives the DLL the way Explorer and prevhost do: `harness thumb <dll> <asset> <size> <out.bmp>` and `harness preview <dll> <asset> <w> <h> <prefix> [stream|file|item]`.

The package layout follows `FPackageFileSummary`, cross-checked against the open-source [UAssetAPI](https://github.com/atenfyr/UAssetAPI) and CUE4Parse readers. Sample assets for the tests come from public repositories (AirSim, ActionRoguelike, cesium-unreal, leap-ue4, UAssetAPI) and are downloaded by `test/fetch_samples.sh`, not redistributed here.

## License

MIT. Uses [stb_image](https://github.com/nothings/stb) (public domain / MIT).
