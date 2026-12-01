// SPDX-License-Identifier: GPL-3.0-or-later
// PS4 libSceVideodec2 backend. The call sequence follows the PS5 backend
// (native/hardware_decoder.cpp, from ProsperoLight and Kodi PS5); the PS4
// structure layouts follow shadPS4 (src/core/libraries/videodec/videodec2.h).
//
// What the 14.02 libSceVideodec2/libSceVdecCore check (read from the firmware's
// own modules): resourceType 1 runs the CPU entropy decoder (libSceVdecSavc*, or
// libSceVdecShevc for HEVC) with GPU compute; 0xB6C8 is H.264 only; 0x12384 is
// accepted only in NEO mode on the Pro's SoC. HEVC is codecType 0xEE049 with
// profile 1 (Main) or 2 (Main10, 10-bit output) and a level of 30 x the level
// number (123 = 4.1). sceVideodec2CreateHevcDecoder is the same function as
// sceVideodec2CreateDecoder.
#include "ps4_video_decoder.hpp"
#include "hardware_video_contract.hpp"
#include <cstdio>
#include <cstring>
#include <limits>

extern "C" {
// PS4 layouts. The PS5 header differs at the end of the decoder config
// (three u32 there; two flags, two reserved bytes and a pointer here).
struct Ps4Vd2DecoderConfig {
 std::uint64_t size;
 std::uint32_t resourceType,codecType,profile,maxLevel;
 std::int32_t maxWidth,maxHeight,maxDpbFrames;
 std::uint32_t pipelineDepth;
 std::uint64_t computeQueue,cpuAffinity;
 std::int32_t cpuPriority;
 std::uint8_t optimizeProgressive,checkMemoryType,reserved0,reserved1;
 void* extra;
};
struct Ps4Vd2DecoderMemory {
 std::uint64_t size,cpuSize; void* cpu;
 std::uint64_t gpuSize; void* gpu;
 std::uint64_t cpuGpuSize; void* cpuGpu;
 std::uint64_t maxFrameSize;
 std::uint32_t frameAlignment,reserved;
};
struct Ps4Vd2ComputeConfig { std::uint64_t size; std::uint16_t pipeId,queueId; std::uint8_t checkMemoryType,reserved0; std::uint16_t reserved1; };
struct Ps4Vd2ComputeMemory { std::uint64_t size,cpuGpuSize; void* cpuGpu; };
struct Ps4Vd2Input { std::uint64_t size; void* au; std::uint64_t auSize,pts,dts,attached; };
struct Ps4Vd2Frame { std::uint64_t size; void* buffer; std::uint64_t bufferSize; std::uint8_t accepted,pad[7]; };
struct Ps4Vd2Output {
 std::uint64_t size;
 std::uint8_t valid,error,pictureCount,padding;
 std::uint32_t codec,width,pitch,height,reserved;
 void* buffer;
 std::uint64_t bufferSize;
 std::uint32_t frameFormat,pitchBytes;
};
int32_t sceVideodec2QueryComputeMemoryInfo(Ps4Vd2ComputeMemory*);
int32_t sceVideodec2AllocateComputeQueue(const Ps4Vd2ComputeConfig*,const Ps4Vd2ComputeMemory*,void**);
int32_t sceVideodec2ReleaseComputeQueue(void*);
int32_t sceVideodec2QueryDecoderMemoryInfo(const Ps4Vd2DecoderConfig*,Ps4Vd2DecoderMemory*);
int32_t sceVideodec2CreateDecoder(const Ps4Vd2DecoderConfig*,const Ps4Vd2DecoderMemory*,void**);
int32_t sceVideodec2DeleteDecoder(void*);
int32_t sceVideodec2Decode(void*,Ps4Vd2Input*,Ps4Vd2Frame*,Ps4Vd2Output*);
int32_t sceVideodec2Flush(void*,Ps4Vd2Frame*,Ps4Vd2Output*);
int32_t sceVideodec2Reset(void*);
int32_t sceSysmoduleLoadModule(std::uint32_t);
std::int64_t sceKernelGetDirectMemorySize();
int sceKernelAllocateDirectMemory(std::int64_t,std::int64_t,std::size_t,std::size_t,int,std::int64_t*);
int sceKernelMapDirectMemory(void**,std::size_t,int,int,std::int64_t,std::size_t);
int sceKernelReleaseDirectMemory(std::int64_t,std::size_t);
int sceKernelMapNamedFlexibleMemory(void**,std::size_t,int,int,const char*);
int sceKernelMunmap(void*,std::size_t);
const char* sceKernelGetFsSandboxRandomWord();
int sceKernelIsNeoMode();
int sceKernelLoadStartModule(const char*,std::size_t,const void*,std::uint32_t,void*,int*);
void opennow_media_note(const char*);
unsigned long long sceKernelGetProcessTime();
}
static_assert(sizeof(Ps4Vd2DecoderConfig)==0x48&&offsetof(Ps4Vd2DecoderConfig,extra)==0x40);
static_assert(sizeof(Ps4Vd2DecoderMemory)==0x48);
static_assert(sizeof(Ps4Vd2ComputeConfig)==0x10&&sizeof(Ps4Vd2ComputeMemory)==0x18);
static_assert(sizeof(Ps4Vd2Input)==0x30&&sizeof(Ps4Vd2Frame)==0x20);
static_assert(sizeof(Ps4Vd2Output)==0x38&&offsetof(Ps4Vd2Output,buffer)==0x20);

