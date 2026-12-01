// SPDX-License-Identifier: GPL-3.0-or-later
// PS4 hardware video decoding through libSceVideodec2, read back by the CPU: H.264 on any
// PS4, HEVC (Main10 SDR, 8- or 10-bit streams) on a PS4 Pro running the app in NEO mode.
// The PS5 backend (native/hardware_decoder) hands its surfaces to the GPU; the PS4 app
// draws with the CPU, so decoded frames live in CPU-cached memory and are converted with
// swscale. All calls belong to the video decode thread.
#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace opennow::video {
class Ps4VideoDecoder {
public:
 enum class Codec { h264, hevc };
 struct Picture {
  const std::uint8_t* luma=nullptr;
  const std::uint8_t* chroma=nullptr;
  unsigned width=0,height=0,pitch=0,slot=0;   // pitch in bytes
  unsigned generation=0;   // reset() and close() end a generation; older pictures need no release
  // 1: 8-bit NV12. 2: 16-bit words, 10-bit samples (HEVC Main10); sampleShift says where
  // the top 8 bits start (2 when the low 10 bits hold the value, 8 when the high ones do).
  unsigned sampleBytes=1,sampleShift=0;
 };
 // blocked: every picture slot is still held (the screen shows one, one waits): nothing was
 // submitted; call again with the same access unit once one is released.
 enum class Result { picture, none, error, blocked };
 Ps4VideoDecoder()=default;
 Ps4VideoDecoder(const Ps4VideoDecoder&)=delete;
 Ps4VideoDecoder& operator=(const Ps4VideoDecoder&)=delete;
 ~Ps4VideoDecoder() { close(); }
 bool open(Codec codec,unsigned width,unsigned height,unsigned fps) noexcept;
 bool open(unsigned width,unsigned height,unsigned fps) noexcept { return open(Codec::h264,width,height,fps); }
 // A picture stays valid until release(); release it before the next decode().
 Result decode(const std::uint8_t* au,std::size_t bytes,std::uint64_t pts,Picture& out) noexcept;
 void release(const Picture&) noexcept;
 bool reset() noexcept;
 void close() noexcept;
 bool active() const noexcept { return decoder_!=nullptr; }
 int error() const noexcept { return error_; }
 Codec codec() const noexcept { return codec_; }
 // The resource type Videodec2 accepted (1, or 0x12384 for the Pro's own path).
 unsigned resource() const noexcept { return resource_; }
 // HEVC needs a PS4 Pro running the app in NEO mode (Videodec2 itself checks for NEO).
 static bool hevcSupported() noexcept;
 // Where the decode thread's time goes (microseconds, sums and maxima).
 // hist: access units whose Decode+Flush took <4, <8, <12, <16, <24 and >=24 ms.
 // depth: the pipeline depth in use; drains: Flush calls that took a pipelined picture out because
 // input paused.
 struct Timing { std::uint64_t pictures=0,copyUs=0,decodeUs=0,decodeMaxUs=0,flushUs=0,flushMaxUs=0,flushCalls=0,linesUs=0,units=0,bytes=0,maxBytes=0,hist[6]{},depth=1,drains=0; };
 Timing timing() const noexcept { return timing_; }
 // GPU presentation (ps4_gpu_presenter): decode into this GPU-visible memory instead of the
 // decoder's own, when the pictures fit. Set before open().
 void usePictureMemory(std::uint8_t* base,std::size_t bytes) noexcept { external_={base,bytes}; }
 bool picturesExternal() const noexcept { return picturesExternal_; }
 // Whether the CPU reads the pictures (each one's stale cache lines are flushed first). Any thread.
 void setCpuReads(bool on) noexcept { cpuReads_.store(on); }
 // Pipelining. At depth 1 each access unit's picture is taken at once (Decode, then Flush);
 // deeper, Videodec2 works on the next unit while the last finishes, and a picture comes out one
 // unit later. setPipelineDepth: for the next open(), 0 = automatic (2 for H.264 above 720p at
 // 50 fps or more, where one 1080p picture at a time took ~18 ms; else 1).
 void setPipelineDepth(unsigned depth) noexcept { wantedDepth_=depth; }
 unsigned depth() const noexcept { return depth_; }
 // Access units whose picture hasn't come out yet; drain() takes the next one out (Flush) when no
 // input follows: picture, none when the decoder holds nothing more, blocked, or error.
 unsigned inFlight() const noexcept { return fifoCount_; }
 Result drain(Picture& out) noexcept;
private:
 struct Memory { void* address=nullptr; std::size_t bytes=0; std::int64_t start=-1; };
 // Slots move free -> decoder/picture on the decode thread; release() may run on the
 // converter thread, so each state is atomic.
 enum class Slot : std::uint8_t { free, decoder, picture };
 static constexpr unsigned slots=6;
 static constexpr std::size_t inputCapacity=4*1024*1024;
 bool allocate(std::size_t bytes,int type,int protection,std::size_t alignment,Memory&) noexcept;
 static void release(Memory&) noexcept;
 void releaseDecoderMemory() noexcept;   // what one CreateDecoder attempt took
 bool fail(int rc) noexcept { error_=rc?rc:-1; return false; }
 std::uint8_t* slotAddress(unsigned slot) const noexcept {
  return static_cast<std::uint8_t*>(pictures_.address)+slot*frameBytes_;
 }
 unsigned sampleLayout(const std::uint8_t* luma,unsigned width,unsigned height,unsigned pitch,unsigned samples,unsigned bytes) noexcept;
 // A valid output's picture checked and handed out (frees the oldest pipelined input).
 struct Output { void* buffer; unsigned width,height,pitch,pitchBytes,frameFormat; };
 Result settle(const Output&,Picture& out) noexcept;
 Result offerSlot(unsigned& offered) noexcept;
 Memory compute_,gpu_,shared_,input_,pictures_;
 void* cpu_=nullptr;
 std::size_t cpuBytes_=0,frameBytes_=0;
 void* queue_=nullptr;
 void* decoder_=nullptr;
 Codec codec_=Codec::h264;
 unsigned resource_=0;
 unsigned visibleHeight_=0;
 unsigned layout_=0;   // HEVC sample layout (sampleLayout), found on the first picture
 int error_=0;
 unsigned notes_=0;
 std::array<std::atomic<Slot>,slots> pool_{};
 Timing timing_{};
 void clearPool() noexcept { for(auto& slot:pool_)slot.store(Slot::free); }
 struct External { std::uint8_t* base=nullptr; std::size_t bytes=0; } external_{};
 bool picturesExternal_=false;
 std::atomic_bool cpuReads_{true};
 std::atomic<unsigned> generation_{0};
 // Pipelined input: depth+1 buffers of inputCapacity (one at depth 1). An access unit's buffer stays
 // in use until a picture comes out for it; pictures leave in decoding order (no B-frames).
 static constexpr unsigned maxInputs=4;
 unsigned depth_=1,wantedDepth_=0;
 std::array<bool,maxInputs> inputUsed_{};
 std::array<unsigned,maxInputs> fifo_{};
 unsigned fifoHead_=0,fifoCount_=0;
 unsigned inputs() const noexcept { return depth_>1?depth_+1:1; }
 void clearInputs() noexcept { inputUsed_={};fifoHead_=fifoCount_=0; }
 void retireOldestInput() noexcept {
  if(!fifoCount_)return;
  inputUsed_[fifo_[fifoHead_]]=false;fifoHead_=(fifoHead_+1)%maxInputs;--fifoCount_;
 }
};
}
