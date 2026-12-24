#include <windows.h>
#include <fontsub.h>

/* A font of five glyphs is cut down to one character whose glyph is made of another. The exit code is the line of the first check that
 * failed. */
#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

enum { GLYPHS = 5, OUTLINE = 16, TABLES = 6, HEADER = 12 + TABLES * 16, HEAD = 54, MAXP = 6, LOCA = (GLYPHS + 1) * 2, GLYF = GLYPHS * OUTLINE, CMAP = 12 + 32, DSIG = 8 };

static BYTE font[1024];
static DWORD font_size, tables;

static void put16(BYTE *at, DWORD value) { at[0] = (BYTE)(value >> 8); at[1] = (BYTE)value; }
static void put32(BYTE *at, DWORD value) { put16(at, value >> 16); put16(at + 2, value); }
static DWORD get16(const BYTE *at) { return at[0] << 8 | at[1]; }
static DWORD get32(const BYTE *at) { return get16(at) << 16 | get16(at + 2); }

static void *__cdecl allocate(size_t size) { return HeapAlloc(GetProcessHeap(), 0, size); }
static void *__cdecl reallocate(void *old, size_t size) { return old ? HeapReAlloc(GetProcessHeap(), 0, old, size) : allocate(size); }
static void __cdecl release(void *old) { HeapFree(GetProcessHeap(), 0, old); }

static BYTE *add_table(const char *tag, DWORD size)
{
	BYTE *const entry = font + 12 + tables++ * 16, *const at = font + font_size;
	int index;
	for (index = 0; index < 4; ++index)
		entry[index] = (BYTE)tag[index];
	put32(entry + 8, font_size);
	put32(entry + 12, size);
	font_size += (size + 3) & ~3u;
	return at;
}

/* The letters A to D are the glyphs 1 to 4, and C is made of B. */
static void make_font(void)
{
	BYTE *at;
	int index;
	put32(font, 0x00010000);
	put16(font + 4, TABLES);
	font_size = HEADER;
	add_table("DSIG", DSIG);
	at = add_table("cmap", CMAP);
	put16(at + 2, 1);
	put16(at + 4, 3);
	put16(at + 6, 1);
	put32(at + 8, 12);
	at += 12;
	put16(at, 4);
	put16(at + 2, 32);
	put16(at + 6, 4);
	put16(at + 14, 'D');
	put16(at + 16, 0xffff);
	put16(at + 20, 'A');
	put16(at + 22, 0xffff);
	put16(at + 24, 1 - 'A');
	put16(at + 26, 1);
	at = add_table("glyf", GLYF);
	for (index = 0; index < GLYF; ++index)
		at[index] = (BYTE)(index / OUTLINE + 1);
	at += 3 * OUTLINE;
	put16(at, 0xffff);
	put16(at + 10, 0);
	put16(at + 12, 2);
	at = add_table("head", HEAD);
	put32(at + 8, 0x12345678);
	at = add_table("loca", LOCA);
	for (index = 0; index <= GLYPHS; ++index)
		put16(at + index * 2, index * OUTLINE / 2);
	at = add_table("maxp", MAXP);
	put16(at + 4, GLYPHS);
}

static const BYTE *table(const BYTE *bytes, const char *tag, DWORD *size)
{
	DWORD index;
	for (index = 0; index < get16(bytes + 4); ++index) {
		const BYTE *const entry = bytes + 12 + index * 16;
		if (entry[0] == tag[0] && entry[1] == tag[1] && entry[2] == tag[2] && entry[3] == tag[3]) {
			*size = get32(entry + 12);
			return bytes + get32(entry + 8);
		}
	}
	return NULL;
}

static int check_kept(const BYTE *made, ULONG size, unsigned kept)
{
	DWORD loca_size, glyf_size, some, index, sum = 0, outlines = 0;
	const BYTE *const loca = table(made, "loca", &loca_size), *const glyf = table(made, "glyf", &glyf_size);
	CHECK(loca && glyf && loca_size == LOCA && !table(made, "DSIG", &some) && table(made, "cmap", &some) && some == CMAP);
	for (index = 0; index < GLYPHS; ++index) {
		const DWORD from = get16(loca + index * 2) * 2, to = get16(loca + index * 2 + 2) * 2;
		CHECK(to - from == (kept >> index & 1 ? OUTLINE : 0));
		CHECK(from == to || glyf[from + 15] == index + 1);
		outlines += to - from;
	}
	CHECK(glyf_size == outlines);
	for (index = 0; index < size; index += 4)
		sum += get32(made + index);
	CHECK(sum == 0xb1b0afba);
	return 0;
}

int raven_entry(void)
{
	static const unsigned short letter[] = {'C'}, glyph[] = {4};
	const unsigned short flags = TTFCFP_FLAGS_SUBSET;
	unsigned char *made = NULL, *again = NULL;
	ULONG size = 0, written = 0;
	int failed;
	make_font();
	CHECK(CreateFontPackage(font, font_size, &made, &size, &written, flags, 0, TTFCFP_SUBSET, 0, TTFCFP_MS_PLATFORMID, TTFCFP_UNICODE_CHAR_SET,
		letter, 1, allocate, reallocate, release, NULL) == 0);
	CHECK(made && written && written <= size && written < font_size);
	if ((failed = check_kept(made, written, 1 << 0 | 1 << 2 | 1 << 3)))
		return failed;
	/* What was made is a font, to be cut down again. */
	CHECK(CreateFontPackage(made, written, &again, &size, &written, flags | TTFCFP_FLAGS_GLYPHLIST, 0, TTFCFP_SUBSET, 0, TTFCFP_MS_PLATFORMID,
		TTFCFP_UNICODE_CHAR_SET, glyph, 1, allocate, reallocate, release, NULL) == 0);
	if ((failed = check_kept(again, written, 1 << 0)))
		return failed;
	release(made);
	release(again);
	CHECK(CreateFontPackage(font, font_size, &made, &size, &written, 0, 0, TTFCFP_SUBSET, 0, TTFCFP_MS_PLATFORMID, TTFCFP_UNICODE_CHAR_SET,
		NULL, 0, allocate, reallocate, release, NULL) == 0);
	if ((failed = check_kept(made, written, (1 << GLYPHS) - 1)))
		return failed;
	release(made);
	CHECK(CreateFontPackage(font, 40, &made, &size, &written, flags, 0, TTFCFP_SUBSET, 0, TTFCFP_MS_PLATFORMID, TTFCFP_UNICODE_CHAR_SET,
		letter, 1, allocate, reallocate, release, NULL) != 0);
	return 0;
}
