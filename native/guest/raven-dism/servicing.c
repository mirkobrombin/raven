/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Servicing packages, which dism /Online /Add-Package adds as Windows Update ships them: a cabinet whose update.mum names the packages
 * it holds, each meant for the Windows packages it lists as its parents. Those meant for this Windows install their components, each
 * after the components it depends on, from the component manifests beside them: the files with where they go and the links that place
 * them elsewhere too, and the registry keys with their values. The installed packages are recorded in the servicing stack's key, where
 * setups look for them. There is no component store: files land where the manifests send them. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "dism.h"

/* ---- the manifests: UTF-8 XML, whose tags and attributes are read where they are ---- */
static char *read_text(const WCHAR *path)
{
	HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	const DWORD size = file == INVALID_HANDLE_VALUE ? 0 : GetFileSize(file, NULL);
	char *text = file == INVALID_HANDLE_VALUE || size == INVALID_FILE_SIZE ? NULL : HeapAlloc(GetProcessHeap(), 0, size + 1);
	DWORD done = 0;
	if (text) {
		ReadFile(file, text, size, &done, NULL);
		text[done] = 0;
	}
	if (file != INVALID_HANDLE_VALUE)
		CloseHandle(file);
	return text;
}

static BOOL begins(const char *text, const char *prefix)
{
	while (*prefix && *text == *prefix)
		++text, ++prefix;
	return !*prefix;
}

static BOOL is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

/* The next tag named `name` from `at` on, before `end` when there is one: "file" finds <file ...> and not <fileList>. */
static const char *find_tag(const char *at, const char *end, const char *name)
{
	const size_t length = strlen(name);
	for (; *at && (!end || at < end); ++at)
		if (*at == '<' && begins(at + 1, name) && (is_space(at[length + 1]) || at[length + 1] == '>' || at[length + 1] == '/'))
			return at;
	return NULL;
}

/* Where the element that starts at `tag` ends: the tag itself when it closes itself, otherwise its closing tag. */
static const char *element_end(const char *tag, const char *closing)
{
	const char *end = tag;
	while (*end && *end != '>')
		++end;
	if (end > tag && end[-1] == '/')
		return end;
	for (; *end; ++end)
		if (begins(end, closing))
			return end;
	return end;
}

/* The value of the attribute `name` of the tag at `tag`, as UTF-16 with its entities decoded; FALSE when the tag has none. */
static BOOL attribute(const char *tag, const char *name, WCHAR *value, int capacity)
{
	static const struct {
		const WCHAR *text;
		WCHAR character;
	} entities[] = {{L"&amp;", L'&'}, {L"&quot;", L'"'}, {L"&lt;", L'<'}, {L"&gt;", L'>'}, {L"&apos;", L'\''}};
	const size_t length = strlen(name);
	const char *at;
	for (at = tag + 1; *at && *at != '>'; ++at) {
		const char *start = at + length + 2, *stop = start;
		WCHAR *read, *write;
		int count;
		if (!is_space(at[-1]) || !begins(at, name) || at[length] != '=' || at[length + 1] != '"')
			continue;
		while (*stop && *stop != '"')
			++stop;
		count = MultiByteToWideChar(CP_UTF8, 0, start, (int)(stop - start), value, capacity - 1);
		value[count > 0 ? count : 0] = 0;
		for (read = write = value; *read; ++write) {
			size_t index = 0;
			while (*read == L'&' && index < sizeof(entities) / sizeof(entities[0]) && !starts_with(read, entities[index].text))
				++index;
			if (*read == L'&' && index < sizeof(entities) / sizeof(entities[0])) {
				*write = entities[index].character;
				read += wcslen(entities[index].text);
			} else
				*write = *read++;
		}
		*write = 0;
		return TRUE;
	}
	return FALSE;
}

/* A component's or package's identity as the index keeps it: name, architecture and version, in capitals. */
static BOOL identity(const char *tag, WCHAR *key)
{
	WCHAR part[256];
	WCHAR *at;
	if (!tag || !attribute(tag, "name", key, 256) || !attribute(tag, "processorArchitecture", part, 256))
		return FALSE;
	wcscat(key, L"|");
	wcscat(key, part);
	if (!attribute(tag, "version", part, 256))
		return FALSE;
	wcscat(key, L"|");
	wcscat(key, part);
	for (at = key; *at; ++at)
		*at = *at >= L'a' && *at <= L'z' ? (WCHAR)(*at - 32) : *at;
	return TRUE;
}

