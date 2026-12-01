# OpenNOW PS4: the OpenNOW PS5 port's app on the ps4-kit runtime (OpenOrbis C library, clang 21,
# libc++ 21). Built by ps4/build.sh in WSL.
#
# This first build is the PS5 port's CPU path (no OPENNOW_GPU): the UI drawn by the CPU into linear
# VideoOut buffers, H.264 decoded by FFmpeg in software, or by the PS4's video hardware through
# libSceVideodec2 (src/stream/ps4_video_decoder.cpp) when Settings > Streaming > Decoding is Hardware.
cmake_minimum_required(VERSION 3.20)
project(opennow_ps4 C CXX ASM)
include($ENV{HOME}/ps4-kit/ps4-kit.cmake)

set(OPENNOW_ROOT ${CMAKE_CURRENT_LIST_DIR}/..)
set(OPENNOW_DEPS $ENV{HOME}/onow-build/deps CACHE PATH "ps4/build-deps.sh's install prefix")

# Every app source, as the PS5 build takes them (tools/build.sh), less the PS5-only ones.
file(GLOB_RECURSE OPENNOW_SOURCES CONFIGURE_DEPENDS ${OPENNOW_ROOT}/src/*.c ${OPENNOW_ROOT}/src/*.cpp)
set(OPENNOW_PS5_ONLY
    # Platform: sceNet sockets, curl's resolver/fcntl shims, a heap and libc stand-ins the PS5's
    # clean-room libc needed. The kit and OpenOrbis provide all of these (src/platform/ps4/).
    src/platform/ps5_sockets.c src/platform/console_curl.c src/platform/app_heap.c
    src/platform/runtime_shims.c src/platform/stream_compat.c src/platform/gpu_compat.c
    src/platform/inet_pton.c
    # Home-screen tiles: PS5 forwarder titles (src/platform/ps4/forwarder_ps4.cpp says unavailable).
    src/forwarder/forwarder.cpp src/forwarder/installer_client.cpp src/forwarder/tile_store.cpp
    src/forwarder/image.cpp
    # Videodec2 + PS5 OpenGL presentation (OPENNOW_GPU builds only).
    src/stream/native/hardware_decoder.cpp)
foreach (file ${OPENNOW_PS5_ONLY})
    list(REMOVE_ITEM OPENNOW_SOURCES ${OPENNOW_ROOT}/${file})
endforeach ()

# libpeer (WebRTC: ICE, DTLS-SRTP, SCTP data channels), as tools/build-peer.sh compiles it.
file(GLOB LIBPEER_SOURCES ${OPENNOW_ROOT}/vendor/libpeer/src/*.c)
list(REMOVE_ITEM LIBPEER_SOURCES ${OPENNOW_ROOT}/vendor/libpeer/src/peer_signaling.c
     ${OPENNOW_ROOT}/vendor/libpeer/src/ssl_transport.c ${OPENNOW_ROOT}/vendor/libpeer/src/mdns.c)
add_library(opennow_peer STATIC ${LIBPEER_SOURCES})
target_compile_options(opennow_peer PRIVATE -std=c11 -O2 -ffunction-sections -fdata-sections -Wno-everything)
target_compile_definitions(opennow_peer PRIVATE OPENNOW_PS5=1 OPENNOW_PS4=1 DISABLE_PEER_SIGNALING=1
                           CONFIG_USE_USRSCTP=1 LOG_LEVEL=-1)
target_include_directories(opennow_peer PRIVATE ${OPENNOW_DEPS}/include ${OPENNOW_ROOT}/vendor/libpeer/src
                           ${OPENNOW_ROOT}/src/vendor)

set(OPENNOW_VERSION "00.32" CACHE STRING "App version")
add_executable(opennow ${OPENNOW_SOURCES})
# OPENNOW_PS4_VERSION: the About page and the media log show the package's version (src/version.hpp).
target_compile_definitions(opennow PRIVATE OPENNOW_PS5=1 OPENNOW_PS4=1 "OPENNOW_PS4_VERSION=\"${OPENNOW_VERSION}\"")
target_include_directories(opennow PRIVATE ${OPENNOW_DEPS}/include ${OPENNOW_ROOT}/vendor/libpeer/src
                           ${OPENNOW_ROOT}/src ${PS4_SYSROOT}/include)
target_compile_options(opennow PRIVATE -O2 -ffunction-sections -fdata-sections
    $<$<COMPILE_LANGUAGE:C>:-std=c11>
    $<$<COMPILE_LANGUAGE:CXX>:-std=c++20 -fno-exceptions -fno-rtti>)
target_link_libraries(opennow PRIVATE opennow_peer
    ${OPENNOW_DEPS}/lib/libsrtp2.a ${OPENNOW_DEPS}/lib/libusrsctp.a
    ${OPENNOW_DEPS}/lib/libmbedtls.a ${OPENNOW_DEPS}/lib/libmbedx509.a ${OPENNOW_DEPS}/lib/libmbedcrypto.a
    ${OPENNOW_DEPS}/lib/libopus.a
    ${PS4_SYSROOT}/lib/libcurl.a ${PS4_SYSROOT}/lib/libssl.a ${PS4_SYSROOT}/lib/libcrypto.a
    ${PS4_SYSROOT}/lib/libavcodec.a ${PS4_SYSROOT}/lib/libswscale.a ${PS4_SYSROOT}/lib/libavutil.a
    ${PS4_SYSROOT}/lib/libz.a
    -lSceVideoOut -lSceAudioOut -lScePad -lSceUserService -lSceSystemService -lSceNet -lSceVideodec2 -lSceKeyboard -lSceMouse -lSceImeDialog)
ps4_kit_app(opennow)
# The kit wraps statvfs/fstatvfs but (unlike openat & co.) doesn't force the C library's statvfs.lo in,
# so a reference to __real_fstatvfs stayed an import and create-fself refused the eboot ("missing module
# for symbol (fstatvfs)"). Belongs in ps4-kit.cmake's --undefined list.
target_link_options(opennow PRIVATE --undefined=statvfs --undefined=fstatvfs)
