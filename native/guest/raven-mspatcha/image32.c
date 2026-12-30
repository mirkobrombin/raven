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

static int parse(struct image *image, unsigned char *data, size_t size)
{
	memset(image, 0, sizeof(*image));
	image->source = image->target = data;
	image->size = image->budget = size;
	if (size < 64 || data[0] != 'M' || data[1] != 'Z')
		return 0;
	size_t header = get_32(data + 60);
	if (header > size || size - header < 24 + 96 || memcmp(data + header, "PE\0\0", 4))
		return 0;
	size_t optional_size = get_16(data + header + 20);
	image->stamp = header + 8;
	image->optional = header + 24;
	image->section_count = get_16(data + header + 6);
	if (optional_size < 96 || optional_size > size - image->optional || get_16(data + image->optional) != 0x10b ||
	    !image->section_count || image->section_count > sections_limit)
		return 0;
	size_t table = image->optional + optional_size;
	if (image->section_count > (size - table) / 40)
		return 0;
	image->base = get_32(data + image->optional + 28);
	image->image_size = get_32(data + image->optional + 56);
	uint32_t directories = get_32(data + image->optional + 92);
	image->directory_count = directories < (optional_size - 96) / 8 ? directories : (unsigned)((optional_size - 96) / 8);
	for (unsigned index = 0; index < image->section_count; index++) {
		const unsigned char *entry = data + table + 40 * index;
		image->sections[index] = (struct section){ get_32(entry + 8), get_32(entry + 12), get_32(entry + 16), get_32(entry + 20),
			get_32(entry + 36) };
		if (image->sections[index].raw_size && (image->sections[index].raw > size ||
			image->sections[index].raw_size > size - image->sections[index].raw))
			return 0;
	}
	return 1;
}

static const struct section *section_at(const struct image *image, uint32_t rva)
{
	for (unsigned index = 0; index < image->section_count; index++)
		if (rva >= image->sections[index].rva && rva - image->sections[index].rva < image->sections[index].raw_size)
			return &image->sections[index];
	return NULL;
}

/* Where length bytes at an RVA are in the file, or nowhere. */
static size_t locate(const struct image *image, uint32_t rva, size_t length)
{
	const struct section *section = section_at(image, rva);
	size_t offset = section ? section->raw + (size_t)(rva - section->rva) : rva < image->sections[0].rva ? rva : nowhere;
	return offset <= image->size && length <= image->size - offset ? offset : nowhere;
}

/* The file offset of a data directory's contents, or nowhere when the image has none. */
static size_t directory(const struct image *image, unsigned index, uint32_t *rva, uint32_t *size)
{
	if (index >= image->directory_count)
		return nowhere;
	const unsigned char *entry = image->source + image->optional + 96 + 8 * index;
	*rva = get_32(entry);
	*size = get_32(entry + 4);
	return *size ? locate(image, *rva, 1) : nowhere;
}

static int by_value(const void *left, const void *right)
{
	uint32_t a = *(const uint32_t *)left, b = *(const uint32_t *)right;
	return a < b ? -1 : a > b;
}

/* Lists where the relocation table says the image holds 32-bit addresses. */
static enum image32_status read_sites(struct image *image)
{
	uint32_t rva, size;
	size_t at = directory(image, directory_relocation, &rva, &size);
	if (at == nowhere)
		return image32_done;
	size_t end = size < image->size - at ? at + size : image->size;
	image->sites = malloc((end - at) / 2 * sizeof(*image->sites) + 1);
	if (!image->sites)
		return image32_no_memory;
	while (end - at >= 8) {
		uint32_t page = get_32(image->source + at), block = get_32(image->source + at + 4);
		if (block < 8 || block > end - at)
			break;
		for (size_t entry = at + 8; entry + 2 <= at + block; entry += 2) {
			unsigned value = get_16(image->source + entry);
			if (value >> 12 == relocation_highlow)
				image->sites[image->site_count++] = page + (value & 0xfff);
		}
		at += block;
	}
	qsort(image->sites, image->site_count, sizeof(image->sites[0]), by_value);
	return image32_done;
}

/* Whether any of the length bytes at an RVA belongs to a relocated address. */
static int relocated(const struct image *image, uint32_t rva, uint32_t length)
{
	uint32_t first = rva < 3 ? 0 : rva - 3;
	size_t low = 0, high = image->site_count;
	while (low < high) {
		size_t middle = low + (high - low) / 2;
		if (image->sites[middle] < first)
			low = middle + 1;
		else
			high = middle;
	}
	return low < image->site_count && image->sites[low] < (uint64_t)rva + length;
}

