# OpenNOW PS4 build

PS4 port by [iHaiDeeZ](https://github.com/iHaiDeeZ). Original PS5 port by
[Portablelle](https://github.com/Portablelle); [OpenNOW](https://github.com/OpenCloudGaming/OpenNOW),
[OpenNOW-PS5](https://github.com/OpenCloudGaming/OpenNOW-PS5) and
[OpenNOW-Switch](https://github.com/OpenCloudGaming/OpenNOW-Switch) by Open Cloud Gaming.

The PS4 build of [OpenNOW PS5](https://github.com/OpenCloudGaming/OpenNOW-PS5): the same app on the
[ps4-kit](https://github.com/iHaiDeeZ/ps4-kit) runtime (OpenOrbis C library, clang 21, libc++ 21), packaged
as a fake-signed PKG for GoldHEN. Title ID `ONOW00001`; data in `/data/opennow` on the console.

## Status

The PS5 port's CPU path: the UI is drawn by the CPU into linear VideoOut buffers (1920x1080 SDR).
Video is H.264 only, decoded one of two ways (Settings > Streaming > Decoding):

- **Hardware**: the PS4's video decoder through `libSceVideodec2`, up to 1080p60. If it can't open or
  fails mid-stream, FFmpeg takes over and the stream says so ("Hardware decoder unavailable").
- **Software**: FFmpeg on the Jaguar cores, up to 1080p30 or 720p60 (1080p60 doesn't keep up).

HEVC, HDR and 4K aren't available. A session resumed from another device with such a profile isn't
played: the app says why and leaves it running.

A PS4 Pro runs the app in NEO mode (Pro clocks, no Boost Mode needed). Home-screen game tiles are
PS5-only and report themselves unavailable.

## Controls

- L1 / R1: Library, Recent, Store and Settings tabs.
- Cross confirms and Circle goes back, swapped on consoles set to confirm with Circle.
- During a stream: Options + touchpad ends the session (also from the queue and failure screens);
  Options + Triangle opens the keyboard, Options + R3 the launcher mouse, Options + Square sends Back.
- Settings > Input & controllers > End session shortcut: buttons held together end the session
  (default L1 + L2 + L3 + R1 + R2 + R3).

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
| Video decoding | Videodec2 + OpenGL (H.264, HEVC, HDR, 4K) | Videodec2 or FFmpeg into the CPU canvas (H.264, 1080p) |
| Home-screen tiles | yes | no |

Everything in the PS4 build is marked `OPENNOW_PS4` in the source.
