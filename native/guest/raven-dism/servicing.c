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

/* ---- the folders the manifests name, through variables ---- */
static WCHAR windows_folder[MAX_PATH], system_folder[MAX_PATH], wow_folder[MAX_PATH], programs[MAX_PATH], programs_x86[MAX_PATH],
	program_data[MAX_PATH];
/* The component being installed is a 32-bit one on a 64-bit Windows: its system folder, program files and registry are the 32-bit ones. */
static BOOL wow;

static void find_folders(void)
{
	GetWindowsDirectoryW(windows_folder, MAX_PATH);
	GetSystemDirectoryW(system_folder, MAX_PATH);
	join(wow_folder, windows_folder, windows_64 ? L"SysWOW64" : L"System32");
	if (!GetEnvironmentVariableW(L"ProgramW6432", programs, MAX_PATH) && !GetEnvironmentVariableW(L"ProgramFiles", programs, MAX_PATH))
		join(programs, L"C:", L"Program Files");
	if (!GetEnvironmentVariableW(L"ProgramFiles(x86)", programs_x86, MAX_PATH))
		wcscpy(programs_x86, programs);
	if (!GetEnvironmentVariableW(L"ProgramData", program_data, MAX_PATH))
		join(program_data, L"C:", L"ProgramData");
}

/* `text` with its $(runtime.*) variables replaced; FALSE when it names one that is not known here. $(assembly.empty) is nothing: values
 * write "$$(assembly.empty)(Registry:...)" for MSBuild's own "$(Registry:...)". */
static BOOL expand(const WCHAR *text, WCHAR *out, size_t capacity)
{
	static const struct {
		const WCHAR *name, *below;
		int base;
	} variables[] = {{L"runtime.windows", L"", 0}, {L"runtime.system32", L"", 1}, {L"runtime.inf", L"\\INF", 0}, {L"runtime.wbem", L"\\wbem", 1},
		{L"runtime.drivers", L"\\drivers", 1}, {L"runtime.fonts", L"\\Fonts", 0}, {L"runtime.help", L"\\Help", 0},
		{L"runtime.programFiles", L"", 2}, {L"runtime.programFilesX86", L"", 3}, {L"runtime.commonFiles", L"\\Common Files", 2},
		{L"runtime.programData", L"", 4}, {L"runtime.systemRoot", L"", 0}, {L"assembly.empty", L"", 5}};
	size_t used = 0;
	out[0] = 0;
	while (*text) {
		const WCHAR *close = starts_with(text, L"$(") ? wcschr(text, L')') : NULL;
		const WCHAR *bases[] = {windows_folder, wow ? wow_folder : system_folder, wow ? programs_x86 : programs, programs_x86, program_data, L""};
		size_t index, length;
		if (!close) {
			if (used + 1 >= capacity)
				return FALSE;
			out[used++] = *text++;
			out[used] = 0;
			continue;
		}
		for (index = 0; index < sizeof(variables) / sizeof(variables[0]); ++index)
			if (wcslen(variables[index].name) == (size_t)(close - text - 2) && starts_with(text + 2, variables[index].name))
				break;
		if (index == sizeof(variables) / sizeof(variables[0]))
			return FALSE;
		length = wcslen(bases[variables[index].base]) + wcslen(variables[index].below);
		if (used + length + 1 >= capacity)
			return FALSE;
		wcscat(out, bases[variables[index].base]);
		wcscat(out, variables[index].below);
		used += length;
		text = close + 1;
	}
	return TRUE;
}

/* Makes the folders above a path. */
static void make_folders(const WCHAR *path)
{
	WCHAR folder[MAX_PATH];
	size_t at;
	for (at = 3; path[at] && at < MAX_PATH - 1; ++at)
		if (path[at] == L'\\') {
			memcpy(folder, path, at * sizeof(WCHAR));
			folder[at] = 0;
			CreateDirectoryW(folder, NULL);
		}
}

/* ---- the index of the package's manifests: every .manifest and .mum by the identity it declares ---- */
typedef struct {
	WCHAR key[300], file[MAX_PATH];
	BOOL installed;
} indexed;

static indexed *entries;
static size_t entry_count;
static WCHAR package_folder[MAX_PATH];

