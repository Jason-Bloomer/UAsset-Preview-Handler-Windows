#!/bin/sh
# Cross-compiles UAssetPreview.dll (x64) with MinGW-w64. Fully static: no runtime DLLs needed.
#   ./build.sh          DLL + test harness (Windows) + native parser tool (Linux)
#   ./build.sh test     ...then run the parser tests (needs sample assets: test/fetch_samples.sh)
set -e
cd "$(dirname "$0")"
mkdir -p build/win build/native
CXX=x86_64-w64-mingw32-g++-posix
command -v $CXX >/dev/null 2>&1 || CXX=x86_64-w64-mingw32-g++
FLAGS="-O2 -DNDEBUG -D_WIN32_WINNT=0x0601 -DWINVER=0x0601 -ffunction-sections -fdata-sections"
$CXX $FLAGS -std=c++17 -Wall -Wextra -Wno-unused-function -Wno-missing-field-initializers -c src/uasset.cpp -o build/win/uasset.o
$CXX $FLAGS -std=c++17 -Wall -Wextra -Wno-unused-function -Wno-missing-field-initializers -c src/shellext.cpp -o build/win/shellext.o
x86_64-w64-mingw32-windres src/version.rc -O coff -o build/win/version.o
$CXX -shared -static -static-libgcc -static-libstdc++ -o build/win/UAssetPreview.dll \
    build/win/shellext.o build/win/uasset.o build/win/version.o src/UAssetPreview.def \
    -lole32 -loleaut32 -luuid -lshlwapi -lshell32 -lgdi32 -luser32 -ladvapi32 -Wl,--gc-sections -s
echo "Built build/win/UAssetPreview.dll"
$CXX -O2 -std=c++17 -municode -static -static-libgcc -static-libstdc++ -o build/win/harness.exe test/harness.cpp \
    -lole32 -luuid -lshlwapi -lshell32 -lgdi32 -luser32 -s
echo "Built build/win/harness.exe"
g++ -O2 -std=c++17 -Wall -Wno-unused-function -o build/native/uasset_dump test/uasset_dump.cpp src/uasset.cpp
echo "Built build/native/uasset_dump"
if [ "$1" = "test" ]; then
    [ -f test/samples.txt ] || sh test/fetch_samples.sh
    python3 test/run_tests.py build/native/uasset_dump test/samples.txt
fi
