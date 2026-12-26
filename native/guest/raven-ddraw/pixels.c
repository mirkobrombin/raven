/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The memory of surfaces, and copies between two blocks of pixels of the same format. */
#include "directdraw.h"

int format_bits(const DDPIXELFORMAT *format)
{
	if (format->dwFlags & DDPF_FOURCC)
		return format->dwFourCC == MAKEFOURCC('D', 'X', 'T', '1') ? 4 : 8;
	return (int)(format->dwFlags & DDPF_ZBUFFER ? format->dwZBufferBitDepth : format->dwRGBBitCount);
}

/* The bytes of a block of four by four pixels, or none for a format of single pixels. */
int block_bytes(const DDPIXELFORMAT *format) { return format->dwFlags & DDPF_FOURCC ? format_bits(format) * 2 : 0; }

static BOOL is(const DDPIXELFORMAT *format, DWORD bits, DWORD red, DWORD green, DWORD blue)
{
	return format->dwRGBBitCount == bits && format->dwRBitMask == red && format->dwGBitMask == green && format->dwBBitMask == blue;
}

BOOL known_format(const DDPIXELFORMAT *format)
{
	const DWORD alpha = format->dwFlags & DDPF_ALPHAPIXELS ? format->dwRGBAlphaBitMask : 0;
	if (format->dwFlags & DDPF_FOURCC)
		return (format->dwFourCC & 0xffffff) == (MAKEFOURCC('D', 'X', 'T', 0)) && format->dwFourCC >> 24 >= '1' && format->dwFourCC >> 24 <= '5';
	if (format->dwFlags & DDPF_ZBUFFER)
		return format->dwZBufferBitDepth == 16 || format->dwZBufferBitDepth == 24 || format->dwZBufferBitDepth == 32;
	if (format->dwFlags & (DDPF_LUMINANCE | DDPF_ALPHA | DDPF_BUMPDUDV))
		return format->dwRGBBitCount == 8 || format->dwRGBBitCount == 16 || format->dwRGBBitCount == 32;
	if (!(format->dwFlags & DDPF_RGB))
		return FALSE;
	if (format->dwFlags & (DDPF_PALETTEINDEXED1 | DDPF_PALETTEINDEXED2 | DDPF_PALETTEINDEXED4))
		return FALSE;
	if (format->dwFlags & DDPF_PALETTEINDEXED8)
		return format->dwRGBBitCount == 8 || format->dwRGBBitCount == 16;
	return is(format, 32, 0xff0000, 0xff00, 0xff) || is(format, 32, 0xff, 0xff00, 0xff0000) || is(format, 24, 0xff0000, 0xff00, 0xff) || is(format, 16, 0xf800, 0x7e0, 0x1f) ||
		is(format, 16, 0x7c00, 0x3e0, 0x1f) || (is(format, 16, 0xf00, 0xf0, 0xf) && alpha) || is(format, 16, 0xe0, 0x1c, 3) || is(format, 8, 0xe0, 0x1c, 3);
}

BOOL same_format(const DDPIXELFORMAT *a, const DDPIXELFORMAT *b)
{
	const DWORD kind = DDPF_FOURCC | DDPF_ZBUFFER | DDPF_PALETTEINDEXED8 | DDPF_PALETTEINDEXED4 | DDPF_PALETTEINDEXED2 | DDPF_PALETTEINDEXED1 | DDPF_LUMINANCE | DDPF_ALPHA | DDPF_BUMPDUDV;
	if ((a->dwFlags & kind) != (b->dwFlags & kind))
		return FALSE;
	if (a->dwFlags & DDPF_FOURCC)
		return a->dwFourCC == b->dwFourCC;
	if ((a->dwFlags & DDPF_ALPHAPIXELS ? a->dwRGBAlphaBitMask : 0) != (b->dwFlags & DDPF_ALPHAPIXELS ? b->dwRGBAlphaBitMask : 0))
		return FALSE;
	return a->dwRGBBitCount == b->dwRGBBitCount && (a->dwFlags & kind || (a->dwRBitMask == b->dwRBitMask && a->dwGBitMask == b->dwGBitMask && a->dwBBitMask == b->dwBBitMask));
}

