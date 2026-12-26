/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Messages of ASN.1 as msasn1.dll writes and reads them under three rules, and the order of its values. The zones of UTC times with minutes
 * aren't compared, since Windows counts those minutes wrong. */
#include <windows.h>
#include <msasn1.h>
#include <msber.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "asn1_messages_answers.inc"
#endif

static HMODULE library;
#define CALL(name) ((__typeof__(name) *)GetProcAddress(library, #name))
typedef int (WINAPI *compare_t)(ASN1intx_t *, ASN1intx_t *);
static int step, tagged;
static void bytes(const char *title, const void *data, UINT size)
{
	const BYTE *at = data;
	note("%s %u:", title, size);
	for (UINT i = 0; at && i < size && i < 90; ++i) note(" %02x", at[i]);
	note("\n");
}
static ASN1char16_t wide[] = {'a', 0xe9, 0x20ac, 'z'};
static ASN1char32_t huge[] = {'a', 0x20ac, 0x1f600};
static WCHAR unicode[] = {'a', 0xe9, 0x20ac, 0xd83d, 0xde00, 'z'};
static BYTE blob[300];
static const int numbers[] = {0, 1, -1, 127, 128, 255, 256, -128, -129, 32767, 32768, 65536, 0x7fffffff, (int)0x80000000};
static const UINT tags[] = {0x02, 0x1e, 0x1f, 0x7f, 0x80, 0x3fff, 0x4000, 0x80000000, 0x80000001, 0x80000005, 0x8000001f, 0x40000003, 0xc0000022, 0x20000010, 0x60000002, 0x00100000, 0x10000004};
static const UINT lengths[] = {0, 1, 127, 128, 255, 256, 65535, 65536, 0x1000000};
static const double reals[] = {0, 1, -1, 0.5, 3.25, 1e10, 1e-10, 1e300, 0.1};
static ASN1generalizedtime_t times[] = {{2026, 12, 26, 13, 5, 9, 0, 1, 0}, {2026, 1, 2, 3, 4, 5, 120, 1, 0}, {1999, 12, 31, 23, 59, 59, 5, 0, 0}, {2000, 2, 29, 0, 0, 0, 0, 0, 90}, {2000, 2, 29, 1, 30, 0, 500, 0, -150}};
static ASN1utctime_t shorts[] = {{26, 12, 26, 13, 5, 9, 1, 0}, {99, 1, 2, 3, 4, 0, 0, 0}, {0, 2, 29, 0, 0, 1, 0, 90}, {49, 2, 28, 1, 30, 0, 0, -150}};
static struct ASN1objectidentifier_s parts[7];
static ASN1objectidentifier2_t flat[] = {{4, {1, 2, 840, 113549}}, {2, {2, 5}}, {3, {2, 100, 3}}, {3, {1, 3, 0xffffffff}}, {1, {1}}, {0, {0}}, {2, {0, 39}}};
#define STEPS 125
static int WINAPI encode(ASN1encoding_t e, ASN1uint32_t tag, void *data)
{
	int at = step;
	ASN1uint32_t offset = 77, offset2 = 78;
	void *block = NULL;
	ASN1encoding_t inner = NULL;
	(void)tag; (void)data;
	if (at < 14) return CALL(ASN1BEREncS32)(e, 2, numbers[at]);
	if ((at -= 14) < 14) return CALL(ASN1BEREncU32)(e, 2, numbers[at]);
	if ((at -= 14) < 17) return CALL(ASN1BEREncTag)(e, tags[at]);
	if ((at -= 17) < 9) return CALL(ASN1BEREncLength)(e, lengths[at]);
	if ((at -= 9) < 9) return CALL(ASN1BEREncDouble)(e, 9, reals[at]);
	if ((at -= 9) < 5) return CALL(ASN1BEREncGeneralizedTime)(e, 24, &times[at]);
	if ((at -= 5) < 5) return CALL(ASN1CEREncGeneralizedTime)(e, 24, &times[at]);
	if ((at -= 5) < 4) return CALL(ASN1BEREncUTCTime)(e, 23, &shorts[at]);
	if ((at -= 4) < 4) return CALL(ASN1CEREncUTCTime)(e, 23, &shorts[at]);
	if ((at -= 4) < 7) return CALL(ASN1BEREncObjectIdentifier2)(e, 6, &flat[at]);
	at -= 7;
	ASN1intx_t big = {5, (BYTE *)"\x01\x02\x03\x04\x05"}, padded = {4, (BYTE *)"\x00\x00\x00\x85"}, below = {3, (BYTE *)"\xff\xff\x80"};
	ASN1charstring_t text = {4, "ab\xe9z"};
	ASN1open_t open = {.length = 3, .encoded = "\x02\x01\x07"};
	ASN1encodedOID_t dotted = {0, 0};
	ASN1objectidentifier_t first = parts;
	switch (at) {
	case 0: return CALL(ASN1BEREncSX)(e, 2, &big);
	case 1: return CALL(ASN1BEREncSX)(e, 2, &padded);
	case 2: return CALL(ASN1BEREncSX)(e, 2, &below);
	case 3: return CALL(ASN1BEREncBool)(e, 1, 1);
	case 4: return CALL(ASN1BEREncBool)(e, 1, 0);
	case 5: return CALL(ASN1BEREncNull)(e, 5);
	case 6: return CALL(ASN1BEREncOctetString)(e, 4, 5, blob);
	case 7: return CALL(ASN1BEREncOctetString)(e, 4, 200, blob);
	case 8: return CALL(ASN1BEREncOctetString)(e, 4, 0, NULL);
	case 9: return CALL(ASN1BEREncBitString)(e, 3, 13, blob + 0x70);
	case 10: return CALL(ASN1BEREncBitString)(e, 3, 16, blob + 0x70);
	case 11: return CALL(ASN1BEREncBitString)(e, 3, 0, blob);
	case 12: return CALL(ASN1BEREncCharString)(e, 22, 4, "ab\xe9z");
	case 13: return CALL(ASN1BEREncChar16String)(e, 30, 4, wide);
	case 14: return CALL(ASN1BEREncChar32String)(e, 28, 3, huge);
	case 15: return CALL(ASN1BEREncUTF8String)(e, 12, 6, unicode);
	case 16: return CALL(ASN1BEREncUTF8String)(e, 12, 0, unicode);
	case 17: return CALL(ASN1BEREncMultibyteString)(e, 30, &text);
	case 18: return CALL(ASN1BEREncZeroMultibyteString)(e, 30, "ab\xe9z");
	case 19: return CALL(ASN1BEREncOpenType)(e, &open);
	case 20: return CALL(ASN1BEREncObjectIdentifier)(e, 6, &first);
	case 21: return CALL(ASN1BERDotVal2Eoid)(e, "1.2.840.113549", &dotted) && CALL(ASN1BEREncEoid)(e, 6, &dotted);
	case 22: case 23: case 24:
		if (!CALL(ASN1BEREncExplicitTag)(e, 0x10, &offset)) return 0;
		if (!CALL(ASN1BEREncExplicitTag)(e, 0x80000001, &offset2)) return 0;
		note("offsets %u %u\n", offset, offset2);
		if (at > 22) CALL(ASN1BEREncOctetString)(e, 4, at == 23 ? 120 : 280, blob);
		if (!CALL(ASN1BEREncEndOfContents)(e, offset2)) return 0;
		return CALL(ASN1BEREncEndOfContents)(e, offset);
	case 25: case 26:
		if (!CALL(ASN1BEREncExplicitTag)(e, 0x11, &offset)) return 0;
		int fine = CALL(ASN1CEREncBeginBlk)(e, ASN1_DER_SET_OF_BLOCK, &block);
		note("block %d %d\n", fine, block != NULL);
		if (!fine) return 0;
		static const int order[] = {5, 300, 3, 5, -1};
		for (int i = 0; i < 5; ++i) {
			fine = CALL(ASN1CEREncNewBlkElement)(block, &inner);
			note("element %d %d %d", fine, inner != NULL, inner == e);
			if (fine) note(" len %u rule %x flags %x", inner->len, inner->eRule, inner->dwFlags);
			note(" %d", CALL(ASN1BEREncS32)(inner, 2, order[i]));
			note(" %d\n", CALL(ASN1CEREncFlushBlkElement)(block));
		}
		note("end %d\n", CALL(ASN1CEREncEndBlk)(block));
		return CALL(ASN1BEREncEndOfContents)(e, offset);
	case 27: return CALL(ASN1CEREncOctetString)(e, 4, 280, blob);
	case 28: return CALL(ASN1CEREncBitString)(e, 3, 13, blob + 0x70);
	case 29: return CALL(ASN1CEREncCharString)(e, 22, 4, "ab\xe9z");
	case 30: return CALL(ASN1BEREncCheck)(e, 10000);
	case 31: CALL(ASN1EncSetError)(e, ASN1_ERR_CONSTRAINT); return 0;
	case 32: CALL(ASN1EncSetError)(e, ASN1_ERR_CONSTRAINT); return 1;
	case 33: return 0;
	case 34: return CALL(ASN1BEREncFlush)(e);
	case 35: return CALL(ASN1BEREncNull)(e, 5) && CALL(ASN1BEREncFlush)(e) && CALL(ASN1BEREncBool)(e, 1, 1);
	}
	return 1;
}
static void name(const char *what, const ASN1encoding_t e, int answer)
{
	note("%s %d err %d len %u size %u bit %u pos %d buf %d extra %u rule %x flags %x\n", what, answer, e->err, e->len, e->size, e->bit, e->buf ? (int)(e->pos - e->buf) : -1, e->buf != NULL, e->cbExtraHeader, e->eRule, e->dwFlags);
}
static void released(void *data) { note("released %d\n", data != NULL); }
static int WINAPI none(ASN1encoding_t e, ASN1uint32_t tag, void *data) { (void)e; note("whole tag %x data %d\n", tag, data != NULL); return 1; }
static void WINAPI loosen(void *data) { released(data); }

