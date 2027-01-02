#!/bin/bash
# Half-Life: Alyx for Linux ARM64 on the Mac, without Linux: builds the program that opens it (Mac with Apple Silicon).
#   build.sh <work folder> <output folder>
# - alyx_host: VeRantyx's native runtime (github.com/armax9/VeRantyx at COMMIT, MIT) on Klepton (MIT), which loads the
#   game's Linux libraries in a Mac process. It is built as its own MoltenVRBridge/build-release.sh does, without its
#   bridge to MoltenVR, whose place takes puente.cpp.
# - svr_host: Valve's own ARM64 SteamVR server, loaded the same way, for the controllers (see ../steamvr).
# - puente: between the game and VRmin Host.
# - Half-Life Alyx: the window on the Mac with what you see (ventana.swift).
# - libMoltenVK.dylib (Khronos, Apache 2.0): Vulkan on Metal.
# - libalyxloading.dylib: VeRantyx's own drawing of the loading room, with the files of your copy of the game.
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
# For SteamVR (../steamvr): the game's controllers can come from it, and a program, not only a library, can be loaded
# The game's renderer has one lock: shared while a thread draws, exclusive for a moment to change a texture. As the game
# asks for it, whoever waits for the exclusive one keeps everybody else out, also the work that those already drawing wait
# for: it stayed still forever, for example while saving. The lock itself can be asked for without that (its constructor's
# argument): with the game's own libtier0 and two threads like those, one way stops within a second and the other never.
python3 - "$native/vrruntime/vr_clientcore.cpp" "$kl/runtime/kl_image.c" "$native/host/kl_guestfix.c" <<'P'
import sys
def once(path, *changes):
    text = open(path).read()
    for old, new in changes:
        if new not in text:
            assert text.count(old) == 1, old
            text = text.replace(old, new)
    open(path, "w").write(text)
once(sys.argv[1], ("vr::IVRInput *vrrt_input();\n", "vr::IVRInput *vrrt_input();\nvr::IVRInput *(*vrrt_input_hook)(vr::IVRInput *);   // (see burrow/steamvr/input.cpp)\n"),
     ("IVRInput_Version)) p = vrrt_input();", "IVRInput_Version)) p = vrrt_input_hook ? vrrt_input_hook(vrrt_input()) : vrrt_input();"))
fixed = "        int fixed = 0;\n"   # (a program has its thread variables at fixed distances: see svr_host.c)
once(sys.argv[2], (fixed, fixed + "        for (int j = 0; j < phnum; j++) if (ph[j].p_type == 3) fixed = 1;\n"))
fix = """    { "librendersystemvulkan.so", 0x22b990, 1, 0xac229b6c7f6fbc1aull, { 0xd2800001u },
      "the renderer's lock lets in those that the threads already drawing wait for" },
"""
last = "};\n\nstatic uint64_t fnv1a"
once(sys.argv[3], (last, fix + last))
P
[ -d "$work/openvr/.git" ] || git clone -q --filter=blob:none https://github.com/ValveSoftware/openvr.git "$work/openvr"
git -C "$work/openvr" checkout -q 89a78f2224fae83a99334ee87609be92daed17f1
[ -d "$work/zstd/.git" ] || git clone -q --filter=blob:none https://github.com/facebook/zstd.git "$work/zstd"
git -C "$work/zstd" checkout -q f8745da6ff1ad1e7bab384bd1f9d742439278e99   # (1.5.7)
(cd "$work/zstd/build/single_file_libs" && bash create_single_file_decoder.sh > /dev/null)
svr="$(cd "$here/../steamvr" && pwd)"
make -C "$native/host" -j"$(sysctl -n hw.ncpu)" MVK_DIR=./moltenvk-game -f Makefile -f "$svr/svr.mk" SVR="$svr" OPENVR="$work/openvr" ../build/host/alyx_svr ../build/host/svr_host ${SVR_TESTS:+../build/host/svr_game}
rm -rf "${out:?}"/*; mkdir -p "$out/moltenvk-game" "$out/preparation/gb"
strip -S -o "$out/alyx_host" "$native/build/host/alyx_svr"
strip -S -o "$out/svr_host" "$native/build/host/svr_host"
xcrun clang -arch arm64 -O2 -w -mmacosx-version-min=14.2 -I"$work/zstd/build/single_file_libs" "$svr/unzstd.c" -o "$out/unzstd"
xcrun clang++ -arch arm64 -std=c++17 -O2 -mmacosx-version-min=14.2 "$here/puente.cpp" -o "$out/puente"
lipo -thin arm64 "$kl/vendor-moltenvk/out/macos/libMoltenVK.dylib" -output "$out/moltenvk-game/libMoltenVK.dylib"
# The game's window on the Mac
xcrun swiftc -O -target arm64-apple-macos14.2 "$here/ventana.swift" -o "$out/Half-Life Alyx"
# The loading room of the game, which puente opens
xcrun swiftc -emit-library -O -target arm64-apple-macos14.2 "$m/loading/LoadingScene.swift" -o "$out/libalyxloading.dylib"
install_name_tool -id '@loader_path/libalyxloading.dylib' "$out/libalyxloading.dylib"
cp "$here/vr_fidelity_levels_override.csv" "$m/prepare_native_ui.py" "$m/normalize_save_names.py" "$out/"
cp "$m/preparation/"{alyx.recipe,pipelines.py,install_cache.py,manage_cache.py,cache_control.py,merge_recordings.py,SOURCE.json} "$out/preparation/"
cp "$m/preparation/gb/"*.py "$out/preparation/gb/"
{ for f in "VeRantyx:$src/LICENSE" "Klepton:$kl/LICENSE" "Fossilize:$fz/LICENSE" "Glovebox:$m/preparation/Glovebox-LICENSE" "OpenVR SDK:$native/vrruntime/openvr/LICENSE" "Zstandard:$work/zstd/LICENSE"; do
    echo "== ${f%%:*}"; echo; cat "${f#*:}"; echo; echo; done; echo "== Others"; echo; cat "$src/THIRD_PARTY_NOTICES.md"; } > "$out/LICENSES.txt"
for f in "$out/moltenvk-game/libMoltenVK.dylib" "$out/libalyxloading.dylib" "$out/alyx_host" "$out/svr_host" "$out/unzstd" "$out/puente" "$out/Half-Life Alyx"; do codesign --force --sign - "$f"; done
otool -L "$out/alyx_host" "$out/svr_host" "$out/unzstd" "$out/puente"; ls -laR "$out"
