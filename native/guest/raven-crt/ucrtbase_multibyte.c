/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The rest of the multibyte strings: the classes of double byte characters, the Japanese conversions, and the copies, counts and
 * comparisons by characters and by bytes. Included by ucrtbase.c after the parts it takes its helpers from. */

/* ---- classes ---- */

static int mb_japanese(void) { return _getmbcp() == 932; }

/* Whether a byte can be the second of a character, by the ranges of the four double byte code pages. */
static int mb_trail(unsigned c)
{
	switch (_getmbcp()) {
	case 932: return (c >= 0x40 && c <= 0x7e) || (c >= 0x80 && c <= 0xfc);
	case 936: return (c >= 0x40 && c <= 0x7e) || (c >= 0x80 && c <= 0xfe);
	case 949: return (c >= 0x41 && c <= 0x5a) || (c >= 0x61 && c <= 0x7a) || (c >= 0x81 && c <= 0xfe);
	case 950: return (c >= 0x40 && c <= 0x7e) || (c >= 0xa1 && c <= 0xfe);
	default: return 0;
	}
}

static int mb_legal(unsigned code) { return code > 0xff && code <= 0xffff && mb_lead((unsigned char)(code >> 8)) && mb_trail(code & 0xff); }
static int mb_within(unsigned code, unsigned first, unsigned last) { return mb_japanese() && mb_legal(code) && code >= first && code <= last; }

OWN(int, _ismbbtrail)(unsigned c) { return mb_trail(c & 0xff); }
OWN(int, _ismbbkana)(unsigned c) { return mb_japanese() && c >= 0xa1 && c <= 0xdf; }
OWN(int, _ismbclegal)(unsigned code) { return mb_legal(code); }
/* The classes of a character: the bits of a single byte's, and of a double byte one those the system gives it. */
static int mb_classes(unsigned code, unsigned mask)
{
	if (code <= 0xff)
		return raven_crt__pctype[code] & mask;
	const unsigned char bytes[2] = {(unsigned char)(code >> 8), (unsigned char)code};
	WCHAR letters[2];
	WORD classes[2];
	if (!mb_legal(code))
		return 0;
	const int count = MultiByteToWideChar((unsigned)_getmbcp(), MB_ERR_INVALID_CHARS, (const char *)bytes, 2, letters, 2);
	return count == 1 && GetStringTypeW(CT_CTYPE1, letters, 1, classes) && (classes[0] & mask) != 0;
}

CRT int _ismbcalpha(unsigned code) { return mb_classes(code, 0x103) != 0; }
CRT int _ismbcdigit(unsigned code) { return mb_classes(code, 4); }
CRT int _ismbcalnum(unsigned code) { return mb_classes(code, 0x107) != 0; }
CRT int _ismbcspace(unsigned code) { return mb_classes(code, 8); }
CRT int _ismbcprint(unsigned code) { return code > 0xff ? mb_legal(code) : mb_classes(code, 0x157); }
OWN(int, _ismbcgraph)(unsigned code) { return code > 0xff ? mb_legal(code) : mb_classes(code, 0x117); }
OWN(int, _ismbcpunct)(unsigned code) { return mb_classes(code, 0x10); }
OWN(int, _ismbclower)(unsigned code) { return mb_classes(code, 2); }
OWN(int, _ismbcupper)(unsigned code) { return mb_classes(code, 1); }
CRT int _ismbblead(unsigned c) { return mb_lead((unsigned char)c); }
OWN(int, _ismbchira)(unsigned code) { return mb_within(code, 0x829f, 0x82f1); }
OWN(int, _ismbckata)(unsigned code) { return mb_within(code, 0x8340, 0x8396); }
OWN(int, _ismbcsymbol)(unsigned code) { return mb_within(code, 0x8141, 0x81ac); }
/* The symbols, and the two levels of the Japanese standard's ideographs. */
OWN(int, _ismbcl0)(unsigned code) { return mb_within(code, 0x8140, 0x889e); }
OWN(int, _ismbcl1)(unsigned code) { return mb_within(code, 0x889f, 0x9872); }
OWN(int, _ismbcl2)(unsigned code) { return mb_within(code, 0x989f, 0xeaa4); }

