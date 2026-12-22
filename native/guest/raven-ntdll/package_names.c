/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: kernel32's calls that take the names of app packages apart and put them together. */
#include "ntdll_private.h"
#include <appmodel.h>
#include <wincrypt.h>

enum { name_length = 50, resource_length = 30, publisher_length = 13, version_length = 23, application_length = 64,
	family_length = name_length + 1 + publisher_length, full_length = family_length + 1 + version_length + 1 + 7 + 1 + resource_length };

static const struct {
	const WCHAR *name;
	UINT32 number;
} architectures[] = {{L"x86", PROCESSOR_ARCHITECTURE_INTEL}, {L"arm", PROCESSOR_ARCHITECTURE_ARM}, {L"x64", PROCESSOR_ARCHITECTURE_AMD64},
	{L"neutral", PROCESSOR_ARCHITECTURE_NEUTRAL}, {L"arm64", PROCESSOR_ARCHITECTURE_ARM64}};

typedef struct {
	WCHAR name[name_length + 1], resource[resource_length + 1], publisher[publisher_length + 1];
	PACKAGE_VERSION version;
	UINT32 architecture;
} package_name;

static BOOL is_plain(WCHAR character)
{
	return (character >= '0' && character <= '9') || (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z');
}

/* Copies the part of a name up to `end` or the end of the text, when it has from `least` to `most` letters, digits, dots and dashes. */
static const WCHAR *take_part(const WCHAR *at, WCHAR end, WCHAR *part, int least, int most)
{
	int count = 0;
	for (; *at && *at != end; ++at) {
		if (count == most || (!is_plain(*at) && *at != '.' && *at != '-'))
			return NULL;
		part[count++] = *at;
	}
	part[count] = 0;
	return count < least || *at != end ? NULL : end ? at + 1 : at;
}

static BOOL is_publisher(const WCHAR *text)
{
	int count = 0;
	for (; is_plain(text[count]); ++count)
		;
	return count == publisher_length && !text[count];
}

static BOOL read_version(const WCHAR *text, PACKAGE_VERSION *version)
{
	USHORT parts[4];
	for (int index = 0; index < 4; ++index) {
		ULONG value = 0;
		const WCHAR *start = text;
		for (; *text >= '0' && *text <= '9' && value <= 0xffff; ++text)
			value = value * 10 + *text - '0';
		if (text == start || value > 0xffff || *text != (index < 3 ? '.' : 0))
			return FALSE;
		parts[index] = (USHORT)value;
		++text;
	}
	version->Major = parts[0];
	version->Minor = parts[1];
	version->Build = parts[2];
	version->Revision = parts[3];
	return TRUE;
}

/* name_version_architecture_resource_publisher */
static BOOL read_full_name(const WCHAR *text, package_name *result)
{
	WCHAR version[version_length + 1], architecture[8];
	if (!text || !(text = take_part(text, '_', result->name, 3, name_length)) || !(text = take_part(text, '_', version, 7, version_length)) ||
		!(text = take_part(text, '_', architecture, 3, 7)) || !(text = take_part(text, '_', result->resource, 0, resource_length)) ||
		!take_part(text, 0, result->publisher, publisher_length, publisher_length) || !is_publisher(result->publisher) ||
		!read_version(version, &result->version))
		return FALSE;
	for (SIZE_T index = 0; index < ARRAYSIZE(architectures); ++index)
		if (CompareStringOrdinal(architectures[index].name, -1, architecture, -1, TRUE) == CSTR_EQUAL) {
			result->architecture = architectures[index].number;
			return TRUE;
		}
	return FALSE;
}

static BOOL read_family(const WCHAR *text, package_name *result)
{
	return text && (text = take_part(text, '_', result->name, 3, name_length)) &&
		take_part(text, 0, result->publisher, publisher_length, publisher_length) && is_publisher(result->publisher);
}

/* A name within a package starts each of its parts, which dots separate, with a letter. */
static BOOL is_application(const WCHAR *text)
{
	int count = 0;
	BOOL first = TRUE;
	for (; text && text[count]; ++count) {
		if (text[count] == '.' ? first : !is_plain(text[count]) || (first && text[count] <= '9'))
			return FALSE;
		first = text[count] == '.';
	}
	return count && count <= application_length && !first;
}

/* The thirteen characters that stand for a publisher: the first 65 bits of the SHA-256 of its name and a zero, five by five. */
static BOOL publisher_id(const WCHAR *publisher, WCHAR *result)
{
	BYTE digest[32];
	DWORD size = sizeof digest;
	HCRYPTPROV provider = 0;
	HCRYPTHASH hash = 0;
	const BOOL worked = CryptAcquireContextW(&provider, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) &&
		CryptCreateHash(provider, CALG_SHA_256, 0, 0, &hash) &&
		CryptHashData(hash, (const BYTE *)publisher, lstrlenW(publisher) * sizeof(WCHAR), 0) && CryptGetHashParam(hash, HP_HASHVAL, digest, &size, 0);
	if (hash)
		CryptDestroyHash(hash);
	if (provider)
		CryptReleaseContext(provider, 0);
	if (!worked)
		return FALSE;
	digest[8] = 0;
	for (int index = 0; index < publisher_length; ++index) {
		const int bit = index * 5;
		result[index] = L"0123456789abcdefghjkmnpqrstvwxyz"[((digest[bit / 8] << 8 | digest[bit / 8 + 1]) >> (11 - bit % 8)) & 31];
	}
	result[publisher_length] = 0;
	return TRUE;
}

static LONG write_text(const WCHAR *text, UINT32 *length, WCHAR *result)
{
	const UINT32 room = *length, needed = lstrlenW(text) + 1;
	*length = needed;
	if (room < needed)
		return ERROR_INSUFFICIENT_BUFFER;
	if (!result)
		return ERROR_INVALID_PARAMETER;
	CopyMemory(result, text, needed * sizeof(WCHAR));
	return ERROR_SUCCESS;
}

static WCHAR *append(WCHAR *at, const WCHAR *text)
{
	while (*text)
		*at++ = *text++;
	*at = 0;
	return at;
}

static LONG write_family(const package_name *package, UINT32 *length, WCHAR *result)
{
	WCHAR family[family_length + 1];
	append(append(append(family, package->name), L"_"), package->publisher);
	return write_text(family, length, result);
}

/* Checks the parts of an identity and completes the one of its publisher. */
static BOOL read_id(const PACKAGE_ID *id, package_name *result)
{
	if (!id || !id->name || !take_part(id->name, 0, result->name, 3, name_length) ||
		!take_part(id->resourceId ? id->resourceId : L"", 0, result->resource, 0, resource_length))
		return FALSE;
	result->version = id->version;
	result->architecture = id->processorArchitecture;
	if (id->publisherId && *id->publisherId) {
		if (!is_publisher(id->publisherId))
			return FALSE;
		append(result->publisher, id->publisherId);
		return TRUE;
	}
	return id->publisher && *id->publisher && publisher_id(id->publisher, result->publisher);
}

NATIVE(LONG) VerifyPackageFullName(const WCHAR *name)
{
	package_name package;
	return read_full_name(name, &package) ? ERROR_SUCCESS : ERROR_INVALID_PARAMETER;
}

NATIVE(LONG) VerifyPackageFamilyName(const WCHAR *name)
{
	package_name package;
	return read_family(name, &package) ? ERROR_SUCCESS : ERROR_INVALID_PARAMETER;
}