static void index_manifests(const WCHAR *pattern)
{
	WCHAR path[MAX_PATH], wanted[MAX_PATH];
	WIN32_FIND_DATAW found;
	HANDLE search;
	join(wanted, package_folder, pattern);
	if ((search = FindFirstFileW(wanted, &found)) == INVALID_HANDLE_VALUE)
		return;
	do {
		char *text;
		indexed *grown = entries ? HeapReAlloc(GetProcessHeap(), 0, entries, (entry_count + 1) * sizeof(indexed))
					 : HeapAlloc(GetProcessHeap(), 0, sizeof(indexed));
		if (!grown)
			break;
		entries = grown;
		join(path, package_folder, found.cFileName);
		if (!(text = read_text(path)))
			continue;
		if (identity(find_tag(text, NULL, "assemblyIdentity"), entries[entry_count].key)) {
			wcscpy(entries[entry_count].file, path);
			entries[entry_count++].installed = FALSE;
		}
		HeapFree(GetProcessHeap(), 0, text);
	} while (FindNextFileW(search, &found));
	FindClose(search);
}

static indexed *find_entry(const WCHAR *key)
{
	size_t index;
	for (index = 0; index < entry_count; ++index)
		if (!wcscmp(entries[index].key, key))
			return &entries[index];
	return NULL;
}

/* ---- a component: the ones it depends on, then its files and registry ---- */
/* What failed goes to the log with its error, as the servicing stack writes it to CBS.log. */
static DWORD failed(const WCHAR *what, const WCHAR *name, DWORD code)
{
	WCHAR line[MAX_PATH + 64], number[12];
	size_t at = sizeof(number) / sizeof(number[0]) - 1;
	DWORD left = code;
	number[at] = 0;
	do
		number[--at] = (WCHAR)(L'0' + left % 10);
	while (left /= 10);
	wcscpy(line, what);
	wcscat(line, name);
	wcscat(line, L": error ");
	wcscat(line, number + at);
	wcscat(line, L"\r\n");
	say(line);
	return code;
}

/* Puts the file at `placed` also at `target`, as a link when the file system can. */
static DWORD place(const WCHAR *placed, const WCHAR *target)
{
	make_folders(target);
	DeleteFileW(target);
	return CreateHardLinkW(target, placed, NULL) || CopyFileW(placed, target, FALSE) ? 0 : failed(L"Linking ", target, GetLastError());
}

/* Where the global assembly cache of the .NET Framework 4 keeps an assembly the component copies there, by the file's name and the
 * assembly's version, culture and key: assembly\GAC_64\System.Data\v4.0_4.0.0.0__b77a5c561934e089\System.Data.dll. */
static BOOL cache_path(const char *identity, const char *gac, const WCHAR *name, WCHAR *path)
{
	WCHAR architecture[16], runtime[16], version[48], culture[32], token[32];
	if (!attribute(gac, "clrarch", architecture, 16) || !attribute(gac, "clrversion", runtime, 16) || !same(runtime, L"4.0") ||
		!attribute(gac, "managedversion", version, 48) || !attribute(identity, "publicKeyToken", token, 32))
		return FALSE;
	if (!attribute(identity, "language", culture, 32) || same(culture, L"neutral"))
		culture[0] = 0;
	join(path, windows_folder, L"Microsoft.NET\\assembly");
	wcscat(path, same(architecture, L"amd64") ? L"\\GAC_64\\" : same(architecture, L"x86") ? L"\\GAC_32\\" : L"\\GAC_MSIL\\");
	wcscat(path, name);
	if (wcsrchr(path, L'.') > wcsrchr(path, L'\\'))
		*wcsrchr(path, L'.') = 0;
	wcscat(path, L"\\v4.0_");
	wcscat(path, version);
	wcscat(path, L"_");
	wcscat(path, culture);
	wcscat(path, L"_");
	wcscat(path, token);
	wcscat(path, L"\\");
	wcscat(path, name);
	return TRUE;
}

