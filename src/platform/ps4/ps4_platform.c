// SPDX-License-Identifier: GPL-3.0-or-later
// PS4 versions of the PS5 port's platform shims (ps5_sockets.c, console_curl.c, stream_compat.c).
//
// The PS4 build runs on the ps4-kit runtime and the OpenOrbis C library, which already give the
// app BSD sockets and a name resolver (the kit wraps getaddrinfo onto libSceNet's), so the PS5's
// sceNet adapters reduce to the C library's own calls here.
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <curl/curl.h>

#define MBEDTLS_ALLOW_PRIVATE_ACCESS
#include <mbedtls/timing.h>

#include "../../app_storage.h"
#include "../console_curl.h"
#include "address.h"

extern unsigned long long sceKernelGetProcessTime(void);

// --- libpeer's socket hooks (vendor/libpeer/src/socket.c, ports.c) -------------------------------

int ps5_socket_close(int socket_id) { return close(socket_id); }

int ps5_socket_select(int count, fd_set* reading, fd_set* writing, fd_set* failing, struct timeval* timeout)
{
    return select(count, reading, writing, failing, timeout);
}

int ps5_socket_fcntl(int socket_id, int command, ...)
{
    va_list args;
    va_start(args, command);
    const int value = va_arg(args, int);
    va_end(args);
    return fcntl(socket_id, command, value);
}

int ps5_socket_ioctl(int socket_id, unsigned long request, ...)
{
    va_list args;
    va_start(args, request);
    void* value = va_arg(args, void*);
    va_end(args);
    return ioctl(socket_id, request, value);
}

// --- curl ---------------------------------------------------------------------------------------

const char* console_curl_ca_file(void) { return OPENNOW_CACERT_PATH; }

int console_curl_nonblocking(int socket)
{
    const int flags = fcntl(socket, F_GETFL, 0);
    if (flags < 0)
        return -1;
    return fcntl(socket, F_SETFL, flags | O_NONBLOCK) < 0 ? -1 : 0;
}

void console_curl_setup(CURL* easy)
{
    curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(easy, CURLOPT_CAINFO, console_curl_ca_file());
    // The kit's curl resolves through its getaddrinfo wrapper (libSceNet), IPv4 only.
    curl_easy_setopt(easy, CURLOPT_IPRESOLVE, (long)CURL_IPRESOLVE_V4);
}

// --- mbedTLS: DTLS timers (no MBEDTLS_TIMING_C). Its entropy (mbedtls_hardware_poll) and usrsctp's
// arc4random_buf are stream.cpp's, on opennow::randomBytes (random.cpp: getentropy on the PS4).

void mbedtls_timing_set_delay(void* data, uint32_t intermediate, uint32_t final)
{
    mbedtls_timing_delay_context* c = data;
    const uint64_t now = sceKernelGetProcessTime() / 1000;
    memcpy(c->timer.opaque, &now, sizeof(now));
    c->int_ms = intermediate;
    c->fin_ms = final;
}

int mbedtls_timing_get_delay(void* data)
{
    mbedtls_timing_delay_context* c = data;
    if (!c->fin_ms)
        return -1;
    uint64_t start;
    memcpy(&start, c->timer.opaque, sizeof(start));
    const uint64_t elapsed = sceKernelGetProcessTime() / 1000 - start;
    return elapsed >= c->fin_ms ? 2 : elapsed >= c->int_ms ? 1 : 0;
}

// --- usrsctp (built against ps4/usrsctp-compat/ps4_usrsctp_compat.h) ------------------------------

int timingsafe_bcmp(const void* left, const void* right, size_t size)
{
    const volatile unsigned char* a = left;
    const volatile unsigned char* b = right;
    unsigned char difference = 0;
    while (size--)
        difference |= *a++ ^ *b++;
    return difference != 0;
}

// --- FFmpeg -------------------------------------------------------------------------------------

// The kit's minimal FFmpeg 7.1 build leaves out libavcodec/aom_film_grain.o, but the H.264 SEI
// parser still calls this; its parser lives in the same missing object, so nothing is ever
// allocated to free (ps4-kit notes, God of War v00.10).
struct AVFilmGrainAFGS1Params;
__attribute__((weak)) void ff_aom_uninit_film_grain_params(struct AVFilmGrainAFGS1Params* params)
{
    (void)params;
}

// --- demo_renderer.cpp's allocation probe (the PS5 build's tooling/native/app_cpp_runtime.cpp) ---

_Bool ps5ObserveOwnedAllocation(const void* address)
{
    __asm__ volatile("" : : "r"(address) : "memory");
    return address != NULL;
}

// --- libpeer ------------------------------------------------------------------------------------

// GeForce NOW's ICE candidates are routable addresses, never LAN mDNS names.
int mdns_resolve_addr(const char* name, Address* address)
{
    (void)name;
    (void)address;
    return -1;
}
