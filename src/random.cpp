// SPDX-License-Identifier: GPL-3.0-or-later
// Native entropy mechanism adapted from ProsperoLight platform/ps5/ps5_entropy.c.
#include "random.hpp"
#include <cstring>
extern "C" int sysctlbyname(const char*,void*,std::size_t*,const void*,std::size_t);
extern "C" int getentropy(void*,std::size_t);
namespace opennow {
namespace {
void wipe(void* p,std::size_t n) noexcept {
    auto* bytes=static_cast<volatile unsigned char*>(p);
    while (n--) *bytes++=0;
}
}
bool randomBytes(void* output,std::size_t length) noexcept {
    if (!output && length) return false;
#ifdef OPENNOW_PS4
    // The ps4-kit's getentropy reads the kernel's kern.arandom (no kern.rng_pseudo on the PS4).
    auto* bytes=static_cast<unsigned char*>(output);
    for (std::size_t done=0;done<length;) {
        const std::size_t chunk=length-done<256 ? length-done : 256;
        if (getentropy(bytes+done,chunk)!=0) {wipe(output,length);return false;}
        done+=chunk;
    }
    return true;
#endif
    auto* destination=static_cast<unsigned char*>(output);
    std::size_t remaining=length;
    while (remaining) {
        unsigned char block[64]{};
        std::size_t received=sizeof(block);
        const auto count=remaining<sizeof(block) ? remaining : sizeof(block);
        if (sysctlbyname("kern.rng_pseudo",block,&received,nullptr,0)!=0 || received<count || received>sizeof(block)) {
            wipe(block,sizeof(block));wipe(output,length);return false;
        }
        std::memcpy(destination,block,count);wipe(block,sizeof(block));
        destination+=count;remaining-=count;
    }
    return true;
}
}
