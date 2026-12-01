<p align="center">
  <img src="docs/images/banner.png" alt="OpenNOW PS4, GeForce NOW cloud gaming on a jailbroken PS4" width="100%">
</p>

<p align="center">
  <a href="https://github.com/iHaiDeeZ/OpenNOW-PS4/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/iHaiDeeZ/OpenNOW-PS4?label=release&color=76b900"></a>
  <img alt="PS4 homebrew" src="https://img.shields.io/badge/PS4-homebrew-1f5fd6">
  <img alt="GeForce NOW" src="https://img.shields.io/badge/GeForce%20NOW-cloud%20gaming-40e0d0">
  <a href="LICENSE"><img alt="GPL-3.0-or-later" src="https://img.shields.io/badge/license-GPL--3.0--or--later-ff8ad4"></a>
</p>

<h3 align="center">Your GeForce NOW library, streamed to the PS4.</h3>

<p align="center">
  <a href="https://github.com/iHaiDeeZ/OpenNOW-PS4/releases/latest"><b>⬇ Get the latest version</b></a> ·
  <a href="#getting-started">Getting started</a> ·
  <a href="#controls">Controls</a> ·
  <a href="#faq">FAQ</a> ·
  <a href="#thanks">Credits</a> ·
  <a href="ps4/README.md">Building</a>
</p>

---

## Overview

OpenNOW PS4 brings NVIDIA's GeForce NOW cloud gaming to jailbroken PS4 consoles as an app you launch
from the home screen. You sign in with your NVIDIA account, browse your library and the store, press
**Cross**, and play your PC games streamed from a GeForce NOW server with a DualShock 4, a USB keyboard
and a USB mouse.