HRESULT make_pixels(pixels *out, const DDPIXELFORMAT *format, int width, int height, BOOL drawable)
{
	const int bits = format_bits(format), align = sizeof(void *) == 8 ? 4 : 8;
	memset(out, 0, sizeof *out);
	if (block_bytes(format)) {
		out->pitch = (width + 3) / 4 * block_bytes(format);
		out->size = (height + 3) / 4 * out->pitch;
	} else {
		if (width > (INT_MAX / 8 - 64) / bits)
			return DDERR_OUTOFMEMORY;
		out->pitch = ((width * bits + 7) / 8 + align - 1) & -align;
		if (height > INT_MAX / out->pitch)
			return DDERR_OUTOFMEMORY;
		out->size = height * out->pitch;
	}
	if (drawable && !(format->dwFlags & (DDPF_FOURCC | DDPF_ZBUFFER)) && bits >= 8) {
		struct {
			BITMAPINFOHEADER header;
			union { RGBQUAD colors[256]; DWORD masks[3]; };
		} about = {{sizeof about.header, out->pitch * 8 / bits, -height, 1, (WORD)bits}};
		/* GDI's rows end at four bytes: a row is as wide as the pitch lets it, which a three byte pixel may not fill. */
		if (((about.header.biWidth * bits + 31) / 32) * 4 == out->pitch) {
			if (bits == 16) {
				about.header.biCompression = BI_BITFIELDS;
				about.masks[0] = format->dwRBitMask;
				about.masks[1] = format->dwGBitMask;
				about.masks[2] = format->dwBBitMask;
			}
			void *bytes = NULL;
			out->bitmap = CreateDIBSection(NULL, (BITMAPINFO *)&about, DIB_RGB_COLORS, &bytes, NULL, 0);
			out->bits = bytes;
			if (out->bitmap)
				return DD_OK;
		}
	}
	out->owned = TRUE;
	return (out->bits = grab(out->size + 16)) ? DD_OK : DDERR_OUTOFMEMORY;
}

HRESULT share_pixels(pixels *out, pixels *from)
{
	if (!from->shared && !(from->shared = grab(sizeof *from->shared)))
		return DDERR_OUTOFMEMORY;
	++*from->shared;
	*out = *from;
	/* A bitmap is in one device context at a time: the other surface draws through pixels it borrows. */
	out->dc = NULL;
	return DD_OK;
}

void drop_pixels(pixels *from)
{
	if (from->shared && (*from->shared)--) {
		if (from->dc)
			DeleteDC(from->dc);
		memset(from, 0, sizeof *from);
		return;
	}
	release(from->shared);
	if (from->dc)
		DeleteDC(from->dc);
	if (from->bitmap)
		DeleteObject(from->bitmap);
	if (from->owned)
		release(from->bits);
	memset(from, 0, sizeof *from);
}

static DWORD load(const BYTE *at, int bytes)
{
	switch (bytes) {
	case 1: return *at;
	case 2: return *(const WORD *)at;
	case 3: return *(const WORD *)at | (DWORD)at[2] << 16;
	default: return *(const DWORD *)at;
	}
}
static void store(BYTE *at, int bytes, DWORD value)
{
	switch (bytes) {
	case 1: *at = (BYTE)value; break;
	case 2: *(WORD *)at = (WORD)value; break;
	case 3:
		*(WORD *)at = (WORD)value;
		at[2] = (BYTE)(value >> 16);
		break;
	default: *(DWORD *)at = value; break;
	}
}

static BOOL in_key(const DDCOLORKEY *key, DWORD value) { return value >= key->dwColorSpaceLowValue && value <= key->dwColorSpaceHighValue; }

/* Copies the part of `target` inside `part` from the pixels of `source` that fall on it, each the nearest one. */
/* Where a row of `to` pixels starts in one of `from`, in halves of a step. */
static ULONGLONG nearest(int from, int to, int bytes) { return bytes == 3 || from == to ? 0 : from < to ? from : 2 * (ULONGLONG)((from + to) / 2 - 1); }

