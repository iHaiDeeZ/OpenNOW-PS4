# OpenNOW PS4 build

The PS4 build of [OpenNOW PS5](https://github.com/OpenCloudGaming/OpenNOW-PS5): the same app on the
[ps4-kit](https://github.com/iHaiDeeZ/ps4-kit) runtime (OpenOrbis C library, clang 21, libc++ 21), packaged
as a fake-signed PKG for GoldHEN. Title ID `ONOW00001`; data in `/data/opennow` on the console.

## Status

First build: the PS5 port's CPU path. The UI is drawn by the CPU into linear VideoOut buffers and
H.264 is decoded in software by FFmpeg (720p or 1080p at 30-60 FPS, depending on what the Jaguar cores
keep up with). Hardware decoding through `libSceVideodec2` (present on PS4 firmware) is the next step.

Home-screen game tiles are PS5-only and report themselves unavailable.

## Building (WSL, with ps4-kit at `~/ps4-kit`)

```
ps4/build-deps.sh                     # mbedTLS, libsrtp2, usrsctp, Opus -> ~/onow-build/deps
OPENNOW_VERSION=00.01 ps4/build.sh    # -> out/OpenNOW-PS4-v00.01.pkg
```

`build-deps.sh` takes mbedTLS, libsrtp and usrsctp from the same pinned OpenNOW-Switch source the PS5 port
uses, with the same source changes. usrsctp is built without IPv4/IPv6 (libpeer only uses its AF_CONN
sockets) against `usrsctp-compat/`, as OpenOrbis has no FreeBSD system headers. libcurl, OpenSSL and
FFmpeg come from the ps4-kit sysroot.

## What differs from the PS5 build

| Area | PS5 | PS4 |
|---|---|---|
| Sockets, DNS, curl | sceNet adapters, own resolver (`ps5_sockets.c`, `console_curl.c`) | C library sockets, the kit's resolver (`src/platform/ps4/ps4_platform.c`) |
| Frame buffers | tiled, `sceVideoOutRegisterBuffers2` | linear, `sceVideoOutRegisterBuffers` (`demo_renderer.cpp`) |
| Randomness | `kern.rng_pseudo` | `getentropy` (kern.arandom) |
| FFmpeg | PacBrew 7.0, `ff_h264_decoder` | ps4-kit 7.1, `avcodec_find_decoder` |
| Storage | `/download0/opennow` | `/data/opennow` |
| Home-screen tiles | yes | no |

Everything in the PS4 build is marked `OPENNOW_PS4` in the source.