It is the PS4 port of [OpenNOW PS5](https://github.com/OpenCloudGaming/OpenNOW-PS5), the native PS5
client [Portablelle](https://github.com/Portablelle) created with [zortos293](https://github.com/zortos293),
built on the open [OpenNOW](https://github.com/OpenCloudGaming/OpenNOW) projects of
[Open Cloud Gaming](https://github.com/OpenCloudGaming). Their history is part of this repository.

Under the hood, the stream arrives over WebRTC, the PS4's video decoder (or FFmpeg on the CPU) decodes
the H.264 video, and the PS4's GPU converts, scales and draws every frame through Vulkan: Mesa's RADV
driver, adapted to the PS4 by [ps4-kit](https://github.com/iHaiDeeZ/ps4-kit).

You need your own GeForce NOW membership. Nothing is bundled: the games run on NVIDIA's servers, from
the stores you own them on.

## Highlights

**Your cloud library on the TV**
- **Library**, **Recent**, **Store** and **Settings** tabs, switched with **L1 / R1**, with cover art
  (kept on the PS4 if you like).
- Search the store with the on-screen keyboard, a USB keyboard, or the PS4's own keyboard (**R1**).
- Each game shows its stores; pick the stream profile before you press Play.

**Up to 1080p at 60 frames a second**
- H.264 decoded by the PS4's video hardware or in software; presets for 1080p60, 1080p30, 720p60 and
  720p30, or your own resolution, frame rate and bitrate.
- The PS4's GPU converts each picture from YUV, scales it to the screen and draws the menus over it, so
  the CPU is free for decoding and the network. On a launch PS4, 1080p60 with software decoding plays
  at full speed (1.4 ms of GPU time a frame).
- HEVC on a PS4 Pro running in its NEO mode (experimental).

**The DualShock 4, a keyboard and a mouse**
- The controller goes straight to the game, with rumble.
- **OPTIONS + Triangle** opens an on-screen keyboard; **OPTIONS + R3** turns the right stick into a mouse.
- USB keyboards and mice work in games; the keyboard also drives the menus (arrows, Enter, Esc, Tab).
- End the session with **OPTIONS + touchpad** or your own button shortcut.

**Settings that apply at once**
- Streaming, display, controller deadzones and vibration, region and cover art storage, saved the moment
  you change them.
- Switches for the diagnostics: a frame-time log and the live video statistics, both easy to turn off.

## Getting started

**You need:** a jailbroken PS4 with **GoldHEN**, a wired or good 5 GHz network connection, and a
**GeForce NOW** account. A paid membership is recommended: free accounts wait in a queue with adverts
and can be limited by NVIDIA.

1. Grab the latest **`OpenNOW-PS4-vXX.XX.pkg`** from the
   [releases page](https://github.com/iHaiDeeZ/OpenNOW-PS4/releases/latest) and install it with
   GoldHEN's **Package Installer**.
2. Start **OpenNOW**. Press **Cross** to sign in: it shows a code and a QR code. Open NVIDIA's link on
   your phone or PC, enter the code and log in there. The PS4 never sees your password.
3. Pick a game in **Library** or **Store**, press **Cross**, choose a stream profile and press **Cross**
   again to play.

> **Tip:** for 1080p60, set **Settings → Streaming → Decoding** to **Software**: on a launch PS4 it keeps
> up at full speed. **Hardware** uses less of the CPU and is smooth at 720p60; at 1080p60 the PS4's
> decoder can fall behind and stutter.

**Updating OpenNOW:** install the newer package on top of the old one. Your login and settings live in
`/data/opennow/` and survive updates. **Settings → About** shows which version you're on.

## Controls

### In the menus

| Press | To |
|---|---|
| D-pad | Move around |
| L1 / R1 | Switch tabs (Library, Recent, Store, Settings) |
| Cross | Open a game / play / confirm |
| Circle | Go back (on the main tabs: close OpenNOW) |
| Triangle | Search the store |
| Square | Reload the page |
| Up / Down on a game | Choose the stream profile |
| Left / Right on a game | Switch between the game's stores |

### In the search

| Press | To |
|---|---|
| D-pad, Cross | Type with the on-screen keyboard |
| Square / Triangle | Delete a letter / clear the field |
| R1 | Type with the PS4's keyboard |
| OPTIONS | Search |
| Circle | Close the search |

### While playing

Everything goes to the game, except:

| Press | To |
|---|---|
| OPTIONS + touchpad click | End the session (also from the queue and error screens) |
| Your end-session shortcut | End the session (default **L1 + L2 + L3 + R1 + R2 + R3**, set in **Settings → Input & controllers**) |
| OPTIONS + Triangle | Open or close the on-screen keyboard |
| OPTIONS + R3 | Mouse mode on or off |
| OPTIONS + Square | Send the game's Back button |

**On-screen keyboard:** D-pad and **Cross** type, **Square** deletes, **Triangle** types a space, **L1**
is Shift, **R1** opens the PS4's keyboard, **Circle** closes it.

**Mouse mode:** the right stick moves the pointer, **R2** and **L2** are the left and right buttons, the
D-pad scrolls, **Square** changes the pointer speed and **Triangle** opens the keyboard.

Consoles set to confirm with **Circle** swap Cross and Circle in the menus.

## Settings at a glance

| Section | What's there |
|---|---|
| Streaming | Resolution, frame rate, bitrate, decoding (Hardware / Software), codec, presets |
| Display & audio | **Draw the screen with the GPU** (on by default; applies at the next start), video output, last session's audio |
| Input & controllers | Stick deadzones, vibration, game settings persistence, end-session shortcut |
| Network | Your GeForce NOW region and the connection check |
| Storage | Cover art cache, **Performance log**, **Video statistics** |
| Account | Your NVIDIA account and sign-out |
| About | Version, credits and licences |

## Your files

Everything the app creates sits in **`/data/opennow/`**:

- `account.bin`: your saved NVIDIA login (sign out to delete it)
- `settings.bin`, `recent.bin`, `end-shortcut.bin`: your settings, recent games and shortcut
- `session.bin`: the running cloud session, to resume it after a restart
- `artwork/`: the cover art cache
- `network.log`, `media.log`: connection and streaming logs for bug reports
- `live-video.status`: live video statistics while streaming (**Settings → Storage → Video statistics**)
- `ui-perf.log`: frame times (**Settings → Storage → Performance log**)

## FAQ

**Which settings should I use?**
Start with **720p60** and **Hardware** decoding. For 1080p60, use **Software** decoding. Lower the
bitrate if your connection struggles.

**The picture stutters or freezes for a moment.**
Check the network first: a wired connection helps most. Then lower the bitrate or the resolution. With
**Video statistics** on, `live-video.status` shows whether frames were lost on the way or by the decoder.

**I'm stuck in a queue with adverts.**
That's GeForce NOW's free tier. A paid membership skips it.

**A session is still running after an error.**
Press **OPTIONS + touchpad** on the error screen to end it, or end it from another device.

**Does it work on a PS4 Pro?**
Yes. The Pro runs OpenNOW in its NEO mode (its own CPU clocks): there the CPU draws the screen, and HEVC
is available (experimental). Software decoding at 1080p60 is offered there too, as a test of whether
its faster CPU keeps up. The GPU drawing is tested on the original PS4.

**How do I report a bug?**
[Open an issue](https://github.com/iHaiDeeZ/OpenNOW-PS4/issues). Attach `media.log`, `network.log` and
`live-video.status` from `/data/opennow/`, and mention the version (**Settings → About**), your PS4 model
and firmware, and the stream settings.

## Good to know

- OpenNOW draws a 1920×1080 SDR picture; the PS4 scales it to your TV. No HDR or 4K.
- Audio is stereo.
- Home-screen tiles for single games are a PS5 feature and aren't available on the PS4.
- Turn off **Settings → Display & audio → Draw the screen with the GPU** if the picture looks wrong; the
  CPU then draws it as in earlier versions.

## Building

See **[ps4/README.md](ps4/README.md)**: OpenNOW PS4 builds in WSL with
[ps4-kit](https://github.com/iHaiDeeZ/ps4-kit) (OpenOrbis toolchain, clang 21). The PS5 build and its
documentation are unchanged in `docs/`.

## Thanks

- **[Portablelle](https://github.com/Portablelle)**: created OpenNOW PS5, the app this port is built on
- **[zortos293](https://github.com/zortos293)**: OpenNOW, OpenNOW-Switch and much of OpenNOW PS5
- **[Brozz-bot](https://github.com/Brozz-bot)**: OpenNOW PS5's QWERTY search keyboard
- **[Kief5555](https://github.com/Kief5555)**, **[Jayian1890](https://github.com/Jayian1890)**,
  **[zaloguj12](https://github.com/zaloguj12)** and every [OpenNOW](https://github.com/OpenCloudGaming/OpenNOW)
  contributor, and **[Blade-Punisher](https://github.com/Blade-Punisher)** for
  [OpenNOW-Switch](https://github.com/OpenCloudGaming/OpenNOW-Switch)
- **[Open Cloud Gaming](https://github.com/OpenCloudGaming)**: home of the OpenNOW projects
- **[Mesa](https://mesa3d.org)**: the RADV Vulkan driver that draws every frame
- **[OpenOrbis](https://github.com/OpenOrbis)** and **[GoldHEN](https://github.com/GoldHEN)**: the PS4
  toolchain and homebrew enabler
- **[shadPS4](https://github.com/shadps4-emu/shadPS4)**: the PS4 Videodec2 structure layouts
- **[FFmpeg](https://ffmpeg.org)**, **[libpeer](https://github.com/sepfy/libpeer)**, **Mbed TLS**,
  **libsrtp**, **usrsctp**, **Opus**, **curl** and **cJSON**

Everyone's licences are in **[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)** and `licenses/`.

## License and disclaimer

Released under the **GNU General Public License, version 3 or later**, the same licence as OpenNOW PS5.
See [LICENSE](LICENSE). Third-party components keep their own licences.

This is a fan-made project with no ties to NVIDIA or Sony Interactive Entertainment. NVIDIA and
GeForce NOW are trademarks of NVIDIA Corporation; PlayStation, PS4 and DualShock are trademarks of Sony
Interactive Entertainment. You need your own GeForce NOW membership, and you play games you own on
their stores.
