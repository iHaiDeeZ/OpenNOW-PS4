#pragma once
#include <type_traits>
#include "audio_format.hpp"
namespace opennow {
// Streaming targets. Native profiles are exposed only after console startup
// qualification; sustained frame rate and received codec are measured separately.
enum class StreamProfile { quality, smooth, experimental, compatibility,
 native_hdr120, native_hdr60, native_4k120, native_1080,
 native_hdr90, native_4k90, count };
enum class VideoCodec { h264, hevc };
enum class VideoMode { h264Software, h264Hardware, hevcMain10SdrHardware, hevcMain10HdrHardware };
enum class QualityMode { original, adaptive, clarity };
enum class NetworkPolicy { adaptive, fixed };
struct StreamSettings {
 int width=1920,height=1080,fps=30,bitrate_kbps=25000;
 VideoMode mode=VideoMode::h264Software;
 QualityMode quality=QualityMode::original;
 NetworkPolicy network=NetworkPolicy::adaptive;
 audio::Mode audio_mode=audio::Mode::stereo;
 int controller_left_deadzone=5,controller_right_deadzone=5;
 int vibration_intensity=100,mouse_sensitivity=100;
 bool persist_game_settings=true;
 VideoCodec codec() const noexcept {return tenBit()?VideoCodec::hevc:VideoCodec::h264;}
 bool hardware() const noexcept {return mode!=VideoMode::h264Software;}
 bool hdr() const noexcept {return mode==VideoMode::hevcMain10HdrHardware;}
 bool tenBit() const noexcept {return mode==VideoMode::hevcMain10SdrHardware||hdr();}
 bool operator==(const StreamSettings&) const = default;
};
static_assert(std::is_trivially_copyable_v<StreamSettings> && std::is_standard_layout_v<StreamSettings>);
enum class SettingsError { none, mode, quality, network, dimensions, fps, bitrate, audio, controller, mouse };
inline SettingsError validateSettings(const StreamSettings& settings) noexcept {
 if(settings.mode<VideoMode::h264Software||settings.mode>VideoMode::hevcMain10HdrHardware)return SettingsError::mode;
 if(settings.quality<QualityMode::original||settings.quality>QualityMode::clarity)return SettingsError::quality;
 if(settings.network<NetworkPolicy::adaptive||settings.network>NetworkPolicy::fixed)return SettingsError::network;
 if(settings.mode==VideoMode::h264Hardware&&settings.network==NetworkPolicy::adaptive)return SettingsError::network;
 if(settings.width<320||settings.height<180||settings.width>(settings.hardware()?3840:1920)||
    settings.height>(settings.hardware()?2160:1080)||(settings.width&1)||(settings.height&1))return SettingsError::dimensions;
 if(settings.fps<30||settings.fps>(settings.hardware()?120:60))return SettingsError::fps;
 if(settings.bitrate_kbps<4000||settings.bitrate_kbps>100000)return SettingsError::bitrate;
 if(settings.audio_mode<audio::Mode::automatic||settings.audio_mode>audio::Mode::surround71)return SettingsError::audio;
 if(settings.controller_left_deadzone<0||settings.controller_left_deadzone>50||
    settings.controller_right_deadzone<0||settings.controller_right_deadzone>50||
    settings.vibration_intensity<0||settings.vibration_intensity>100)return SettingsError::controller;
 if(settings.mouse_sensitivity<10||settings.mouse_sensitivity>300)return SettingsError::mouse;
 return SettingsError::none;
}
#ifdef OPENNOW_PS4
// HEVC needs a PS4 Pro running the app in NEO mode (sceKernelIsNeoMode; ps4_video_decoder.cpp).
bool ps4HevcAvailable() noexcept;
// The GPU draws the screen in this run (ps4_gpu_presenter.cpp); before it starts, whether it will try.
bool ps4GpuPresentation() noexcept;
// A PS4 Pro running the app in NEO mode (its CPU at 2.13 GHz; the GPU presenter doesn't run there).
bool ps4NeoMode() noexcept;
// What a PS4 plays. Hardware (Videodec2) up to 1920x1080 at 60 FPS: H.264 on any PS4, HEVC SDR
// (Main10, 8- or 10-bit streams) on a Pro. Software (FFmpeg on the Jaguar cores, H.264 only): on a
// launch PS4 (1.6 GHz) with the CPU also converting every picture it kept up with 1080p30-sized work
// (1080p30, 720p60). With the GPU converting and drawing, FFmpeg has those cores and 1080p60 plays at
// full speed (v00.40). A Pro in NEO mode draws with the CPU, but its cores run a third faster: 1080p60
// is offered there too, as a test of whether it keeps up.
inline long long ps4SoftwarePixelRate() noexcept {return 1920LL*1080*(ps4GpuPresentation()||ps4NeoMode()?60:30);}
inline bool ps4WithinLimits(const StreamSettings& s) noexcept {
 if(s.hardware()) {
  if(s.width>1920||s.height>1080||s.fps>60)return false;
  return s.mode==VideoMode::h264Hardware||(s.mode==VideoMode::hevcMain10SdrHardware&&ps4HevcAvailable());
 }
 return static_cast<long long>(s.width)*s.height*s.fps<=ps4SoftwarePixelRate();
}
#endif
inline StreamSettings settingsFor(StreamProfile profile) {
 switch(profile) {
 case StreamProfile::native_hdr120: return {3840,2160,120,100000,VideoMode::hevcMain10HdrHardware,QualityMode::original,NetworkPolicy::fixed};
 case StreamProfile::native_hdr90: return {3840,2160,90,100000,VideoMode::hevcMain10HdrHardware,QualityMode::original,NetworkPolicy::fixed};
 case StreamProfile::native_hdr60: return {3840,2160,60,100000,VideoMode::hevcMain10HdrHardware,QualityMode::original,NetworkPolicy::fixed};
 case StreamProfile::native_4k120: return {3840,2160,120,100000,VideoMode::h264Hardware,QualityMode::original,NetworkPolicy::fixed};
 case StreamProfile::native_4k90: return {3840,2160,90,100000,VideoMode::h264Hardware,QualityMode::original,NetworkPolicy::fixed};
#ifdef OPENNOW_PS4
 // The PS4 decoder's CPU stage unpacks every bit (CABAC): at 60 fps the PS5's 75/20 Mbps made
 // busy scenes take longer than a frame to decode.
 case StreamProfile::native_1080: return {1920,1080,60,25000,VideoMode::h264Hardware,QualityMode::original,NetworkPolicy::fixed};
 case StreamProfile::smooth: return {1280,720,60,15000};
#else
 case StreamProfile::native_1080: return {1920,1080,60,75000,VideoMode::h264Hardware,QualityMode::original,NetworkPolicy::fixed};
 case StreamProfile::smooth: return {1280,720,60,20000};
#endif
 case StreamProfile::experimental: return {1920,1080,60,75000};
 case StreamProfile::compatibility: return {1280,720,30,10000};
 default: return {};
 }
}
inline StreamProfile nextProfile(StreamProfile profile) {
 switch(profile) {
 case StreamProfile::native_hdr120: return StreamProfile::native_hdr90;
 case StreamProfile::native_hdr90: return StreamProfile::native_hdr60;
 case StreamProfile::native_hdr60: return StreamProfile::native_4k120;
 case StreamProfile::native_4k120: return StreamProfile::native_4k90;
 case StreamProfile::native_4k90: return StreamProfile::native_1080;
 case StreamProfile::native_1080: return StreamProfile::quality;
 case StreamProfile::quality: return StreamProfile::smooth;
 case StreamProfile::smooth: return StreamProfile::experimental;
 case StreamProfile::experimental: return StreamProfile::compatibility;
 default: return StreamProfile::native_hdr120;
 }
}
inline const char* profileLabel(StreamProfile profile) {
 switch(profile) {
 case StreamProfile::native_hdr120: return "4K120 HDR / HEVC / 100 MBPS";
 case StreamProfile::native_hdr90: return "4K90 HDR / HEVC / 100 MBPS";
 case StreamProfile::native_hdr60: return "4K60 HDR / HEVC / 100 MBPS";
 case StreamProfile::native_4k120: return "4K120 SDR / HARDWARE / 100 MBPS";
 case StreamProfile::native_4k90: return "4K90 SDR / HARDWARE / 100 MBPS";
#ifdef OPENNOW_PS4
 case StreamProfile::native_1080: return "1080P60 SDR / HARDWARE / 25 MBPS";
 case StreamProfile::smooth: return "SMOOTH 720P60 SDR / 15 MBPS";
#else
 case StreamProfile::native_1080: return "1080P60 SDR / HARDWARE / 75 MBPS";
 case StreamProfile::smooth: return "SMOOTH 720P60 SDR / 20 MBPS";
#endif
 case StreamProfile::experimental: return "EXPERIMENTAL 1080P60 SDR / 75 MBPS";
 case StreamProfile::compatibility: return "COMPATIBILITY 720P30 SDR / 10 MBPS";
 default: return "QUALITY 1080P30 SDR / 25 MBPS";
 }
}
}
