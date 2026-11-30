/* usrsctp on the PS4 (OpenOrbis musl headers with FreeBSD values, no FreeBSD system headers).
 * Forced into every usrsctp file by ps4/build-deps.sh. */
#ifndef PS4_USRSCTP_COMPAT_H
#define PS4_USRSCTP_COMPAT_H
#include <stddef.h>
/* <sys/mutex.h>: a kernel lock type the userspace structures embed but never use. */
struct mtx { void *opaque[4]; };
/* <machine/param.h> */
#ifndef _ALIGNBYTES
#define _ALIGNBYTES (sizeof(long) - 1)
#endif
#ifndef _ALIGN
#define _ALIGN(p) (((unsigned long)(p) + _ALIGNBYTES) & ~_ALIGNBYTES)
#endif
/* Supplied by the app (src/platform/ps4/ps4_platform.c). */
int timingsafe_bcmp(const void *, const void *, size_t);
void arc4random_buf(void *, size_t);
#endif