void copy_pixels(const picture *to, const RECT *target, const picture *from, const RECT *source, const RECT *part, const copy_rule *rule)
{
	const int block = block_bytes(to->format), bytes = block ? block : format_bits(to->format) / 8, side = block ? 4 : 1;
	const int wide = target->right - target->left, high = target->bottom - target->top, from_wide = source->right - source->left, from_high = source->bottom - source->top;
	/* A pixel comes from the one whose middle is nearest when it grows. The ways to shrink it, and to copy pixels of three bytes, are Windows' own. */
	const ULONGLONG start_wide = nearest(from_wide, wide, bytes), start_high = nearest(from_high, high, bytes);
	const BOOL plain = !rule->by_source && !rule->by_target && !rule->mirror && from_wide == wide;
	const int left = part->left / side, right = (part->right + side - 1) / side;
	const int height = part->bottom - part->top;
	/* A surface over itself is copied from the far end when the source lies above the target. */
	const BOOL same = to->bits == from->bits, upwards = same && target->top > source->top;
	/* A row over itself, or one that is stretched from itself, is read whole first. */
	BYTE *const line = same && !plain ? grab((SIZE_T)from->width * bytes) : NULL;
	for (int row = 0; row < height; row += side) {
		const int y = part->top + (upwards ? height - 1 - row : row);
		int at = (int)(((ULONGLONG)(y - target->top) * 2 * from_high + start_high) / (2 * (ULONGLONG)high));
		if (rule->flip)
			at = from_high - 1 - at;
		BYTE *const out = (BYTE *)to->bits + y / side * to->pitch;
		const BYTE *in = from->bits + (source->top + at) / side * from->pitch;
		if (plain) {
			memmove(out + left * bytes, in + ((source->left - target->left) / side + left) * bytes, (SIZE_T)(right - left) * bytes);
			continue;
		}
		if (line)
			in = memcpy(line, in, (SIZE_T)from->width * bytes);
		/* Counted on without a division for each. */
		const ULONGLONG twice_wide = 2 * (ULONGLONG)wide, first = (ULONGLONG)(part->left - target->left) * 2 * from_wide + start_wide;
		int next = (int)(first / twice_wide);
		ULONGLONG rest = first % twice_wide;
		for (int x = part->left; x < part->right; ++x) {
			int column = next;
			for (rest += 2 * (ULONGLONG)from_wide; rest >= twice_wide; rest -= twice_wide)
				++next;
			if (rule->mirror)
				column = from_wide - 1 - column;
			const DWORD value = load(in + (source->left + column) * bytes, bytes);
			if (rule->by_source && in_key(&rule->source, value))
				continue;
			if (rule->by_target && !in_key(&rule->target, load(out + x * bytes, bytes)))
				continue;
			store(out + x * bytes, bytes, value);
		}
	}
	release(line);
}

/* Sets the bits of `mask` of every pixel of the part. */
void fill_pixels(const picture *to, const RECT *part, DWORD value, DWORD mask)
{
	const int bytes = format_bits(to->format) / 8;
	const DWORD all = bytes == 4 ? ~0U : (1U << bytes * 8) - 1;
	const int count = part->right - part->left;
	if (part->bottom <= part->top || count <= 0)
		return;
	BYTE *const first = (BYTE *)to->bits + part->top * to->pitch + part->left * bytes;
	if ((mask & all) != all) {
		for (int y = part->top; y < part->bottom; ++y)
			for (int x = 0; x < count; ++x) {
				BYTE *const at = (BYTE *)to->bits + y * to->pitch + (part->left + x) * bytes;
				store(at, bytes, (load(at, bytes) & ~mask) | (value & mask));
			}
		return;
	}
	for (int x = 0; x < count; ++x)
		store(first + x * bytes, bytes, value);
	for (int y = part->top + 1; y < part->bottom; ++y)
		memcpy(first + (y - part->top) * to->pitch, first, (SIZE_T)count * bytes);
}
