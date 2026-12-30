#!/usr/bin/env bash
# Build the standalone GUI without making Cargo a requirement for CMake.
set -euo pipefail
repo="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
case "${1:-}" in
    linux) target=x86_64-unknown-linux-gnu; file=monolith-launcher ;;
    windows) target=x86_64-pc-windows-gnu; file=monolith-launcher.exe ;;
    *) echo "Usage: $0 linux|windows" >&2; exit 2 ;;
esac
out="$repo/build/rust"
cd "$repo/launcher"
# Remap absolute panic locations from the crate registry and workspace.
flags=()
for prefix in "$repo" "${CARGO_HOME:-$HOME/.cargo}" "$HOME"; do
    case "$OSTYPE" in msys*|cygwin*) prefix="$(cygpath -aw "$prefix")" ;; esac
    flags+=("--remap-path-prefix=$prefix=.")
done
printf -v mapped '%s\x1f' "${flags[@]}"
export CARGO_ENCODED_RUSTFLAGS="${mapped%$'\x1f'}"
cargo build --release --locked --target "$target" --target-dir "$out"
binary="$out/$target/release/$file"
python3 "$repo/tools/check_portable_paths.py" "$binary"
echo "$binary"
