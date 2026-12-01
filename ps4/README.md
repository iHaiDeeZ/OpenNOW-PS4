# OpenNOW PS4 build

PS4 port by [iHaiDeeZ](https://github.com/iHaiDeeZ). Original PS5 port by
[Portablelle](https://github.com/Portablelle) with [zortos293](https://github.com/zortos293);
[OpenNOW](https://github.com/OpenCloudGaming/OpenNOW),
[OpenNOW-PS5](https://github.com/OpenCloudGaming/OpenNOW-PS5) and
[OpenNOW-Switch](https://github.com/OpenCloudGaming/OpenNOW-Switch) by Open Cloud Gaming.

The PS4 build of [OpenNOW PS5](https://github.com/OpenCloudGaming/OpenNOW-PS5): the same app on the
[ps4-kit](https://github.com/iHaiDeeZ/ps4-kit) runtime (OpenOrbis C library, clang 21, libc++ 21), packaged
as a fake-signed PKG for GoldHEN. Title ID `ONOW00001`; data in `/data/opennow` on the console.

## Status (v01.01)

**The screen:** the PS4's GPU draws it (`src/stream/ps4_gpu_presenter.cpp`): ps4-kit's Mesa RADV and its
VideoOut swapchain. The shaders (`ps4/shaders/`) read each video picture where it lies (Videodec2 decodes
into the presenter's memory pool; FFmpeg pictures are copied in), convert YUV to RGB, scale it into the
1920x1080 SDR frame and composite the CPU-drawn interface over it (premultiplied alpha). Measured on a
launch PS4 at 1080p60: 0.2 ms of CPU and 1.4 ms of GPU a frame. If Vulkan doesn't start, a frame fails,
**Settings > Display & audio > Draw the screen with the GPU** is off, or a PS4 Pro runs the app in NEO
mode (the kit's RADV knows the base PS4 GPU only), the CPU draws the screen into linear VideoOut buffers
as before.

**Closing the app and rest mode:** once anything has used the GPU (Videodec2 decodes with GPU compute),
the system suspends the app only at its next `sceGnmSubmitDone`; without one it ends the app as a crash
(0xa0d0c00a). ps4-kit's RADV calls it after its flips, and both screen loops call it after each flip and
while they wait (`ps4gpu::submitDone()`, at most every 4 ms).

**Video** is decoded one of two ways (Settings > Streaming > Decoding):

- **Hardware**: the PS4's video decoder through `libSceVideodec2`, up to 1080p60 (H.264, and HEVC on a
  Pro in NEO mode). Above 720p at 50 fps it runs pipelined (depth 2). If it can't open or fails
  mid-stream, FFmpeg takes over and the stream says so ("Hardware decoder unavailable").
- **Software**: FFmpeg on the Jaguar cores (H.264): up to 1080p60 while the GPU draws the screen, and on a
  Pro in NEO mode (2.13 GHz cores; the CPU draws there) as a test (5 frame threads above 1080p30-sized
  work); else up to 1080p30 or 720p60.

HDR and 4K aren't available. A session resumed from another device with such a profile isn't played:
the app says why and leaves it running. USB keyboards and mice (libSceKeyboard, libSceMouse) and the PS4's
keyboard dialog work in games and search. Home-screen game tiles are PS5-only and report themselves
unavailable.

**Diagnostics** (each with a switch in Settings > Storage): Performance log (`ui-perf.log`) and Video
statistics (`live-video.status`: decode, conversion, presenter and GPU times).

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
OPENNOW_VERSION=01.01 ps4/build.sh    # -> out/OpenNOW-PS4-v01.01.pkg
```

ps4-kit must have its Mesa built (`gpu/build-mesa.sh`) and glslangValidator in
`~/ps4kit-build/host-tools/bin`. `ONOW_APP_BUILD=<dir>` builds in another directory (two checkouts at
once). The README banner is drawn by `ps4/make-banner.py`.

`build-deps.sh` takes mbedTLS, libsrtp and usrsctp from the same pinned OpenNOW-Switch source the PS5 port
uses, with the same source changes. usrsctp is built without IPv4/IPv6 (libpeer only uses its AF_CONN
sockets) against `usrsctp-compat/`, as OpenOrbis has no FreeBSD system headers. libcurl, OpenSSL and
FFmpeg come from the ps4-kit sysroot.

## What differs from the PS5 build

| Area | PS5 | PS4 |
|---|---|---|
| Sockets, DNS, curl | sceNet adapters, own resolver (`ps5_sockets.c`, `console_curl.c`) | C library sockets, the kit's resolver (`src/platform/ps4/ps4_platform.c`) |
| Frame buffers | tiled, `sceVideoOutRegisterBuffers2` | linear: ps4-kit's swapchain (GPU), or `sceVideoOutRegisterBuffers` (CPU, `demo_renderer.cpp`) |
| Randomness | `kern.rng_pseudo` | `getentropy` (kern.arandom) |
| FFmpeg | PacBrew 7.0, `ff_h264_decoder` | ps4-kit 7.1, `avcodec_find_decoder` |
| Storage | `/download0/opennow` | `/data/opennow` |
| Video decoding | Videodec2 + OpenGL (H.264, HEVC, HDR, 4K) | Videodec2 or FFmpeg, drawn by Vulkan (RADV) or the CPU (H.264; HEVC on a Pro; 1080p) |
| Home-screen tiles | yes | no |

Everything in the PS4 build is marked `OPENNOW_PS4` in the source.