/* Whether `at` is the second byte of a character, judged from the start of the text. */
OWN(int, _ismbstrail)(const unsigned char *start, const unsigned char *at)
{
	EXPECT(start && at, 0);
	return mb_role(start, at) == 2 ? -1 : 0;
}

/* What a byte is after one of the given kind: single 0, lead 1, trail 2, and -1 for one that cannot stand there. */
OWN(int, _mbbtype)(unsigned char c, int previous)
{
	if (previous == 1)
		return mb_trail(c) ? 2 : -1;
	return mb_lead(c) ? 1 : c < 0x20 || c == 0x7f || c == 0x80 || c > 0xfc ? -1 : 0;
}

OWN(int, _mbsbtype)(const unsigned char *text, size_t count)
{
	EXPECT(text, -1);
	int type = 0;
	for (size_t at = 0; at <= count; ++at) {
		if (!text[at])
			return -1;
		type = raven_crt__mbbtype(text[at], type);
	}
	return type;
}

/* ---- Japanese ---- */

/* The wide forms of the single byte characters: 0x20 to 0x3f, the punctuation after them, and the katakana from 0xa1. */
static const unsigned short mb_symbols[] = {0x8140, 0x8149, 0x8168, 0x8194, 0x8190, 0x8193, 0x8195, 0x8166, 0x8169, 0x816a, 0x8196, 0x817b, 0x8143,
	0x817c, 0x8144, 0x815e, 0x824f, 0x8250, 0x8251, 0x8252, 0x8253, 0x8254, 0x8255, 0x8256, 0x8257, 0x8258, 0x8146, 0x8147, 0x8183, 0x8181, 0x8184,
	0x8148, 0x8197};
static const unsigned short mb_brackets[] = {0x816d, 0x818f, 0x816e, 0x814f, 0x8151, 0x8165}, mb_braces[] = {0x816f, 0x8162, 0x8170, 0x8150};
static const unsigned short mb_katakana[] = {0x8142, 0x8175, 0x8176, 0x8141, 0x8145, 0x8392, 0x8340, 0x8342, 0x8344, 0x8346, 0x8348, 0x8383, 0x8385,
	0x8387, 0x8362, 0x815b, 0x8341, 0x8343, 0x8345, 0x8347, 0x8349, 0x834a, 0x834c, 0x834e, 0x8350, 0x8352, 0x8354, 0x8356, 0x8358, 0x835a, 0x835c,
	0x835e, 0x8360, 0x8363, 0x8365, 0x8367, 0x8369, 0x836a, 0x836b, 0x836c, 0x836d, 0x836e, 0x8371, 0x8374, 0x8377, 0x837a, 0x837d, 0x837e, 0x8380,
	0x8381, 0x8382, 0x8384, 0x8386, 0x8388, 0x8389, 0x838a, 0x838b, 0x838c, 0x838d, 0x838f, 0x8393, 0x814a, 0x814b};

OWN(unsigned, _mbbtombc)(unsigned c)
{
	if (!mb_japanese())
		return c;
	if (c >= 0x20 && c <= 0x40)
		return mb_symbols[c - 0x20];
	if (c >= 'A' && c <= 'Z')
		return 0x8260 + c - 'A';
	if (c >= 'a' && c <= 'z')
		return 0x8281 + c - 'a';
	if (c >= 0x5b && c <= 0x60)
		return mb_brackets[c - 0x5b];
	if (c >= 0x7b && c <= 0x7e)
		return mb_braces[c - 0x7b];
	return c >= 0xa1 && c <= 0xdf ? mb_katakana[c - 0xa1] : c;
}

OWN(unsigned, _mbctombb)(unsigned code)
{
	if (code > 0xff && mb_japanese())
		for (unsigned c = 0x20; c <= 0xdf; ++c)
			if (raven_crt__mbbtombc(c) == code)
				return c;
	return code;
}

