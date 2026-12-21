/* Random bytes for keys, salts and nonces. Kernel 3.0 has no getrandom(), so
 * /dev/urandom it is; a short read is an error, never a silently zeroed key or
 * a repeated nonce. Returns 0 only when all n bytes were filled. */
#ifndef ALM_RAND_H
#define ALM_RAND_H

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <unistd.h>

static inline int alm_random(void *p, size_t n) {
  int f = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
  if (f < 0) return -1;
  size_t got = 0;
  while (got < n) {
    ssize_t r = read(f, (char *)p + got, n - got);
    if (r < 0 && errno == EINTR) continue;
    if (r <= 0) break;
    got += (size_t)r;
  }
  close(f);
  return got == n ? 0 : -1;
}

#endif
