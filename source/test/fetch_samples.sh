#!/bin/sh
# Downloads the public sample assets the tests use (editor packages from UE 4.9 to 5.7, plus cooked
# ones) into test/samples/ with sparse git checkouts, and writes test/samples.txt.
set -e
cd "$(dirname "$0")"
mkdir -p samples && cd samples
get() {  # repo  patterns...
    name=$(basename "$1"); repo=$1; shift
    [ -d "$name" ] || git clone -q --depth 1 --filter=blob:none --sparse "https://github.com/$repo.git" "$name"
    (cd "$name" && git sparse-checkout set --no-cone "$@" >/dev/null 2>&1)
}
get microsoft/AirSim '/Unreal/Environments/Blocks/Content/Geometry/Meshes/*.uasset' \
    '/Unreal/Environments/Blocks/Content/Flying/Meshes/*.uasset' '/Unreal/Plugins/AirSim/Content/HUDAssets/*.uasset' \
    '/Unreal/Plugins/AirSim/Content/StarterContent/Textures/T_Tech_Hex_Tile_*.uasset'
get tomlooman/ActionRoguelike '/Content/ActionRoguelike/Actions/Effect_*.uasset' '/Content/ActionRoguelike/Audio/Blueprints/*.uasset' \
    '/Content/ActionRoguelike/BP_ApplyEffectZone.uasset' '/Content/ActionRoguelike/Materials/MI_RageBar.uasset' \
    '/Content/ActionRoguelike/Materials/M_HealthBar.uasset' '/Content/ActionRoguelike/Materials/M_DevZone.uasset' \
    '/Content/ActionRoguelike/Materials/T_DevPatterns.uasset' '/Content/ActionRoguelike/Materials/M_PBRDemo.uasset' \
    '/Content/Characters/Mannequins/Textures/Manny/T_Manny_01_BN.uasset'
get CesiumGS/cesium-unreal '/Content/*.uasset' '/Content/Curves/FlyTo/*.uasset'
get getnamo/leap-ue4 '/Plugins/LeapMotion/Content/Blueprints/*.uasset' '/Plugins/LeapMotion/Content/Blueprints/*/*.uasset'
get atenfyr/UAssetAPI '/UAssetAPI.Tests/TestAssets/TestEditorUE5_7/*' '/UAssetAPI.Tests/TestAssets/TestUE5_5/BlankGame/*' \
    '/UAssetAPI.Tests/TestAssets/TestUE5_4/BlankGame/*' '/UAssetAPI.Tests/TestAssets/TestManyAssets/Clay/Engine/Content/BasicShapes/*'
cd ..
find "$(pwd)/samples" \( -name '*.uasset' -o -name '*.umap' \) -not -path '*/.git/*' | sort > samples.txt
echo "$(wc -l < samples.txt) sample assets listed in test/samples.txt"
