#!/bin/bash
set -eu
cd "$(dirname "$0")"
dir=.deps/pose
out="$1/camera"
mkdir -p "$dir" "$out" "$1/licenses"
artifact() {
  if [ ! -s "$dir/$1" ]; then
    curl -fsSL "$2" -o "$dir/$1.part"
    mv "$dir/$1.part" "$dir/$1"
  fi
  echo "$3  $dir/$1" | shasum -a 256 -c -
}
artifact task.tgz 'https://registry.npmjs.org/@mediapipe/tasks-vision/-/tasks-vision-0.10.22-rc.20250304.tgz' 22394f64b4ad92d1e97a586ea08002d73735a390b726af40beac9bb3b0cc6563
artifact pose.task 'https://storage.googleapis.com/mediapipe-models/pose_landmarker/pose_landmarker_lite/float16/1/pose_landmarker_lite.task' 59929e1d1ee95287735ddd833b19cf4ac46d29bc7afddbbf6753c459690d574a
artifact LICENSE 'https://raw.githubusercontent.com/google-ai-edge/mediapipe/v0.10.22/LICENSE' 8707eef0533987efc5b155d64761eeb6e20793f50b9bd1a68dad1cf4719d0ed8
tar -xzf "$dir/task.tgz" -C "$dir" package/vision_bundle.mjs package/wasm
cp "$dir/package/vision_bundle.mjs" "$out/vision.js"
cp -R "$dir/package/wasm" "$out/"
cp "$dir/pose.task" camera/*.js camera/index.html "$out/"
cp "$dir/LICENSE" "$1/licenses/MediaPipe.txt"
