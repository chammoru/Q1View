#!/bin/bash
# Build a relocatable, decoder-only prefix for the Intel Qt Viewer.
set -euo pipefail
prefix=${1:?absolute install prefix required}
[[ "$prefix" == /* && "$(uname -m)" == x86_64 && "$(uname -s)" == Darwin ]]
script="$PWD/build/qt-macos-codecs.sh"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

fetch() {
    local url=$1 sha=$2
    curl -fsSL --retry 3 "$url" -o source.tar.gz
    echo "$sha  source.tar.gz" | shasum -a 256 -c -
    tar -xzf source.tar.gz
}

build() {
    local src=$1
    shift
    echo "Building $src"
    cmake -S "$src" -B "$src-build" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_PREFIX_PATH="$prefix" \
        -DCMAKE_OSX_ARCHITECTURES=x86_64 -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 \
        -DCMAKE_INSTALL_NAME_DIR=@rpath -DBUILD_SHARED_LIBS=ON "$@"
    cmake --build "$src-build" --parallel "$(sysctl -n hw.logicalcpu)"
    cmake --install "$src-build"
}

fetch https://storage.googleapis.com/aom-releases/libaom-3.15.3.tar.gz \
    12c01dc731ed7b5a999e28120b45bf58a002ba3435a4ba2cfbc1e084a27c9c04
build libaom-3.15.3 -DCONFIG_AV1_ENCODER=0 -DCONFIG_AV1_DECODER=1 \
    -DENABLE_APPS=OFF -DENABLE_TOOLS=OFF -DENABLE_EXAMPLES=OFF -DENABLE_TESTS=OFF -DENABLE_DOCS=OFF

fetch https://codeload.github.com/strukturag/libde265/tar.gz/refs/tags/v1.1.3 \
    189baa08fd6d2dd34db099de411bd6b2e6bd5eb88e81236a3d0fa3826b9715c4
build libde265-1.1.3 -DENABLE_DECODER=OFF -DENABLE_ENCODER=OFF -DENABLE_SDL=OFF

fetch https://codeload.github.com/strukturag/libheif/tar.gz/refs/tags/v1.23.7 \
    90e389caad285ca4946461d56d1c115e56bcbb5141d9038050282af91064fbc7
build libheif-1.23.7 -DENABLE_PLUGIN_LOADING=OFF -DWITH_LIBDE265=ON -DWITH_AOM_DECODER=ON \
    -DWITH_AOM_ENCODER=OFF -DWITH_X265=OFF -DWITH_X264=OFF -DWITH_OpenH264_DECODER=OFF \
    -DWITH_LIBSHARPYUV=OFF -DWITH_EXAMPLES=OFF -DWITH_GDK_PIXBUF=OFF \
    -DBUILD_DOCUMENTATION=OFF -DBUILD_TESTING=OFF

notices="$prefix/notices"
mkdir -p "$notices" "$prefix/samples"
cp libheif-1.23.7/COPYING "$notices/libheif-COPYING"
cp libde265-1.1.3/COPYING "$notices/libde265-COPYING"
cp libaom-3.15.3/LICENSE "$notices/libaom-LICENSE"
cp libaom-3.15.3/PATENTS "$notices/libaom-PATENTS"
cp libheif-1.23.7/examples/example.{heic,avif} "$prefix/samples/"
cp "$script" "$notices/build-qt-macos-codecs.sh"
otool -L "$prefix/lib/libheif.dylib"
