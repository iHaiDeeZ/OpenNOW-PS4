#!/usr/bin/env bash
# Builds the PC probe in WSL/Linux. Uses the system libcurl with headers that
# match its version, and the mbedTLS sources fetched by ps4/build-deps.sh.
set -euo pipefail
cd "$(dirname "$0")/../.."
out=${PROBE_OUT:-$HOME/onow-pc/build}
mkdir -p "$out"
curl_version=$(curl --version | head -1 | awk '{print $2}')
headers="$out/curl-$curl_version/include"
if [[ ! -f $headers/curl/curl.h ]]; then
    tag=curl-${curl_version//./_}
    curl -fsSL "https://github.com/curl/curl/releases/download/$tag/curl-$curl_version.tar.gz" | tar -xz -C "$out" "curl-$curl_version/include"
fi
mbed=${MBEDTLS_SRC:-$HOME/onow-build/src/stream-sources/mbedtls}
flags=(-O1 -g -ffunction-sections -fdata-sections -I"$headers")
for name in sha1 base64 platform_util constant_time; do
    cc -std=c11 "${flags[@]}" -I"$mbed/include" -I"$mbed/library" -c "$mbed/library/$name.c" -o "$out/mbed-$name.o"
done
cc -std=c11 "${flags[@]}" -c src/vendor/cJSON.c -o "$out/cjson.o"
cc -std=c11 "${flags[@]}" -c tools/pc-probe/pc_platform.c -o "$out/pc-platform.o"
c++ -std=c++20 "${flags[@]}" -DOPENNOW_PC_PROBE -Isrc -Isrc/stream -I"$mbed/include" \
    tools/pc-probe/pc_probe.cpp src/cloud.cpp src/gfn.cpp src/http.cpp src/random.cpp tests/host_entropy.cpp \
    src/stream/WebSocketClient.cpp "$out"/mbed-*.o "$out/cjson.o" "$out/pc-platform.o" \
    /usr/lib/x86_64-linux-gnu/libcurl.so.4 -pthread -Wl,--gc-sections -o "$out/pc-probe"
echo "built $out/pc-probe"