static DWORD install_files(const char *text, const WCHAR *payload)
{
	const char *identity = find_tag(text, NULL, "assemblyIdentity"), *tag;
	for (tag = find_tag(text, NULL, "file"); tag; tag = find_tag(tag + 1, NULL, "file")) {
		static WCHAR name[MAX_PATH], from[MAX_PATH], folder[MAX_PATH], where[MAX_PATH], placed[MAX_PATH], link[MAX_PATH];
		const char *end = element_end(tag, "</file>"), *step;
		DWORD code;
		if (!attribute(tag, "name", name, MAX_PATH))
			continue;
		/* The package holds the file under its name; sourceName is the one it had where it was built. */
		join(from, payload, name);
		wcscpy(placed, from);
		if (attribute(tag, "destinationPath", folder, MAX_PATH) && folder[0]) {
			if (!expand(folder, where, MAX_PATH))
				return failed(L"Unknown folder ", folder, ERROR_BAD_PATHNAME);
			join(placed, where, name);
			make_folders(placed);
			if (!CopyFileW(from, placed, FALSE))
				return failed(L"Copying ", from, GetLastError());
		}
		for (step = find_tag(tag + 1, end, "link"); step; step = find_tag(step + 1, end, "link")) {
			if (!attribute(step, "destination", folder, MAX_PATH) || !expand(folder, link, MAX_PATH))
				return failed(L"Unknown folder ", folder, ERROR_BAD_PATHNAME);
			if ((code = place(placed, link)))
				return code;
		}
		/* An assembly whose <gac> does not say fileCopy="false" is copied into the cache; the others reach it through a link. */
		if ((step = find_tag(tag + 1, end, "gac")) && (!attribute(step, "fileCopy", folder, MAX_PATH) || !same(folder, L"false")) &&
			cache_path(identity, step, name, link) && (code = place(placed, link)))
			return code;
	}
	return 0;
}

static ULONGLONG number(const WCHAR *text)
{
	ULONGLONG value = 0;
	const BOOL hex = starts_with(text, L"0x");
	for (text += hex ? 2 : 0; *text; ++text) {
		const WCHAR c = upper(*text);
		const int digit = c >= L'0' && c <= L'9' ? c - L'0' : hex && c >= L'A' && c <= L'F' ? c - L'A' + 10 : -1;
		if (digit < 0)
			break;
		value = value * (hex ? 16 : 10) + (ULONGLONG)digit;
	}
	return value;
}

/* A value as the manifest writes it: strings with their variables replaced, numbers in decimal or 0x hexadecimal, string lists as
 * "a","b", and binary data as hexadecimal digits. */
static LONG set_value(HKEY key, const WCHAR *name, const WCHAR *type, const WCHAR *text)
{
	static WCHAR expanded[16384];
	static BYTE data[32768];
	DWORD size = 0, kind = REG_NONE;
	if (!expand(text, expanded, sizeof(expanded) / sizeof(expanded[0])))
		return ERROR_BAD_FORMAT;
	if (same(type, L"REG_SZ") || same(type, L"REG_EXPAND_SZ")) {
		kind = same(type, L"REG_SZ") ? REG_SZ : REG_EXPAND_SZ;
		size = (DWORD)(wcslen(expanded) + 1) * sizeof(WCHAR);
		memcpy(data, expanded, size);
	} else if (same(type, L"REG_DWORD") || same(type, L"REG_QWORD")) {
		const ULONGLONG value = number(expanded);
		kind = same(type, L"REG_DWORD") ? REG_DWORD : REG_QWORD;
		size = kind == REG_DWORD ? 4 : 8;
		memcpy(data, &value, size);
	} else if (same(type, L"REG_MULTI_SZ")) {
		WCHAR *write = (WCHAR *)data, *read = expanded;
		kind = REG_MULTI_SZ;
		while ((read = wcschr(read, L'"'))) {
			const WCHAR *stop = wcschr(++read, L'"');
			if (!stop)
				break;
			while (read < stop)
				*write++ = *read++;
			*write++ = 0;
			++read;
		}
		*write++ = 0;
		size = (DWORD)((BYTE *)write - data);
	} else if (same(type, L"REG_BINARY")) {
		const WCHAR *read;
		kind = REG_BINARY;
		for (read = expanded; read[0] && read[1] && size < sizeof(data); read += 2) {
			const WCHAR pair[3] = {read[0], read[1], 0};
			WCHAR hex[5] = L"0x";
			wcscat(hex, pair);
			data[size++] = (BYTE)number(hex);
		}
	}
	return RegSetValueExW(key, name[0] ? name : NULL, 0, kind, data, size);
}

