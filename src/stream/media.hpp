#pragma once
#include "../demo_renderer.hpp"
#include "video_recovery.hpp"
#include "compressed_queue.hpp"
#include "stream_settings.hpp"
#include "audio_receiver.hpp"
#include "audio_output.hpp"
#include "native/hardware_decoder.hpp"
#ifdef OPENNOW_PS4
#include "ps4_video_decoder.hpp"
#include "ps4_gpu_presenter.hpp"
#endif
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <pthread.h>
struct AVCodecContext;struct AVFrame;struct AVPacket;struct SwsContext;
namespace opennow {
class Media {
public:
 bool start(const StreamSettings& = {},unsigned audioChannels=2) noexcept;
 bool configureAudio(const audio::Format&) noexcept;
 unsigned audioCapacity() const noexcept {return audioOutput_.channels();}
 void stop() noexcept;
 void requireKeyframe() noexcept;
 bool video(const std::uint8_t*,std::size_t) noexcept;
 void audio(const std::uint8_t*,std::size_t,std::uint16_t,std::uint8_t,std::uint32_t) noexcept;
 bool draw(ps5::demo::Canvas&,bool redraw=false) noexcept;
#ifdef OPENNOW_PS4
 // The PS4 always presents through the CPU canvas, whatever decodes.
 bool hardwareVideo() const noexcept {return false;}
 bool ps4Hardware() const noexcept {return ps4Hardware_.load();}
 video::Ps4VideoDecoder::Timing ps4Timing() const noexcept {return ps4Decoder_.timing();}
 // HEVC on a PS4 Pro, launch time: can Videodec2 open it at this size? Holds the hwdec.try
 // crash guard around the attempt; false if the last hardware start never came back.
 static bool ps4HevcUsable(const StreamSettings&) noexcept;
 // Pictures decoded but never converted because a newer one arrived first.
 std::atomic_uint convertSkipped{0};
 std::atomic<std::uint64_t> convertUs{0},convertMaxUs{0},presentUs{0},presentMaxUs{0},narrowUs{0};std::atomic_uint conversions{0};
 static constexpr int convertThreads=4;
 // This stream's pictures go to the GPU presenter (ps4_gpu_presenter) instead of CPU conversion.
 bool gpuVideo() const noexcept { return gpuVideo_.load(); }
 // The presenter's counters when this stream started (live-video.status reports this stream's share).
 ps4gpu::Stats gpuBaseline() const noexcept { return gpuBaseline_; }
#else
 bool hardwareVideo() const noexcept {return settings_.hardware();}
#endif
 std::atomic_uint frames{0},dropped{0},videoUnits{0},audioPackets{0},audioErrors{0},audioRecovered{0},audioConcealed{0},audioUnderruns{0},queueDrops{0},corruptFrames{0},recoveryResets{0},idrFrames{0};
 std::atomic_uint presented{0};
 std::atomic_bool actualHdr{false};
 std::atomic_int decodedWidth{0},decodedHeight{0};
 std::atomic_uint videoBytes{0};
 std::atomic_uint audioChannels{0},audioBytes{0},audioSamples{0},audioQueueFrames{0},audioQueuePeak{0},audioDroppedFrames{0},audioOutputErrors{0},audioFecAttempts{0},audioStereoFallbacks{0};
 std::atomic_int decodeError{0};
 std::atomic_uint queueDepth{0},queuePeak{0},decodeCalls{0},gpuCalls{0};
 std::atomic<std::uint64_t> decodeUs{0},decodeMaxUs{0},queueMaxUs{0},gpuUs{0},gpuMaxUs{0};
 video::HardwareDecoder::Timing nativeTiming() const noexcept {
#ifdef OPENNOW_GPU
  return nativeDecoder_.timing();
#else
  return {};
#endif
 }
 ~Media(){stop();}
private:
 void clearNativePending() noexcept;
 void updateAudioStats() noexcept;
 static void* decode(void*);static void* output(void*);
 static constexpr unsigned cap=8*1024*1024;
 video::CompressedQueue compressed_;
 std::uint32_t* pixels_=nullptr;bool fresh_=false;video::Recovery recovery_;
 audio::Receiver audioReceiver_;
 audio::Output audioOutput_;
 pthread_mutex_t lock_=PTHREAD_MUTEX_INITIALIZER;
 pthread_cond_t wake_=PTHREAD_COND_INITIALIZER;
 std::atomic_bool running_{false};void* videoThread_=nullptr;void* audioThread_=nullptr;
 StreamSettings settings_{};
#ifdef OPENNOW_GPU
 video::NativeMode nativeMode_{};video::HardwareDecoder nativeDecoder_;
 video::HardwareDecoder::Picture pendingPicture_{};bool nativePending_=false,nativeInFlight_=false;
#endif
#ifdef OPENNOW_PS4
 video::Ps4VideoDecoder ps4Decoder_;std::atomic_bool ps4Hardware_{false};
 // HEVC keeps the hwdec.try marker until its first picture (or a clean stop): a crash in the
 // first decode is caught too. H.264 holds it around open() only.
 std::atomic_bool hevcMarkHeld_{false};
 void releaseHevcMark() noexcept;
 // Decode thread -> converter thread: one pending picture, newest wins. The decoder
 // keeps every access unit (H.264 references need them); only display can skip.
 struct Pending { int kind=0; video::Ps4VideoDecoder::Picture picture{}; std::uint64_t epoch=0; };   // kind 1 hardware, 2 FFmpeg frame
 static void* convert(void*);
 void handOff(int kind,const video::Ps4VideoDecoder::Picture*,AVFrame*,std::uint64_t epoch) noexcept;
 void dropPending() noexcept;        // convertLock_ held
 void drainConversion() noexcept;    // decode thread, before a decoder reset or close
 pthread_mutex_t convertLock_=PTHREAD_MUTEX_INITIALIZER;pthread_cond_t convertWake_=PTHREAD_COND_INITIALIZER;
 Pending pending_{};AVFrame* pendingFrame_=nullptr;bool converting_=false;void* convertThread_=nullptr;
 // Three RGBA pictures: the one the screen shows, the newest finished one, and the one
 // being written. frameLock_ guards only the two indices, never a copy.
 std::uint32_t* frames_[3]{};int front_=-1,ready_=-1;
 pthread_mutex_t frameLock_=PTHREAD_MUTEX_INITIALIZER;
 // GPU presentation. Videodec2 pictures in the presenter's pool are published by the decode thread
 // as they are; anything else is copied into an upload slot by the converter thread first. The
 // screen thread shows the newest (ready -> shown); newest wins, as above. frameLock_ guards both.
 std::atomic_bool gpuVideo_{false};
 struct GpuPicture { int kind=0; video::Ps4VideoDecoder::Picture hw{}; int upload=-1; ps4gpu::Video video{}; std::uint64_t epoch=0; };
 GpuPicture gpuReady_{},gpuShown_{};
 ps4gpu::Stats gpuBaseline_{};
 void publishGpu(const GpuPicture&) noexcept;
 void releaseGpu(const GpuPicture&) noexcept;
 void uploadGpu(const Pending&,const AVFrame*,SwsContext*& toI420) noexcept;   // converter thread
 bool drawGpu() noexcept;                                                      // screen thread
#endif
 AVCodecContext* codec_=nullptr;SwsContext* scaler_=nullptr;
};
}