/* The sum of the file's 16-bit words with the carries added back, plus the file's size. */
static uint32_t checksum(const unsigned char *data, size_t size)
{
	uint32_t sum = 0;
	for (size_t at = 0; at + 1 < size; at += 2) {
		sum += get_16(data + at);
		sum = (sum & 0xffff) + (sum >> 16);
	}
	if (size & 1)
		sum += data[size - 1];
	sum = (sum & 0xffff) + (sum >> 16);
	return sum + (uint32_t)size;
}

enum image32_status image32_normalize(unsigned char *data, size_t size, uint32_t base, uint32_t stamp, int with_checksum)
{
	struct image image;
	if (!parse(&image, data, size))
		return image32_foreign;
	if (base != image.base) {
		enum image32_status status = read_sites(&image);
		if (status != image32_done)
			return status;
		for (size_t index = 0; index < image.site_count; index++) {
			size_t at = locate(&image, image.sites[index], 4);
			/* A site listed twice still moves once. */
			if (at != nowhere && (!index || image.sites[index] != image.sites[index - 1]))
				put_32(data + at, get_32(data + at) + base - image.base);
		}
		free(image.sites);
	}
	put_32(data + image.optional + 28, base);
	put_32(data + image.stamp, stamp);
	put_32(data + image.optional + 64, 0);
	if (with_checksum)
		put_32(data + image.optional + 64, checksum(data, size));
	return image32_done;
}

static uint32_t moved(const struct image *image, uint32_t rva)
{
	size_t low = 0, high = image->rift_count;
	while (low < high) {
		size_t middle = low + (high - low) / 2;
		if (image->rifts[middle].old_rva <= rva)
			low = middle + 1;
		else
			high = middle;
	}
	return low ? rva + image->rifts[low - 1].new_rva - image->rifts[low - 1].old_rva : rva;
}

/* Moves the RVA stored at a file offset; zero stands for none. */
static void move_at(struct image *image, size_t at)
{
	uint32_t rva = get_32(image->source + at);
	if (rva)
		put_32(image->target + at, moved(image, rva));
}

static void move_addresses(struct image *image)
{
	for (size_t index = 0; index < image->site_count; index++) {
		size_t at = locate(image, image->sites[index], 4);
		if (at == nowhere)
			continue;
		uint32_t rva = get_32(image->source + at) - image->base;
		if (rva < image->image_size)
			put_32(image->target + at, moved(image, rva) + image->base);
	}
}

/* An import by name is the RVA of its name; one by number has the high bit set. */
static void move_thunks(struct image *image, uint32_t rva)
{
	for (size_t at; rva && (at = locate(image, rva, 4)) != nowhere && image->budget; rva += 4, image->budget--) {
		uint32_t value = get_32(image->source + at);
		if (!value)
			return;
		if (!(value >> 31))
			move_at(image, at);
	}
}

static void move_imports(struct image *image)
{
	uint32_t rva, size;
	if (directory(image, directory_import, &rva, &size) == nowhere)
		return;
	for (size_t at; (at = locate(image, rva, 20)) != nowhere && get_32(image->source + at + 12) && image->budget; rva += 20, image->budget--) {
		uint32_t names = get_32(image->source + at), addresses = get_32(image->source + at + 16);
		move_thunks(image, names);
		if (addresses != names)
			move_thunks(image, addresses);
		move_at(image, at);
		move_at(image, at + 12);
		move_at(image, at + 16);
	}
}

static void move_table(struct image *image, uint32_t rva, uint32_t count)
{
	for (size_t at; count && (at = locate(image, rva, 4)) != nowhere; rva += 4, count--)
		move_at(image, at);
}

static void move_exports(struct image *image)
{
	uint32_t rva, size;
	if (directory(image, directory_export, &rva, &size) == nowhere)
		return;
	size_t at = locate(image, rva, 40);
	if (at == nowhere)
		return;
	const unsigned char *exports = image->source + at;
	move_at(image, at + 12);
	move_table(image, rva + 28, 3);
	move_table(image, get_32(exports + 28), get_32(exports + 20));
	move_table(image, get_32(exports + 32), get_32(exports + 24));
}

/* Offsets in the resource tree count from its start, which moves too; the high bit tells names and directories from the rest. */
static uint32_t moved_offset(const struct image *image, uint32_t root, uint32_t value)
{
	return (value & 0x80000000u) | ((moved(image, root + (value & 0x7fffffff)) - moved(image, root)) & 0x7fffffff);
}