/* The two syllabaries run in parallel, but for the byte no character has in the middle of the katakana. */
OWN(unsigned, _mbctohira)(unsigned code) { return mb_within(code, 0x8340, 0x8393) && code != 0x837f ? code - (code >= 0x8380 ? 0xa2 : 0xa1) : code; }
OWN(unsigned, _mbctokata)(unsigned code) { return mb_within(code, 0x829f, 0x82f1) ? code + (code >= 0x82de ? 0xa2 : 0xa1) : code; }

/* Between Shift JIS and the rows and cells of JIS X 0208. */
OWN(unsigned, _mbcjistojms)(unsigned code)
{
	unsigned high = code >> 8, low = code & 0xff;
	if (!mb_japanese())
		return code;
	if (high < 0x21 || high > 0x7e || low < 0x21 || low > 0x7e)
		return 0;
	low += high & 1 ? (low <= 0x5f ? 0x1f : 0x20) : 0x7e;
	high = (high - 0x21) / 2 + 0x81;
	return (high > 0x9f ? high + 0x40 : high) << 8 | low;
}

OWN(unsigned, _mbcjmstojis)(unsigned code)
{
	unsigned high = code >> 8, low = code & 0xff;
	if (!mb_japanese())
		return code;
	if (!mb_legal(code) || high >= 0xf0)
		return 0;
	high = (high - (high >= 0xe0 ? 0xc1 : 0x81)) * 2 + 0x21;
	if (low >= 0x9f)
		return (high + 1) << 8 | (low - 0x7e);
	return high << 8 | (low - (low >= 0x80 ? 0x20 : 0x1f));
}

/* ---- characters of a text ---- */
OWN(unsigned, _mbsnextc)(const unsigned char *text)
{
	EXPECT(text, 0);
	return mb_code(text);
}

OWN(int, _mbccpy_s)(unsigned char *to, size_t size, int *copied, const unsigned char *from);
OWN(void, _mbccpy)(unsigned char *to, const unsigned char *from) { raven_crt__mbccpy_s(to, 2, NULL, from); }

OWN(int, _mbccpy_s)(unsigned char *to, size_t size, int *copied, const unsigned char *from)
{
	if (copied)
		*copied = 0;
	if (!to || !size || !from) {
		if (to && size)
			*to = 0;
		return refuse(22);
	}
	/* Half a character is none. */
	if (mb_lead(*from) && !from[1]) {
		*to = 0;
		if (copied)
			*copied = 1;
		set_errno(42);
		return 42;
	}
	const size_t length = mb_size(from);
	if (length > size) {
		*to = 0;
		return refuse(34);
	}
	memcpy(to, from, length);
	if (copied)
		*copied = (int)length;
	return 0;
}

/* The bytes that `count` characters take, no more than the text has. */
static size_t mb_span(const unsigned char *text, size_t count)
{
	const unsigned char *at = text;
	while (count-- && *at)
		at += mb_size(at);
	return (size_t)(at - text);
}

/* The bytes of the whole characters within the first `bytes` of a text. */
static size_t mb_whole(const unsigned char *text, size_t bytes)
{
	size_t done = 0;
	while (done < bytes && text[done] && (!mb_lead(text[done]) || (done + 1 < bytes && text[done + 1])))
		done += mb_size(text + done);
	return done;
}

/* Half a character at the end counts for none. */
OWN(size_t, _mbslen)(const unsigned char *text)
{
	size_t count = 0;
	for (; *text; text += mb_size(text))
		count += !mb_lead(*text) || text[1];
	return count;
}

OWN(size_t, _mbsnlen)(const unsigned char *text, size_t bytes)
{
	size_t count = 0;
	for (size_t at = 0; at < bytes; at += at + 1 < bytes ? mb_size(text + at) : 1, ++count)
		if (!text[at])
			return count;
	return bytes;
}

/* Characters in the first bytes, and bytes in the first characters. */
OWN(size_t, _mbsnccnt)(const unsigned char *text, size_t bytes)
{
	EXPECT(text || !bytes, 0);
	size_t count = 0;
	for (size_t at = 0; at < bytes && text[at]; at += mb_size(text + at))
		if (at + mb_size(text + at) <= bytes)
			++count;
	return count;
}

OWN(size_t, _mbsnbcnt)(const unsigned char *text, size_t count)
{
	EXPECT(text || !count, 0);
	return mb_span(text, count);
}

