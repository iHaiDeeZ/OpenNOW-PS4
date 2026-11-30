#!/usr/bin/env bash
# Streaming libraries for the PS4 build: mbedTLS (DTLS-SRTP), libsrtp2, usrsctp (from the pinned
# OpenNOW-Switch source the PS5 port uses too) and Opus 1.5.2, built with the ps4-kit toolchain into
# ~/onow-build/deps. libcurl, OpenSSL and FFmpeg come from the kit's sysroot. Run in WSL.
#   ps4/build-deps.sh [clean]
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
source "$HOME/ps4-kit/toolchain/env.sh"
OB="${OB:-$HOME/onow-build}"
SRC="$OB/src"
PREFIX="$OB/deps"
[ "${1:-}" = clean ] && rm -rf "$OB/build-deps" "$PREFIX" "$SRC/stream-sources" "$SRC/opus-1.5.2"
mkdir -p "$SRC" "$PREFIX" "$OB/logs"
need cmake ninja curl sha256sum python3

SWITCH_REV=8069d3e535c2aaaac0488bd5b456809c6493282f
SWITCH_TAR="$SRC/opennow-switch-source.tar.gz"
[ -f "$SWITCH_TAR" ] || curl -fsSL "https://codeload.github.com/OpenCloudGaming/OpenNOW-Switch/tar.gz/$SWITCH_REV" -o "$SWITCH_TAR"
echo "ec568fcfba57370c3f8a1ce0508ad651a384c2aa8e6c41d238224dd72ec69cff  $SWITCH_TAR" | sha256sum -c --quiet -
OPUS_TAR="$SRC/opus-1.5.2.tar.gz"
[ -f "$OPUS_TAR" ] || curl -fsSL https://downloads.xiph.org/releases/opus/opus-1.5.2.tar.gz -o "$OPUS_TAR"
echo "65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1  $OPUS_TAR" | sha256sum -c --quiet -

S="$SRC/stream-sources"
if [ ! -f "$S/mbedtls/CMakeLists.txt" ]; then
    mkdir -p "$S"
    tar -xzf "$SWITCH_TAR" -C "$S" --strip-components=4 \
        "OpenNOW-Switch-$SWITCH_REV/extern/libpeer/third_party/mbedtls" \
        "OpenNOW-Switch-$SWITCH_REV/extern/libpeer/third_party/libsrtp" \
        "OpenNOW-Switch-$SWITCH_REV/extern/libpeer/third_party/usrsctp"
fi
[ -f "$SRC/opus-1.5.2/CMakeLists.txt" ] || tar -xzf "$OPUS_TAR" -C "$SRC"

# Same source changes as the PS5 port (tools/build-stream-deps.sh): DTLS-SRTP on, entropy from the
# app (mbedtls_hardware_poll -> getentropy, the kit's kern.arandom), no mbedTLS sockets or timing
# (stream_compat.c times DTLS), and usrsctp on the FreeBSD socket ABI instead of the Switch's.
python3 - "$S" <<'PY'
import sys
from pathlib import Path
s_root = Path(sys.argv[1])
p = s_root / 'mbedtls/include/mbedtls/mbedtls_config.h'
s = p.read_text().split('/* OpenNOW Switch mbedtls overrides */')[0].split('/* OpenNOW PS4 overrides */')[0]
s = s.replace('//#define MBEDTLS_SSL_DTLS_SRTP', '#define MBEDTLS_SSL_DTLS_SRTP')
s += ('\n/* OpenNOW PS4 overrides */\n#define MBEDTLS_NO_PLATFORM_ENTROPY\n#define MBEDTLS_ENTROPY_HARDWARE_ALT\n'
      '#undef MBEDTLS_NET_C\n#undef MBEDTLS_TIMING_C\n')
p.write_text(s)
for name in ('user_malloc.h', 'user_socketvar.h'):
    p = s_root / 'usrsctp/usrsctplib' / name
    p.write_text(p.read_text().replace('#define __SWITCH__ 1', '/* PS4 uses the FreeBSD socket ABI. */'))
PY

B="$OB/build-deps"
# Extra flags go in the Release flags: a CMAKE_C_FLAGS here would replace the toolchain's PS4 target
# and sysroot flags (CMAKE_C_FLAGS_INIT) and build for the PC instead.
common=(-G Ninja -DCMAKE_INSTALL_PREFIX="$PREFIX" -DBUILD_SHARED_LIBS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON
        "-DCMAKE_C_FLAGS_RELEASE=-O2 -DNDEBUG -ffunction-sections -fdata-sections")
build() {  # name source-dir cmake-args...
    local name=$1 dir=$2; shift 2
    echo "==> $name"
    ps4_cmake -S "$dir" -B "$B/$name" "${common[@]}" "$@" > "$OB/logs/deps-$name-configure.log" 2>&1 \
        || { tail -30 "$OB/logs/deps-$name-configure.log"; exit 1; }
    cmake --build "$B/$name" -j"$JOBS" > "$OB/logs/deps-$name-build.log" 2>&1 \
        || { grep -E "error|undefined" "$OB/logs/deps-$name-build.log" | head -30; exit 1; }
    cmake --install "$B/$name" > /dev/null
}
build mbedtls "$S/mbedtls" -DMBEDTLS_FATAL_WARNINGS=OFF -DGEN_FILES=ON -DENABLE_TESTING=OFF -DENABLE_PROGRAMS=OFF
build srtp "$S/libsrtp" -DTEST_APPS=OFF -DENABLE_OPENSSL=OFF
# usrsctp: the target defines __FreeBSD__, so usrsctp takes its FreeBSD userspace path, which wants
# FreeBSD system headers OpenOrbis doesn't have. libpeer only uses AF_CONN sockets (SCTP over the
# DTLS transport), so IPv4/IPv6 support is off, and the rest comes from a forced-include header plus
# empty stand-ins for the headers it includes (ps4/usrsctp-compat).
build usrsctp "$S/usrsctp" -Dsctp_build_programs=OFF -Dsctp_build_shared_lib=OFF -Dsctp_debug=OFF -Dsctp_werror=OFF \
    -Dsctp_build_fuzzer=OFF -Dsctp_inet=OFF -Dsctp_inet6=OFF \
    "-DCMAKE_C_FLAGS_RELEASE=-O2 -DNDEBUG -ffunction-sections -fdata-sections -I$HERE/usrsctp-compat -include $HERE/usrsctp-compat/ps4_usrsctp_compat.h"
build opus "$SRC/opus-1.5.2" -DOPUS_BUILD_PROGRAMS=OFF -DOPUS_BUILD_TESTING=OFF -DOPUS_INSTALL_PKG_CONFIG_MODULE=OFF \
    -DOPUS_INSTALL_CMAKE_CONFIG_MODULE=OFF
ls "$PREFIX/lib"
