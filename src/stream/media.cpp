// SPDX-License-Identifier: GPL-3.0-or-later
#include "media.hpp"
#include "AudioRtpUtils.hpp"
#include "native/gpu_presenter.hpp"
#include "native/hevc_headers.hpp"
#include "video_geometry.hpp"
#include "../app_storage.h"
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <cstdarg>
#include <ctime>
#include <algorithm>
#include <cerrno>
#ifdef OPENNOW_PS4
#include <emmintrin.h>
#endif
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/log.h>
#include <libswscale/swscale.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
// FFmpeg 7.0 FFCodec starts with its public AVCodec, pinned by PacBrew.
extern const AVCodec ff_h264_decoder;
int scePthreadCreate(void**,const void*,void*(*)(void*),void*,const char*);
int scePthreadJoin(void*,void**);
void* scePthreadSelf();
int scePthreadSetprio(void*,int);
int scePthreadGetprio(void*,int*);
int sceKernelUsleep(unsigned);
unsigned long long sceKernelGetProcessTime();
}
extern "C" void opennow_media_note(const char*);
extern "C" void opennow_hevc_sps_note(const std::uint8_t*,std::size_t);
namespace opennow {
namespace {
void decoderLog(void*,int level,const char* format,va_list args){
 if(level>AV_LOG_ERROR)return;
 char line[384];std::vsnprintf(line,sizeof(line),format,args);opennow_media_note(line);
}
}

void Media::updateAudioStats() noexcept {
 const auto stats=audioReceiver_.stats();
 audioPackets=stats.packets;audioErrors=stats.errors;audioRecovered=stats.recovered;audioConcealed=stats.concealed;
 audioFecAttempts=stats.fecAttempts;audioChannels=stats.channels;audioBytes=stats.bytes;audioSamples=stats.samples;
 audioQueueFrames=stats.queueFrames;audioQueuePeak=stats.queuePeak;audioDroppedFrames=stats.droppedFrames;audioUnderruns=stats.underruns;audioStereoFallbacks=stats.stereoFallbacks;
}
bool Media::configureAudio(const audio::Format& format) noexcept {
 if(!running_||!audioReceiver_.configure(format))return false;
 updateAudioStats();
 char note[192];std::snprintf(note,sizeof(note),"AUDIO negotiated=%uch output=%uch streams=%u coupled=%u PT=%d RED=%d ceiling=%u",
     format.channels,audioOutput_.channels(),format.streams,format.coupled,format.payload,format.redPayload,format.bitrate());opennow_media_note(note);
 return true;
}
bool Media::start(const StreamSettings& settings,unsigned requestedAudioChannels) noexcept {
 if(validateSettings(settings)!=SettingsError::none){stop();return false;}
 stop();if(audioOutput_.active())return false;
 if((requestedAudioChannels!=2&&requestedAudioChannels!=6&&requestedAudioChannels!=8)||audio::requestedChannels(settings.audio_mode,requestedAudioChannels)!=requestedAudioChannels)return false;
 settings_=settings;presented=0;actualHdr=false;frames=0;dropped=0;videoUnits=0;audioPackets=0;audioErrors=0;audioRecovered=0;audioConcealed=0;audioUnderruns=0;decodeError=0;fresh_=false;recovery_.reset();queueDrops=0;corruptFrames=0;recoveryResets=0;idrFrames=0;decodedWidth=0;decodedHeight=0;videoBytes=0;
#ifdef OPENNOW_PS4
 // "Hardware" on the PS4 is the Videodec2 decoder feeding the CPU canvas: H.264 on any PS4,
 // with FFmpeg kept ready as its fallback, or HEVC on a Pro, which has none (the kit's FFmpeg
 // decodes H.264 only). An HEVC stream keeps its mode, so codec() still says HEVC.
 const bool wantHardware=settings_.hardware();
 const bool hevc=settings_.codec()==VideoCodec::hevc;
 if(settings_.mode==VideoMode::h264Hardware)settings_.mode=VideoMode::h264Software;
 const bool ffmpeg=!hevc;
#else
 const bool ffmpeg=!settings_.hardware();
#endif
 audioChannels=0;audioBytes=0;audioSamples=0;audioQueueFrames=0;audioQueuePeak=0;audioDroppedFrames=0;audioOutputErrors=0;audioFecAttempts=0;audioStereoFallbacks=0;
 queueDepth=0;queuePeak=0;decodeCalls=0;gpuCalls=0;decodeUs=0;decodeMaxUs=0;queueMaxUs=0;gpuUs=0;gpuMaxUs=0;
 if(!ffmpeg){
#ifdef OPENNOW_GPU
  if(!gpu::available())return false;
  const auto allocation=gpu::allocationFor(settings_);
  const auto output=video::nativeMode(settings_);
  if(!allocation||!output)return false;nativeMode_=*allocation;
  if(!nativeDecoder_.open(nativeMode_)||!nativeDecoder_.expectOutput(*output)){decodeError=nativeDecoder_.error();nativeDecoder_.close();return false;}
 #elif !defined(OPENNOW_PS4)
  return false;
 #endif
 } else {
 av_log_set_callback(decoderLog);
#ifdef OPENNOW_PS4
 // The ps4-kit sysroot's FFmpeg 7.1, looked up the usual way (its decoder list is the H.264 build's).
 const AVCodec* decoder=avcodec_find_decoder(AV_CODEC_ID_H264);
 if(!decoder)return false;
#else
 auto* decoder=&ff_h264_decoder;
 if(LIBAVCODEC_VERSION_INT!=AV_VERSION_INT(61,3,100)||decoder->id!=AV_CODEC_ID_H264)return false;
#endif
 codec_=avcodec_alloc_context3(decoder);if(!codec_)return false;
#ifdef OPENNOW_PS4
 // The calling (network) thread runs above the default priority; FFmpeg's frame threads
 // inherit it, so open the decoder at 700 and keep busy decode threads below it.
 int callerPriority=700;const bool havePriority=scePthreadGetprio(scePthreadSelf(),&callerPriority)==0;
 if(havePriority)scePthreadSetprio(scePthreadSelf(),700);
#endif
#ifdef OPENNOW_PS4
 // GFN sends one slice per frame: slice threading decodes on a single Jaguar core.
 // Frame threading spreads frames over cores (LOW_DELAY would turn it off) at the
 // cost of (threads-1) frames of latency. More than 1080p30-sized work (1080p60, offered
 // while the GPU converts and draws, so the converter's cores are free, or on a Pro in NEO
 // mode, whose cores are a third faster) gets a fifth.
 const bool heavy=static_cast<long long>(settings_.width)*settings_.height*settings_.fps>1920LL*1080*30;
 codec_->thread_count=heavy?5:4;codec_->thread_type=FF_THREAD_FRAME|FF_THREAD_SLICE;codec_->flags2|=AV_CODEC_FLAG2_FAST;
 {char note[120];std::snprintf(note,sizeof(note),"VIDEO software decoder: %d frame threads for %dx%d at %d FPS",codec_->thread_count,settings_.width,settings_.height,settings_.fps);opennow_media_note(note);}
#else
 codec_->thread_count=3;codec_->thread_type=FF_THREAD_SLICE;codec_->flags|=AV_CODEC_FLAG_LOW_DELAY;
#endif
#ifdef OPENNOW_PS4
 const int opened=avcodec_open2(codec_,decoder,nullptr);
 if(havePriority)scePthreadSetprio(scePthreadSelf(),callerPriority);
 if(opened<0){stop();return false;}
#else
 if(avcodec_open2(codec_,decoder,nullptr)<0){stop();return false;}
#endif
 }
#ifdef OPENNOW_PS4
 // The GPU presenter draws this stream when it runs: pictures go to it as YUV, no RGBA is made.
 gpuVideo_=ps4gpu::active();gpuBaseline_=ps4gpu::stats();ps4gpu::resetMaxima();
 pthread_mutex_lock(&frameLock_);gpuReady_=gpuShown_=GpuPicture{};pthread_mutex_unlock(&frameLock_);
 bool framesReady=true;
 // Allocated once and kept: the screen thread copies a picture without holding a lock, so
 // a stream ending mid-copy must never free it.
 if(!gpuVideo_.load())for(auto*& buffer:frames_){if(!buffer)buffer=static_cast<std::uint32_t*>(std::aligned_alloc(64,1920*1080*4));framesReady=framesReady&&buffer;}
 pendingFrame_=av_frame_alloc();framesReady=framesReady&&pendingFrame_;
 pthread_mutex_lock(&frameLock_);front_=ready_=-1;pthread_mutex_unlock(&frameLock_);
 pending_={};converting_=false;convertSkipped=0;convertUs=0;convertMaxUs=0;presentUs=0;presentMaxUs=0;narrowUs=0;conversions=0;
#else
 if(!settings_.hardware())pixels_=static_cast<std::uint32_t*>(std::calloc(1920*1080,4));
#endif
#ifdef OPENNOW_PS4
 ps4Hardware_=false;
 // Crash guard: the marker stays only if a hardware start never came back.
 const char* hardwareMark=opennow_storage_file("hwdec.try");
 bool previousCrash=false;
 if(FILE* f=std::fopen(hardwareMark,"rb")){std::fclose(f);previousCrash=true;std::remove(hardwareMark);}
 if(wantHardware&&previousCrash) {
  if(hevc){opennow_media_note("HWDEC skipped: the last hardware start did not finish, and HEVC has no software decoder (try again next stream)");stop();return false;}
  opennow_media_note("HWDEC skipped: the last hardware start did not finish; software decoding (try again next stream)");
 }
 if(wantHardware&&!previousCrash) {
  if(FILE* f=std::fopen(hardwareMark,"wb"))std::fclose(f);
  // GPU presentation: Videodec2 writes its pictures straight into the presenter's pool. HEVC's
  // 10-bit pictures aren't NV12: the converter narrows them for the GPU, so it reads them.
  const auto pool=gpuVideo_.load()?ps4gpu::decoderPool():ps4gpu::Pool{};
  ps4Decoder_.usePictureMemory(pool.base,pool.bytes);
  ps4Decoder_.setCpuReads(!gpuVideo_.load()||hevc);
  const bool opened=ps4Decoder_.open(hevc?video::Ps4VideoDecoder::Codec::hevc:video::Ps4VideoDecoder::Codec::h264,
   static_cast<unsigned>(settings_.width),static_cast<unsigned>(settings_.height),static_cast<unsigned>(settings_.fps));
  // Pictures outside the pool are copied for the GPU by the converter, which reads them.
  if(opened&&gpuVideo_.load()&&!ps4Decoder_.picturesExternal())ps4Decoder_.setCpuReads(true);
  // HEVC keeps the marker until its first picture: Media::decode or stop() drops it.
  if(opened&&hevc)hevcMarkHeld_=true;else std::remove(hardwareMark);
  char note[120];
  if(hevc)std::snprintf(note,sizeof(note),"HWDEC HEVC %s (error %x, resource %x)",opened?"ready":"unavailable; no software HEVC",ps4Decoder_.error(),ps4Decoder_.resource());
  else std::snprintf(note,sizeof(note),"HWDEC %s (error %x); %s decoding",opened?"ready":"unavailable",ps4Decoder_.error(),opened?"hardware":"software");
  opennow_media_note(note);
  ps4Hardware_=opened;
  if(hevc&&!opened){decodeError=ps4Decoder_.error();stop();return false;}
 }
#endif
#ifdef OPENNOW_PS4
 // 16 access units (~270 ms at 60 fps): a decode spike or a network burst costs some lag
 // instead of an overflow, which drops to the next keyframe (a freeze, then a jump).
 const bool queueReady=compressed_.open(16,cap,AV_INPUT_BUFFER_PADDING_SIZE);
#else
 const bool queueReady=compressed_.open(settings_.hardware()?8:2,cap,AV_INPUT_BUFFER_PADDING_SIZE);
#endif
 #ifdef OPENNOW_PS4
 if(!framesReady||!queueReady){stop();return false;}
 #else
 if((!settings_.hardware()&&!pixels_)||!queueReady){stop();return false;}
 #endif
 if(!audioOutput_.open(requestedAudioChannels)||!audioReceiver_.open(audioOutput_.channels())){stop();return false;}
 running_=true;
 if(scePthreadCreate(&videoThread_,nullptr,decode,this,"opennow-video")||scePthreadCreate(&audioThread_,nullptr,output,this,"opennow-audio")){stop();return false;}
 #ifdef OPENNOW_PS4
 if(scePthreadCreate(&convertThread_,nullptr,convert,this,"opennow-convert")){stop();return false;}
 #endif
 return true;
}
void Media::stop() noexcept {
 running_=false;pthread_cond_broadcast(&wake_);
 #ifdef OPENNOW_PS4
 pthread_mutex_lock(&convertLock_);pthread_cond_broadcast(&convertWake_);pthread_mutex_unlock(&convertLock_);
 #endif
 if(videoThread_){scePthreadJoin(videoThread_,nullptr);videoThread_=nullptr;}
 if(audioThread_){scePthreadJoin(audioThread_,nullptr);audioThread_=nullptr;}
 #ifdef OPENNOW_PS4
 if(convertThread_){scePthreadJoin(convertThread_,nullptr);convertThread_=nullptr;}
 pthread_mutex_lock(&convertLock_);dropPending();converting_=false;pthread_mutex_unlock(&convertLock_);
 av_frame_free(&pendingFrame_);
 #endif
 if(!audioOutput_.close())++audioOutputErrors;
 audioReceiver_.close();
 #ifdef OPENNOW_GPU
 pthread_mutex_lock(&lock_);clearNativePending();while(nativeInFlight_)pthread_cond_wait(&wake_,&lock_);pthread_mutex_unlock(&lock_);
 nativeDecoder_.close();
 #endif
 #ifdef OPENNOW_PS4
 ps4Decoder_.close();ps4Hardware_=false;
 // (closing ended the decoder's pictures; upload slots are free once neither ready nor shown)
 pthread_mutex_lock(&frameLock_);gpuReady_=gpuShown_=GpuPicture{};pthread_mutex_unlock(&frameLock_);
 releaseHevcMark();   // a clean stop: whatever the first HEVC decode did, it came back
 #endif
 avcodec_free_context(&codec_);if(scaler_){sws_freeContext(scaler_);scaler_=nullptr;}
 compressed_.close();
 pthread_mutex_lock(&lock_);std::free(pixels_);pixels_=nullptr;fresh_=false;pthread_mutex_unlock(&lock_);
 #ifdef OPENNOW_PS4
 pthread_mutex_lock(&frameLock_);front_=ready_=-1;pthread_mutex_unlock(&frameLock_);
 #endif
}
void Media::clearNativePending() noexcept {
 #ifdef OPENNOW_GPU
 if(nativePending_){nativeDecoder_.release(pendingPicture_);nativePending_=false;}
 #endif
}
void Media::requireKeyframe() noexcept {
 pthread_mutex_lock(&lock_);recovery_.invalidate();compressed_.clear();queueDepth=0;fresh_=false;clearNativePending();
 ++recoveryResets;pthread_mutex_unlock(&lock_);
}
bool Media::video(const std::uint8_t* data,std::size_t size) noexcept {
 videoBytes+=static_cast<unsigned>(size);
 const auto units=++videoUnits;
 if(units<=3){char note[256];unsigned mask=0;
  for(std::size_t i=0;data&&i+4<size;++i)if(data[i]==0&&data[i+1]==0){if(data[i+2]==1)mask|=1u<<(data[i+3]&31);else if(data[i+2]==0&&data[i+3]==1)mask|=1u<<(data[i+4]&31);}
  std::snprintf(note,sizeof(note),"VIDEO codec=%s unit=%u bytes=%zu nalTypesMask=%u",settings_.codec()==VideoCodec::hevc?"HEVC":"H264",units,size,mask);opennow_media_note(note);
 }
 if(!running_||!data||!size||size>cap)return false;
 const bool keyframe=video::Recovery::hasIdr(data,size,settings_.codec()==VideoCodec::hevc);
 pthread_mutex_lock(&lock_);
 if(compressed_.full()){
  const auto discarded=compressed_.discardBeforeKeyframe(keyframe);
  if(discarded){queueDrops+=discarded;dropped+=discarded;}
  else{
   recovery_.invalidate();compressed_.clear();queueDepth=0;fresh_=false;clearNativePending();++queueDrops;++recoveryResets;++dropped;
  }
  // A retained or incoming keyframe restores references without a decoder
  // reset or another network IDR request. With no safe prefix, fail closed.
 }
 if(!recovery_.accept(data,size,settings_.codec()==VideoCodec::hevc)){pthread_mutex_unlock(&lock_);return false;}
 const bool queued=compressed_.push(data,size,sceKernelGetProcessTime(),keyframe);queueDepth=compressed_.size();if(queueDepth.load()>queuePeak.load())queuePeak=queueDepth.load();
 if(queued)pthread_cond_signal(&wake_);pthread_mutex_unlock(&lock_);return queued;
}
#ifdef OPENNOW_PS4
namespace {
void keepBuffer(void*,std::uint8_t*) {}
void raisePriority(int priority) noexcept {scePthreadSetprio(scePthreadSelf(),priority);}
// 10-bit samples in 16-bit words -> 8 bits, rounded: `shift` 2 for values in the low bits,
// 8 for P010. `count` samples a row (the width for luma, also for interleaved chroma).
void narrowPlane(const std::uint8_t* from,unsigned fromPitch,std::uint8_t* to,unsigned toPitch,unsigned count,unsigned rows,unsigned shift) noexcept {
 const __m128i bits=_mm_cvtsi32_si128(static_cast<int>(shift)),half=_mm_set1_epi16(static_cast<short>(1u<<(shift-1)));
 for(unsigned y=0;y<rows;++y) {
  const auto* source=reinterpret_cast<const std::uint16_t*>(from+std::size_t(y)*fromPitch);
  auto* target=to+std::size_t(y)*toPitch;
  unsigned x=0;
  for(;x+16<=count;x+=16) {
   const __m128i a=_mm_srl_epi16(_mm_adds_epu16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(source+x)),half),bits);
   const __m128i b=_mm_srl_epi16(_mm_adds_epu16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(source+x+8)),half),bits);
   _mm_storeu_si128(reinterpret_cast<__m128i*>(target+x),_mm_packus_epi16(a,b));
  }
  for(;x<count;++x){const unsigned v=(source[x]+(1u<<(shift-1)))>>shift;target[x]=static_cast<std::uint8_t>(v>255?255:v);}
 }
}
}
void Media::releaseHevcMark() noexcept {
 if(hevcMarkHeld_.exchange(false))std::remove(opennow_storage_file("hwdec.try"));
}
bool Media::ps4HevcUsable(const StreamSettings& settings) noexcept {
 if(settings.codec()!=VideoCodec::hevc||!video::Ps4VideoDecoder::hevcSupported())return false;
 const char* mark=opennow_storage_file("hwdec.try");
 if(FILE* f=std::fopen(mark,"rb")) {
  std::fclose(f);std::remove(mark);
  opennow_media_note("HWDEC HEVC skipped at launch: the last hardware start did not finish (H.264 this time, HEVC again next launch)");
  return false;
 }
 if(FILE* f=std::fopen(mark,"wb"))std::fclose(f);
 bool opened;
 {
  video::Ps4VideoDecoder probe;
  opened=probe.open(video::Ps4VideoDecoder::Codec::hevc,static_cast<unsigned>(settings.width),static_cast<unsigned>(settings.height),static_cast<unsigned>(settings.fps));
  char note[120];std::snprintf(note,sizeof(note),"HWDEC HEVC launch check %dx%d@%d: %s (error %x, resource %x)",settings.width,settings.height,settings.fps,
   opened?"opens":"refused",probe.error(),probe.resource());opennow_media_note(note);
 }
 std::remove(mark);
 return opened;
}
void Media::dropPending() noexcept {
 if(pending_.kind==1)ps4Decoder_.release(pending_.picture);
 else if(pending_.kind==2&&pendingFrame_)av_frame_unref(pendingFrame_);
 pending_={};
}
void Media::drainConversion() noexcept {
 pthread_mutex_lock(&convertLock_);
 dropPending();
 while(converting_)pthread_cond_wait(&convertWake_,&convertLock_);
 pthread_mutex_unlock(&convertLock_);
}
void Media::handOff(int kind,const video::Ps4VideoDecoder::Picture* picture,AVFrame* frame,std::uint64_t epoch) noexcept {
 // GPU presentation: a Videodec2 picture in the presenter's pool is shown where it lies, if it is
 // NV12 (HEVC's 16-bit samples are narrowed by the converter's upload first).
 if(kind==1&&gpuVideo_.load()&&picture->sampleBytes==1&&ps4gpu::sampleable(picture->luma)) {
  GpuPicture shown;shown.kind=1;shown.hw=*picture;shown.epoch=epoch;
  shown.video={ps4gpu::Video::Format::nv12,picture->luma,picture->chroma,nullptr,picture->width,picture->height,picture->pitch,picture->pitch,false,false};
  publishGpu(shown);
  return;
 }
 pthread_mutex_lock(&convertLock_);
 if(pending_.kind)++convertSkipped;
 dropPending();
 pending_.kind=kind;pending_.epoch=epoch;
 if(kind==1)pending_.picture=*picture;else av_frame_move_ref(pendingFrame_,frame);
 pthread_cond_broadcast(&convertWake_);
 pthread_mutex_unlock(&convertLock_);
}
// YUV -> RGBA for the screen, on its own thread and on convertThreads cores (swscale's
// slice threads), into the buffer neither shown nor waiting; never under lock_.
void* Media::convert(void* context) {
 auto& self=*static_cast<Media*>(context);
 raisePriority(600);
 AVFrame* working=av_frame_alloc();AVFrame* source=av_frame_alloc();AVFrame* target=av_frame_alloc();
 SwsContext* scaler=nullptr;int key[7]{};bool threadedFailed=false;
 SwsContext* toI420=nullptr;   // GPU presentation: software pictures in a format other than 4:2:0
 // HEVC Main10 pictures come as 16-bit words: narrowed here to 8-bit NV12 (the screen is 8-bit
 // SDR) so they take the same swscale path as H.264. Allocated on the first one.
 constexpr unsigned narrowPitch=1920;constexpr std::size_t narrowBytes=std::size_t(narrowPitch)*1088*3/2;
 std::uint8_t* narrow=nullptr;
 while(working&&source&&target) {
  pthread_mutex_lock(&self.convertLock_);
  while(self.running_&&!self.pending_.kind)pthread_cond_wait(&self.convertWake_,&self.convertLock_);
  if(!self.running_){pthread_mutex_unlock(&self.convertLock_);break;}
  const Pending job=self.pending_;self.pending_={};
  if(job.kind==2)av_frame_move_ref(working,self.pendingFrame_);
  self.converting_=true;
  pthread_mutex_unlock(&self.convertLock_);
  int width=0,height=0,matrix=SWS_CS_ITU709;bool full=false;AVPixelFormat format=AV_PIX_FMT_NONE;
  if(job.kind==1){width=static_cast<int>(job.picture.width);height=static_cast<int>(job.picture.height);format=AV_PIX_FMT_NV12;}
  else{
   width=working->width;height=working->height;format=static_cast<AVPixelFormat>(working->format);full=working->color_range==AVCOL_RANGE_JPEG;
   if(working->colorspace==AVCOL_SPC_BT470BG||working->colorspace==AVCOL_SPC_SMPTE170M)matrix=SWS_CS_ITU601;
  }
  pthread_mutex_lock(&self.lock_);const bool current=self.recovery_.current(job.epoch);pthread_mutex_unlock(&self.lock_);
  if(current&&width>0&&width<=1920&&height>0&&height<=1080&&self.gpuVideo_.load()) {
   // The GPU converts and scales: only copy the picture where it can read it.
   self.uploadGpu(job,working,toI420);
  } else if(current&&width>0&&width<=1920&&height>0&&height<=1080) {
   const auto viewport=video::fitVideoRect(width,height,1920,1080);
   const int wanted[7]={width,height,static_cast<int>(format),static_cast<int>(viewport.width),static_cast<int>(viewport.height),matrix,full?1:0};
   if(!scaler||std::memcmp(key,wanted,sizeof(key))) {
    sws_freeContext(scaler);scaler=sws_alloc_context();
    const int threads=threadedFailed?1:convertThreads;
    if(scaler) {
     av_opt_set_int(scaler,"srcw",width,0);av_opt_set_int(scaler,"srch",height,0);av_opt_set_int(scaler,"src_format",format,0);
     av_opt_set_int(scaler,"dstw",viewport.width,0);av_opt_set_int(scaler,"dsth",viewport.height,0);av_opt_set_int(scaler,"dst_format",AV_PIX_FMT_RGBA,0);
     av_opt_set_int(scaler,"sws_flags",SWS_FAST_BILINEAR,0);av_opt_set_int(scaler,"threads",threads,0);
     if(sws_init_context(scaler,nullptr,nullptr)<0){sws_freeContext(scaler);scaler=nullptr;}
    }
    if(scaler){const auto* coefficients=sws_getCoefficients(matrix);sws_setColorspaceDetails(scaler,coefficients,full?1:0,coefficients,1,0,1<<16,1<<16);}
    std::memcpy(key,wanted,sizeof(key));
    const char* name=av_get_pix_fmt_name(format);
    char note[160];std::snprintf(note,sizeof(note),"VIDEO converter %dx%d %s -> %dx%d threads=%d %s",width,height,name?name:"?",viewport.width,viewport.height,threads,scaler?"ready":"failed");opennow_media_note(note);
   }
   if(scaler) {
    pthread_mutex_lock(&self.frameLock_);int index=0;while(index==self.front_||index==self.ready_)++index;pthread_mutex_unlock(&self.frameLock_);
    // start() makes these for CPU presentation; after the GPU presenter stopped mid-stream, here.
    if(!self.frames_[index])self.frames_[index]=static_cast<std::uint32_t*>(std::aligned_alloc(64,1920*1080*4));
    auto* pixels=self.frames_[index];
    if(pixels) {
    const auto convertStart=sceKernelGetProcessTime();
    if(viewport.width!=1920||viewport.height!=1080)std::fill_n(pixels,1920*1080,video::packedVideoBlack(false));
    const AVFrame* input=working;
    bool usable=true;
    if(job.kind==1) {
     const std::uint8_t* luma=job.picture.luma;const std::uint8_t* chroma=job.picture.chroma;unsigned pitch=job.picture.pitch;
     if(job.picture.sampleBytes==2) {
      if(!narrow)narrow=static_cast<std::uint8_t*>(std::aligned_alloc(64,narrowBytes));
      usable=narrow&&static_cast<unsigned>(width)<=narrowPitch&&std::size_t(narrowPitch)*height*3/2<=narrowBytes;
      if(usable) {
       const auto narrowStart=sceKernelGetProcessTime();
       std::uint8_t* narrowChroma=narrow+std::size_t(narrowPitch)*height;
       narrowPlane(luma,pitch,narrow,narrowPitch,static_cast<unsigned>(width),static_cast<unsigned>(height),job.picture.sampleShift);
       narrowPlane(chroma,pitch,narrowChroma,narrowPitch,(static_cast<unsigned>(width)+1)&~1u,(static_cast<unsigned>(height)+1)/2,job.picture.sampleShift);
       self.narrowUs+=sceKernelGetProcessTime()-narrowStart;
       luma=narrow;chroma=narrowChroma;pitch=narrowPitch;
      }
     }
     source->format=AV_PIX_FMT_NV12;source->width=width;source->height=height;
     source->data[0]=const_cast<std::uint8_t*>(luma);source->data[1]=const_cast<std::uint8_t*>(chroma);
     source->linesize[0]=source->linesize[1]=static_cast<int>(pitch);
     source->buf[0]=av_buffer_create(source->data[0],static_cast<std::size_t>(chroma-luma)+std::size_t(pitch)*height/2,keepBuffer,nullptr,AV_BUFFER_FLAG_READONLY);
     input=source;
    }
    target->format=AV_PIX_FMT_RGBA;target->width=viewport.width;target->height=viewport.height;
    target->data[0]=reinterpret_cast<std::uint8_t*>(pixels+viewport.y*1920+viewport.x);target->linesize[0]=1920*4;
    target->buf[0]=av_buffer_create(reinterpret_cast<std::uint8_t*>(pixels),std::size_t(1920)*1080*4,keepBuffer,nullptr,0);
    int rc=-1;
    if(!usable){}
    else if(!threadedFailed&&input->buf[0]&&target->buf[0]) {
     rc=sws_scale_frame(scaler,target,input);
     if(rc<0){threadedFailed=true;char note[120];std::snprintf(note,sizeof(note),"VIDEO threaded conversion failed (%d); single-threaded from now on",rc);opennow_media_note(note);}
    }
    if(rc<0&&usable)rc=sws_scale(scaler,input->data,input->linesize,0,height,target->data,target->linesize);
    av_frame_unref(target);if(job.kind==1)av_frame_unref(source);
    const auto spent=sceKernelGetProcessTime()-convertStart;self.convertUs+=spent;if(spent>self.convertMaxUs.load())self.convertMaxUs=spent;++self.conversions;
    if(rc>=0){pthread_mutex_lock(&self.frameLock_);self.ready_=index;pthread_mutex_unlock(&self.frameLock_);}
    }
   }
  }
  if(job.kind==1)self.ps4Decoder_.release(job.picture);else av_frame_unref(working);
  pthread_mutex_lock(&self.convertLock_);self.converting_=false;pthread_cond_broadcast(&self.convertWake_);pthread_mutex_unlock(&self.convertLock_);
 }
 sws_freeContext(scaler);sws_freeContext(toI420);av_frame_free(&working);av_frame_free(&source);av_frame_free(&target);std::free(narrow);
 return nullptr;
}
// GPU presentation. The newest picture waits in gpuReady_; one it replaces was never shown.
void Media::publishGpu(const GpuPicture& picture) noexcept {
 pthread_mutex_lock(&frameLock_);
 const bool keep=gpuVideo_.load();   // (the GPU stopped mid-stream: Media::draw converts on the CPU now)
 const GpuPicture replaced=keep?gpuReady_:picture;
 if(keep)gpuReady_=picture;
 pthread_mutex_unlock(&frameLock_);
 if(replaced.kind){if(keep)++convertSkipped;releaseGpu(replaced);}
}
void Media::releaseGpu(const GpuPicture& picture) noexcept {
 // An upload slot is free once it is neither ready nor shown; a decoder picture goes back.
 if(picture.kind==1&&picture.upload<0)ps4Decoder_.release(picture.hw);
}
// Converter thread: a picture the GPU can't read where it is (an FFmpeg frame, or a Videodec2
// picture outside the presenter's pool) copied into a free upload slot as NV12 or I420.
void Media::uploadGpu(const Pending& job,const AVFrame* frame,SwsContext*& toI420) noexcept {
 const auto pool=ps4gpu::uploadPool();
 if(!pool.base)return;
 // Three slots: at most one is ready and one shown.
 pthread_mutex_lock(&frameLock_);int slot=0;while(slot==gpuReady_.upload||slot==gpuShown_.upload)++slot;pthread_mutex_unlock(&frameLock_);
 std::uint8_t* at=pool.base+std::size_t(slot)*ps4gpu::uploadSlotBytes;
 const auto start=sceKernelGetProcessTime();
 const auto copyPlane=[](std::uint8_t* to,unsigned toPitch,const std::uint8_t* from,int fromPitch,unsigned bytes,unsigned rows){
  for(unsigned row=0;row<rows;++row)std::memcpy(to+std::size_t(row)*toPitch,from+std::ptrdiff_t(row)*fromPitch,bytes);
 };
 GpuPicture picture;picture.kind=job.kind;picture.upload=slot;picture.epoch=job.epoch;
 if(job.kind==1) {
  const auto& h=job.picture;
  const unsigned pitch=(h.width+63)&~63u,chromaRows=(h.height+1)/2;
  if(std::size_t(pitch)*(h.height+chromaRows)>ps4gpu::uploadSlotBytes)return;
  std::uint8_t* chroma=at+std::size_t(pitch)*h.height;
  if(h.sampleBytes==2) {
   // HEVC Main10: 16-bit samples narrowed to 8-bit NV12 on the way in (the presenter samples NV12).
   const auto narrowStart=sceKernelGetProcessTime();
   narrowPlane(h.luma,h.pitch,at,pitch,h.width,h.height,h.sampleShift);
   narrowPlane(h.chroma,h.pitch,chroma,pitch,(h.width+1)&~1u,chromaRows,h.sampleShift);
   narrowUs+=sceKernelGetProcessTime()-narrowStart;
  } else {
   copyPlane(at,pitch,h.luma,static_cast<int>(h.pitch),h.width,h.height);
   copyPlane(chroma,pitch,h.chroma,static_cast<int>(h.pitch),(h.width+1)&~1u,chromaRows);
  }
  picture.video={ps4gpu::Video::Format::nv12,at,chroma,nullptr,h.width,h.height,pitch,pitch,false,false};
 } else {
  if(!frame)return;
  const unsigned w=static_cast<unsigned>(frame->width),h=static_cast<unsigned>(frame->height),cw=(w+1)/2,ch=(h+1)/2;
  const unsigned pitch=(w+63)&~63u,chromaPitch=(cw+63)&~63u;
  std::uint8_t* y=at;std::uint8_t* u=y+std::size_t(pitch)*h;std::uint8_t* v=u+std::size_t(chromaPitch)*ch;
  if(std::size_t(v-at)+std::size_t(chromaPitch)*ch>ps4gpu::uploadSlotBytes)return;
  const auto format=static_cast<AVPixelFormat>(frame->format);
  if(format==AV_PIX_FMT_YUV420P||format==AV_PIX_FMT_YUVJ420P) {
   copyPlane(y,pitch,frame->data[0],frame->linesize[0],w,h);
   copyPlane(u,chromaPitch,frame->data[1],frame->linesize[1],cw,ch);
   copyPlane(v,chromaPitch,frame->data[2],frame->linesize[2],cw,ch);
  } else {
   toI420=sws_getCachedContext(toI420,frame->width,frame->height,format,frame->width,frame->height,AV_PIX_FMT_YUV420P,SWS_POINT,nullptr,nullptr,nullptr);
   if(!toI420)return;
   std::uint8_t* planes[4]={y,u,v,nullptr};const int pitches[4]={static_cast<int>(pitch),static_cast<int>(chromaPitch),static_cast<int>(chromaPitch),0};
   if(sws_scale(toI420,frame->data,frame->linesize,0,frame->height,planes,pitches)<0)return;
  }
  const bool full=frame->color_range==AVCOL_RANGE_JPEG||format==AV_PIX_FMT_YUVJ420P;
  const bool bt601=frame->colorspace==AVCOL_SPC_BT470BG||frame->colorspace==AVCOL_SPC_SMPTE170M;
  picture.video={ps4gpu::Video::Format::i420,y,u,v,w,h,pitch,chromaPitch,full,bt601};
 }
 const auto spent=sceKernelGetProcessTime()-start;convertUs+=spent;if(spent>convertMaxUs.load())convertMaxUs=spent;++conversions;
 publishGpu(picture);
}
// Screen thread, after the presenter waited for the GPU: nothing reads the shown picture now.
bool Media::drawGpu() noexcept {
 GpuPicture old{},dropped{};bool fresh=false;ps4gpu::Video shown{};
 pthread_mutex_lock(&frameLock_);
 if(gpuReady_.kind) {
  pthread_mutex_lock(&lock_);const bool current=recovery_.current(gpuReady_.epoch);pthread_mutex_unlock(&lock_);
  if(current){old=gpuShown_;gpuShown_=gpuReady_;shown=gpuShown_.video;fresh=true;}
  else dropped=gpuReady_;
  gpuReady_={};
 }
 pthread_mutex_unlock(&frameLock_);
 releaseGpu(old);releaseGpu(dropped);
 if(!fresh)return false;
 ps4gpu::setVideo(shown);++presented;
 return true;
}
#endif
void* Media::decode(void* context) {
 auto& self=*static_cast<Media*>(context);auto* packet=av_packet_alloc();auto* frame=av_frame_alloc();
 if(!packet||!frame){av_packet_free(&packet);av_frame_free(&frame);return nullptr;}
 std::uint64_t decoderEpoch=UINT64_MAX;int colourKey=-1;
#ifdef OPENNOW_PS4
 // Above the converter and the UI's bulk work, below the network thread.
 raisePriority(520);(void)colourKey;
 video::HevcHeaders spsSeen;unsigned spsLogs=0,hevcFailures=0;
 // When the last access unit went to Videodec2: a pipelined decoder (depth 2) is drained when
 // nothing follows for a frame and a half.
 std::uint64_t lastPs4Input=0;
#endif
#ifdef OPENNOW_GPU
 video::HevcHeaders headers;unsigned headerLogs=0;
 std::uint64_t lastNativeInput=0;
 auto publishNative=[&](video::HardwareDecoder::Picture& picture,std::uint64_t epoch){
  pthread_mutex_lock(&self.lock_);
  if(!self.running_||!self.recovery_.current(epoch))self.nativeDecoder_.release(picture);
  else{self.clearNativePending();self.pendingPicture_=picture;self.nativePending_=true;++self.frames;self.decodedWidth=picture.surface.width;self.decodedHeight=picture.mode.visible_height;self.actualHdr=picture.mode.hdr;self.decodeError=0;}
  pthread_mutex_unlock(&self.lock_);
 };
 auto recoverNative=[&](){
  self.decodeError=self.nativeDecoder_.error();++self.dropped;
  const bool deeper=self.nativeDecoder_.timing().pipeline_depth>1;
  self.requireKeyframe();
  if(deeper){
   pthread_mutex_lock(&self.lock_);self.clearNativePending();while(self.nativeInFlight_)pthread_cond_wait(&self.wake_,&self.lock_);pthread_mutex_unlock(&self.lock_);
   if(!self.nativeDecoder_.fallbackToClassic())return false;
   decoderEpoch=UINT64_MAX;
  }
  return true;
 };
#endif
 while(self.running_) {
  bool drainNow=false;
  pthread_mutex_lock(&self.lock_);while(!self.compressed_.size()&&self.running_){
#ifdef OPENNOW_GPU
   const auto timing=self.nativeDecoder_.timing();
   if(self.settings_.hardware()&&timing.pipeline_depth>1&&timing.in_flight&&self.recovery_.current(decoderEpoch)){
    const auto grace=std::max(20000u,1500000u/unsigned(self.settings_.fps));
    if(sceKernelGetProcessTime()-lastNativeInput>=grace){drainNow=true;break;}
    timespec until{};
    if(clock_gettime(CLOCK_REALTIME,&until)){pthread_mutex_unlock(&self.lock_);sceKernelUsleep(5000);pthread_mutex_lock(&self.lock_);continue;}
    until.tv_nsec+=5000000;
    if(until.tv_nsec>=1000000000){++until.tv_sec;until.tv_nsec-=1000000000;}
    const int waited=pthread_cond_timedwait(&self.wake_,&self.lock_,&until);
    if(waited&&waited!=ETIMEDOUT){pthread_mutex_unlock(&self.lock_);sceKernelUsleep(5000);pthread_mutex_lock(&self.lock_);}
    continue;
   }
#endif
#ifdef OPENNOW_PS4
   if(self.ps4Hardware_.load()&&self.ps4Decoder_.inFlight()&&self.recovery_.current(decoderEpoch)){
    const auto grace=std::max(20000u,1500000u/unsigned(self.settings_.fps>0?self.settings_.fps:60));
    if(sceKernelGetProcessTime()-lastPs4Input>=grace){drainNow=true;break;}
    timespec until{};
    if(clock_gettime(CLOCK_REALTIME,&until)){pthread_mutex_unlock(&self.lock_);sceKernelUsleep(5000);pthread_mutex_lock(&self.lock_);continue;}
    until.tv_nsec+=5000000;
    if(until.tv_nsec>=1000000000){++until.tv_sec;until.tv_nsec-=1000000000;}
    const int waited=pthread_cond_timedwait(&self.wake_,&self.lock_,&until);
    if(waited&&waited!=ETIMEDOUT){pthread_mutex_unlock(&self.lock_);sceKernelUsleep(5000);pthread_mutex_lock(&self.lock_);}
    continue;
   }
#endif
   pthread_cond_wait(&self.wake_,&self.lock_);
  }
  if(!self.running_){pthread_mutex_unlock(&self.lock_);break;}
  const auto packetEpoch=self.recovery_.epoch();
#ifdef OPENNOW_PS4
  if(drainNow){
   // No access unit for a frame and a half: take the pipelined pictures out (the newest shows).
   pthread_mutex_unlock(&self.lock_);
   while(self.running_&&self.ps4Hardware_.load()&&self.ps4Decoder_.inFlight()){
    video::Ps4VideoDecoder::Picture picture;const auto result=self.ps4Decoder_.drain(picture);
    if(result==video::Ps4VideoDecoder::Result::blocked){sceKernelUsleep(1000);continue;}
    if(result==video::Ps4VideoDecoder::Result::picture){
     ++self.frames;self.decodeError=0;self.decodedWidth=static_cast<int>(picture.width);self.decodedHeight=static_cast<int>(picture.height);
     self.handOff(1,&picture,nullptr,packetEpoch);continue;
    }
    if(result==video::Ps4VideoDecoder::Result::error){
     char note[120];std::snprintf(note,sizeof(note),"HWDEC drain failed (error %x); switching to software decoding",self.ps4Decoder_.error());opennow_media_note(note);
     self.drainConversion();self.ps4Decoder_.close();self.ps4Hardware_=false;decoderEpoch=UINT64_MAX;self.requireKeyframe();
    }
    break;   // none: nothing left inside
   }
   lastPs4Input=sceKernelGetProcessTime();
   continue;
  }
#endif
#ifdef OPENNOW_GPU
  if(drainNow){
   pthread_mutex_unlock(&self.lock_);bool recovered=true;
   // Once flushing starts, fully drain before taking any newly queued AU.
   while(self.running_&&self.nativeDecoder_.timing().in_flight){
    video::HardwareDecoder::Picture picture;const auto result=self.nativeDecoder_.drain(picture);
    if(result==video::HardwareDecoder::Result::blocked){sceKernelUsleep(1000);continue;}
    if(result!=video::HardwareDecoder::Result::picture){recovered=recoverNative();break;}
    publishNative(picture,packetEpoch);
   }
   if(!recovered)break;
   continue;
  }
#else
  (void)drainNow;
#endif
  const auto unit=self.compressed_.take();self.queueDepth=self.compressed_.size();pthread_mutex_unlock(&self.lock_);
  const auto waited=sceKernelGetProcessTime()-unit.received;if(waited>self.queueMaxUs.load())self.queueMaxUs=waited;
  // Native decode consumes the owned handoff buffer directly. Software FFmpeg
  // retains its refcounted packet allocation for delayed frame references.
  const std::uint8_t* data=unit.data;const auto size=unit.size;
 #ifdef OPENNOW_GPU
  if(self.settings_.hardware()){
   if(decoderEpoch!=packetEpoch){
    pthread_mutex_lock(&self.lock_);self.clearNativePending();while(self.nativeInFlight_)pthread_cond_wait(&self.wake_,&self.lock_);pthread_mutex_unlock(&self.lock_);
    if(!self.nativeDecoder_.reset()){self.decodeError=self.nativeDecoder_.error();av_packet_unref(packet);break;}decoderEpoch=packetEpoch;
   }
   if(self.settings_.codec()==VideoCodec::hevc){
    const auto previous=headers;const bool valid=video::updateHevcHeaders(data,size,headers);
    if(headerLogs<3&&(!headerLogs||(previous.width!=headers.width||previous.height!=headers.height||previous.bit_depth!=headers.bit_depth||previous.primaries!=headers.primaries||previous.transfer!=headers.transfer||previous.matrix!=headers.matrix||previous.full_range!=headers.full_range||previous.profile!=headers.profile||previous.valid!=headers.valid))){
     const std::uint8_t* nal=nullptr;std::size_t bytes=0;video::hevcSpsView(data,size,nal,bytes);
     if(nal)opennow_hevc_sps_note(nal,bytes);
     char note[256];std::snprintf(note,sizeof(note),"HEVC SPS valid=%d %ux%u profile=%u level=%u depth=%u colors=%u/%u/%u full=%d dpb=%u/%u bytes=%zu",valid,headers.width,headers.height,headers.profile,headers.level,headers.bit_depth,headers.primaries,headers.transfer,headers.matrix,headers.full_range,headers.max_dpb_frames,video::nativeDpbFrames(self.nativeMode_),bytes);opennow_media_note(note);++headerLogs;
    }
    const bool sdr=valid&&headers.primaries==1&&headers.matrix==1&&(headers.transfer==1||headers.transfer==13);
    const auto actual=video::nativeMode(headers.hdr10()?video::NativeCodec::hevc_main10:headers.bit_depth==10?video::NativeCodec::hevc_main10_sdr:video::NativeCodec::hevc,headers.width,headers.height,self.settings_.fps);
    if(!valid||(!headers.hdr10()&&!sdr)||!actual||(actual->hdr&&!self.settings_.hdr())||headers.profile!=actual->profile||headers.level>self.nativeMode_.level||headers.max_dpb_frames>video::nativeDpbFrames(self.nativeMode_)){
     self.decodeError=-1001;if(headerLogs==1){opennow_media_note("HEVC color metadata rejected; retaining the last picture");++headerLogs;}av_packet_unref(packet);self.requireKeyframe();continue;
    }
    auto output=*actual;output.full_range=headers.full_range;
    if(!self.nativeDecoder_.expectOutput(output)){self.decodeError=self.nativeDecoder_.error();av_packet_unref(packet);self.requireKeyframe();continue;}
   }
   if(video::Recovery::hasIdr(data,size,self.settings_.codec()==VideoCodec::hevc))++self.idrFrames;
   const auto decodeStart=sceKernelGetProcessTime();
   video::HardwareDecoder::Picture picture;auto result=self.nativeDecoder_.decode(data,size,unit.received,picture);
   while(result==video::HardwareDecoder::Result::blocked&&self.running_){sceKernelUsleep(1000);result=self.nativeDecoder_.decode(data,size,unit.received,picture);}
   const auto decodeTime=sceKernelGetProcessTime()-decodeStart;++self.decodeCalls;self.decodeUs+=decodeTime;if(decodeTime>self.decodeMaxUs.load())self.decodeMaxUs=decodeTime;
   lastNativeInput=sceKernelGetProcessTime();
   av_packet_unref(packet);
   if(result==video::HardwareDecoder::Result::error){if(!recoverNative())break;continue;}
   if(result==video::HardwareDecoder::Result::picture)publishNative(picture,packetEpoch);
   continue;
  }
 #endif
#ifdef OPENNOW_PS4
  const bool hevcStream=self.settings_.codec()==VideoCodec::hevc;
  const bool keyframe=(hevcStream||self.ps4Hardware_.load())&&video::Recovery::hasIdr(data,size,hevcStream);
  if(hevcStream&&keyframe&&spsLogs<3) {
   // What the cloud really sends (bit depth, profile, colours): the first SPS and changes.
   const auto previous=spsSeen;const bool valid=video::updateHevcHeaders(data,size,spsSeen);
   if(valid&&(!spsLogs||previous.width!=spsSeen.width||previous.height!=spsSeen.height||previous.bit_depth!=spsSeen.bit_depth||previous.profile!=spsSeen.profile||
      previous.primaries!=spsSeen.primaries||previous.transfer!=spsSeen.transfer||previous.matrix!=spsSeen.matrix||previous.full_range!=spsSeen.full_range)) {
    char note[200];std::snprintf(note,sizeof(note),"HEVC SPS %ux%u profile=%u level=%u depth=%u colors=%u/%u/%u full=%d dpb=%u",spsSeen.width,spsSeen.height,spsSeen.profile,spsSeen.level,
     spsSeen.bit_depth,spsSeen.primaries,spsSeen.transfer,spsSeen.matrix,spsSeen.full_range,spsSeen.max_dpb_frames);opennow_media_note(note);++spsLogs;
   }
  }
  if(self.ps4Hardware_.load()){
   if(decoderEpoch!=packetEpoch){self.drainConversion();self.ps4Decoder_.reset();decoderEpoch=packetEpoch;}
   if(keyframe)++self.idrFrames;
   video::Ps4VideoDecoder::Picture picture;
   const auto hardwareStart=sceKernelGetProcessTime();
   auto result=self.ps4Decoder_.decode(data,size,unit.received,picture);
   // Every picture slot held (the screen keeps two, the decoder its own): one comes back at the
   // next vblank. Half a second without one means they leaked: start over from a keyframe.
   for(unsigned waits=0;result==video::Ps4VideoDecoder::Result::blocked&&self.running_&&waits<500;++waits) {
    sceKernelUsleep(1000);result=self.ps4Decoder_.decode(data,size,unit.received,picture);
   }
   lastPs4Input=sceKernelGetProcessTime();
   {const auto spent=sceKernelGetProcessTime()-hardwareStart;++self.decodeCalls;self.decodeUs+=spent;if(spent>self.decodeMaxUs.load())self.decodeMaxUs=spent;}
   if(result==video::Ps4VideoDecoder::Result::blocked) {
    if(self.running_){opennow_media_note("HWDEC no free picture slot for 500 ms; starting again from a keyframe");self.requireKeyframe();}
    continue;
   }
   if(result==video::Ps4VideoDecoder::Result::error&&hevcStream){
    // No software HEVC to fall back to: start again from the next keyframe (the epoch change
    // resets the decoder), and stop after a run of failures with no picture between them.
    self.decodeError=self.ps4Decoder_.error();++self.dropped;
    char note[140];
    if(++hevcFailures<=4){
     std::snprintf(note,sizeof(note),"HWDEC HEVC error %x (%u in a row); waiting for a keyframe",self.ps4Decoder_.error(),hevcFailures);opennow_media_note(note);
     self.requireKeyframe();continue;
    }
    std::snprintf(note,sizeof(note),"HWDEC HEVC keeps failing (error %x); video stops (no software HEVC)",self.ps4Decoder_.error());opennow_media_note(note);
    self.drainConversion();self.ps4Decoder_.close();self.ps4Hardware_=false;self.releaseHevcMark();continue;
   }
   if(result==video::Ps4VideoDecoder::Result::error){
    char note[120];std::snprintf(note,sizeof(note),"HWDEC failed (error %x); switching to software decoding",self.ps4Decoder_.error());opennow_media_note(note);
    self.drainConversion();self.ps4Decoder_.close();self.ps4Hardware_=false;decoderEpoch=UINT64_MAX;self.requireKeyframe();continue;
   }
   if(result==video::Ps4VideoDecoder::Result::picture){
    if(hevcStream){hevcFailures=0;self.releaseHevcMark();}   // the first HEVC picture came back
    ++self.frames;self.decodeError=0;self.decodedWidth=static_cast<int>(picture.width);self.decodedHeight=static_cast<int>(picture.height);
    self.handOff(1,&picture,nullptr,packetEpoch);
   }
   continue;
  }
  // HEVC whose decoder stopped: FFmpeg here decodes H.264 only.
  if(hevcStream||!self.codec_){++self.dropped;continue;}
#endif
  if(av_new_packet(packet,size)<0)break;
  std::memcpy(packet->data,data,size);
  // Flush only on the decoder thread; recovered IDRs must not share old
  // reference pictures, and stale in-flight output must never be published.
  if(decoderEpoch!=packetEpoch){avcodec_flush_buffers(self.codec_);decoderEpoch=packetEpoch;}
  if(video::Recovery::hasIdr(packet->data,packet->size))++self.idrFrames;
  const auto softwareStart=sceKernelGetProcessTime();
  int result=avcodec_send_packet(self.codec_,packet);av_packet_unref(packet);
  {const auto spent=sceKernelGetProcessTime()-softwareStart;++self.decodeCalls;self.decodeUs+=spent;if(spent>self.decodeMaxUs.load())self.decodeMaxUs=spent;}
  if(result<0){self.decodeError=result;++self.dropped;self.requireKeyframe();continue;}
  while(avcodec_receive_frame(self.codec_,frame)==0){
   if((frame->flags&AV_FRAME_FLAG_CORRUPT)||frame->decode_error_flags){++self.corruptFrames;++self.dropped;self.requireKeyframe();av_frame_unref(frame);continue;}
   if(self.decodedWidth!=frame->width||self.decodedHeight!=frame->height){
    char note[128];std::snprintf(note,sizeof(note),"VIDEO dimensions changed: %dx%d",frame->width,frame->height);opennow_media_note(note);
   }
   self.decodedWidth=frame->width;self.decodedHeight=frame->height;
   if(frame->width<=0||frame->width>1920||frame->height<=0||frame->height>1080){++self.dropped;av_frame_unref(frame);continue;}
#ifdef OPENNOW_PS4
   ++self.frames;self.decodeError=0;self.handOff(2,nullptr,frame,packetEpoch);av_frame_unref(frame);continue;
#endif
   const auto viewport=video::fitVideoRect(frame->width,frame->height,1920,1080);
   const int scaleFlags=SWS_BILINEAR;
   auto* previousScaler=self.scaler_;
   self.scaler_=sws_getCachedContext(self.scaler_,frame->width,frame->height,static_cast<AVPixelFormat>(frame->format),viewport.width,viewport.height,AV_PIX_FMT_RGBA,scaleFlags,nullptr,nullptr,nullptr);
   if(self.scaler_){
    // Honor the stream's YUV range/matrix instead of swscale's SD defaults.
    int matrix=SWS_CS_ITU709;
    if(frame->colorspace==AVCOL_SPC_BT470BG||frame->colorspace==AVCOL_SPC_SMPTE170M)matrix=SWS_CS_ITU601;
    const int colour=matrix*2+(frame->color_range==AVCOL_RANGE_JPEG?1:0);
    if(self.scaler_!=previousScaler||colour!=colourKey) {
     const auto* coefficients=sws_getCoefficients(matrix);
     sws_setColorspaceDetails(self.scaler_,coefficients,frame->color_range==AVCOL_RANGE_JPEG,
                             coefficients,1,0,1<<16,1<<16);
     colourKey=colour;
    }
    pthread_mutex_lock(&self.lock_);
    if(!self.recovery_.current(packetEpoch)){pthread_mutex_unlock(&self.lock_);av_frame_unref(frame);continue;}
    const auto convertStart=sceKernelGetProcessTime();
    // Black bars only need painting when the picture does not fill the screen.
    if(viewport.width!=1920||viewport.height!=1080)std::fill_n(self.pixels_,1920*1080,video::packedVideoBlack(false));
    std::uint8_t* dst[]={reinterpret_cast<std::uint8_t*>(self.pixels_+viewport.y*1920+viewport.x)};int stride[]={1920*4};sws_scale(self.scaler_,frame->data,frame->linesize,0,frame->height,dst,stride);self.fresh_=true;++self.frames;pthread_mutex_unlock(&self.lock_);
    const auto convertTime=sceKernelGetProcessTime()-convertStart;++self.gpuCalls;self.gpuUs+=convertTime;if(convertTime>self.gpuMaxUs.load())self.gpuMaxUs=convertTime;}
   av_frame_unref(frame);
  }
 }
 av_packet_free(&packet);av_frame_free(&frame);return nullptr;
}
void Media::audio(const std::uint8_t* data,std::size_t size,std::uint16_t sequence,std::uint8_t payloadType,std::uint32_t timestamp) noexcept {
 if(!running_)return;
 const auto fallbacks=audioStereoFallbacks.load();
 audioReceiver_.receive(data,size,sequence,payloadType,timestamp);updateAudioStats();
 if(audioStereoFallbacks.load()>fallbacks)opennow_media_note("AUDIO startup fallback: server sent stereo instead of described surround");
}
void* Media::output(void* context) {
 auto& self=*static_cast<Media*>(context);alignas(64) std::int16_t block[256*8];
#ifdef OPENNOW_PS4
 raisePriority(400);
#endif
 while(self.running_){self.audioReceiver_.pop(block);self.updateAudioStats();
  if(self.audioOutput_.write(block)<0){++self.audioOutputErrors;sceKernelUsleep(5000);}
 }
 return nullptr;
}
bool Media::draw(ps5::demo::Canvas& c,bool redraw) noexcept {
 #ifdef OPENNOW_GPU
 if(settings_.hardware()){
  pthread_mutex_lock(&lock_);if(!nativePending_){pthread_mutex_unlock(&lock_);return redraw&&gpu::hasRetainedVideo();}
  const auto picture=pendingPicture_;nativePending_=false;nativeInFlight_=true;pthread_mutex_unlock(&lock_);
  const auto drawStart=sceKernelGetProcessTime();const bool drawn=gpu::drawVideo(picture.surface,picture.mode);nativeDecoder_.release(picture);
  const auto drawTime=sceKernelGetProcessTime()-drawStart;++gpuCalls;gpuUs+=drawTime;if(drawTime>gpuMaxUs.load())gpuMaxUs=drawTime;
  pthread_mutex_lock(&lock_);nativeInFlight_=false;pthread_cond_broadcast(&wake_);pthread_mutex_unlock(&lock_);
  if(drawn)++presented;else{decodeError=-1002;requireKeyframe();}return drawn;
 }
 #endif
 #ifdef OPENNOW_PS4
 if(gpuVideo_.load()) {
  // The GPU draws the picture: hand it the newest one; the canvas isn't touched.
  if(ps4gpu::active())return drawGpu();
  // The GPU presenter stopped mid-stream: the converter makes RGBA pictures again from here on.
  pthread_mutex_lock(&frameLock_);gpuVideo_=false;const GpuPicture ready=gpuReady_,shown=gpuShown_;gpuReady_=gpuShown_=GpuPicture{};pthread_mutex_unlock(&frameLock_);
  ps4Decoder_.setCpuReads(true);
  releaseGpu(ready);releaseGpu(shown);
  opennow_media_note("VIDEO the GPU presenter stopped: the CPU converts this stream from now on");
  return false;
 }
 pthread_mutex_lock(&frameLock_);
 bool fresh=false;
 if(ready_>=0){front_=ready_;ready_=-1;fresh=true;}
 const int index=front_;
 pthread_mutex_unlock(&frameLock_);
 if(index<0||(!fresh&&!redraw))return false;
 const auto presentStart=sceKernelGetProcessTime();
 c.image(0,0,1920,1080,frames_[index]);
 const auto spent=sceKernelGetProcessTime()-presentStart;presentUs+=spent;if(spent>presentMaxUs.load())presentMaxUs=spent;
 if(fresh)++presented;
 return true;
 #else
 pthread_mutex_lock(&lock_);const bool changed=(fresh_||redraw)&&pixels_;if(changed){c.image(0,0,1920,1080,pixels_);if(fresh_)++presented;fresh_=false;}pthread_mutex_unlock(&lock_);return changed;
 #endif
}
}