static DWORD install_registry(const char *text)
{
	const char *tag;
	for (tag = find_tag(text, NULL, "registryKey"); tag; tag = find_tag(tag + 1, NULL, "registryKey")) {
		static WCHAR path[1024], name[512], type[32], value[16384];
		static const struct {
			const WCHAR *name;
			HKEY root;
		} roots[] = {{L"HKEY_LOCAL_MACHINE\\", HKEY_LOCAL_MACHINE}, {L"HKEY_CLASSES_ROOT\\", HKEY_CLASSES_ROOT},
			{L"HKEY_CURRENT_USER\\", HKEY_CURRENT_USER}, {L"HKEY_USERS\\", HKEY_USERS}};
		const char *end = element_end(tag, "</registryKey>"), *step;
		size_t index = 0;
		HKEY key;
		LONG status;
		if (!attribute(tag, "keyName", path, 1024))
			continue;
		while (index < sizeof(roots) / sizeof(roots[0]) && !starts_with(path, roots[index].name))
			++index;
		if (index == sizeof(roots) / sizeof(roots[0]))
			return ERROR_BAD_PATHNAME;
		if ((status = RegCreateKeyExW(roots[index].root, path + wcslen(roots[index].name), 0, NULL, 0,
				 KEY_SET_VALUE | (wow ? KEY_WOW64_32KEY : KEY_WOW64_64KEY), NULL, &key, NULL)))
			return failed(L"Creating ", path, (DWORD)status);
		for (step = find_tag(tag + 1, end, "registryValue"); step && !status; step = find_tag(step + 1, end, "registryValue")) {
			if (!attribute(step, "name", name, 512))
				name[0] = 0;
			if (!attribute(step, "value", value, 16384))
				value[0] = 0;
			status = attribute(step, "valueType", type, 32) ? set_value(key, name, type, value) : ERROR_BAD_FORMAT;
		}
		RegCloseKey(key);
		if (status)
			return failed(L"Setting a value of ", path, (DWORD)status);
	}
	return 0;
}

static DWORD install_component(const WCHAR *key)
{
	indexed *entry = find_entry(key);
	WCHAR payload[MAX_PATH], dependency[300], architecture[32];
	const char *step;
	char *text;
	DWORD code = 0;
	/* A component the package does not hold is one of Windows itself, which is there. */
	if (!entry || entry->installed)
		return 0;
	entry->installed = TRUE;
	if (!(text = read_text(entry->file)))
		return failed(L"Reading ", entry->file, ERROR_FILE_NOT_FOUND);
	for (step = find_tag(text, NULL, "dependentAssembly"); step && !code; step = find_tag(step + 1, NULL, "dependentAssembly"))
		if (attribute(step, "dependencyType", dependency, 300) && same(dependency, L"install") &&
			identity(find_tag(step, NULL, "assemblyIdentity"), dependency))
			code = install_component(dependency);
	if (!code) {
		attribute(find_tag(text, NULL, "assemblyIdentity"), "processorArchitecture", architecture, 32);
		wow = windows_64 && (same(architecture, L"x86") || same(architecture, L"wow64"));
		wcscpy(payload, entry->file);
		*wcsrchr(payload, L'.') = 0;
		code = install_files(text, payload);
		if (!code)
			code = install_registry(text);
	}
	HeapFree(GetProcessHeap(), 0, text);
	return code;
}

/* ---- the packages: which are meant for this Windows, and their record ---- */
/* The packages of the Windows 10 Pro this system is that updates name as their parents: the edition, its desktop and the 32-bit
 * programs of a 64-bit one, and the .NET Framework 4 with its shared parts. */
static BOOL on_this_windows(const char *package)
{
	static const WCHAR *const parents[] = {L"Microsoft-Windows-ProfessionalEdition", L"Microsoft-Windows-Client-Desktop-Required-Package",
		L"Microsoft-Windows-Client-Desktop-Required-WOW64-Package", L"Microsoft-Windows-NetFx4-OC-Package", L"Microsoft-Windows-NetFx-Shared-"};
	const char *parent;
	for (parent = find_tag(package, NULL, "parent"); parent; parent = find_tag(parent + 1, NULL, "parent")) {
		const char *next = find_tag(parent + 1, NULL, "parent"), *close = parent + 1, *step;
		BOOL met = FALSE;
		while (*close && !begins(close, "</parent>"))
			++close;
		if (next && next < close)
			close = next;
		for (step = find_tag(parent, close, "assemblyIdentity"); step && !met; step = find_tag(step + 1, close, "assemblyIdentity")) {
			WCHAR name[256], version[48];
			size_t index;
			if (!attribute(step, "name", name, 256) || !attribute(step, "version", version, 48))
				continue;
			/* The parent's build is at most this Windows' 19045: 10.0.19041 is, 10.0.20348 of Windows Server 2022 is not. */
			if (!starts_with(version, L"10.0.") || wcstol(version + 5, NULL, 10) > 19045)
				continue;
			for (index = 0; index < sizeof(parents) / sizeof(parents[0]) && !met; ++index)
				met = starts_with(name, parents[index]) && (windows_64 || !wcsstr(parents[index], L"WOW64"));
		}
		if (!met)
			return FALSE;
	}
	return TRUE;
}

