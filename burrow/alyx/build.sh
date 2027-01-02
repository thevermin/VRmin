#!/bin/bash
# Half-Life: Alyx for Linux ARM64 on the Mac, without Linux: builds the program that opens it (Mac with Apple Silicon).
#   build.sh <work folder> <output folder>
# - alyx_host: VeRantyx's native runtime (github.com/armax9/VeRantyx at COMMIT, MIT) on Klepton (MIT), which loads the
#   game's Linux libraries in a Mac process. It is built as its own MoltenVRBridge/build-release.sh does, without its
#   bridge to MoltenVR, whose place takes puente.cpp.
# - puente: between the game and VRmin Host.
# - libMoltenVK.dylib (Khronos, Apache 2.0): Vulkan on Metal.
# - preparation/: rebuilds from your own copy of the game the list of shaders to prepare before playing.
# Nothing of the game comes here. Needs the Xcode command line tools.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; mkdir -p "$1" "$2"; work="$(cd "$1" && pwd)"; out="$(cd "$2" && pwd)"
src="$work/VeRantyx"; native="$src/NativeARM"; kl="$native/build/Klepton"; fz="$native/build/Fossilize"; commit="$(cat "$here/COMMIT")"
if [ "$(git -C "$src" rev-parse HEAD 2>/dev/null)" != "$commit" ]; then
  rm -rf "$src"; git clone -q --filter=blob:none https://github.com/armax9/VeRantyx.git "$src"; git -C "$src" checkout -q "$commit"
fi
m="$src/MoltenVRBridge"
if [ ! -d "$kl/.git" ]; then
  git clone -q --filter=blob:none https://github.com/shinyquagsire23/Klepton.git "$kl"
  git -C "$kl" checkout -q "$(cat "$m/klepton/COMMIT")"
  git -C "$kl" apply "$m/klepton/working-runtime.patch"
  cp -R "$m/klepton/new/runtime/." "$kl/runtime/"
  python3 "$native/klepton-patches/apply.py" "$kl"
fi
make -C "$kl" mvk   # (MoltenVK's own release, checked by its SHA-256)
if [ ! -d "$fz/.git" ]; then
  git clone -q https://github.com/ValveSoftware/Fossilize.git "$fz"
  git -C "$fz" checkout -q 556da9ff7d7616704dda515756219ab1dab693ec
  git -C "$fz" submodule update -q --init --recursive
fi
# (the worker that turns each frame into what VRmin takes, optimized: it took 13 ms per frame on an M2)
sed -i '' 's/^CXXFLAGS  := -std=c++17 -g -O1/CXXFLAGS  := -std=c++17 -g -O3/' "$native/host/Makefile"; grep -q '^CXXFLAGS.* -O3' "$native/host/Makefile"
make -C "$native/host" -j"$(sysctl -n hw.ncpu)" MVK_DIR=./moltenvk-game
rm -rf "${out:?}"/*; mkdir -p "$out/moltenvk-game" "$out/preparation/gb"
strip -S -o "$out/alyx_host" "$native/build/host/alyx_host"
xcrun clang++ -arch arm64 -std=c++17 -O2 -mmacosx-version-min=14.2 "$here/puente.cpp" -o "$out/puente"
lipo -thin arm64 "$kl/vendor-moltenvk/out/macos/libMoltenVK.dylib" -output "$out/moltenvk-game/libMoltenVK.dylib"
cp "$here/vr_fidelity_levels_override.csv" "$m/prepare_native_ui.py" "$m/normalize_save_names.py" "$out/"
cp "$m/preparation/"{alyx.recipe,pipelines.py,install_cache.py,manage_cache.py,cache_control.py,merge_recordings.py,SOURCE.json} "$out/preparation/"
cp "$m/preparation/gb/"*.py "$out/preparation/gb/"
{ for f in "VeRantyx:$src/LICENSE" "Klepton:$kl/LICENSE" "Fossilize:$fz/LICENSE" "Glovebox:$m/preparation/Glovebox-LICENSE" "OpenVR SDK:$native/vrruntime/openvr/LICENSE"; do
    echo "== ${f%%:*}"; echo; cat "${f#*:}"; echo; echo; done; echo "== Others"; echo; cat "$src/THIRD_PARTY_NOTICES.md"; } > "$out/LICENSES.txt"
for f in "$out/moltenvk-game/libMoltenVK.dylib" "$out/alyx_host" "$out/puente"; do codesign --force --sign - "$f"; done
otool -L "$out/alyx_host" "$out/puente"; ls -laR "$out"