typedef struct { const char *text; UINT size; } sample_t;
#define S(text) {text, sizeof(text) - 1}
static const sample_t samples[] = {
	S("\x02\x01\x05"), S("\x02\x02\x00\x80"), S("\x02\x02\xff\x7f"), S("\x02\x04\x7f\xff\xff\xff"), S("\x02\x05\x00\xff\xff\xff\xff"), S("\x02\x05\x01\x02\x03\x04\x05"), S("\x02\x00"), S("\x02\x81\x01\x05"),
	S("\x01\x01\xff"), S("\x01\x01\x01"), S("\x01\x01\x00"), S("\x01\x02\x00\x01"), S("\x05\x00"), S("\x05\x01\x00"),
	S("\x04\x03" "abc"), S("\x04\x05" "abc"), S("\x24\x80\x04\x02" "ab\x04\x01" "c\x00\x00"), S("\x24\x07\x04\x02" "ab\x04\x01" "c"), S("\x04\x00"),
	S("\x03\x02\x03\xa8"), S("\x03\x01\x00"), S("\x03\x02\x08\xa8"), S("\x23\x80\x03\x02\x00\xaa\x03\x02\x04\xf0\x00\x00"), S("\x03\x02\x00\xa8"),
	S("\x16\x04" "ab\xe9z"), S("\x1e\x04\x00" "a\x20\xac"), S("\x1e\x03\x00" "a\x20"), S("\x1c\x08\x00\x00\x00" "a\x00\x01\xf6\x00"), S("\x0c\x05" "a\xe2\x82\xac" "z"), S("\x0c\x02\xe2\x82"), S("\x0c\x04\xf0\x9f\x98\x80"),
	S("\x06\x06\x2a\x86\x48\x86\xf7\x0d"), S("\x06\x01\x55"), S("\x06\x02\x81\x34"), S("\x06\x00"), S("\x06\x02\x2a\x86"),
	S("\x09\x00"), S("\x09\x03\x80\x00\x01"), S("\x09\x03\x80\xff\x01"), S("\x09\x01\x40"), S("\x09\x01\x41"), S("\x09\x05\x03" "3.25"), S("\x09\x03\xc0\x01\x05"), S("\x09\x03\x90\x01\x05"),
	S("\x18\x0f" "20261226130509Z"), S("\x18\x12" "20261226130509.12Z"), S("\x18\x0e" "20261226130509"), S("\x18\x0b" "2026122613Z"), S("\x18\x13" "20261226130509+0130"), S("\x18\x0f" "20261326130509Z"), S("\x18\x0d" "202612261305Z"), S("\x18\x11" "20261226130509-05"),
	S("\x17\x0d" "261226130509Z"), S("\x17\x0b" "2612261305Z"), S("\x17\x11" "261226130509+0130"), S("\x17\x0f" "2612261305-0500"), S("\x17\x0c" "261226130509"), S("\x17\x0d" "261326130509Z"),
	S("\x30\x03\x02\x01\x07"), S("\x30\x80\x02\x01\x07\x00\x00"), S("\x30\x80\x02\x01\x07"), S("\x30\x05\x02\x01\x07"), S("\x1f\x81\x01\x01" "x"), S("\x85\x02" "xy"), S("\x04\x84\x00\x00\x00\x01" "x"), S("\x04\x85\x00\x00\x00\x00\x01" "x"), S("\x04\xff" "x"), S("\x04"), S(""), S("\x00\x00"),
	S("\x17\x11" "261226130509+0100"), S("\x17\x11" "261226130509+0145"), S("\x17\x11" "261226130509+1000"), S("\x17\x11" "261226130509-0030"), S("\x17\x0f" "261226130509+05"), S("\x17\x11" "261226130509+0015"),
	S("\x18\x13" "20261226130509+1045"), S("\x18\x11" "20261226130509.1Z"), S("\x18\x13" "20261226130509.123Z"), S("\x18\x14" "20261226130509.1239Z"), S("\x18\x11" "20261226130509,5Z"), S("\x18\x0a" "2026122613"), S("\x18\x08" "20261226"), S("\x18\x0f" "2026122613050xZ"),
	S("\x1e\x04\x00" "a\x00" "b"), S("\x1e\x02" "ab"), S("\x02\x03\x00\x00\x05"), S("\x02\x02\x00\x05"), S("\x02\x02\xff\xff"), S("\x02\x02\xff\x80"), S("\x02\x05\xff\xff\xff\xff\x80"),
	S("\x24\x80\x24\x80\x04\x01" "a\x00\x00\x04\x01" "b\x00\x00"), S("\x04\x80" "a\x00\x00"), S("\x24\x03\x02\x01" "a"), S("\x05\x80\x00\x00"), S("\x31\x03\x02\x01\x07"), S("\x30\x04\x02\x01\x07\x09"), S("\x30\x80\x02\x01\x07\x00"),
	S("\x3f\x81\x01\x02\x05\x00"), S("\x1f"), S("\x1f\x81"), S("\x1f\x8f\xff\xff\xff\x7f\x00"), S("\x06\x06\x2b\x8f\xff\xff\xff\x7f"), S("\x06\x06\x2b\x9f\xff\xff\xff\x7f"), S("\x06\x01\x00"), S("\x06\x02\x2b\x80"),
	S("\x16\x03" "a\x00" "b"), S("\x36\x07\x16\x02" "ab\x16\x01" "c"), S("\x2c\x07\x0c\x02" "ab\x0c\x01" "c"), S("\x0c\x04" "a\xc0\x80" "b"), S("\x0c\x03\xed\xa0\x80"), S("\x0c\x01\x80"), S("\x0c\x05\xf8\x88\x80\x80\x80")};
