#pragma once

#include <malloc.h>

// Lets the C library keep what a graphics driver frees, for its next frame. A driver takes and frees megabytes for every frame, and the
// C library's own settings give them back to the kernel each time, which then clears the same pages again one fault after another.
// Blocks below 32 MiB, the most it takes, stay in its heaps, and a heap returns its free end past 256 MiB alone.
static inline void keep_driver_memory(void)
{
#ifdef __GLIBC__
	mallopt(M_MMAP_THRESHOLD, 32 * 1024 * 1024);
	mallopt(M_TRIM_THRESHOLD, 256 * 1024 * 1024);
#endif
}
