/* What the maker of a PA19 patch does to an old 32-bit executable before comparing it with the new one, so that code which only moved
   compares equal: the image takes the new file's base and time stamp, then every address in it that the rifts cover is moved. The
   decoder has to rebuild the same bytes, since the stream refers back to them. */

#include <stdlib.h>
#include <string.h>

#include "image32.h"

enum {
	sections_limit = 96,
	section_executable = 0x20000000,
	relocation_highlow = 3,
	directory_export = 0,
	directory_import = 1,
	directory_resource = 2,
	directory_relocation = 5,
	resource_depth_limit = 8,
};

static const size_t nowhere = SIZE_MAX;

struct section
{
	uint32_t virtual_size, rva, raw_size, raw, flags;
};

struct image
{
	/* Everything is read from source; what is moved is written to target. */
	const unsigned char *source;
	unsigned char *target;
	size_t size, stamp, optional;
	uint32_t base, image_size;
	unsigned directory_count, section_count;
	struct section sections[sections_limit];
	const struct image32_rift *rifts;
	size_t rift_count;
	/* The sites of the 32-bit relocations, ascending. */
	uint32_t *sites;
	size_t site_count;
	/* Entries left to visit: tables that share their entries could otherwise be walked without end. */
	size_t budget;
};

static uint16_t get_16(const unsigned char *at)
{
	return (uint16_t)(at[0] | at[1] << 8);
}

static uint32_t get_32(const unsigned char *at)
{
	return at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24;
}

static void put_32(unsigned char *at, uint32_t value)
{
	for (int index = 0; index < 4; index++)
		at[index] = (unsigned char)(value >> (8 * index));
}
