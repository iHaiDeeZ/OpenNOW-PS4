// SPDX-License-Identifier: GPL-3.0-or-later
// PS4 screen drawn by the GPU, through ps4-kit's RADV (Vulkan) and its VideoOut swapchain.
//
// The GPU samples each video picture where it lies (Videodec2's NV12 output, or an FFmpeg picture
// copied into GPU-visible memory as I420), converts YUV to RGB, scales it into the 1920x1080 frame
// and composites the CPU-drawn interface over it. The CPU draws only the interface.
//
// demo_renderer.cpp calls start() before it opens VideoOut. When start() fails (Settings turned it
// off, a PS4 Pro running the app in NEO mode, or any Vulkan error) or a frame later fails, the CPU
// draws the screen as before (the canvas copied into linear VideoOut buffers).
#pragma once
#include <cstddef>
#include <cstdint>

namespace opennow::ps4gpu {
// --- lifetime (main thread) -------------------------------------------------------------------
// Vulkan, the memory pools, the pipelines and the swapchain. False: CPU presentation; status() says why.
bool start() noexcept;
// The GPU draws the screen. Any thread.
bool active() noexcept;
// Waits for the GPU and stops presenting. The memory pools stay valid for the app's lifetime (a
// decoder may still write into them). VideoOut stays open for the CPU path (videoHandle()).
void stop() noexcept;
// The VideoOut handle ps4-kit opened for the swapchain, or -1 when it never did.
int videoHandle() noexcept;
// One line for Settings > Display & audio: what draws the screen in this run, and why.
const char* status() noexcept;

// --- settings, read at start() ----------------------------------------------------------------
// Settings > Display & audio > Draw the screen with the GPU (marker gpu-present.off when off).
bool wanted() noexcept;
void setWanted(bool) noexcept;
// Settings > Storage > Video statistics: live-video.status, GPU frame timings (timestamp queries) and
// the swapchain's step trace. Changes apply at once.
void setStatistics(bool) noexcept;
bool statisticsOn() noexcept;

// --- the interface layer ----------------------------------------------------------------------
constexpr unsigned screenWidth=1920,screenHeight=1080;
// The canvas the CPU draws into: 1920x1080, bytes R,G,B,A, CPU-cached, read by the GPU.
std::uint32_t* canvas() noexcept;
// What the canvas is in the next frame: the whole screen; a layer over the video (premultiplied
// alpha: transparent = 0); or unused (the video alone).
enum class Layer : std::uint8_t { screen, overlay, none };
void setLayer(Layer) noexcept;

// --- video ------------------------------------------------------------------------------------
struct Pool { std::uint8_t* base=nullptr; std::size_t bytes=0; };
// Where Videodec2 writes its pictures (2 MiB aligned).
Pool decoderPool() noexcept;
// Pictures the GPU couldn't read where they were decoded, copied in: uploadSlots of uploadSlotBytes.
constexpr unsigned uploadSlots=3;
constexpr std::size_t uploadSlotBytes=4u<<20;
Pool uploadPool() noexcept;
// Whether a picture's planes lie in GPU-visible memory the presenter can sample.
bool sampleable(const void* plane) noexcept;
struct Video {
 enum class Format : std::uint8_t { none, nv12, i420 } format=Format::none;
 const std::uint8_t* luma=nullptr;
 const std::uint8_t* chroma=nullptr;   // NV12: interleaved CbCr; I420: Cb
 const std::uint8_t* chromaV=nullptr;  // I420: Cr
 unsigned width=0,height=0,lumaPitch=0,chromaPitch=0;
 bool fullRange=false,bt601=false;
};
// Main thread, between acquire() and present(): the picture the next frames show.
void setVideo(const Video&) noexcept;

// --- frames (main thread) ---------------------------------------------------------------------
// The next swapchain image is off screen (waits for a flip). False: the GPU path failed.
bool acquire() noexcept;
// The GPU has finished the last frame: the canvas and the last picture are free to change.
void waitIdle() noexcept;
// Draws the frame and queues its flip behind the GPU work. False: the GPU path failed.
bool present() noexcept;

// --- the system's suspend (closing the app, rest mode) -----------------------------------------
// Once the app has put work on the GPU (Videodec2 decodes with GPU compute; this presenter draws),
// the system suspends it only at its next sceGnmSubmitDone. Without one the suspend times out and
// the app ends as a crash (0xa0d0c00a CPU_FAULT_SUBMITDONE_TIMEOUT_IN_SUSPEND_ASYNC). ps4-kit's RADV
// calls it after its flips; both screen loops call submitDone() after each flip and while they wait.
// gnmDriver(): libSceGnmDriver (its NEO build on a Pro in NEO mode), loaded once: the module handle or
// the load error. From then on submitDone() calls its sceGnmSubmitDone, at most every 4 ms. Any thread.
int gnmDriver() noexcept;
void submitDone() noexcept;

// --- statistics (live-video.status) -----------------------------------------------------------
struct Stats {
 std::uint64_t frames=0,cpuUs=0,cpuMaxUs=0;        // present(): recording + submit + present, on the CPU
 std::uint64_t gpuFrames=0,gpuUs=0,gpuMaxUs=0;     // the frame's commands on the GPU (timestamps)
 std::uint64_t videoFrames=0;                       // frames that drew a picture
};
Stats stats() noexcept;
// The maxima start again (Media::start: each stream's own; the sums are taken as differences).
void resetMaxima() noexcept;
}