namespace opennow::video {
namespace {
constexpr int wbOnion=0,wcGarlic=3;          // CPU-cached / GPU-only memory types
constexpr int cpuGpuRw=0x33,cpuWriteGpuRw=0x32;
constexpr std::uint32_t videodec2Module=0xCF;
constexpr std::uint32_t neoResource=0x12384;   // Videodec2's PS4 Pro (NEO mode) resource type
std::size_t alignUp(std::uint64_t n,std::size_t to) noexcept {
 if(n>std::numeric_limits<std::size_t>::max()-to)return 0;
 return (static_cast<std::size_t>(n)+to-1)&~(to-1);
}
void flushLines(const void* at,std::size_t bytes) noexcept {
 auto* p=static_cast<const std::uint8_t*>(at);
 for(std::size_t n=0;n<bytes;n+=64)__builtin_ia32_clflush(p+n);
 __builtin_ia32_mfence();
}
void note(const char* text) noexcept { opennow_media_note(text); }
}

bool Ps4VideoDecoder::allocate(std::size_t bytes,int type,int protection,std::size_t alignment,Memory& mem) noexcept {
 if(!bytes)return true;
 std::int64_t start=-1;
 int rc=sceKernelAllocateDirectMemory(0,sceKernelGetDirectMemorySize(),bytes,alignment,type,&start);
 if(rc)return fail(rc);
 void* pointer=nullptr;
 rc=sceKernelMapDirectMemory(&pointer,bytes,protection,0,start,alignment);
 if(rc||!pointer){sceKernelReleaseDirectMemory(start,bytes);return fail(rc?rc:-1);}
 mem={pointer,bytes,start};return true;
}
void Ps4VideoDecoder::release(Memory& mem) noexcept {
 if(mem.address)sceKernelMunmap(mem.address,mem.bytes);
 if(mem.start>=0)sceKernelReleaseDirectMemory(mem.start,mem.bytes);
 mem={};
}

bool Ps4VideoDecoder::hevcSupported() noexcept {
 static const bool neo=sceKernelIsNeoMode()==1;
 return neo;
}
}
namespace opennow {
bool ps4HevcAvailable() noexcept { return video::Ps4VideoDecoder::hevcSupported(); }
}
namespace opennow::video {

bool Ps4VideoDecoder::open(Codec codec,unsigned width,unsigned height,unsigned fps) noexcept {
 close();error_=0;notes_=0;timing_={};codec_=codec;resource_=0;layout_=0;
 const bool hevc=codec==Codec::hevc;
 // HEVC opens as Main10: a Main10 decoder also takes 8-bit (Main) streams.
 const auto mode=nativeMode(hevc?NativeCodec::hevc_main10_sdr:NativeCodec::h264,width,height,fps);
 if(!mode)return fail(-2);
 char text[256];
 if(hevc&&!hevcSupported()){note("HWDEC HEVC needs a PS4 Pro in NEO mode");return fail(-9);}
 // libSceVdecCore calls into libSceGnmDriver, which an app that never draws with
 // GNM does not load: the first call ends the app (0xa0020101). Load it first.
 static const int gnm=[]{
  char path[128];const char* word=sceKernelGetFsSandboxRandomWord();
  // A Pro running the app in NEO mode uses the NEO build of the driver.
  if(sceKernelIsNeoMode()==1) {
   std::snprintf(path,sizeof(path),"/%s/common/lib/libSceGnmDriverForNeoMode.sprx",word?word:"system");
   const int neo=sceKernelLoadStartModule(path,0,nullptr,0,nullptr,nullptr);
   if(neo>=0)return neo;
  }
  std::snprintf(path,sizeof(path),"/%s/common/lib/libSceGnmDriver.sprx",word?word:"system");
  return sceKernelLoadStartModule(path,0,nullptr,0,nullptr,nullptr);
 }();
 // (With the GPU presenter running, ps4-kit's RADV has loaded the same module already.)
 if(gnm<0){std::snprintf(text,sizeof(text),"HWDEC libSceGnmDriver load rc=%x%s",gnm,external_.base?" (loaded by the GPU presenter: going on)":"");note(text);}
 if(gnm<0&&!external_.base)return fail(gnm);
 static const int loaded=sceSysmoduleLoadModule(videodec2Module);
 if(loaded){std::snprintf(text,sizeof(text),"HWDEC module load rc=%x",loaded);note(text);return fail(loaded);}
 Ps4Vd2ComputeMemory compute{};compute.size=sizeof(compute);
 int rc=sceVideodec2QueryComputeMemoryInfo(&compute);
 if(rc||!allocate(alignUp(compute.cpuGpuSize,0x4000),wbOnion,cpuGpuRw,0x4000,compute_)){
  std::snprintf(text,sizeof(text),"HWDEC compute memory rc=%x error=%x size=%llu",rc,error_,static_cast<unsigned long long>(compute.cpuGpuSize));note(text);
  close();return fail(rc?rc:error_);
 }
 compute.cpuGpu=compute_.address;compute.cpuGpuSize=compute_.bytes;
 Ps4Vd2ComputeConfig queueConfig{};queueConfig.size=sizeof(queueConfig);
 rc=sceVideodec2AllocateComputeQueue(&queueConfig,&compute,&queue_);
 if(rc||!queue_){queue_=nullptr;std::snprintf(text,sizeof(text),"HWDEC compute queue rc=%x",rc);note(text);close();return fail(rc?rc:-1);}

 Ps4Vd2DecoderConfig config{};config.size=sizeof(config);
 config.codecType=mode->codec_type;config.profile=mode->profile;config.maxLevel=mode->level;
 config.maxWidth=static_cast<std::int32_t>(mode->visible_width);config.maxHeight=static_cast<std::int32_t>(mode->coded_height);
 config.maxDpbFrames=static_cast<std::int32_t>(nativeDpbFrames(*mode));config.pipelineDepth=1;
 // Videodec2 runs its own CPU worker threads at this priority (256 highest .. 767). Left at the
 // default they sat below the converter and the UI, and each 720p decode took ~12 ms. 490 keeps
 // them under audio (400), the screen (470) and the network thread (480).
 config.computeQueue=reinterpret_cast<std::uint64_t>(queue_);config.cpuAffinity=0x3f;config.cpuPriority=490;
 config.optimizeProgressive=1;
 // H.264 has always taken 1 (0 is refused). HEVC: 1 is the path H.264 already runs on
 // (libSceVdecShevc instead of Savc); 0x12384 is the Pro's own one, tried when 1 fails.
 const std::uint32_t avcResources[]={1u,0u},hevcResources[]={1u,neoResource};
 // Pipeline depth (setPipelineDepth): resource 1 decodes one H.264 picture at a time in ~18 ms at
 // 1080p (CPU entropy decoding, then GPU compute), so 1080p60 gets depth 2 and Videodec2 overlaps
 // the next picture with the last. Depth 1 again if it refuses.
 const unsigned automatic=!hevc&&fps>=50&&std::size_t(width)*height>std::size_t(1280)*720?2u:1u;
 const unsigned firstDepth=wantedDepth_?(wantedDepth_>3?3u:wantedDepth_):automatic;
 const unsigned depths[2]={firstDepth,1u};
 rc=-1;
 for(unsigned attempt=0;attempt<(firstDepth>1?2u:1u)&&!decoder_;++attempt) {
 depth_=depths[attempt];config.pipelineDepth=depth_;
 if(attempt){std::snprintf(text,sizeof(text),"HWDEC pipeline depth %u refused (rc=%x): depth 1",firstDepth,rc);note(text);}
 for(std::uint32_t resource:hevc?hevcResources:avcResources) {
  config.resourceType=resource;
  Ps4Vd2DecoderMemory memory{};memory.size=sizeof(memory);
  rc=sceVideodec2QueryDecoderMemoryInfo(&config,&memory);
  std::snprintf(text,sizeof(text),"HWDEC query %s resource=%x depth=%u profile=%u level=%u %dx%d dpb=%d rc=%x cpu=%llu gpu=%llu shared=%llu frame=%llu align=%u",
   hevc?"HEVC":"H264",resource,depth_,config.profile,config.maxLevel,config.maxWidth,config.maxHeight,config.maxDpbFrames,rc,
   static_cast<unsigned long long>(memory.cpuSize),static_cast<unsigned long long>(memory.gpuSize),static_cast<unsigned long long>(memory.cpuGpuSize),
   static_cast<unsigned long long>(memory.maxFrameSize),memory.frameAlignment);note(text);
  if(rc)continue;
  const std::size_t frameAlign=memory.frameAlignment>0x4000?memory.frameAlignment:0x4000;
  if(frameAlign&(frameAlign-1)){rc=-3;continue;}
  cpuBytes_=alignUp(memory.cpuSize,0x4000);frameBytes_=alignUp(memory.maxFrameSize,frameAlign);
  // At least an 8-bit picture; decode() checks each picture's real size (10-bit output
  // takes 16 bits a sample) against the slot.
  const std::size_t minimum=std::size_t(mode->visible_width)*mode->visible_height*3/2;
  if(!frameBytes_||frameBytes_<minimum){
   std::snprintf(text,sizeof(text),"HWDEC frame size %zu below the %zu the picture needs",frameBytes_,minimum);note(text);
   releaseDecoderMemory();rc=-4;continue;
  }
  if(cpuBytes_){
   rc=sceKernelMapNamedFlexibleMemory(&cpu_,cpuBytes_,3,0,"OpenNowVdecCpu");
   if(rc||!cpu_){cpu_=nullptr;releaseDecoderMemory();rc=rc?rc:-1;continue;}
  }
  memory.cpu=cpu_;memory.cpuSize=cpuBytes_;
  // GPU presentation: the pictures go where the GPU samples them (the same CPU-cached, GPU-coherent
  // memory type as below), if they fit and the start is aligned as the decoder asks.
  const std::size_t pictureBytes=frameBytes_*slots;
  picturesExternal_=external_.base&&pictureBytes<=external_.bytes&&!(reinterpret_cast<std::uintptr_t>(external_.base)&(frameAlign-1));
  if(picturesExternal_)pictures_={external_.base,pictureBytes,-1};
  if(external_.base){
   std::snprintf(text,sizeof(text),"HWDEC pictures %s (%zu of %zu bytes)",picturesExternal_?"in the GPU pool":"in decoder memory: the GPU pool doesn't fit them",
    pictureBytes,external_.bytes);note(text);
  }
  // Output frames are read by the CPU: cached (WB onion), flushed before each read.
  if(!allocate(alignUp(memory.gpuSize,0x4000),wcGarlic,cpuWriteGpuRw,0x4000,gpu_)||
     !allocate(alignUp(memory.cpuGpuSize,0x4000),wbOnion,cpuGpuRw,0x4000,shared_)||
     !allocate(inputCapacity*inputs(),wbOnion,cpuGpuRw,0x4000,input_)||
     (!picturesExternal_&&!allocate(pictureBytes,wbOnion,cpuGpuRw,frameAlign,pictures_))){
   rc=error_;std::snprintf(text,sizeof(text),"HWDEC direct memory rc=%x",rc);note(text);releaseDecoderMemory();continue;
  }
  memory.gpu=gpu_.address;memory.gpuSize=gpu_.bytes;memory.cpuGpu=shared_.address;memory.cpuGpuSize=shared_.bytes;
  rc=sceVideodec2CreateDecoder(&config,&memory,&decoder_);
  std::snprintf(text,sizeof(text),"HWDEC create %s resource=%x depth=%u rc=%x %ux%u (coded %u) level=%u dpb=%u frame=%zu",hevc?"HEVC":"H264",resource,depth_,rc,
   mode->visible_width,mode->visible_height,mode->coded_height,mode->level,nativeDpbFrames(*mode),frameBytes_);note(text);
  if(!rc&&decoder_){resource_=resource;break;}
  decoder_=nullptr;rc=rc?rc:-1;releaseDecoderMemory();
 }
 }
 if(!decoder_){close();return fail(rc);}
 timing_.depth=depth_;
 visibleHeight_=height;
 return reset();
}

Ps4VideoDecoder::Result Ps4VideoDecoder::offerSlot(unsigned& offered) noexcept {
 offered=slots;
 for(unsigned i=0;i<slots;++i)if(pool_[i].load()==Slot::free){offered=i;break;}
 // Every slot held: by the screen (GPU presentation keeps the picture it shows and the next one)
 // and inside the decoder. One comes back at the next vblank: wait for it rather than fail.
 return offered==slots?Result::blocked:Result::none;
}

Ps4VideoDecoder::Result Ps4VideoDecoder::decode(const std::uint8_t* au,std::size_t bytes,std::uint64_t pts,Picture& out) noexcept {
 out={};
 if(!decoder_||!au||!bytes||bytes>inputCapacity){fail(-5);return Result::error;}
 unsigned offered=slots;
 if(offerSlot(offered)==Result::blocked)return Result::blocked;
 // The unit's own input buffer: pipelined, one no unit still inside the decoder uses.
 unsigned in=inputs();
 for(unsigned i=0;i<inputs();++i)if(!inputUsed_[i]){in=i;break;}
 if(in==inputs()){fail(-10);return Result::error;}
 auto* at=static_cast<std::uint8_t*>(input_.address)+std::size_t(in)*inputCapacity;
 auto stage=sceKernelGetProcessTime();
 std::memcpy(at,au,bytes);
 flushLines(at,bytes);
 timing_.copyUs+=sceKernelGetProcessTime()-stage;
 Ps4Vd2Input input{};input.size=sizeof(input);input.au=at;input.auSize=bytes;input.pts=pts;input.dts=UINT64_MAX;
 Ps4Vd2Frame frame{};frame.size=sizeof(frame);frame.buffer=slotAddress(offered);frame.bufferSize=frameBytes_;
 Ps4Vd2Output output{};output.size=sizeof(output);
 stage=sceKernelGetProcessTime();
 const auto unitStart=stage;
 ++timing_.units;timing_.bytes+=bytes;if(bytes>timing_.maxBytes)timing_.maxBytes=bytes;
 int rc=sceVideodec2Decode(decoder_,&input,&frame,&output);
 {const auto spent=sceKernelGetProcessTime()-stage;timing_.decodeUs+=spent;if(spent>timing_.decodeMaxUs)timing_.decodeMaxUs=spent;}
 bool accepted=frame.accepted,flushed=false;
 // Pipeline depth one: take the picture now instead of one access unit later.
 if(depth_==1&&!rc&&!output.error&&!output.valid){
  flushed=true;output={};output.size=sizeof(output);
  stage=sceKernelGetProcessTime();
  rc=sceVideodec2Flush(decoder_,&frame,&output);accepted=accepted||frame.accepted;
  const auto spent=sceKernelGetProcessTime()-stage;timing_.flushUs+=spent;++timing_.flushCalls;if(spent>timing_.flushMaxUs)timing_.flushMaxUs=spent;
 }
 {
  const auto unitMs=(sceKernelGetProcessTime()-unitStart)/1000;
  ++timing_.hist[unitMs<4?0:unitMs<8?1:unitMs<12?2:unitMs<16?3:unitMs<24?4:5];
 }
 if(((rc||output.error)&&notes_<6)||(output.valid&&notes_<2)||(depth_>1&&timing_.units<=3&&notes_<8)) {
  ++notes_;char text[300];
  std::snprintf(text,sizeof(text),"HWDEC decode depth=%u rc=%x flush=%d accepted=%u valid=%u error=%u count=%u codec=%x %ux%u pitch=%u pitchBytes=%u format=%x bytes=%llu",
   depth_,rc,flushed,accepted,output.valid,output.error,output.pictureCount,output.codec,output.width,output.height,output.pitch,output.pitchBytes,output.frameFormat,
   static_cast<unsigned long long>(output.bufferSize));note(text);
 }
 if(accepted)pool_[offered].store(Slot::decoder);
 if(rc||output.error){fail(rc?rc:-7);return Result::error;}
 if(depth_>1) {
  // This unit's input stays in use until its picture is out. At most depth_ units are inside
  // the decoder once Decode returns: an older one still counted made no picture (and is done).
  inputUsed_[in]=true;fifo_[(fifoHead_+fifoCount_)%maxInputs]=in;++fifoCount_;
  while(fifoCount_>depth_+(output.valid?1u:0u))retireOldestInput();
 }
 if(!output.valid)return Result::none;
 return settle({output.buffer,output.width,output.height,output.pitch,output.pitchBytes,output.frameFormat},out);
}

// A pipelined decoder keeps its newest picture until the next unit arrives: when none comes,
// Flush takes it out (one picture a call; none when nothing is left inside).
Ps4VideoDecoder::Result Ps4VideoDecoder::drain(Picture& out) noexcept {
 out={};
 if(!decoder_){fail(-1);return Result::error;}
 if(!fifoCount_)return Result::none;
 unsigned offered=slots;
 if(offerSlot(offered)==Result::blocked)return Result::blocked;
 Ps4Vd2Frame frame{};frame.size=sizeof(frame);frame.buffer=slotAddress(offered);frame.bufferSize=frameBytes_;
 Ps4Vd2Output output{};output.size=sizeof(output);
 const auto stage=sceKernelGetProcessTime();
 const int rc=sceVideodec2Flush(decoder_,&frame,&output);
 {const auto spent=sceKernelGetProcessTime()-stage;timing_.flushUs+=spent;++timing_.flushCalls;++timing_.drains;if(spent>timing_.flushMaxUs)timing_.flushMaxUs=spent;}
 if(frame.accepted)pool_[offered].store(Slot::decoder);
 if(rc||output.error){
  if(notes_<8){++notes_;char text[120];std::snprintf(text,sizeof(text),"HWDEC drain rc=%x error=%u",rc,output.error);note(text);}
  fail(rc?rc:-7);return Result::error;
 }
 if(!output.valid){clearInputs();return Result::none;}   // nothing left inside
 return settle({output.buffer,output.width,output.height,output.pitch,output.pitchBytes,output.frameFormat},out);
}

Ps4VideoDecoder::Result Ps4VideoDecoder::settle(const Output& output,Picture& out) noexcept {
 unsigned returned=slots;
 for(unsigned i=0;i<slots;++i)if(output.buffer==slotAddress(i)){returned=i;break;}
 const unsigned pitch=output.pitchBytes?output.pitchBytes:output.pitch;   // bytes
 // Only linear output (format 0) is read here; anything else is an error.
 if(returned==slots||output.frameFormat!=0||!pitch||output.width<16||output.height<16||
    output.width>pitch||std::size_t(pitch)*output.height*3/2>frameBytes_) {
  if(notes_<8){
   ++notes_;char text[200];
   std::snprintf(text,sizeof(text),"HWDEC picture refused: buffer=%p ours=%d format=%x %ux%u pitch=%u pitchBytes=%u slot=%zu",
    output.buffer,returned<slots,output.frameFormat,output.width,output.height,output.pitch,output.pitchBytes,frameBytes_);note(text);
  }
  fail(-8);return Result::error;
 }
 // The oldest unit still counted made this picture: its input buffer is free again.
 if(depth_>1)retireOldestInput();
 const std::size_t planes=std::size_t(pitch)*output.height*3/2;
 const auto stage=sceKernelGetProcessTime();
 // Drop stale cached lines from this slot's last CPU read. The GPU doesn't need it: it reads
 // memory, and every submission starts by invalidating the GPU's own caches. HEVC's first
 // pictures are read here to tell 8- from 10-bit output (sampleLayout), so they get it anyway.
 if(cpuReads_.load()||(codec_==Codec::hevc&&!layout_))flushLines(output.buffer,planes);
 timing_.linesUs+=sceKernelGetProcessTime()-stage;++timing_.pictures;
 pool_[returned].store(Slot::picture);
 const auto* base=static_cast<const std::uint8_t*>(output.buffer);
 const unsigned height=visibleHeight_&&visibleHeight_<output.height?visibleHeight_:output.height;
 // H.264 is NV12. HEVC opens as Main10 and may write 16-bit words: see what this one holds.
 const unsigned layout=codec_==Codec::hevc?sampleLayout(base,output.width,height,pitch,output.pitch,output.pitchBytes):8u;
 out={base,base+std::size_t(pitch)*output.height,output.width,height,pitch,returned,generation_.load(),layout==8?1u:2u,layout==8?0u:layout-10};
 return Result::picture;
}

// What a HEVC picture's luma words hold: 8 (8-bit NV12), 12 (10-bit values in the low bits of
// 16-bit words, as the PS5's Videodec2 writes Main10) or 18 (10-bit values in the high bits,
// P010). Low-bit words never exceed 1023, so their high byte is at most 3; high-bit words have
// their low six bits clear; 8-bit samples read in pairs show neither. Decided from the first
// picture that isn't all zero and logged; until then, the low-bit layout when the pitch has
// room for 16-bit samples.
unsigned Ps4VideoDecoder::sampleLayout(const std::uint8_t* luma,unsigned width,unsigned height,unsigned pitch,unsigned samples,unsigned bytes) noexcept {
 if(layout_)return layout_;
 if(std::size_t(width)*2>pitch)layout_=8;   // no room for 16-bit samples
 else {
  std::uint16_t any=0;bool highByte=false,lowBits=false;
  for(unsigned row=0;row<height;row+=height/16?height/16:1) {
   const auto* line=reinterpret_cast<const std::uint16_t*>(luma+std::size_t(row)*pitch);
   for(unsigned x=0;x<width;x+=7){const std::uint16_t w=line[x];any|=w;highByte=highByte||(w>>8)>3;lowBits=lowBits||(w&0x3F);}
  }
  if(!any)return 12;
  layout_=!highByte?12:!lowBits?18:8;
 }
 char text[160];
 std::snprintf(text,sizeof(text),"HWDEC HEVC output %s (pitch %u samples, %u bytes)",
  layout_==8?"8-bit NV12":layout_==12?"10-bit in the low bits of 16-bit words":"10-bit in the high bits of 16-bit words (P010)",samples,bytes);note(text);
 return layout_;
}

void Ps4VideoDecoder::release(const Picture& picture) noexcept {
 // A picture from before a reset: its slot was freed then and may hold a newer picture now.
 if(picture.generation!=generation_.load())return;
 if(picture.slot<slots){auto expected=Slot::picture;pool_[picture.slot].compare_exchange_strong(expected,Slot::free);}
}

bool Ps4VideoDecoder::reset() noexcept {
 if(!decoder_)return fail(-1);
 const int rc=sceVideodec2Reset(decoder_);
 if(rc){char text[80];std::snprintf(text,sizeof(text),"HWDEC reset rc=%x",rc);note(text);return fail(rc);}
 ++generation_;clearPool();clearInputs();return true;
}

void Ps4VideoDecoder::releaseDecoderMemory() noexcept {
 if(picturesExternal_)pictures_={};   // the presenter's memory, not ours to free
 release(pictures_);release(input_);release(shared_);release(gpu_);
 if(cpu_)sceKernelMunmap(cpu_,cpuBytes_);
 cpu_=nullptr;cpuBytes_=frameBytes_=0;picturesExternal_=false;
}

void Ps4VideoDecoder::close() noexcept {
 if(decoder_){sceVideodec2DeleteDecoder(decoder_);decoder_=nullptr;}
 if(queue_){sceVideodec2ReleaseComputeQueue(queue_);queue_=nullptr;}
 releaseDecoderMemory();release(compute_);
 visibleHeight_=0;++generation_;clearPool();clearInputs();depth_=1;
}
}
