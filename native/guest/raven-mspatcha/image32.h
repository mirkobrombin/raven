#ifndef RAVEN_MSPATCHA_IMAGE32_H
#define RAVEN_MSPATCHA_IMAGE32_H

#include <stddef.h>
#include <stdint.h>

/* From old_rva on, up to the next rift, the new file has the old one's contents at new_rva. */
struct image32_rift
{
	uint32_t old_rva, new_rva;
};

enum image32_status
{
	image32_done,
	/* Not a 32-bit executable, or one whose headers do not hold together. */
	image32_foreign,
	image32_no_memory,
};

/* Gives an image, in place, the base address and time stamp of the new file and the checksum that follows from them. */
enum image32_status image32_normalize(unsigned char *image, size_t size, uint32_t base, uint32_t stamp, int with_checksum);

/* Moves the addresses in an image, in place, to where the new file has them. The rifts are in the order of their old RVA. */
enum image32_status image32_rewrite(unsigned char *image, size_t size, const struct image32_rift *rifts, size_t count);

#endif
