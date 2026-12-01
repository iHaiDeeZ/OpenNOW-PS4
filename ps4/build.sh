#!/usr/bin/env bash
# Build OpenNOW PS4 and package it as out/OpenNOW-PS4-vXX.YY.pkg (title ONOW00001). Run in WSL,
# after ps4/build-deps.sh.
#   OPENNOW_VERSION=00.01 ps4/build.sh [clean]
# Then, from Windows (Git Bash): ~/ps4-kit/scripts/upload.sh out/OpenNOW-PS4-vXX.YY.pkg <console-ip>
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
source "$HOME/ps4-kit/toolchain/env.sh"
VERSION="${OPENNOW_VERSION:-00.01}"
OB="${OB:-$HOME/onow-build}"
# ONOW_APP_BUILD: another build directory (a second checkout building at the same time).
B="${ONOW_APP_BUILD:-$OB/build/app}"
[ "${1:-}" = clean ] && rm -rf "$B"
mkdir -p "$OB/logs" "$OB/oelf"
need cmake ninja
[ -f "$OB/deps/lib/libusrsctp.a" ] && [ -f "$OB/deps/lib/libopus.a" ] || bash "$HERE/build-deps.sh"

# Logs named after the build directory: app-configure.log / app-build.log for the default one.
LOGS="$OB/logs/$(basename "$B")"
ps4_cmake -S "$HERE" -B "$B" -G Ninja -DOPENNOW_VERSION="$VERSION" > "$LOGS-configure.log" 2>&1 \
    || { tail -30 "$LOGS-configure.log"; exit 1; }
ninja -C "$B" -j"$JOBS" > "$LOGS-build.log" 2>&1 \
    || { grep -E "error|undefined|missing module" "$LOGS-build.log" | head -60; exit 1; }

STAGE="$B/stage"
rm -rf "$STAGE"
mkdir -p "$STAGE/sce_sys" "$STAGE/assets/fonts"
cp "$B/opennow_eboot/eboot.bin" "$STAGE/eboot.bin"
cp "$ROOT/sce_sys/icon0.png" "$STAGE/sce_sys/"
# What the app reads from /app0: the CA list curl and the WebSocket use, and the UI fonts.
cp "$ROOT/assets/cacert.pem" "$STAGE/assets/"
cp "$ROOT"/assets/fonts/*.ttf "$STAGE/assets/fonts/"
# The notices that ship with them (fonts: SIL OFL; the rest as in THIRD_PARTY_NOTICES.md).
if [ -d "$ROOT/assets/licenses" ]; then cp -r "$ROOT/assets/licenses" "$STAGE/assets/"; fi
if [ -d "$ROOT/assets/fonts/licenses" ]; then cp -r "$ROOT/assets/fonts/licenses" "$STAGE/assets/fonts/"; fi
# The app's own licence and the notices for what is linked into the eboot (mbedTLS, libsrtp,
# usrsctp, libpeer, cJSON, OpenNOW-Switch), which the About page says ship with the app.
cp "$ROOT/LICENSE" "$ROOT/THIRD_PARTY_NOTICES.md" "$STAGE/"
mkdir -p "$STAGE/licenses" && cp "$ROOT"/licenses/*.txt "$STAGE/licenses/"
# 0x800002: Cross confirms in system dialogs, and "supports NEO mode": a PS4 Pro runs the app at
# its own clocks (CPU 2.13 GHz, not 1.6) without Boost Mode. NEO mode also hands the app the Pro's GPU,
# which the kit's RADV doesn't describe: there the GPU presenter doesn't start and the CPU draws the
# screen (src/stream/ps4_gpu_presenter.cpp). Without the flag a Pro would run the GPU presenter.
PKG="$(SFO_ATTRIBUTE=0x800002 NO_RIGHT_SPRX=1 bash "$HOME/ps4-kit/scripts/make-pkg.sh" "$STAGE" ONOW00001 "OpenNOW PS4" "$VERSION" OPENNOWPS4 "$OB/out" | tail -1)"
mkdir -p "$ROOT/out"
NAME="OpenNOW-PS4-v$VERSION.pkg"
cp "$PKG" "$ROOT/out/$NAME"
# Symbols of every packaged build: crash logs are symbolized against the exact binary.
cp "$B/opennow_eboot/opennow.oelf" "$OB/oelf/opennow-v$VERSION.oelf"
cp "$B/opennow" "$OB/oelf/opennow-v$VERSION.elf"
ls -la "$ROOT/out/$NAME"
