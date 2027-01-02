#!/bin/bash
# Optional Lab dependency. Upstream sources and protocol are pinned together.
set -euo pipefail
cd "$(dirname "$0")"
pin=b0e97741c442aecfef42ea2ed9bcb3c9706166ab
temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT
mkdir "$temp/src"
for file in Cargo.toml Cargo.lock src/main.rs; do
    curl -fsSL "https://raw.githubusercontent.com/SpecialOperations/Obelisk/$pin/crates/alvr-bridge/$file" -o "$temp/$file"
done
manifest="$PWD/sources.sha256"
(cd "$temp" && shasum -a 256 -c "$manifest" &&
 cargo test --locked --release -- --test-threads=1 && cargo build --locked --release)
install -m 755 "$temp/target/release/obelisk-alvr-bridge" VRminALVR