OWN(unsigned char *, _mbsninc)(const unsigned char *text, size_t count) { return text ? (unsigned char *)text + mb_span(text, count) : NULL; }

OWN(unsigned char *, _mbsspnp)(const unsigned char *text, const unsigned char *set)
{
	text += _mbsspn(text, set);
	return *text ? (unsigned char *)text : NULL;
}

/* ---- comparisons by characters ---- */

static int mb_compare_characters(const unsigned char *a, const unsigned char *b, size_t count, int fold)
{
	if (!count)
		return 0;
	EXPECT(a && b, NOT_COMPARED);
	for (; count--; a += mb_size(a), b += mb_size(b)) {
		const unsigned x = fold ? mb_lower(mb_code(a)) : mb_code(a), y = fold ? mb_lower(mb_code(b)) : mb_code(b);
		if (x != y)
			return x < y ? -1 : 1;
		if (!x)
			break;
	}
	return 0;
}

OWN(int, _mbsncmp)(const unsigned char *a, const unsigned char *b, size_t count) { return mb_compare_characters(a, b, count, 0); }
OWN(int, _mbsnicmp)(const unsigned char *a, const unsigned char *b, size_t count) { return mb_compare_characters(a, b, count, 1); }

/* ---- copies ---- */

/* Copies the bytes of the first characters and fills what is left of the count with zeros, as strncpy does. */
OWN(unsigned char *, _mbsncpy)(unsigned char *to, const unsigned char *from, size_t count)
{
	unsigned char *at = to;
	for (; count && *from; --count) {
		const size_t size = mb_size(from);
		memcpy(at, from, size);
		at += size;
		from += size;
	}
	memset(at, 0, count);
	return to;
}

OWN(unsigned char *, _mbsnbcpy)(unsigned char *to, const unsigned char *from, size_t bytes)
{
	const size_t whole = mb_whole(from, bytes);
	memcpy(to, from, whole);
	memset(to + whole, 0, bytes - whole);
	return to;
}

static unsigned char *mb_append(unsigned char *to, const unsigned char *from, size_t bytes)
{
	unsigned char *end = to + strlen((char *)to);
	/* A lead byte that lost its trail gives way to what is appended. */
	if (end > to && _ismbslead(to, end - 1))
		--end;
	memcpy(end, from, bytes);
	end[bytes] = 0;
	return to;
}

OWN(unsigned char *, _mbsncat)(unsigned char *to, const unsigned char *from, size_t count) { return mb_append(to, from, mb_span(from, count)); }
/* Half a character that the count leaves becomes a zero, a second one after the end. */
OWN(unsigned char *, _mbsnbcat)(unsigned char *to, const unsigned char *from, size_t bytes)
{
	const size_t whole = mb_whole(from, bytes);
	mb_append(to, from, whole);
	if (whole < bytes && from[whole])
		to[strlen((char *)to) + 1] = 0;
	return to;
}

/* The secure copies: the text at `start` of the buffer becomes the given bytes, or the buffer is emptied. A count of all characters that fit
 * (-1) cuts the text instead, and says so. */
static int mb_store(unsigned char *to, size_t size, size_t start, const unsigned char *from, size_t bytes, int truncate)
{
	if (!to || !size || start >= size || (!from && bytes)) {
		if (to && size)
			*to = 0;
		return refuse(22);
	}
	const int cut = bytes >= size - start;
	if (cut && !truncate) {
		memcpy(to + start, from, size - start);
		*to = 0;
		return refuse(34);
	}
	/* Half a character at the end is left out and told of. */
	const size_t whole = bytes ? mb_whole(from, bytes) : 0;
	if (!cut && whole < bytes) {
		memcpy(to + start, from, whole);
		to[start + whole] = to[start + whole + 1] = 0;
		set_errno(42);
		return 42;
	}
	if (cut)
		bytes = mb_whole(from, size - start - 1);
	if (bytes)
		memcpy(to + start, from, bytes);
	to[start + bytes] = 0;
	return cut ? 80 : 0;
}

