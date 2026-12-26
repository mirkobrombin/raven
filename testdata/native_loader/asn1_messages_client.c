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
