#!/usr/bin/env bash
# Installs the Palm toolchain where palm/Makefile expects it, on Ubuntu 24.04 (the CI runner):
# m68k-palmos-gcc and build-prc in /usr/bin, pilrc in /usr/local/bin, the Palm OS 5 SDK and the
# PalmOne headers in /opt/palmdev, then palmdev-prep makes SDK 5r3 the default. Every piece is pinned.
#
#   sudo ci/palm-toolchain.sh <pilrc-3.2-linux-x64.tar.xz from the deps release>
set -euo pipefail

pilrc_tarball=$1
work=$(mktemp -d)

# prc-tools-remix 2.3.6: upstream's own package for Ubuntu 24.04 (noble).
curl -fsSL -o "$work/prc-tools-remix.deb" \
    https://github.com/jichu4n/prc-tools-remix/releases/download/v2.3.6/prc-tools-remix_2.3.6.noble_amd64.deb
echo "f85c870a016d655ec940d3f1ff52b52de0180bf6960eb61f20b2a503417c1080  $work/prc-tools-remix.deb" | sha256sum -c -
dpkg -i "$work/prc-tools-remix.deb" >/dev/null

# PilRC 3.2, built by ci/build-deps.sh and published on the deps release. The build is reproducible:
# two clean ubuntu:24.04 builds gave this SHA; if the Deps run prints another, that one wins.
echo "3b98e449c690d62dd093a73686bd79eef3d0d84b3f5ca169c77ff9ac4eb34b24  $pilrc_tarball" | sha256sum -c -
tar -xJf "$pilrc_tarball" -C /usr/local ./bin/pilrc

# Palm OS SDK 5r3 and the PalmOne (Treo) headers, from the archive the AUR palm-os-sdk-git package
# installs, at the commit installed on the dev machine. Fetched from upstream rather than re-hosted:
# the PalmSource SDK licence does not allow redistributing it. A shallow fetch (~28 MB, seconds);
# only the two directories the build reads are copied out.
sdk_commit=1fa22066ca0f8b74949c14dd1d626294145d1c09
git init -q "$work/sdk"
cd "$work/sdk"
git remote add origin https://github.com/jichu4n/palm-os-sdk.git
git fetch -q --depth 1 origin "$sdk_commit"
git checkout -q FETCH_HEAD -- sdk-5r3 PalmOne/Incs
mkdir -p /opt/palmdev/PalmOne
cp -r sdk-5r3 /opt/palmdev/
cp -r PalmOne/Incs /opt/palmdev/PalmOne/
cd /

palmdev-prep -d sdk-5r3 >/dev/null
m68k-palmos-gcc --version | sed -n 1p
pilrc 2>&1 | sed -n 1p
