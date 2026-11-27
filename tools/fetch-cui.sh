#!/bin/sh
set -eu

archive=$1
destination=$2
revision=a03c157c4016c29ff1b4e012855298a98ce5ffe3
checksum=1be6d43df7ba3d9de182d9d653dfb304bf89f2828825af7ff06eca5308ebe22d

curl -fsSL --retry 3 "https://codeload.github.com/mattmezza/cui/tar.gz/$revision" -o "$archive"
printf '%s  %s\n' "$checksum" "$archive" | sha256sum -c -
mkdir -p "$destination"
tar -xzf "$archive" --strip-components=1 -C "$destination"
