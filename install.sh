#!/bin/sh
set -eu

usage() {
    echo "Usage: install.sh [--version vX.Y.Z] [--prefix /absolute/path]"
}

version=
prefix=
while [ "$#" -gt 0 ]; do
    case "$1" in
        --version) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; version=$2; shift 2 ;;
        --prefix) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; prefix=$2; shift 2 ;;
        --help) usage; exit 0 ;;
        *) usage >&2; exit 2 ;;
    esac
done
if [ -z "$prefix" ] && [ -n "${HOME:-}" ]; then
    prefix=$HOME/.local
fi
case "$prefix" in /*) ;; *) echo "pinpass: --prefix must be absolute" >&2; exit 2 ;; esac
case "$(uname -s):$(uname -m)" in
    Linux:x86_64) arch=x86_64 ;;
    Linux:aarch64|Linux:arm64) arch=aarch64 ;;
    *) echo "pinpass: a Linux x86_64 or aarch64 host is required" >&2; exit 1 ;;
esac

repo=https://github.com/mattmezza/pinpass/releases
if [ -n "$version" ]; then
    printf '%s\n' "$version" | grep -Eq '^v(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$' ||
        { echo "pinpass: expected --version vX.Y.Z" >&2; exit 2; }
    url=$repo/download/$version
else
    url=$repo/latest/download
fi

asset=pinpass-linux-$arch
mkdir -p "$prefix/bin"
tmp=$(mktemp -d "$prefix/bin/.pinpass.XXXXXX")
trap 'rm -r "$tmp"' EXIT
trap 'exit 1' HUP INT TERM

download() {
    curl --proto '=https' --proto-redir '=https' -fsSL --retry 3 "$url/$1" -o "$tmp/$1"
}

download "$asset"
download "$asset.sha256"
read -r digest name < "$tmp/$asset.sha256"
printf '%s\n' "$digest" | grep -Eq '^[a-f0-9]{64}$' &&
    [ "$name" = "$asset" ] ||
    { echo "pinpass: invalid release checksum" >&2; exit 1; }
(cd "$tmp" && printf '%s  %s\n' "$digest" "$asset" | sha256sum -c -)
chmod 755 "$tmp/$asset"
reported=$("$tmp/$asset" --version)
case "$reported" in
    "pinpass "*) ;;
    *) echo "pinpass: unexpected release executable" >&2; exit 1 ;;
esac
if [ -n "$version" ] && [ "$reported" != "pinpass ${version#v}" ]; then
    echo "pinpass: release version does not match the requested version" >&2
    exit 1
fi
if [ -d "$prefix/bin/pinpass" ]; then
    echo "pinpass: $prefix/bin/pinpass is a directory" >&2
    exit 1
fi
mv -fT "$tmp/$asset" "$prefix/bin/pinpass"
printf 'Installed %s at %s/bin/pinpass\n' "$reported" "$prefix"
