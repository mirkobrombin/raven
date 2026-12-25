/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The files of the system directory as programs look at them: the libraries of the system are there, with their exports and their version,
 * and loading one by its path gives the one in the process. */
#include <windows.h>
#include <winver.h>

static int checks, failures;

static void check(BOOL holds, const char *what)
{
	char line[200];
	DWORD written;
	++checks;
	if (holds)
		return;
	++failures;
	wsprintfA(line, "FAIL %s (error %lu)\n", what, GetLastError());
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), line, lstrlenA(line), &written, NULL);
}

static DWORD offset_of(const IMAGE_NT_HEADERS *headers, DWORD address)
{
	const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(headers);
	for (WORD i = 0; i < headers->FileHeader.NumberOfSections; ++i, ++section)
		if (address >= section->VirtualAddress && address < section->VirtualAddress + section->SizeOfRawData)
			return address - section->VirtualAddress + section->PointerToRawData;
	return 0;
}

/* Whether the file of a library has a function, by its export table. */
static BOOL file_exports(const WCHAR *path, const char *name)
{
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	const DWORD size = file != INVALID_HANDLE_VALUE ? GetFileSize(file, NULL) : 0;
	BYTE *const bytes = size ? HeapAlloc(GetProcessHeap(), 0, size) : NULL;
	DWORD got = 0;
	BOOL found = FALSE;
	if (bytes && ReadFile(file, bytes, size, &got, NULL) && got == size && bytes[0] == 'M' && bytes[1] == 'Z') {
		const IMAGE_NT_HEADERS *const headers = (const IMAGE_NT_HEADERS *)(bytes + ((const IMAGE_DOS_HEADER *)bytes)->e_lfanew);
		const DWORD table = offset_of(headers, headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress);
		const IMAGE_EXPORT_DIRECTORY *const exports = (const IMAGE_EXPORT_DIRECTORY *)(bytes + table);
		if (headers->Signature == IMAGE_NT_SIGNATURE && headers->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR_MAGIC && table)
			for (DWORD i = 0; i < exports->NumberOfNames && !found; ++i)
				found = !lstrcmpA((const char *)bytes + offset_of(headers, ((const DWORD *)(bytes + offset_of(headers, exports->AddressOfNames)))[i]), name);
	}
	if (bytes)
		HeapFree(GetProcessHeap(), 0, bytes);
	if (file != INVALID_HANDLE_VALUE)
		CloseHandle(file);
	return found;
}

void raven_entry(void)
{
	static const WCHAR *const names[] = {L"kernel32.dll", L"ntdll.dll", L"user32.dll", L"shell32.dll", L"advapi32.dll", L"ws2_32.dll"};
	WCHAR folder[MAX_PATH], path[MAX_PATH], found[MAX_PATH], *part;
	WIN32_FIND_DATAW data;
	HANDLE search;
	DWORD unused, size, written;
	char line[80];
	GetSystemDirectoryW(folder, MAX_PATH);
	for (int i = 0; i < (int)ARRAYSIZE(names); ++i) {
		wsprintfW(path, L"%s\\%s", folder, names[i]);
		check(GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES, "a library of the system is a file");
	}
	wsprintfW(path, L"%s\\kernel32.dll", folder);
	check(file_exports(path, "CreateFileW"), "the exports of the file");
	check(!file_exports(path, "NoSuchFunction"), "a function it does not have");
	check(LoadLibraryW(path) == GetModuleHandleW(L"kernel32.dll"), "the library loaded by its path");
	check(SearchPathW(NULL, L"user32.dll", NULL, MAX_PATH, found, &part) && !lstrcmpiW(part, L"user32.dll"), "the library found by a search");
	size = GetFileVersionInfoSizeW(path, &unused);
	check(size != 0, "the version of the file");
	if (size) {
		void *const block = HeapAlloc(GetProcessHeap(), 0, size);
		VS_FIXEDFILEINFO *fixed = NULL;
		UINT length = 0;
		WCHAR *text = NULL;
		check(GetFileVersionInfoW(path, 0, size, block) && VerQueryValueW(block, L"\\", (void **)&fixed, &length) && HIWORD(fixed->dwFileVersionMS) == 10,
			"its number");
		check(VerQueryValueW(block, L"\\StringFileInfo\\040904b0\\OriginalFilename", (void **)&text, &length) && !lstrcmpiW(text, L"kernel32.dll"), "its name");
		HeapFree(GetProcessHeap(), 0, block);
	}
	wsprintfW(path, L"%s\\user3*.dll", folder);
	search = FindFirstFileW(path, &data);
	check(search != INVALID_HANDLE_VALUE && !lstrcmpiW(data.cFileName, L"user32.dll") && data.nFileSizeLow, "the file in a list");
	if (search != INVALID_HANDLE_VALUE)
		FindClose(search);
	wsprintfA(line, "%d checks passed\n", checks);
	if (!failures)
		WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), line, lstrlenA(line), &written, NULL);
	ExitProcess(failures != 0);
}
