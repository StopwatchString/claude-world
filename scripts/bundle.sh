#!/bin/sh
# Builds a standalone executable, with all map data inside it, for each
# platform named. The results go to dist/.
#
#   scripts/bundle.sh [--no-hires] windows|linux|macos|all ...
#
#   windows  x86-64 .exe   from any machine (downloads the llvm-mingw compiler)
#   linux    x86-64        from any machine with Docker
#   macos    this Mac's architecture, on a Mac
#
# --no-hires leaves out the sharp surface maps: about 340 MB smaller.
set -eu
cd "$(dirname "$0")/.."
ROOT=$PWD
JOBS=$( (nproc || sysctl -n hw.ncpu) 2>/dev/null | head -1)

usage() { sed -n '2,13s/^# \{0,1\}//p' "$0" >&2; exit 2; }

hires=--hires
suffix=
targets=
for arg in "$@"; do
    case "$arg" in
        --no-hires) hires=; suffix=-small ;;
        windows|linux|macos) targets="$targets $arg" ;;
        all) targets="windows linux macos" ;;
        *) usage ;;
    esac
done
[ -n "$targets" ] || usage

scripts/fetch-deps.sh
scripts/fetch-assets.sh $hires | grep -v "^have" || true

pack="$ROOT/build/world$suffix.pack"
cmake -S . -B build/host -DCMAKE_BUILD_TYPE=Release > /dev/null
cmake --build build/host -j "$JOBS" --target pack_assets > /dev/null
newest=$(ls -t assets/* build/host/pack_assets "$pack" 2>/dev/null | head -1)
if [ "$newest" != "$pack" ]; then
    echo "packing the map data"
    build/host/pack_assets assets "$pack.tmp" $([ -n "$hires" ] || echo --no-hires)
    mv "$pack.tmp" "$pack"
fi

mkdir -p dist

# build <build dir> <cmake arguments...>
build() {
    dir=$1
    shift
    cmake -S . -B "$dir" -DCMAKE_BUILD_TYPE=Release -DCW_BUNDLE=ON -DCW_PACK="$pack" "$@" > "$dir.log" 2>&1 &&
        cmake --build "$dir" -j "$JOBS" --target claude-world >> "$dir.log" 2>&1 || {
        tail -30 "$dir.log" >&2
        echo "error: the build failed; see $dir.log" >&2
        exit 1
    }
}

for target in $targets; do
    echo "building for $target"
    case "$target" in
        windows)
            mingw=${CW_LLVM_MINGW:-$(scripts/fetch-mingw.sh)}
            build "build/bundle-windows$suffix" -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/windows-x64.cmake" \
                -DCW_LLVM_MINGW="$mingw"
            out=dist/ClaudeWorld$suffix.exe
            cp "build/bundle-windows$suffix/claude-world.exe" "$out"
            ;;
        linux)
            docker build -q -t claude-world-linux -f packaging/linux.Dockerfile packaging > /dev/null
            # assets/ may be a link out of this folder; the pack is all it needs.
            docker run --rm -u "$(id -u):$(id -g)" -v "$ROOT:$ROOT" -w "$ROOT" claude-world-linux sh -c "
                cmake -S . -B build/bundle-linux$suffix -DCMAKE_BUILD_TYPE=Release -DCW_BUNDLE=ON -DCW_PACK='$pack' \
                    -DCMAKE_TOOLCHAIN_FILE='$ROOT/cmake/linux-x64.cmake' &&
                cmake --build build/bundle-linux$suffix -j \$(nproc) --target claude-world
            " > "build/bundle-linux$suffix.log" 2>&1 || {
                tail -30 "build/bundle-linux$suffix.log" >&2
                exit 1
            }
            out=dist/ClaudeWorld$suffix-linux-x86_64
            cp "build/bundle-linux$suffix/claude-world" "$out"
            ;;
        macos)
            [ "$(uname -s)" = Darwin ] || { echo "error: macOS bundles need a Mac" >&2; exit 1; }
            build "build/bundle-macos$suffix"
            out=dist/ClaudeWorld$suffix-macos-$(uname -m)
            cp "build/bundle-macos$suffix/claude-world" "$out"
            ;;
    esac
    echo "$out ($(($(wc -c < "$out") / 1000000)) MB)"
done
