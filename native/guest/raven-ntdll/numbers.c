/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: numbers as text and back, identifiers, random numbers, checksums and the arithmetic of 32-bit programs. */
#include "ntdll_private.h"

#undef RtlCompareMemory

static BOOL known_base(ULONG base)
{
	return !base || base == 2 || base == 8 || base == 10 || base == 16;
}

/* The digits of a value, from the end of `text`, which has room for 64; the first one's index. */
static int digits_of(ULONGLONG value, ULONG base, char text[64])
{
	int at = 64;
	if (!base)
		base = 10;
	do {
		const int digit = (int)(value % base);
		text[--at] = (char)(digit < 10 ? '0' + digit : 'A' + digit - 10);
	} while (value /= base);
	return at;
}

/* A number after blanks, with a sign and, when no base is given, a prefix that names one; it ends at the first other character. */
static NTSTATUS number_from(const WCHAR *text, SIZE_T length, ULONG base, ULONG *value)
{
	SIZE_T at = 0;
	BOOL negative = FALSE;
	ULONG total = 0;
	if (!known_base(base))
		return STATUS_INVALID_PARAMETER;
	if (!value)
		return STATUS_ACCESS_VIOLATION;
	while (at < length && text[at] && text[at] <= ' ')
		++at;
	if (at < length && (text[at] == '+' || text[at] == '-'))
		negative = text[at++] == '-';
	if (!base) {
		base = 10;
		if (at + 1 < length && text[at] == '0') {
			const WCHAR mark = text[at + 1];
			base = mark == 'b' ? 2 : mark == 'o' ? 8 : mark == 'x' ? 16 : 10;
			if (base != 10)
				at += 2;
		}
	}
	for (; at < length; ++at) {
		const WCHAR character = upper_character(text[at]);
		const ULONG digit = character >= '0' && character <= '9' ? character - '0' : character >= 'A' && character <= 'F' ? character - 'A' + 10 : 16;
		if (digit >= base)
			break;
		total = total * base + digit;
	}
	*value = negative ? 0 - total : total;
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlCharToInteger(const char *text, ULONG base, ULONG *value)
{
	WCHAR wide[80];
	SIZE_T length = 0;
	while (*text && (BYTE)*text <= ' ')
		++text;
	while (length < ARRAYSIZE(wide) && text[length]) {
		wide[length] = (BYTE)text[length];
		++length;
	}
	return number_from(wide, length, base, value);
}

NATIVE(NTSTATUS) RtlUnicodeStringToInteger(const UNICODE_STRING *text, ULONG base, ULONG *value)
{
	return number_from(text->Buffer, text->Length / sizeof(WCHAR), base, value);
}

/* The terminator is written when there is room for it. */
NATIVE(NTSTATUS) RtlLargeIntegerToChar(const ULONGLONG *value, ULONG base, ULONG length, char *text)
{
	char digits[64];
	if (!known_base(base))
		return STATUS_INVALID_PARAMETER;
	const int first = digits_of(*value, base, digits);
	const ULONG count = 64 - first;
	if (count > length)
		return STATUS_BUFFER_OVERFLOW;
	if (!text)
		return STATUS_ACCESS_VIOLATION;
	CopyMemory(text, digits + first, count);
	if (count < length)
		text[count] = 0;
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlIntegerToChar(ULONG value, ULONG base, ULONG length, char *text)
{
	const ULONGLONG wide = value;
	return RtlLargeIntegerToChar(&wide, base, length, text);
}

NATIVE(NTSTATUS) RtlInt64ToUnicodeString(ULONGLONG value, ULONG base, UNICODE_STRING *text)
{
	char digits[64];
	if (!known_base(base))
		return STATUS_INVALID_PARAMETER;
	const int first = digits_of(value, base, digits), count = 64 - first;
	text->Length = (USHORT)(count * sizeof(WCHAR));
	if (text->Length > text->MaximumLength)
		return STATUS_BUFFER_OVERFLOW;
	for (int index = 0; index < count; ++index)
		text->Buffer[index] = digits[first + index];
	if (text->Length + sizeof(WCHAR) <= text->MaximumLength)
		text->Buffer[count] = 0;
	return STATUS_SUCCESS;
}

/* Where the bytes of an identifier stand in {xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}. */
static const BYTE guid_places[16] = {7, 5, 3, 1, 12, 10, 17, 15, 20, 22, 25, 27, 29, 31, 33, 35};

NATIVE(NTSTATUS) RtlStringFromGUID(const GUID *guid, UNICODE_STRING *text)
{
	static const WCHAR shape[] = L"{00000000-0000-0000-0000-000000000000}", hex[] = L"0123456789ABCDEF";
	if (!RtlCreateUnicodeString(text, shape))
		return STATUS_NO_MEMORY;
	for (int index = 0; index < 16; ++index) {
		text->Buffer[guid_places[index]] = hex[((const BYTE *)guid)[index] >> 4];
		text->Buffer[guid_places[index] + 1] = hex[((const BYTE *)guid)[index] & 15];
	}
	return STATUS_SUCCESS;
}

static int hex_digit(WCHAR character)
{
	character = upper_character(character);
	return character >= '0' && character <= '9' ? character - '0' : character >= 'A' && character <= 'F' ? character - 'A' + 10 : -1;
}

NATIVE(NTSTATUS) RtlGUIDFromString(const UNICODE_STRING *text, GUID *guid)
{
	const WCHAR *at = text->Buffer;
	if (text->Length < 38 * sizeof(WCHAR) || at[0] != '{' || at[9] != '-' || at[14] != '-' || at[19] != '-' || at[24] != '-' || at[37] != '}')
		return STATUS_INVALID_PARAMETER;
	for (int index = 0; index < 16; ++index) {
		const int high = hex_digit(at[guid_places[index]]), low = hex_digit(at[guid_places[index] + 1]);
		if (high < 0 || low < 0)
			return STATUS_INVALID_PARAMETER;
		((BYTE *)guid)[index] = (BYTE)(high << 4 | low);
	}
	return STATUS_SUCCESS;
}

/* The linear congruential generator the documentation of RtlUniform gives: D. H. Lehmer's, modulo 2^31 - 1. */
NATIVE(ULONG) RtlUniform(ULONG *seed)
{
	return *seed = (ULONG)((*seed * 0x7fffffedULL + 0x7fffffc3) % 0x7fffffff);
}

/* The generator's numbers in another order: each takes the place of one drawn earlier. */
NATIVE(ULONG) RtlRandomEx(ULONG *seed)
{
	static ULONG kept[128];
	const ULONG place = RtlUniform(seed) & (ARRAYSIZE(kept) - 1), drawn = RtlUniform(seed);
	const ULONG earlier = (ULONG)InterlockedExchange((LONG *)&kept[place], (LONG)drawn);
	return earlier ? earlier : drawn;
}

NATIVE(ULONG) RtlRandom(ULONG *seed)
{
	return RtlRandomEx(seed);
}

static ULONGLONG cyclic_sum(ULONGLONG initial, const BYTE *bytes, SIZE_T length, ULONGLONG polynomial)
{
	ULONGLONG sum = ~initial;
	while (length--) {
		sum ^= *bytes++;
		for (int bit = 0; bit < 8; ++bit)
			sum = sum >> 1 ^ (sum & 1 ? polynomial : 0);
	}
	return ~sum;
}

NATIVE(ULONG) RtlComputeCrc32(ULONG initial, const BYTE *bytes, LONG length)
{
	return (ULONG)cyclic_sum(0xffffffff00000000ULL | initial, bytes, length > 0 ? length : 0, 0xedb88320);
}

/* The two sums of newer programs: Castagnoli's, which the processor computes too, and the one of 64 bits that NVMe drives use. */
NATIVE(ULONG) RtlCrc32(const void *bytes, size_t length, ULONG initial)
{
	return (ULONG)cyclic_sum(0xffffffff00000000ULL | initial, bytes, length, 0x82f63b78);
}

NATIVE(ULONGLONG) RtlCrc64(const void *bytes, size_t length, ULONGLONG initial)
{
	return cyclic_sum(initial, bytes, length, 0x9a6c9329ac4bc9b5);
}

NATIVE(BOOLEAN) RtlIsZeroMemory(const void *memory, SIZE_T length)
{
	for (SIZE_T index = 0; index < length; ++index)
		if (((const BYTE *)memory)[index])
			return FALSE;
	return TRUE;
}

NATIVE(SIZE_T) RtlCompareMemory(const void *left, const void *right, SIZE_T length)
{
	SIZE_T same = 0;
	while (same < length && ((const BYTE *)left)[same] == ((const BYTE *)right)[same])
		++same;
	return same;
}

NATIVE(SIZE_T) RtlCompareMemoryUlong(const ULONG *memory, SIZE_T length, ULONG pattern)
{
	SIZE_T same = 0;
	while (same < length / sizeof(ULONG) && memory[same] == pattern)
		++same;
	return same * sizeof(ULONG);
}

NATIVE(void) RtlFillMemoryUlong(ULONG *memory, SIZE_T length, ULONG pattern)
{
	for (SIZE_T index = 0; index < length / sizeof(ULONG); ++index)
		memory[index] = pattern;
}

#undef RtlCopyMemory
NATIVE(void) RtlCopyMemory(void *target, const void *source, SIZE_T length)
{
	MoveMemory(target, source, length);
}

NATIVE(void) RtlCopyMemoryNonTemporal(void *target, const void *source, SIZE_T length)
{
	MoveMemory(target, source, length);
}

#ifdef _WIN64
NATIVE(USHORT) RtlUshortByteSwap(USHORT value)
{
	return (USHORT)(value << 8 | value >> 8);
}

NATIVE(ULONG) RtlUlongByteSwap(ULONG value)
{
	return __builtin_bswap32(value);
}

NATIVE(ULONGLONG) RtlUlonglongByteSwap(ULONGLONG value)
{
	return __builtin_bswap64(value);
}
#else
/* 64-bit arithmetic by call, for compilers of 32-bit programs that had none. */
NATIVE(LONGLONG) RtlLargeIntegerAdd(LONGLONG left, LONGLONG right) { return (LONGLONG)((ULONGLONG)left + (ULONGLONG)right); }
NATIVE(LONGLONG) RtlLargeIntegerSubtract(LONGLONG left, LONGLONG right) { return (LONGLONG)((ULONGLONG)left - (ULONGLONG)right); }
NATIVE(LONGLONG) RtlLargeIntegerNegate(LONGLONG value) { return (LONGLONG)(0 - (ULONGLONG)value); }
NATIVE(LONGLONG) RtlLargeIntegerShiftLeft(LONGLONG value, UCHAR count) { return (LONGLONG)((ULONGLONG)value << (count & 63)); }
NATIVE(LONGLONG) RtlLargeIntegerShiftRight(LONGLONG value, UCHAR count) { return (LONGLONG)((ULONGLONG)value >> (count & 63)); }
NATIVE(LONGLONG) RtlLargeIntegerArithmeticShift(LONGLONG value, UCHAR count) { return value >> (count & 63); }
NATIVE(LONGLONG) RtlConvertLongToLargeInteger(LONG value) { return value; }
NATIVE(ULONGLONG) RtlConvertUlongToLargeInteger(ULONG value) { return value; }
NATIVE(LONGLONG) RtlEnlargedIntegerMultiply(LONG left, LONG right) { return (LONGLONG)left * right; }
NATIVE(ULONGLONG) RtlEnlargedUnsignedMultiply(ULONG left, ULONG right) { return (ULONGLONG)left * right; }
NATIVE(LONGLONG) RtlExtendedIntegerMultiply(LONGLONG left, LONG right) { return left * right; }

NATIVE(ULONG) RtlEnlargedUnsignedDivide(ULONGLONG value, ULONG divisor, ULONG *rest)
{
	if (rest)
		*rest = (ULONG)(value % divisor);
	return (ULONG)(value / divisor);
}

NATIVE(ULONGLONG) RtlExtendedLargeIntegerDivide(ULONGLONG value, ULONG divisor, ULONG *rest)
{
	if (rest)
		*rest = (ULONG)(value % divisor);
	return value / divisor;
}

NATIVE(ULONGLONG) RtlLargeIntegerDivide(ULONGLONG value, ULONGLONG divisor, ULONGLONG *rest)
{
	if (rest)
		*rest = value % divisor;
	return value / divisor;
}
#endif

#define FIRST_NAMED_ATOM 0xc000

/* The atom that stands for a number, given as one or as "#" and its digits; numbers that no integer atom has give the first named one. */
NATIVE(BOOLEAN) RtlGetIntegerAtom(const WCHAR *name, USHORT *atom)
{
	ULONG value = 0;
	if (IS_INTRESOURCE(name)) {
		value = (USHORT)(ULONG_PTR)name;
		if (value >= FIRST_NAMED_ATOM)
			return FALSE;
	} else {
		if (*name++ != '#' || !*name)
			return FALSE;
		for (; *name; ++name) {
			if (*name < '0' || *name > '9')
				return FALSE;
			value = min(value * 10 + (*name - '0'), FIRST_NAMED_ATOM);
		}
	}
	if (atom)
		*atom = (USHORT)(value ? min(value, FIRST_NAMED_ATOM) : FIRST_NAMED_ATOM);
	return TRUE;
}

/* A number's digits, after as many zeros as the least length asks for. What doesn't fit is cut. */
NATIVE(NTSTATUS) RtlConvertLCIDToString(LCID value, ULONG base, ULONG least, WCHAR *text, ULONG room)
{
	char digits[64];
	if (!known_base(base) || least > ARRAYSIZE(digits))
		return STATUS_INVALID_PARAMETER;
	int at = digits_of(value, base, digits);
	while ((ULONG)(ARRAYSIZE(digits) - at) < least)
		digits[--at] = '0';
	const ULONG length = ARRAYSIZE(digits) - at, kept = room ? min(length, room - 1) : 0;
	for (ULONG index = 0; index < kept; ++index)
		text[index] = digits[at + index];
	if (room)
		text[kept] = 0;
	return kept == length ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}
