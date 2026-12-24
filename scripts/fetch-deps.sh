#!/bin/sh
# Downloads the sources of SDL (window, gamepads, graphics) and zstd (data
# compression) into build/deps. Safe to re-run: skips what is there.
set -eu
cd "$(dirname "$0")/.."
DEPS="${CW_DEPS:-build/deps}"
SDL_VERSION=3.4.22
SDL_SHA256=60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427
ZSTD_VERSION=1.5.7
ZSTD_SHA256=eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3

sha256() {
    if command -v sha256sum > /dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi | cut -d' ' -f1
}

# fetch <name> <directory in the archive> <url> <sha256>
fetch() {
    [ -d "$DEPS/$1" ] && return
    echo "downloading $1"
    mkdir -p "$DEPS"
    tmp="$DEPS/.$1.$$"
    mkdir "$tmp"
    trap 'rm -rf "$tmp"' EXIT
    curl -fL --retry 3 --silent --show-error -o "$tmp/archive.tar.gz" "$3"
    if [ "$(sha256 "$tmp/archive.tar.gz")" != "$4" ]; then
        echo "error: $3 does not have the expected contents" >&2
        exit 1
    fi
    tar -xzf "$tmp/archive.tar.gz" -C "$tmp"
    mv "$tmp/$2" "$DEPS/$1"
    rm -rf "$tmp"
    trap - EXIT
}

fetch SDL "SDL3-$SDL_VERSION" \
    "https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VERSION/SDL3-$SDL_VERSION.tar.gz" "$SDL_SHA256"
fetch zstd "zstd-$ZSTD_VERSION" \
    "https://github.com/facebook/zstd/releases/download/v$ZSTD_VERSION/zstd-$ZSTD_VERSION.tar.gz" "$ZSTD_SHA256"