enum { KINDS = 36 };
static ASN1uint32_t wanted_tag(ASN1decoding_t d)
{
	ASN1uint32_t tag = 0;
	CALL(ASN1BERDecPeekTag)(d, &tag);
	return tag;
}
static int WINAPI decode(ASN1decoding_t d, ASN1uint32_t tag, void *data)
{
	const BYTE kind = samples[step].size ? samples[step].text[0] : 0;
	(void)tag; (void)data;
	char value[64] = {0};
	int fine = 0;
	ASN1uint32_t number = 0, other = 0; UINT wanted = kind;
	static ASN1objectidentifier2_t whole; ASN1objectidentifier2_t *oid2 = &whole;
	if (kind == 0x24 || kind == 0x23 || kind == 0x2c || kind == 0x36) wanted &= 31;
#define SHOW(call) fine = call; note(" %s %d err %d pos %d\n", #call, fine, d->err, (int)(d->pos - d->buf)); d->pos = d->buf; d->err = 0;
	fine = CALL(ASN1BERDecPeekTag)(d, &number); note("peek %d %x err %d pos %d\n", fine, number, d->err, (int)(d->pos - d->buf)); d->err = 0; d->pos = d->buf;
	fine = CALL(ASN1BERDecTag)(d, number, &other); note("tag %d constructed %u err %d pos %d\n", fine, other, d->err, (int)(d->pos - d->buf)); d->err = 0;
	number = other = 99;
	fine = CALL(ASN1BERDecLength)(d, &number, &other); note("length %d %u infinite %u err %d pos %d\n", fine, number, other, d->err, (int)(d->pos - d->buf)); d->err = 0; d->pos = d->buf;
	{ ASN1uint32_t only = 99; d->pos = d->buf; CALL(ASN1BERDecTag)(d, wanted_tag(d), &other); d->err = 0; fine = CALL(ASN1BERDecLength)(d, &only, NULL); note("only length %d %u err %d pos %d\n", fine, only, d->err, (int)(d->pos - d->buf)); d->err = 0; d->pos = d->buf; }
	fine = CALL(ASN1BERDecSkip)(d); note("skip %d err %d pos %d\n", fine, d->err, (int)(d->pos - d->buf)); d->err = 0; d->pos = d->buf;
	fine = CALL(ASN1BERDecTag)(d, 0x13, NULL); note("othertag %d err %d pos %d\n", fine, d->err, (int)(d->pos - d->buf)); d->err = 0; d->pos = d->buf;
	{
		ASN1open_t open = {0};
		fine = CALL(ASN1BERDecOpenType)(d, &open); note("open %d err %d pos %d inside %d\n", fine, d->err, (int)(d->pos - d->buf), (BYTE *)open.encoded == d->buf);
		if (fine) bytes("open", open.encoded, open.length);
		d->err = 0; d->pos = d->buf;
		fine = CALL(ASN1BERDecOpenType2)(d, &open); note("open2 %d err %d pos %d inside %d\n", fine, d->err, (int)(d->pos - d->buf), (BYTE *)open.encoded == d->buf);
		if (fine) bytes("open2", open.encoded, open.length);
		d->err = 0; d->pos = d->buf;
	}
#define AFTER() d->err = 0; d->pos = d->buf
	switch (wanted) {
	case 2: {
		ASN1int8_t a = 0; ASN1int16_t b = 0; ASN1int32_t c = 0; ASN1uint8_t u = 0; ASN1uint16_t v = 0; ASN1uint32_t w = 0; ASN1intx_t x = {0};
		fine = CALL(ASN1BERDecS8Val)(d, 2, &a); note("s8 %d %d err %d\n", fine, a, d->err); AFTER();
		fine = CALL(ASN1BERDecS16Val)(d, 2, &b); note("s16 %d %d err %d\n", fine, b, d->err); AFTER();
		fine = CALL(ASN1BERDecS32Val)(d, 2, &c); note("s32 %d %d err %d\n", fine, c, d->err); AFTER();
		fine = CALL(ASN1BERDecU8Val)(d, 2, &u); note("u8 %d %u err %d\n", fine, u, d->err); AFTER();
		fine = CALL(ASN1BERDecU16Val)(d, 2, &v); note("u16 %d %u err %d\n", fine, v, d->err); AFTER();
		fine = CALL(ASN1BERDecU32Val)(d, 2, &w); note("u32 %d %u err %d\n", fine, w, d->err); AFTER();
		fine = CALL(ASN1BERDecSXVal)(d, 2, &x); note("sx %d err %d\n", fine, d->err); if (fine) bytes("sx", x.value, x.length);
		break;
	}
	case 1: { ASN1bool_t b = 7; fine = CALL(ASN1BERDecBool)(d, 1, &b); note("bool %d %u err %d\n", fine, b, d->err); break; }
	case 5: fine = CALL(ASN1BERDecNull)(d, 5); note("null %d err %d\n", fine, d->err); break;
	case 4: {
		ASN1octetstring_t s = {0};
		fine = CALL(ASN1BERDecOctetString)(d, 4, &s); note("octets %d err %d pos %d\n", fine, d->err, (int)(d->pos - d->buf)); if (fine) { bytes("octets", s.value, s.length); CALL(ASN1octetstring_free)(&s); note("freed %d %u\n", s.value != NULL, s.length); } AFTER();
		fine = CALL(ASN1BERDecOctetString2)(d, 4, &s); note("octets2 %d err %d pos %d inside %d\n", fine, d->err, (int)(d->pos - d->buf), s.value >= d->buf && s.value < d->buf + d->size); if (fine) bytes("octets2", s.value, s.length);
		break;
	}
	case 3: {
		ASN1bitstring_t s = {0};
		fine = CALL(ASN1BERDecBitString)(d, 3, &s); note("bits %d err %d pos %d %u\n", fine, d->err, (int)(d->pos - d->buf), s.length); if (fine) bytes("bits", s.value, (s.length + 7) / 8); AFTER();
		fine = CALL(ASN1BERDecBitString2)(d, 3, &s); note("bits2 %d err %d pos %d %u\n", fine, d->err, (int)(d->pos - d->buf), s.length); if (fine) bytes("bits2", s.value, (s.length + 7) / 8);
		break;
	}
	case 0x16: {
		ASN1charstring_t s = {0}; ASN1ztcharstring_t z = NULL;
		fine = CALL(ASN1BERDecCharString)(d, 22, &s); note("chars %d err %d\n", fine, d->err); if (fine) bytes("chars", s.value, s.length + 1); AFTER();
		fine = CALL(ASN1BERDecZeroCharString)(d, 22, &z); note("zero %d err %d\n", fine, d->err); if (fine) bytes("zero", z, lstrlenA(z) + 1);
		break;
	}
	case 0x1e: {
		ASN1char16string_t s = {0}; ASN1ztchar16string_t z = NULL; ASN1charstring_t m = {0}; ASN1ztcharstring_t n = NULL;
		fine = CALL(ASN1BERDecChar16String)(d, 30, &s); note("wide %d err %d\n", fine, d->err); if (fine) bytes("wide", s.value, 2 * s.length + 2); AFTER();
		fine = CALL(ASN1BERDecZeroChar16String)(d, 30, &z); note("widezero %d err %d\n", fine, d->err); if (fine) bytes("widezero", z, 6); AFTER();
		fine = CALL(ASN1BERDecMultibyteString)(d, 30, &m); note("multi %d err %d\n", fine, d->err); if (fine) bytes("multi", m.value, m.length + 1); AFTER();
		fine = CALL(ASN1BERDecZeroMultibyteString)(d, 30, &n); note("multizero %d err %d\n", fine, d->err); if (fine) bytes("multizero", n, 3);
		break;
	}
	case 0x1c: { ASN1char32string_t s = {0}; fine = CALL(ASN1BERDecChar32String)(d, 28, &s); note("long %d err %d\n", fine, d->err); if (fine) bytes("long", s.value, 4 * s.length + 4); break; }
	case 0x0c: { ASN1wstring_t s = {0}; fine = CALL(ASN1BERDecUTF8String)(d, 12, &s); note("utf8 %d err %d\n", fine, d->err); if (fine) { bytes("utf8", s.value, 2 * s.length); CALL(ASN1utf8string_free)(&s); } break; }
	case 6: {
		ASN1objectidentifier_t o = NULL; ASN1encodedOID_t e = {0}; char *dots = NULL;
		fine = CALL(ASN1BERDecObjectIdentifier)(d, 6, &o); note("oid %d err %d:", fine, d->err); if (fine) for (; o; o = o->next) note(" %u", o->value); note("\n"); AFTER();
		fine = CALL(ASN1BERDecObjectIdentifier2)(d, 6, oid2); note("oid2 %d err %d:", fine, d->err); if (fine) for (int i = 0; i < oid2->count; ++i) note(" %u", oid2->value[i]); note("\n"); AFTER();
		fine = CALL(ASN1BERDecEoid)(d, 6, &e); note("eoid %d err %d\n", fine, d->err);
		if (fine) { bytes("eoid", e.value, e.length); fine = CALL(ASN1BEREoid2DotVal)(d, &e, &dots); note("dots %d %s err %d\n", fine, dots ? dots : "none", d->err); if (fine) CALL(ASN1Free)(dots); CALL(ASN1BEREoid_free)(&e); note("eoid freed %d %u\n", e.value != NULL, e.length); }
		break;
	}
	case 9: { double r = 0; fine = CALL(ASN1BERDecDouble)(d, 9, &r); ULONGLONG raw; CopyMemory(&raw, &r, 8); note("real %d %08x%08x err %d\n", fine, (UINT)(raw >> 32), (UINT)raw, d->err); break; }
	case 0x18: { ASN1generalizedtime_t t = {0}; fine = CALL(ASN1BERDecGeneralizedTime)(d, 24, &t); note("time %d err %d %u-%u-%u %u:%u:%u.%u %u %d\n", fine, d->err, t.year, t.month, t.day, t.hour, t.minute, t.second, t.millisecond, t.universal, t.diff); break; }
	case 0x17: { ASN1utctime_t t = {0}; fine = CALL(ASN1BERDecUTCTime)(d, 23, &t); note("utc %d err %d %u-%u-%u %u:%u:%u %u %d\n", fine, d->err, t.year, t.month, t.day, t.hour, t.minute, t.second, t.universal, t.diff); break; }
	case 0x30: {
		ASN1decoding_t in = NULL; ASN1octet_t *end = NULL; int value = 0, more;
		fine = CALL(ASN1BERDecExplicitTag)(d, 0x10, &in, &end); note("explicit %d err %d same %d end %d\n", fine, d->err, in == d, end ? (int)(end - d->buf) : -1);
		if (!fine) break;
		more = CALL(ASN1BERDecNotEndOfContents)(in, end); note("more %d\n", more);
		fine = CALL(ASN1BERDecS32Val)(in, 2, (void *)&value); note("inner %d %d err %d\n", fine, value, in->err);
		more = CALL(ASN1BERDecNotEndOfContents)(in, end); note("more %d\n", more);
		fine = CALL(ASN1BERDecEndOfContents)(d, in, end); note("endof %d err %d pos %d\n", fine, d->err, (int)(d->pos - d->buf));
		break;
	}
	}
	(void)value;
	d->err = 0;
	d->pos = d->buf + d->size;
	if (step == 0) { d->pos = d->buf + 1; note("check %d", CALL(ASN1BERDecCheck)(d, 2)); {
		note(" %d", CALL(ASN1BERDecCheck)(d, 3));
		note(" err %d", d->err);
		note("\n");
	} d->err = 0; }
	if (step == 1) return 0;
	if (step == 2) { CALL(ASN1DecSetError)(d, ASN1_ERR_CHOICE); return 0; }
	if (step == 3) CALL(ASN1DecSetError)(d, ASN1_WRN_EXTENDED);
	return 1;
}
static void state(const char *what, ASN1decoding_t d, int answer, void *out)
{
	note("%s %d", what, answer);
	if (d) note(" magic %x version %x err %d len %u size %u bit %u pos %d rule %x flags %x out %d", d->magic, d->version, d->err, d->len, d->size, d->bit, d->buf ? (int)(d->pos - d->buf) : -1, d->eRule, d->dwFlags, out != NULL);
	note("\n");
}
static void compares(void)
{
	static BYTE v[][6] = {{0}, {5}, {0xff}, {0, 0x80}, {0x7f, 0xff}, {0, 0, 0, 5}, {0, 0xff, 0xff, 0xff, 0xff}, {0x80, 0, 0, 0}, {1, 0, 0, 0, 0}};
	static const int n[] = {1, 1, 1, 2, 2, 4, 5, 4, 5};
	const compare_t compare = (compare_t)GetProcAddress(library, "ASN1intx_cmp");
	for (int i = 0; i < 9; ++i) {
		ASN1intx_t a = {n[i], v[i]}, r = {0};
		note("intx %d", i);
		note(": int %d", CALL(ASN1intx2int32)(&a));
		note(" uint %u", CALL(ASN1intx2uint32)(&a));
		note(" is %d", CALL(ASN1intxisuint32)(&a));
		note(" octets %u\n", CALL(ASN1intx_uoctets)(&a));
		for (int j = 0; j < 9; ++j) {
			ASN1intx_t b = {n[j], v[j]};
			const int order = compare(&a, &b);
			note("cmp %d", order > 0 ? 1 : order < 0 ? -1 : 0);
			CALL(ASN1intx_add)(&r, &a, &b); bytes(" add", r.value, r.length); CALL(ASN1intx_free)(&r);
			CALL(ASN1intx_sub)(&r, &a, &b); bytes(" sub", r.value, r.length); CALL(ASN1intx_free)(&r);
		}
	}
	static const UINT u[] = {0, 1, 127, 128, 255, 256, 65535, 65536, 0xffffff, 0x1000000, 0x80000000, 0xffffffff};
	for (int i = 0; i < 12; ++i) {
		ASN1intx_t r = {0};
		CALL(ASN1intx_setuint32)(&r, u[i]);
		note("%u ", CALL(ASN1uint32_uoctets)(u[i])); bytes("set", r.value, r.length);
	}
	for (int i = 0; i < 7; ++i) for (int j = 0; j < 7; ++j) {
		note("%d", CALL(ASN1objectidentifier2_cmp)(&flat[i], &flat[j]));
		note("%s", j == 6 ? "\n" : " ");
	}
	for (int i = 0; i < 5; ++i) for (int j = 0; j < 5; ++j) {
		note("%d", CALL(ASN1generalizedtime_cmp)(&times[i], &times[j]));
		note("%s", j == 4 ? "\n" : " ");
	}
	for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) {
		note("%d", CALL(ASN1utctime_cmp)(&shorts[i], &shorts[j]));
		note("%s", j == 3 ? "\n" : " ");
	}
	ASN1octetstring_t o[] = {{0, NULL}, {2, (BYTE *)"ab"}, {3, (BYTE *)"abc"}, {2, (BYTE *)"b\xff"}, {2, (BYTE *)"a\xff"}};
	for (int i = 0; i < 5; ++i) for (int j = 0; j < 5; ++j) { note("%d ", CALL(ASN1octetstring_cmp)(&o[i], &o[j])); note("%d ", CALL(ASN1charstring_cmp)((void *)&o[i], (void *)&o[j])); {
		note("%d", CALL(ASN1open_cmp)((void *)&o[i], (void *)&o[j]));
		note("%s", j == 4 ? "\n" : " / ");
	} }
	ASN1bitstring_t b[] = {{0, NULL}, {8, (BYTE *)"\xa0"}, {4, (BYTE *)"\xa7"}, {3, (BYTE *)"\xbf"}, {9, (BYTE *)"\xa0\x80"}, {16, (BYTE *)"\xa0\x00"}};
	for (int t = 0; t < 2; ++t) for (int i = 0; i < 6; ++i) for (int j = 0; j < 6; ++j) {
		note("%d", CALL(ASN1bitstring_cmp)(&b[i], &b[j], t));
		note("%s", j == 5 ? "\n" : " ");
	}
	note("%d ", CALL(ASN1ztcharstring_cmp)("ab", "abc")); note("%d ", CALL(ASN1ztcharstring_cmp)("b", "abc")); note("%d ", CALL(ASN1ztcharstring_cmp)("", "")); note("%d ", CALL(ASN1ztcharstring_cmp)("a", "\xe9")); note("%d\n", CALL(ASN1ztcharstring_cmp)("z", "a"));
	note("%d ", CALL(ASN1ztchar16string_cmp)(L"ab", L"abc")); note("%d ", CALL(ASN1ztchar16string_cmp)(L"b", L"abc")); note("%d\n", CALL(ASN1ztchar16string_cmp)(L"\xffff", L"a"));
	struct { UINT bits; BYTE v[4]; } z[] = {{32, {0xa0, 0, 0, 0}}, {13, {0x01, 0x07}}, {8, {0}}, {0, {0}}, {10, {0xff, 0xff}}};
	for (int i = 0; i < 5; ++i) { UINT n = z[i].bits; const int a = CALL(ASN1BEREncRemoveZeroBits)((void *)&n, z[i].v); note("zero bits %d %u\n", a, n); }
}
static int part;
static BYTE big[5000];
static int WINAPI several(ASN1encoding_t e, ASN1uint32_t tag, void *data)
{
	(void)tag; (void)data;
	int fine = 1;
	ASN1encodedOID_t dotted = {7, NULL};
	ASN1charstring_t text = {4, "ab\xe9z"};
	static char *const dots[] = {"", "1", "1.2", "1.2.", "abc", "3.50.1", "0.39.127", "1.2.4294967295", "1.2.4294967296", "1..2", "1.2.3.4.5.6.7.8.9.10.11.12.13.14.15.16.17.18.19.20", "2.999"};
	static const int many[] = {1, 250, 1020, 1021, 1022, 1030, 3000, 5000};
	if (part < 12) {
		fine = CALL(ASN1BERDotVal2Eoid)(e, dots[part], &dotted);
		note("dotted %s %d err %d ", dots[part], fine, e->err);
		if (fine) bytes("made", dotted.value, dotted.length); else note("none\n");
		e->err = 0;
		if (fine) CALL(ASN1BEREoid_free)(&dotted);
		return 1;
	}
	if (part < 20) {
		return CALL(ASN1BEREncOctetString)(e, 4, many[part - 12], big);
	}
	switch (part) {
	case 20: for (int i = 0; i < 400; ++i) CALL(ASN1BEREncS32)(e, 2, i); return 1;
	case 21: { ASN1intx_t none = {0, NULL}; return CALL(ASN1BEREncSX)(e, 2, &none); }
	case 22: return CALL(ASN1BEREncUTF8String)(e, 12, 1, L"\xd800");
	case 23: { ASN1generalizedtime_t t = {5, 1, 2, 3, 4, 5, 12, 1, 0}; return CALL(ASN1BEREncGeneralizedTime)(e, 24, &t); }
	case 24: { ASN1open_t o = {.length = 0}; return CALL(ASN1BEREncOpenType)(e, &o); }
	case 25: note("fine %d\n", CALL(ASN1BEREncCheck)(e, 5)); note("size %u pos %d\n", e->size, (int)(e->pos - e->buf)); note("fine %d\n", CALL(ASN1BEREncCheck)(e, 5000)); note("size %u\n", e->size); return CALL(ASN1BEREncNull)(e, 5);
	case 26: return CALL(ASN1BEREncBool)(e, 1, 77);
	case 27: return CALL(ASN1DEREncOctetString)(e, 4, 5, blob);
	case 28: return CALL(ASN1DEREncBitString)(e, 3, 13, blob);
	case 29: return CALL(ASN1DEREncCharString)(e, 22, 4, "ab\xe9z");
	case 30: return CALL(ASN1DEREncChar16String)(e, 30, 4, wide);
	case 31: return CALL(ASN1DEREncChar32String)(e, 28, 3, huge);
	case 32: return CALL(ASN1DEREncMultibyteString)(e, 30, &text);
	case 33: return CALL(ASN1DEREncZeroMultibyteString)(e, 30, "ab\xe9z");
	case 34: return CALL(ASN1DEREncUTF8String)(e, 12, 6, unicode);
	case 35: return CALL(ASN1CEREncChar16String)(e, 30, 4, wide);
	case 36: return CALL(ASN1CEREncChar32String)(e, 28, 3, huge);
	case 37: return CALL(ASN1CEREncMultibyteString)(e, 30, &text);
	case 38: return CALL(ASN1CEREncZeroMultibyteString)(e, 30, "ab\xe9z");
	case 39: return CALL(ASN1DEREncGeneralizedTime)(e, 24, &times[1]);
	case 40: return CALL(ASN1DEREncUTCTime)(e, 23, &shorts[3]);
	case 41: { void *block = NULL; ASN1encoding_t inner = NULL; note("begin %d\n", CALL(ASN1DEREncBeginBlk)(e, ASN1_DER_SET_OF_BLOCK, &block)); for (int i = 4; i--;) { note("new %d ", CALL(ASN1DEREncNewBlkElement)(block, &inner)); note("put %d ", CALL(ASN1BEREncS32)(inner, 2, i)); note("flush %d\n", CALL(ASN1DEREncFlushBlkElement)(block)); } return CALL(ASN1DEREncEndBlk)(block); }
	case 42: return CALL(ASN1BEREncOctetString)(e, 4, 1023, big) && CALL(ASN1BEREncOctetString)(e, 4, 1023, big);
	case 43: return CALL(ASN1BEREncCheck)(e, 3000);
	}
	return 1;
}
static int WINAPI taken(ASN1decoding_t d, ASN1uint32_t tag, void *data)
{
	(void)tag; (void)data;
	const int fine = CALL(ASN1BERDecNull)(d, 5);
	note("taken %d pos %d\n", fine, (int)(d->pos - d->buf));
	return fine;
}
static void more(void)
{
	const ASN1GenericFun_t encoders[] = {(ASN1GenericFun_t)several, (ASN1GenericFun_t)none}, decoders[] = {(ASN1GenericFun_t)taken, (ASN1GenericFun_t)none};
	const ASN1FreeFun_t frees[] = {loosen, loosen};
	const ASN1uint32_t sizes[] = {64, 16};
	ASN1module_t module = CALL(ASN1_CreateModule)(0x10000, ASN1_BER_RULE_DER, 0, 2, encoders, decoders, frees, sizes, 0x74736574);
	ASN1encoding_t e = NULL, child = NULL;
	ASN1decoding_t d = NULL, inner = NULL;
	BYTE room[64];
	int answer = CALL(ASN1_CreateEncoder)(NULL, &e, NULL, 0, NULL); note("no module %d %d\n", answer, e != NULL);
	answer = CALL(ASN1_CreateEncoder)(module, NULL, NULL, 0, NULL); note("no place %d\n", answer);
	answer = CALL(ASN1_CreateEncoder)(module, &e, room, 64, NULL); note("with room %d %d\n", answer, e != NULL);
	if (e) {
		name("roomy", e, answer);
		part = 26; answer = CALL(ASN1_Encode)(e, &part, 0, 0, NULL, 0); name("roomy", e, answer); bytes("room", room, 6);
		answer = CALL(ASN1_Encode)(e, &part, 1, 0, NULL, 0); name("empty", e, answer); bytes("room", room, 6);
		answer = CALL(ASN1_CreateEncoder)(module, &child, NULL, 0, e); note("child %d parent len %u\n", answer, e->len);
		if (child) { name("child", child, answer); CALL(ASN1_CloseEncoder2)(child); child = NULL; }
		answer = CALL(ASN1_CreateEncoder)(module, &child, room, 9, e); note("roomy child %d\n", answer);
		if (child) { name("child", child, answer); CALL(ASN1_CloseEncoder)(child); }
		CALL(ASN1_CloseEncoder)(e);
	}
	answer = CALL(ASN1_CreateEncoder)(module, &e, NULL, 0, NULL); note("again %d\n", answer);
	for (part = 0; part < 44; ++part) {
		answer = CALL(ASN1_Encode)(e, &part, 0, ASN1ENCODE_ALLOCATEBUFFER, NULL, 0);
		note("%d ", part); name("part", e, answer);
		if (answer >= 0) bytes("bytes", e->buf, e->len > 40 ? 40 : e->len);
		if (e->buf) CALL(ASN1_FreeEncoded)(e, e->buf);
	}
	CALL(ASN1_FreeEncoded)(e, NULL);
	part = 26;
	answer = CALL(ASN1_Encode)(e, &part, 0, 0, NULL, 0); name("flagless", e, answer);
	answer = CALL(ASN1_Encode)(e, &part, 0, ASN1ENCODE_APPEND, NULL, 0); name("appended", e, answer);
	answer = CALL(ASN1_Encode)(e, &part, 0, 0, NULL, 0); name("flagless", e, answer);
	CALL(ASN1_CloseEncoder)(e);
	answer = CALL(ASN1_CreateDecoder)(module, &d, NULL, 0, NULL); state("decoder", d, answer, NULL);
	BYTE two[] = {5, 0, 5, 0, 9};
	void *out = NULL;
	answer = CALL(ASN1_Decode)(d, &out, 0, ASN1DECODE_SETBUFFER, two, 5); state("first", d, answer, out);
	answer = CALL(ASN1_Decode)(d, &out, 0, ASN1DECODE_APPENDED, two, 5); state("appended", d, answer, out);
	answer = CALL(ASN1_Decode)(d, &out, 0, ASN1DECODE_APPENDED, two, 5); state("appended", d, answer, out);
	answer = CALL(ASN1_Decode)(d, &out, 0, ASN1DECODE_REWINDBUFFER, two, 5); state("rewound", d, answer, out);
	answer = CALL(ASN1_Decode)(d, &out, 0, 0, NULL, 0); state("plain", d, answer, out);
	answer = CALL(ASN1_Decode)(d, &out, 0, 0, two, 2); state("plain buffer", d, answer, out);
	answer = CALL(ASN1_Decode)(d, &out, 0, ASN1DECODE_SETBUFFER, two, 2); state("exact", d, answer, out);
	answer = CALL(ASN1_Decode)(d, &out, 0, ASN1DECODE_SETBUFFER | ASN1DECODE_AUTOFREEBUFFER, two, 2); state("auto", d, answer, out);
	answer = CALL(ASN1_CreateDecoder)(module, &inner, NULL, 0, d); note("inner %d\n", answer); state("inner", inner, answer, NULL);
	if (inner) CALL(ASN1_CloseDecoder)(inner);
	inner = NULL;
	answer = CALL(ASN1_CreateDecoder)(module, &inner, two + 2, 3, d); note("inner %d %d\n", answer, inner && inner->buf == two + 2); state("inner", inner, answer, NULL);
	if (inner) CALL(ASN1_CloseDecoder)(inner);
	inner = NULL;
	answer = CALL(ASN1_CreateDecoderEx)(module, &inner, two, 5, NULL, 0x1000); note("ex %d\n", answer); state("ex", inner, answer, NULL);
	if (inner) CALL(ASN1_CloseDecoder)(inner);
	answer = CALL(ASN1_CreateDecoder)(NULL, &inner, two, 5, NULL); note("no module %d\n", answer);
	ASN1optionparam_t option = {.eOption = ASN1OPT_SET_DECODED_BUFFER};
	static BYTE decoded[4096];
	option.Buffer.pbBuf = decoded; option.Buffer.cbBufSize = sizeof decoded;
	note("set decoded %d\n", CALL(ASN1_SetDecoderOption)(d, &option));
	option.eOption = ASN1OPT_DEL_DECODED_BUFFER; note("delete decoded %d\n", CALL(ASN1_SetDecoderOption)(d, &option));
	option.eOption = ASN1OPT_NOT_REUSE_BUFFER; note("decoder not reuse %d\n", CALL(ASN1_SetDecoderOption)(d, &option));
	option.eOption = ASN1OPT_REWIND_BUFFER; note("decoder rewind %d\n", CALL(ASN1_SetDecoderOption)(d, &option));
	note(" %d", 0);
	note("\n");
	BYTE *memory = CALL(ASN1DecAlloc)(d, 40); note("allocated\n"); bytes("allocated", memory, 40);
	FillMemory(memory, 40, 7); memory = CALL(ASN1DecRealloc)(d, memory, 60); bytes("moved", memory, 60);
	memory = CALL(ASN1DecRealloc)(d, memory, 0); note("to nothing %d err %d\n", memory != NULL, d->err); CALL(ASN1Free)(memory);
	memory = CALL(ASN1DecRealloc)(d, NULL, 8); note("from nothing %d err %d\n", memory != NULL, d->err); CALL(ASN1Free)(memory);
	d->err = 0; answer = CALL(ASN1DecSetError)(d, ASN1_ERR_BADTAG); note("set %d %d\n", answer, d->err);
	answer = CALL(ASN1DecSetError)(d, ASN1_WRN_NOEOD); note("set %d %d\n", answer, d->err);
	answer = CALL(ASN1DecSetError)(d, ASN1_SUCCESS); note("set %d %d\n", answer, d->err);
	CALL(ASN1_FreeDecoded)(d, NULL, 0); note("freed none\n");
	memory = CALL(ASN1DecAlloc)(d, 8); CALL(ASN1_FreeDecoded)(d, memory, ASN1DECFREE_NON_PDU_ID); note("freed other\n");
	CALL(ASN1_FreeDecoded)(d, two, 7); note("freed wrong\n");
	CALL(ASN1_CloseDecoder)(d);
	CALL(ASN1_CloseModule)(module);
	static const WCHAR *const words[] = {L"", L"a", L"A", L"z", L"\xe9", L"\x7fff", L"\x8000", L"\xffff", L"ab"};
	for (int i = 0; i < 9; ++i) for (int j = 0; j < 9; ++j) {
		note("%d", CALL(ASN1ztchar16string_cmp)((WCHAR *)words[i], (WCHAR *)words[j]));
		note("%s", j == 8 ? "\n" : " ");
	}
	for (int i = 0; i < 9; ++i) for (int j = 0; j < 9; ++j) { ASN1char16string_t a = {lstrlenW(words[i]), (WCHAR *)words[i]}, b = {lstrlenW(words[j]), (WCHAR *)words[j]}; {
		note("%d", CALL(ASN1char16string_cmp)(&a, &b));
		note("%s", j == 8 ? "\n" : " ");
	} }
	static ASN1char32_t longs[][3] = {{0}, {'a'}, {'z'}, {0x7fffffff}, {0x80000000}, {0xffffffff}, {'a', 'b'}};
	const compare_t longer = (compare_t)GetProcAddress(library, "ASN1ztchar32string_cmp");
	for (int i = 0; i < 7; ++i) for (int j = 0; j < 7; ++j) {
		note("%d", longer((void *)longs[i], (void *)longs[j]));
		note("%s", j == 6 ? "\n" : " ");
	}
	for (int i = 0; i < 7; ++i) for (int j = 0; j < 7; ++j) { ASN1char32string_t a = {i == 0 ? 0 : i == 6 ? 2 : 1, longs[i]}, b = {j == 0 ? 0 : j == 6 ? 2 : 1, longs[j]}; {
		note("%d", CALL(ASN1char32string_cmp)(&a, &b));
		note("%s", j == 6 ? "\n" : " ");
	} }
	int (WINAPI *remove)(ASN1uint32_t *, BYTE *, ASN1uint32_t) = (void *)GetProcAddress(library, "ASN1BEREncRemoveZeroBits2");
	for (UINT least = 0; least < 40; least += 5) { ASN1uint32_t n = 32; BYTE v[4] = {0xa0, 0x10}; const int a = remove(&n, v, least); note("least %u: %d %u\n", least, a, n); }
	struct ASN1objectidentifier_s one[] = {{&one[1], 1}, {NULL, 2}}, two_of[] = {{&two_of[1], 1}, {&two_of[2], 2}, {NULL, 9}}, third[] = {{NULL, 5}};
	ASN1objectidentifier_t lists[] = {one, two_of, third};
	for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) {
		note("%d", CALL(ASN1objectidentifier_cmp)(&lists[i], &lists[j]));
		note("%s", j == 2 ? "\n" : " ");
	}
}
void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	library = LoadLibraryW(L"msasn1.dll");
	if (!library) { note("no library\n"); measured_end(); return; }
	for (int i = 0; i < sizeof blob; ++i) blob[i] = (BYTE)(i + 1);
	static const UINT values[] = {1, 3, 6, 1, 4, 1, 311};
	for (int i = 0; i < 7; ++i) { parts[i].value = values[i]; parts[i].next = i < 6 ? &parts[i + 1] : NULL; }
	const ASN1GenericFun_t encoders[] = {(ASN1GenericFun_t)encode, (ASN1GenericFun_t)none}, decoders[] = {(ASN1GenericFun_t)decode, (ASN1GenericFun_t)none};
	const ASN1FreeFun_t frees[] = {loosen, loosen};
	const ASN1uint32_t sizes[] = {64, 16};
	static const int rules[] = {ASN1_BER_RULE_DER, ASN1_BER_RULE_BER, ASN1_BER_RULE_CER};
	for (int r = 0; r < 3; ++r) {
		ASN1module_t module = CALL(ASN1_CreateModule)(0x10000, rules[r], ASN1FLAGS_NOASSERT, 2, encoders, decoders, frees, sizes, 0x74736574);
		note("module %d\n", module != NULL);
		if (!module) continue;
		note("%x %x %x %u %d %d %d %d\n", module->nModuleName, module->eRule, module->dwFlags, module->cPDUs, module->apfnFreeMemory == frees, module->acbStructSize == sizes, (void *)module->BER.apfnEncoder == encoders, (void *)module->BER.apfnDecoder == decoders);
		ASN1encoding_t e = NULL;
		int answer = CALL(ASN1_CreateEncoder)(module, &e, NULL, 0, NULL);
		note("encoder %d magic %x version %x module %d size %u\n", answer, e->magic, e->version, e->module == module, e->size);
		name("made", e, answer);
		for (step = 0; step < STEPS; ++step) {
			if (r && step < 45) continue;
			answer = CALL(ASN1_Encode)(e, &step, 0, ASN1ENCODE_ALLOCATEBUFFER, NULL, 0);
			note("%d ", step); name("encode", e, answer);
			if (e->buf && answer >= 0) { bytes("bytes", e->buf, e->len); CALL(ASN1_FreeEncoded)(e, e->buf); }
		}
		BYTE room[64];
		step = 3; FillMemory(room, 64, 0xcc);
		answer = CALL(ASN1_Encode)(e, &step, 0, ASN1ENCODE_SETBUFFER, room, 64); name("set", e, answer); note("own %d\n", e->buf == room); bytes("room", room, 8);
		step = 5; answer = CALL(ASN1_Encode)(e, &step, 0, ASN1ENCODE_APPEND, NULL, 0); name("append", e, answer); bytes("room", room, 12);
		step = 6; answer = CALL(ASN1_Encode)(e, &step, 0, ASN1ENCODE_REUSEBUFFER, NULL, 0); name("reuse", e, answer); bytes("room", room, 12);
		step = 12; answer = CALL(ASN1_Encode)(e, &step, 0, ASN1ENCODE_SETBUFFER, room, 3); name("small", e, answer);
		answer = CALL(ASN1_Encode)(e, &step, 0, 0, NULL, 0); name("plain", e, answer);
		answer = CALL(ASN1_Encode)(e, &step, 1, ASN1ENCODE_ALLOCATEBUFFER, NULL, 0); name("second", e, answer);
		answer = CALL(ASN1_Encode)(e, &step, 2, ASN1ENCODE_ALLOCATEBUFFER, NULL, 0); name("beyond", e, answer);
		answer = CALL(ASN1_Encode)(e, NULL, 1, ASN1ENCODE_ALLOCATEBUFFER, NULL, 0); name("nothing", e, answer);
		answer = CALL(ASN1_Encode)(NULL, &step, 0, 0, NULL, 0); note("no encoder %d\n", answer);
		ASN1optionparam_t option = {.eOption = ASN1OPT_GET_RULE};
		note("get rule %d", CALL(ASN1_GetEncoderOption)(e, &option));
		note(" %x", option.eRule);
		note("\n");
		option.eOption = ASN1OPT_CHANGE_RULE; option.eRule = ASN1_BER_RULE_BER;
		answer = CALL(ASN1_SetEncoderOption)(e, &option); name("change", e, answer);
		option.eOption = ASN1OPT_NOT_REUSE_BUFFER; note("not reuse %d\n", CALL(ASN1_SetEncoderOption)(e, &option));
		option.eOption = ASN1OPT_REWIND_BUFFER; note("rewind %d\n", CALL(ASN1_SetEncoderOption)(e, &option));
		option.eOption = 0x999; note("odd %d", CALL(ASN1_SetEncoderOption)(e, &option)); note(" %d\n", CALL(ASN1_GetEncoderOption)(e, &option));
		ASN1encoding_t child = NULL;
		answer = CALL(ASN1_CreateEncoder)(module, &child, NULL, 0, e); note("child %d %d\n", answer, child == e); if (child) name("child", child, answer);
		if (child && child != e) CALL(ASN1_CloseEncoder)(child);
		CALL(ASN1_CloseEncoder)(e);
		ASN1decoding_t d = NULL;
		answer = CALL(ASN1_CreateDecoder)(module, &d, NULL, 0, NULL); state("decoder", d, answer, NULL);
		for (step = 0; step < ARRAYSIZE(samples); ++step) {
			void *out = NULL;
			bytes("sample", samples[step].text, samples[step].size);
			answer = CALL(ASN1_Decode)(d, &out, 0, ASN1DECODE_SETBUFFER, (BYTE *)samples[step].text, samples[step].size); state("decode", d, answer, out);
			if (out) CALL(ASN1_FreeDecoded)(d, out, 0);
		}
		void *out = NULL;
		step = 12; BYTE two[] = {5, 0, 5, 0, 9};
		answer = CALL(ASN1_Decode)(d, &out, 1, ASN1DECODE_SETBUFFER, two, 5); state("unread", d, answer, out);
		answer = CALL(ASN1_Decode)(d, &out, 1, ASN1DECODE_REWINDBUFFER, NULL, 0); state("rewound", d, answer, out);
		answer = CALL(ASN1_Decode)(d, &out, 1, ASN1DECODE_APPENDED, two, 5); state("appended", d, answer, out);
		answer = CALL(ASN1_Decode)(d, &out, 2, ASN1DECODE_SETBUFFER, two, 5); state("beyond", d, answer, out);
		answer = CALL(ASN1_Decode)(d, NULL, 1, ASN1DECODE_SETBUFFER, two, 5); state("nowhere", d, answer, NULL);
		answer = CALL(ASN1_Decode)(d, &out, 1, ASN1DECODE_SETBUFFER, NULL, 0); state("nothing", d, answer, out);
		option.eOption = ASN1OPT_GET_RULE; {
			note("get rule %d", CALL(ASN1_GetDecoderOption)(d, &option));
			note(" %x", option.eRule);
			note("\n");
		}
		option.eOption = ASN1OPT_GET_DECODED_BUFFER_SIZE; note("get size %d", CALL(ASN1_GetDecoderOption)(d, &option)); note(" %d\n", option.cbRequiredDecodedBufSize > 0);
		option.eOption = ASN1OPT_CHANGE_RULE; option.eRule = ASN1_BER_RULE_CER; answer = CALL(ASN1_SetDecoderOption)(d, &option); state("change", d, answer, NULL);
		option.eOption = 0x999; note("odd %d\n", CALL(ASN1_SetDecoderOption)(d, &option));
		CALL(ASN1_CloseDecoder)(d);
		CALL(ASN1_CloseModule)(module);
	}
	note("wrong %d", CALL(ASN1_CreateModule)(0x10000, 0, 0, 2, encoders, decoders, frees, sizes, 1) != NULL);
	note(" %d", CALL(ASN1_CreateModule)(0x20000, ASN1_BER_RULE_DER, 0, 2, encoders, decoders, frees, sizes, 1) != NULL);
	note(" %d", CALL(ASN1_CreateModule)(0x10000, ASN1_BER_RULE_DER, 0, 0, encoders, decoders, frees, sizes, 1) != NULL);
	note(" %d", CALL(ASN1_CreateModule)(0x10000, ASN1_PER_RULE_ALIGNED, 0, 2, encoders, decoders, frees, sizes, 1) != NULL);
	note(" %d\n", CALL(ASN1_CreateModule)(0x10000, ASN1_BER_RULE_DER, 0, 2, NULL, decoders, frees, sizes, 1) != NULL);
	compares();
	more();
	measured_end();
}
