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
