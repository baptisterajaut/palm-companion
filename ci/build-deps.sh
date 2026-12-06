#!/usr/bin/env bash
# Builds, from pinned upstream sources, the Palm toolchain pieces that have no usable upstream binary,
# into <out>/<name>-<version>-linux-x64.tar.xz. The deps workflow publishes them on the "deps"
# release, and ci/palm-toolchain.sh pins each by SHA-256.
#
# Only PilRC so far: prc-tools-remix ships an Ubuntu .deb upstream, and the Palm OS SDK is fetched
# from its upstream repository at a pinned commit (see ci/palm-toolchain.sh).
#
#   ci/build-deps.sh [out-dir]     (default: ./deps-out)
set -euo pipefail

out=$(realpath -m "${1:-deps-out}")
work=$(mktemp -d)
mkdir -p "$out"

fetch() { # url sha256 -> unpacked into $work
    local file
    file=$work/$(basename "$1")
    curl -fsSL -o "$file" "$1"
    echo "$2  $file" | sha256sum -c -
    tar xf "$file" -C "$work"
}

# Same bytes for the same inputs: sorted names, no timestamps or owners.
pack() { # name version dir
    tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner -cJf "$out/$1-$2-linux-x64.tar.xz" -C "$3" .
    sha256sum "$out/$1-$2-linux-x64.tar.xz"
}

# PilRC 3.2, the last release. Flags as in the AUR package: the 2003 sources predate C99 compilers.
# Links libc only; the palette files in its share/ are read only when a .rcp names one.
pilrc() {
    fetch https://downloads.sourceforge.net/project/pilrc/pilrc/3.2/pilrc-3.2.tar.gz \
        f3d6ea3c77f5d2a00707f4372a212377ab7bd77b3d68c3db7e28a553b235903f
    cd "$work/pilrc-3.2"
    CFLAGS="-O2 -std=gnu89 -w" ./unix/configure --prefix=/usr >/dev/null
    make >/dev/null
    strip pilrc
    ./pilrc 2>&1 | grep 'PilRC v3.2' >/dev/null
    local dest=$work/pilrc-out
    mkdir -p "$dest/bin"
    cp pilrc "$dest/bin/"
    cp LICENSE.txt "$dest/"
    pack pilrc 3.2 "$dest"
    # GPL: the exact source goes next to the binary.
    cp "$work/pilrc-3.2.tar.gz" "$out/"
    cd - >/dev/null
}

pilrc
ls -l "$out"