static void move_resources(struct image *image, uint32_t root, uint32_t offset, int depth)
{
	size_t at = locate(image, root + offset, 16);
	if (at == nowhere || depth == resource_depth_limit)
		return;
	unsigned count = get_16(image->source + at + 12) + get_16(image->source + at + 14);
	for (unsigned index = 0; index < count && image->budget; index++, image->budget--) {
		size_t entry = locate(image, root + offset + 16 + 8 * index, 8);
		if (entry == nowhere)
			return;
		uint32_t name = get_32(image->source + entry), child = get_32(image->source + entry + 4);
		if (name >> 31)
			put_32(image->target + entry, moved_offset(image, root, name));
		put_32(image->target + entry + 4, moved_offset(image, root, child));
		if (child >> 31) {
			move_resources(image, root, child & 0x7fffffff, depth + 1);
		} else {
			size_t data = locate(image, root + child, 4);
			if (data != nowhere)
				move_at(image, data);
		}
	}
}

static int executable(const struct image *image, uint32_t rva)
{
	for (unsigned index = 0; index < image->section_count; index++)
		if ((image->sections[index].flags & section_executable) && rva >= image->sections[index].rva &&
		    rva - image->sections[index].rva < image->sections[index].virtual_size)
			return 1;
	return 0;
}

static int fits_byte(uint32_t distance)
{
	return distance + 128 < 256;
}

/* Calls and long jumps between executable sections, found byte by byte. What overlaps a relocated address or leads into one is not a
   branch; a jump that fits one byte before or after the move is left as it is. */
static void move_branches(struct image *image, const struct section *section)
{
	const unsigned char *code = image->source + section->raw;
	uint32_t size = section->virtual_size < section->raw_size ? section->virtual_size : section->raw_size;
	for (uint32_t at = 0; size > 4 && at < size - 4; at++) {
		uint32_t opcode = code[at] == 0xe8 || code[at] == 0xe9 ? 1 : 0;
		if (code[at] == 0x0f && (code[at + 1] & 0xf0) == 0x80 && at + 1 < size - 4)
			opcode = 2;
		if (!opcode)
			continue;
		uint32_t operand = section->rva + at + opcode, old = get_32(code + at + opcode), target = operand + 4 + old;
		if (!executable(image, target) || relocated(image, operand, 4) || relocated(image, target, 1))
			continue;
		uint32_t distance = moved(image, target) - moved(image, operand + 4);
		if (code[at] == 0xe8 || (!fits_byte(old) && !fits_byte(distance)))
			put_32(image->target + section->raw + at + opcode, distance);
		at += opcode + 3;
	}
}

/* The relocation table written again in the order of the new addresses, over what follows it in its section when it grew. */
static enum image32_status rebuild_relocations(struct image *image)
{
	uint32_t rva, size;
	size_t at = directory(image, directory_relocation, &rva, &size);
	const struct section *section = at == nowhere ? NULL : section_at(image, rva);
	if (!section)
		return image32_done;
	for (size_t index = 0; index < image->site_count; index++)
		image->sites[index] = moved(image, image->sites[index]);
	qsort(image->sites, image->site_count, sizeof(image->sites[0]), by_value);
	/* At worst every site is alone in its page: a header of eight bytes, the entry and its padding. */
	unsigned char *table = calloc(image->site_count + 1, 12);
	if (!table)
		return image32_no_memory;
	size_t used = 0;
	for (size_t index = 0; index < image->site_count;) {
		uint32_t page = image->sites[index] >> 12;
		unsigned char *block = table + used;
		size_t length = 8;
		for (; index < image->site_count && image->sites[index] >> 12 == page; index++, length += 2) {
			unsigned entry = relocation_highlow << 12 | (image->sites[index] & 0xfff);
			block[length] = (unsigned char)entry;
			block[length + 1] = (unsigned char)(entry >> 8);
		}
		length = (length + 3) & ~(size_t)3;
		put_32(block, page << 12);
		put_32(block + 4, (uint32_t)length);
		used += length;
	}
	size_t room = section->raw + (size_t)section->raw_size - at;
	if (size > used)
		memset(image->target + at, 0, size < room ? size : room);
	memcpy(image->target + at, table, used < room ? used : room);
	free(table);
	return image32_done;
}

enum image32_status image32_rewrite(unsigned char *data, size_t size, const struct image32_rift *rifts, size_t count)
{
	struct image image;
	if (!parse(&image, data, size))
		return image32_foreign;
	unsigned char *source = malloc(size);
	if (!source)
		return image32_no_memory;
	memcpy(source, data, size);
	image.source = source;
	image.rifts = rifts;
	image.rift_count = count;
	enum image32_status status = read_sites(&image);
	if (status == image32_done) {
		uint32_t root, length;
		move_addresses(&image);
		move_imports(&image);
		move_exports(&image);
		if (directory(&image, directory_resource, &root, &length) != nowhere)
			move_resources(&image, root, 0, 0);
		for (unsigned index = 0; index < image.section_count; index++)
			if (image.sections[index].raw_size && (image.sections[index].flags & section_executable))
				move_branches(&image, &image.sections[index]);
		status = rebuild_relocations(&image);
	}
	free(image.sites);
	free(source);
	return status;
}
