#!/bin/sh
# Downloads the llvm-mingw compiler for Windows programs into build/tools, if
# it is not there, and prints its folder.
set -eu
cd "$(dirname "$0")/.."
VERSION=20261215
case "$(uname -s)-$(uname -m)" in
    Darwin-*) host=macos-universal; sum=b4351e7d29b9b0a706802a29e9006b0c617e06608d8d781d521d463c783bf46c ;;
    *) echo "error: no llvm-mingw download is set up for this machine; get it from
https://github.com/mstorsjo/llvm-mingw/releases and set CW_LLVM_MINGW to its folder" >&2; exit 1 ;;
esac
name="llvm-mingw-$VERSION-ucrt-$host"
dir="build/tools/$name"
if [ ! -d "$dir" ]; then
    echo "downloading llvm-mingw" >&2
    mkdir -p "$dir.part"
    curl -fL --retry 3 --silent --show-error -o "$dir.part/archive.tar.xz" \
        "https://github.com/mstorsjo/llvm-mingw/releases/download/$VERSION/$name.tar.xz"
    if [ "$(shasum -a 256 "$dir.part/archive.tar.xz" | cut -d' ' -f1)" != "$sum" ]; then
        echo "error: $name does not have the expected contents" >&2
        exit 1
    fi
    tar -xJf "$dir.part/archive.tar.xz" -C "$dir.part"
    mv "$dir.part/$name" "$dir"
    rm -r "$dir.part"
fi
echo "$PWD/$dir"