/* Package_for_KB5011048~31bf3856ad364e35~amd64~~10.0.9195.7: CurrentState 0x70 is an installed package. */
static void record(const char *package)
{
	static const char *const parts[] = {"name", "publicKeyToken", "processorArchitecture", "language", "version"};
	WCHAR path[1024] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Component Based Servicing\\Packages\\", part[256];
	const char *tag = find_tag(package, NULL, "assemblyIdentity");
	const DWORD installed = 0x70;
	size_t index;
	HKEY key;
	for (index = 0; tag && index < sizeof(parts) / sizeof(parts[0]); ++index) {
		if (!attribute(tag, parts[index], part, 256) || (index == 3 && same(part, L"neutral")))
			part[0] = 0;
		if (index)
			wcscat(path, L"~");
		wcscat(path, part);
	}
	if (tag && !RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, NULL, &key, NULL)) {
		RegSetValueExW(key, L"CurrentState", 0, REG_DWORD, (const BYTE *)&installed, sizeof(installed));
		RegCloseKey(key);
	}
}

/* Installs a package meant for this Windows: the components it names and the packages it holds. */
static DWORD install_package(const char *package)
{
	const char *step;
	DWORD code = 0;
	if (!on_this_windows(package))
		return 0;
	for (step = find_tag(package, NULL, "update"); step && !code; step = find_tag(step + 1, NULL, "update")) {
		const char *end = element_end(step, "</update>"), *inner;
		WCHAR key[300];
		indexed *held;
		char *text;
		if ((inner = find_tag(step, end, "component")) && identity(find_tag(inner, end, "assemblyIdentity"), key))
			code = install_component(key);
		else if ((inner = find_tag(step, end, "package")) && identity(find_tag(inner, end, "assemblyIdentity"), key) &&
				 (held = find_entry(key)) && !held->installed && (text = read_text(held->file))) {
			held->installed = TRUE;
			code = install_package(text);
			HeapFree(GetProcessHeap(), 0, text);
		}
	}
	if (!code)
		record(package);
	return code;
}

static void remove_tree(const WCHAR *folder)
{
	WCHAR pattern[MAX_PATH], path[MAX_PATH];
	WIN32_FIND_DATAW found;
	HANDLE search;
	join(pattern, folder, L"*");
	if ((search = FindFirstFileW(pattern, &found)) != INVALID_HANDLE_VALUE) {
		do {
			if (!wcscmp(found.cFileName, L".") || !wcscmp(found.cFileName, L".."))
				continue;
			join(path, folder, found.cFileName);
			if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
				remove_tree(path);
			else
				DeleteFileW(path);
		} while (FindNextFileW(search, &found));
		FindClose(search);
	}
	RemoveDirectoryW(folder);
}

DWORD add_servicing_package(const WCHAR *cabinet)
{
	const WCHAR *name = wcsrchr(cabinet, L'\\');
	WCHAR path[MAX_PATH];
	char *update;
	DWORD code;
	find_folders();
	join(path, windows_folder, L"Temp");
	CreateDirectoryW(path, NULL);
	join(package_folder, path, name ? name + 1 : cabinet);
	remove_tree(package_folder);
	join(path, package_folder, L"update.mum");
	if (!unpack(cabinet, package_folder) || !(update = read_text(path))) {
		remove_tree(package_folder);
		say(L"Error: 50\r\n\r\nInstalling this package is not supported.\r\n");
		return ERROR_NOT_SUPPORTED;
	}
	index_manifests(L"*.mum");
	index_manifests(L"*.manifest");
	if (!on_this_windows(update)) {
		say(L"Error: 0x800f081e\r\n\r\nThe specified package is not applicable to this image.\r\n");
		code = 0x800f081e;
	} else if ((code = install_package(update)))
		say(L"Error: the package could not be installed.\r\n");
	else
		say(L"[==========================100.0%==========================]\r\nThe operation completed successfully.\r\n");
	HeapFree(GetProcessHeap(), 0, update);
	HeapFree(GetProcessHeap(), 0, entries);
	entries = NULL;
	entry_count = 0;
	remove_tree(package_folder);
	return code;
}
