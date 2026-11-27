#!/bin/sh
# Run inside a clean Alpine 3.23 container.
set -eu

tag=$1
output=$(realpath "$2")
source_dir=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -r "$work"' EXIT

apk add --no-cache -q build-base cmake ninja pkgconf python3 curl ca-certificates \
    libx11-dev libx11-static libxext-dev libxext-static libxrandr-dev libxcb-static \
    fontconfig-dev fontconfig-static freetype-dev freetype-static libxkbcommon-dev \
    libxkbcommon-static bzip2-static expat-static libpng-static brotli-static zlib-static

fetch() {
    curl -fsSL --retry 3 "$1" -o "$2"
    printf '%s  %s\n' "$3" "$2" | sha256sum -c -
    tar -xf "$2"
}

cd "$work"
fetch https://www.x.org/releases/individual/lib/libXau-1.0.12.tar.xz libXau.tar.xz \
    74d0e4dfa3d39ad8939e99bda37f5967aba528211076828464d2777d477fc0fb
fetch https://www.x.org/releases/individual/lib/libXrandr-1.5.4.tar.xz libXrandr.tar.xz \
    1ad5b065375f4a85915aa60611cc6407c060492a214d7f9daf214be752c3b4d3
fetch https://codeload.github.com/harfbuzz/harfbuzz/tar.gz/refs/tags/12.2.0 harfbuzz.tar.gz \
    f63fc519f150465bd0bdafcdf3d0e9c23474f4c474171cd515ea1b3a72c081fb

export PKG_CONFIG_PATH=/usr/local/lib/pkgconfig
for lib in libXau-1.0.12 libXrandr-1.5.4; do
    (
        cd "$lib"
        ./configure --prefix=/usr/local --enable-static --disable-shared > configure.log 2>&1 ||
            { cat configure.log >&2; exit 1; }
        make -s -j4 install
    )
done
cmake -S harfbuzz-12.2.0 -B hb-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DHB_HAVE_FREETYPE=ON -DHB_BUILD_SUBSET=OFF -DBUILD_SHARED_LIBS=OFF
cmake --build hb-build -j4
cmake --install hb-build

mkdir app
cp -R "$source_dir/Makefile" "$source_dir/src" "$source_dir/config.ini" \
    "$source_dir/assets" "$source_dir/tools" "$source_dir/LICENSE" app
cd app
make -j4 STATIC=1 VERSION="${tag#v}"

asset=pinpass-linux-$(uname -m)
strip -o "$output/$asset" build/pinpass
if readelf -lW "$output/$asset" | grep -q ' INTERP ' ||
    readelf -dW "$output/$asset" | grep -q '(NEEDED)'; then
    echo "Release executable has dynamic link dependencies." >&2
    exit 1
fi
test "$("$output/$asset" --version)" = "pinpass ${tag#v}"
(cd "$output" && sha256sum "$asset" > "$asset.sha256")

mkdir "$work/notices"
cp LICENSE assets/*.txt assets/static/*.txt "$work/notices/"
cp "$work/libXau-1.0.12/COPYING" "$work/notices/libXau-COPYING"
cp "$work/libXrandr-1.5.4/COPYING" "$work/notices/libXrandr-COPYING"
cp "$work/harfbuzz-12.2.0/COPYING" "$work/notices/HarfBuzz-COPYING"
apk info -vv > "$work/notices/Alpine-packages.txt"
tar -czf "$output/$asset-notices.tar.gz" -C "$work/notices" .
