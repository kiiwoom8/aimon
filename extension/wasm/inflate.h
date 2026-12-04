/* inflate.h - a small zlib (RFC 1950) reader for the motion pack's blocks: the browser build has no zlib, and the pack's
   blocks are plain zlib streams (docs/SPECIES.md 8, tools/repack_tailmon_z.py). */
#ifndef AIMON_INFLATE_H
#define AIMON_INFLATE_H
#include <stddef.h>

/* Decompresses the zlib stream src[0..n) into exactly dst_len bytes at dst. Returns 1 when the stream is valid and
   produced exactly dst_len bytes (the Adler-32 is not checked: the pack's sha256 is), else 0. */
int aimon_zlib_exact(const void *src, size_t n, void *dst, size_t dst_len);
#endif