static size_t mb_length(const unsigned char *text, size_t size) { return text ? strnlen((const char *)text, size) : 0; }

OWN(int, _mbscpy_s)(unsigned char *to, size_t size, const unsigned char *from) { return mb_store(to, size, 0, from, from ? strlen((char *)from) : 1, 0); }
OWN(int, _mbscat_s)(unsigned char *to, size_t size, const unsigned char *from)
{
	return mb_store(to, size, mb_length(to, size), from, from ? strlen((char *)from) : 1, 0);
}
OWN(int, _mbsncpy_s)(unsigned char *to, size_t size, const unsigned char *from, size_t count)
{
	return mb_store(to, size, 0, from, from ? mb_span(from, count) : count != 0, count == (size_t)-1);
}
OWN(int, _mbsncat_s)(unsigned char *to, size_t size, const unsigned char *from, size_t count)
{
	return mb_store(to, size, mb_length(to, size), from, from ? mb_span(from, count) : count != 0, count == (size_t)-1);
}
OWN(int, _mbsnbcpy_s)(unsigned char *to, size_t size, const unsigned char *from, size_t bytes)
{
	return mb_store(to, size, 0, from, from ? strnlen((const char *)from, bytes) : bytes != 0, bytes == (size_t)-1);
}
OWN(int, _mbsnbcat_s)(unsigned char *to, size_t size, const unsigned char *from, size_t bytes)
{
	return mb_store(to, size, mb_length(to, size), from, from ? strnlen((const char *)from, bytes) : bytes != 0, bytes == (size_t)-1);
}

/* ---- fills ---- */

/* Writes a character over the first bytes of a text; a last byte too few for a double byte one becomes a space. */
static unsigned char *mb_fill(unsigned char *text, unsigned code, size_t bytes)
{
	for (size_t at = 0; at < bytes; ++at) {
		if (code <= 0xff)
			text[at] = (unsigned char)code;
		else if (at + 1 == bytes)
			text[at] = ' ';
		else {
			text[at] = (unsigned char)(code >> 8);
			text[++at] = (unsigned char)code;
		}
	}
	return text;
}

OWN(unsigned char *, _mbsset)(unsigned char *text, unsigned code) { return mb_fill(text, code, strlen((char *)text)); }
OWN(unsigned char *, _mbsnbset)(unsigned char *text, unsigned code, size_t bytes) { return mb_fill(text, code, strnlen((char *)text, bytes)); }
OWN(unsigned char *, _mbsnset)(unsigned char *text, unsigned code, size_t count)
{
	const size_t length = strlen((char *)text), size = code > 0xff ? 2 : 1;
	return mb_fill(text, code, count < length / size ? count * size : length);
}

OWN(unsigned char *, _mbslwr)(unsigned char *text)
{
	if (text)
		mb_change_case(text, (size_t)-1, mb_lower);
	return text;
}
OWN(unsigned char *, _mbsupr)(unsigned char *text)
{
	if (text)
		mb_change_case(text, (size_t)-1, mb_upper);
	return text;
}

OWN(unsigned char *, _mbstok)(unsigned char *text, const unsigned char *separators)
{
	unsigned char **const context = &thread_errors()->multibyte_token;
	return !text && !*context ? NULL : _mbstok_s(text, separators, context);
}

/* The table of what each byte is, behind its first entry for the end of a file: 4 a lead byte, 8 a trail one, 16 a capital, 32 a small
 * letter, 1 single byte kana and 2 their punctuation. */
unsigned char raven_byte_classes[257];
OWN(unsigned char *, __p__mbctype)(void)
{
	for (unsigned c = 0; c < 256; ++c)
		raven_byte_classes[c + 1] = (unsigned char)((mb_lead((unsigned char)c) ? 4 : 0) | (mb_trail(c) ? 8 : 0) | (c >= 'A' && c <= 'Z' ? 16 : 0) |
			(c >= 'a' && c <= 'z' ? 32 : 0) | (mb_japanese() && c >= 0xa6 && c <= 0xdf ? 1 : 0) | (mb_japanese() && c >= 0xa1 && c <= 0xa5 ? 2 : 0));
	return raven_byte_classes;
}
