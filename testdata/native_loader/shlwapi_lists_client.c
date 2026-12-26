/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The parts of shlwapi.dll programs reach by number: lists of data blocks in memory and in streams, arrays that grow, and beside them the
 * searches of text and the streams over files, with what is out of the ordinary in each. */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <shlwapi.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "shlwapi_lists_answers.inc"
#endif

static HMODULE library;

static void *numbered(int ordinal)
{
	return (void *)GetProcAddress(library, MAKEINTRESOURCEA(ordinal));
}

/* ---- a stream that writes down what is asked of it ---- */

typedef struct {
	IStream iface;
	BYTE data[1024];
	ULONG size, at, limit;
	HRESULT failure;
} told_stream;

static HRESULT WINAPI told_query(IStream *iface, REFIID iid, void **out)
{
	*out = iface;
	return S_OK;
}

static ULONG WINAPI told_count(IStream *iface)
{
	return 1;
}

static HRESULT WINAPI told_read(IStream *iface, void *buffer, ULONG size, ULONG *done)
{
	told_stream *self = (told_stream *)iface;
	const ULONG count = min(min(size, self->limit), self->size - self->at);
	note(" r%lu", size);
	if (FAILED(self->failure))
		return self->failure;
	CopyMemory(buffer, self->data + self->at, count);
	self->at += count;
	if (done)
		*done = count;
	return count == size ? S_OK : S_FALSE;
}

static HRESULT WINAPI told_write(IStream *iface, const void *buffer, ULONG size, ULONG *done)
{
	told_stream *self = (told_stream *)iface;
	const ULONG count = min(min(size, self->limit), sizeof self->data - self->at);
	note(" w%lu", size);
	if (FAILED(self->failure))
		return self->failure;
	CopyMemory(self->data + self->at, buffer, count);
	self->at += count;
	self->size = max(self->size, self->at);
	if (done)
		*done = count;
	return S_OK;
}

static HRESULT WINAPI told_seek(IStream *iface, LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *position)
{
	told_stream *self = (told_stream *)iface;
	note(" s%ld:%ld:%d", move.LowPart, origin, position != NULL);
	const LONGLONG target = move.QuadPart + (origin == STREAM_SEEK_CUR ? self->at : origin == STREAM_SEEK_END ? self->size : 0);
	self->at = (ULONG)max(0, min(target, (LONGLONG)self->size));
	if (position)
		position->QuadPart = self->at;
	return S_OK;
}

static HRESULT WINAPI told_stat(IStream *iface, STATSTG *stat, DWORD flags)
{
	note(" i%lu", flags);
	ZeroMemory(stat, sizeof *stat);
	stat->cbSize.QuadPart = ((told_stream *)iface)->size;
	return S_OK;
}

static HRESULT WINAPI told_nothing(IStream *iface)
{
	note(" other");
	return E_NOTIMPL;
}

static IStreamVtbl told_table;

static void told_start(told_stream *self)
{
	told_table.QueryInterface = told_query;
	told_table.AddRef = told_table.Release = told_count;
	told_table.Read = told_read;
	told_table.Write = told_write;
	told_table.Seek = told_seek;
	told_table.Stat = told_stat;
	told_table.Revert = told_nothing;
	ZeroMemory(self, sizeof *self);
	self->iface.lpVtbl = &told_table;
	self->limit = ~0u;
}

/* ---- lists of data blocks ---- */

static BOOL (WINAPI *add_block)(DATABLOCK_HEADER **list, const DATABLOCK_HEADER *block);
static BOOL (WINAPI *remove_block)(DATABLOCK_HEADER **list, DWORD signature);
static DATABLOCK_HEADER *(WINAPI *find_block)(DATABLOCK_HEADER *list, DWORD signature);
static HRESULT (WINAPI *write_blocks)(IStream *stream, DATABLOCK_HEADER *list);
static HRESULT (WINAPI *read_blocks)(IStream *stream, DATABLOCK_HEADER **list);
static void (WINAPI *free_blocks)(DATABLOCK_HEADER *list);

static void show_blocks(const char *what, const DATABLOCK_HEADER *list)
{
	const BYTE *at = (const BYTE *)list;
	note("%s:", what);
	if (!list) {
		note(" none\n");
		return;
	}
	note(" %d bytes", (int)LocalSize((HLOCAL)list));
	while (((const DATABLOCK_HEADER *)at)->cbSize) {
		const DATABLOCK_HEADER *block = (const DATABLOCK_HEADER *)at;
		note(" [%lu %lx", block->cbSize, block->dwSignature);
		for (DWORD index = sizeof *block; index < block->cbSize; index += 4)
			note(" %lx", *(const DWORD *)(at + index));
		note("]");
		at += block->cbSize;
	}
	note("\n");
}

static BOOL add_one(DATABLOCK_HEADER **list, DWORD size, DWORD signature)
{
	BYTE bytes[128];
	for (int index = 0; index < 128; ++index)
		bytes[index] = (BYTE)(index * 3 + signature);
	((DATABLOCK_HEADER *)bytes)->cbSize = size;
	((DATABLOCK_HEADER *)bytes)->dwSignature = signature;
	return add_block(list, (DATABLOCK_HEADER *)bytes);
}

static void show_lists(void)
{
	static const DWORD blocks[][2] = {{12, 1}, {16, 3}, {11, 11}, {8, 5}, {41, 16}, {9, 82}, {24, 1}, {7, 70}, {0, 71}, {20, ~0u}, {12, 0}};
	static told_stream stream;
	DATABLOCK_HEADER *list = NULL, *found;
	HRESULT status;
	BOOL done;
	add_block = numbered(20);
	free_blocks = numbered(19);
	write_blocks = numbered(17);
	read_blocks = numbered(18);
	remove_block = numbered(21);
	find_block = numbered(22);
	for (int at = 0; at < ARRAYSIZE(blocks); ++at) {
		done = add_one(&list, blocks[at][0], blocks[at][1]);
		note("add %lu %lx: %d\n", blocks[at][0], blocks[at][1], done);
		show_blocks("list", list);
	}
	for (DWORD signature = 0; signature < 90; ++signature)
		if ((found = find_block(list, signature)))
			note("find %lx: %lu at %d\n", signature, found->cbSize, (int)((BYTE *)found - (BYTE *)list));
	found = find_block(list, ~0u);
	note("find container: %d\n", found ? (int)((BYTE *)found - (BYTE *)list) : -1);
	found = find_block(NULL, 1);
	note("find in none: %d\n", found != NULL);

	told_start(&stream);
	note("write:");
	status = write_blocks(&stream.iface, list);
	note(" %08lx, %lu bytes\n", status, stream.size);
	const ULONG whole = stream.size;
	stream.at = 0;
	DATABLOCK_HEADER *again = (DATABLOCK_HEADER *)LocalAlloc(LPTR, 64);
	note("read:");
	status = read_blocks(&stream.iface, &again);
	note(" %08lx, at %lu\n", status, stream.at);
	show_blocks("again", again);
	stream.at = 0;
	stream.size = whole - 4;
	again = NULL;
	note("read without the end:");
	status = read_blocks(&stream.iface, &again);
	note(" %08lx, at %lu\n", status, stream.at);
	show_blocks("again", again);
	stream.at = 0;
	stream.size = 18;
	again = NULL;
	note("read cut:");
	status = read_blocks(&stream.iface, &again);
	note(" %08lx, at %lu\n", status, stream.at);
	show_blocks("again", again);
	static const DWORD sizes[] = {4, 7, 8, 9, 0xffff, 0x10000, 0xffff01, 0x80000000};
	for (int at = 0; at < ARRAYSIZE(sizes); ++at) {
		told_start(&stream);
		stream.size = 40;
		*(DWORD *)stream.data = sizes[at];
		stream.data[4] = 9;
		again = NULL;
		note("read size %lx:", sizes[at]);
		status = read_blocks(&stream.iface, &again);
		note(" %08lx, at %lu\n", status, stream.at);
		show_blocks("again", again);
	}
	told_start(&stream);
	stream.failure = STG_E_ACCESSDENIED;
	note("write refused:");
	status = write_blocks(&stream.iface, list);
	note(" %08lx\n", status);
	again = NULL;
	note("read refused:");
	status = read_blocks(&stream.iface, &again);
	note(" %08lx", status);
	note(" %d\n", again == NULL);
	told_start(&stream);
	stream.limit = 5;
	note("write short:");
	status = write_blocks(&stream.iface, list);
	note(" %08lx\n", status);
	told_start(&stream);
	note("write none:");
	status = write_blocks(&stream.iface, NULL);
	note(" %08lx, %lu bytes\n", status, stream.size);

	static const DWORD removed[] = {11, 4, 1, 1, 1, 82, ~0u, 16, 5, 3, 0, 0};
	for (int at = 0; at < ARRAYSIZE(removed) && list; ++at) {
		done = remove_block(&list, removed[at]);
		note("remove %lx: %d\n", removed[at], done);
		show_blocks("list", list);
	}
	free_blocks(list);
	list = NULL;
	done = remove_block(&list, 1);
	note("remove from none: %d\n", done);
	free_blocks(NULL);
}

/* ---- arrays that grow ---- */

typedef struct {
	DWORD items;
	BYTE *memory;
	DWORD room;
	BYTE step, item;
	BYTE flags;
} growing;

static void show_growing(const char *what, const growing *array, const void *first)
{
	char text[128];
	const DWORD bytes = min(array->items * array->item, 100u);
	CopyMemory(text, array->memory, bytes);
	text[bytes] = 0;
	note("%s: %lu of %lu", what, array->items, array->room);
	note(", step %d, size %d, flags %d", array->step, array->item, array->flags);
	note(", %s '%s'\n", array->memory == first ? "first" : "own", text);
}

/* The library still has the numbers, but no longer takes an array. */
static void show_arrays(void)
{
	BOOL (WINAPI *start)(DWORD size, DWORD step, growing *array, void *memory, DWORD room) = numbered(208);
	BOOL (WINAPI *end)(growing *array) = numbered(209);
	DWORD (WINAPI *insert)(growing *array, DWORD where, const void *item) = numbered(210);
	BOOL (WINAPI *drop)(growing *array, DWORD where) = numbered(211);
	char first[16] = "abcdefgh";
	growing array = {0, (BYTE *)first, 4, 1, 4, 0};
	SetLastError(77);
	const BOOL started = start(4, 3, &array, first, 4);
	note("start %d", started);
	note(" %lu", GetLastError());
	note("\n");
	show_growing("new", &array, first);
	array.items = 1;
	const DWORD where = insert(&array, 0, "new1");
	note("insert %ld\n", where);
	show_growing("now", &array, first);
	const BOOL dropped = drop(&array, 0);
	note("drop %d\n", dropped);
	show_growing("now", &array, first);
	const BOOL ended = end(&array);
	note("end %d\n", ended);
	show_growing("now", &array, first);
}

/* ---- text ---- */

#define FOUND(call, text) \
	do { \
		found = (void *)(call); \
		note(#call ": %d\n", found ? (int)((found - (const BYTE *)(text)) / sizeof *(text)) : -1); \
	} while (0)

static void show_searches(void)
{
	static const char narrow[] = "abcABCabc\xe9\xc9 end";
	static const WCHAR wide[] = L"abcABCabc\x00e9\x00c9 e\x0301nd\x00df";
	const BYTE *found;
	FOUND(StrChrA(narrow, 'b'), narrow);
	FOUND(StrChrA(narrow, 0), narrow);
	FOUND(StrChrA(narrow, 0xe9), narrow);
	FOUND(StrChrA(narrow, 0x162), narrow);
	FOUND(StrChrA(NULL, 'b'), narrow);
	FOUND(StrChrIA(narrow, 'B'), narrow);
	FOUND(StrChrIA(narrow, 0xc9), narrow);
	FOUND(StrChrIA(narrow, 0), narrow);
	FOUND(StrChrW(wide, 'B'), wide);
	FOUND(StrChrW(wide, 0), wide);
	FOUND(StrChrW(NULL, 'b'), wide);
	FOUND(StrChrIW(wide, 'B'), wide);
	FOUND(StrChrIW(wide, 0xc9), wide);
	FOUND(StrChrIW(wide, 'E'), wide);
	FOUND(StrChrIW(wide, 0), wide);
	FOUND(StrChrIW(NULL, 'b'), wide);
	FOUND(StrRChrA(narrow, NULL, 'b'), narrow);
	FOUND(StrRChrA(narrow, narrow + 7, 'b'), narrow);
	FOUND(StrRChrA(narrow, narrow + 8, 'b'), narrow);
	FOUND(StrRChrA(narrow, narrow, 'a'), narrow);
	FOUND(StrRChrA(narrow, narrow + 5, 'z'), narrow);
	FOUND(StrRChrA(narrow, NULL, 0), narrow);
	FOUND(StrRChrA(narrow, NULL, 0x162), narrow);
	FOUND(StrRChrA(NULL, NULL, 'b'), narrow);
	FOUND(StrRChrIA(narrow, NULL, 'B'), narrow);
	FOUND(StrRChrIA(narrow, narrow + 5, 'c'), narrow);
	FOUND(StrRChrIA(narrow, NULL, 0xe9), narrow);
	FOUND(StrRChrIA(NULL, NULL, 'b'), narrow);
	FOUND(StrRChrW(wide, NULL, 'b'), wide);
	FOUND(StrRChrW(wide, wide + 7, 'b'), wide);
	FOUND(StrRChrW(wide, NULL, 0), wide);
	FOUND(StrRChrW(NULL, NULL, 'b'), wide);
	FOUND(StrRChrIW(wide, NULL, 'B'), wide);
	FOUND(StrRChrIW(wide, wide + 5, 'c'), wide);
	FOUND(StrRChrIW(wide, NULL, 0xe9), wide);
	FOUND(StrRChrIW(NULL, NULL, 'b'), wide);
	FOUND(StrStrA(narrow, "ABC"), narrow);
	FOUND(StrStrA(narrow, ""), narrow);
	FOUND(StrStrA(narrow, NULL), narrow);
	FOUND(StrStrA(NULL, "a"), narrow);
	FOUND(StrStrIA(narrow, "CAB"), narrow);
	FOUND(StrStrIA(narrow, "\xc9\xe9"), narrow);
	FOUND(StrStrIA(narrow, ""), narrow);
	FOUND(StrStrW(wide, L"ABC"), wide);
	FOUND(StrStrW(wide, L""), wide);
	FOUND(StrStrW(wide, NULL), wide);
	FOUND(StrStrW(NULL, L"a"), wide);
	FOUND(StrStrIW(wide, L"CAB"), wide);
	FOUND(StrStrIW(wide, L"\x00c9\x00e9"), wide);
	FOUND(StrStrIW(wide, L"ss"), wide);
	FOUND(StrStrIW(wide, L""), wide);
	FOUND(StrRStrIA(narrow, NULL, "ABC"), narrow);
	FOUND(StrRStrIA(narrow, narrow + 6, "ABC"), narrow);
	FOUND(StrRStrIA(narrow, narrow + 7, "ABC"), narrow);
	FOUND(StrRStrIA(narrow, NULL, ""), narrow);
	FOUND(StrRStrIW(wide, NULL, L"ABC"), wide);
	FOUND(StrRStrIW(wide, wide + 6, L"ABC"), wide);
	FOUND(StrRStrIW(wide, wide + 7, L"ABC"), wide);
	FOUND(StrRStrIW(wide, NULL, L""), wide);
	FOUND(StrPBrkA(narrow, "xBc"), narrow);
	FOUND(StrPBrkA(narrow, ""), narrow);
	FOUND(StrPBrkA(NULL, "x"), narrow);
	FOUND(StrPBrkW(wide, L"xBc"), wide);
	FOUND(StrPBrkW(wide, L""), wide);
	FOUND(StrPBrkW(NULL, L"x"), wide);
}

#define ANSWER(call) \
	do { \
		value = (int)(call); \
		note(#call ": %d\n", value); \
	} while (0)
#define SIGN(call) \
	do { \
		value = (int)(call); \
		note(#call ": %s\n", value < 0 ? "less" : value > 0 ? "more" : "same"); \
	} while (0)

static void show_comparisons(void)
{
	int value;
	SIGN(StrCmpNA("abc", "abd", 2));
	SIGN(StrCmpNA("abc", "abd", 3));
	SIGN(StrCmpNA("ab", "abd", 3));
	SIGN(StrCmpNA("abc", "ABC", 3));
	SIGN(StrCmpNA("abc", "abd", 0));
	SIGN(StrCmpNA("a-b", "aab", 3));
	SIGN(StrCmpNA("abc", "abd", -1));
	SIGN(StrCmpNA(NULL, "a", 1));
	SIGN(StrCmpNA("a", NULL, 1));
	SIGN(StrCmpNA(NULL, NULL, 1));
	SIGN(StrCmpNIA("abC", "ABc", 3));
	SIGN(StrCmpNIA("abC", "ABd", 3));
	SIGN(StrCmpNW(L"abc", L"abd", 2));
	SIGN(StrCmpNW(L"abc", L"abd", 3));
	SIGN(StrCmpNW(L"abc", L"ABC", 3));
	SIGN(StrCmpNW(L"abc", L"abd", 0));
	SIGN(StrCmpNW(L"a-b", L"aab", 3));
	SIGN(StrCmpNW(L"abc", L"abd", -1));
	SIGN(StrCmpNW(NULL, L"a", 1));
	SIGN(StrCmpNIW(L"abC", L"ABc", 3));
	SIGN(StrCmpNIW(L"\x00df", L"ss", 2));
	ANSWER(IntlStrEqWorkerA(TRUE, "abc", "abd", 2));
	ANSWER(IntlStrEqWorkerA(TRUE, "abc", "abd", 3));
	ANSWER(IntlStrEqWorkerA(TRUE, "abc", "ABC", 3));
	ANSWER(IntlStrEqWorkerA(FALSE, "abc", "ABC", 3));
	ANSWER(IntlStrEqWorkerA(FALSE, "abc", "ABCD", 3));
	ANSWER(IntlStrEqWorkerA(FALSE, "abc", "ABCD", 4));
	ANSWER(IntlStrEqWorkerA(TRUE, "abc", "abcd", 0));
	ANSWER(IntlStrEqWorkerA(TRUE, "abc", "xbcd", 0));
	ANSWER(IntlStrEqWorkerA(TRUE, "abc", "abc", -1));
	ANSWER(IntlStrEqWorkerA(TRUE, "abc", "abcd", -1));
	ANSWER(IntlStrEqWorkerW(TRUE, L"abc", L"abd", 2));
	ANSWER(IntlStrEqWorkerW(TRUE, L"abc", L"abd", 3));
	ANSWER(IntlStrEqWorkerW(TRUE, L"abc", L"ABC", 3));
	ANSWER(IntlStrEqWorkerW(FALSE, L"abc", L"ABC", 3));
	ANSWER(IntlStrEqWorkerW(FALSE, L"abc", L"ABCD", 3));
	ANSWER(IntlStrEqWorkerW(FALSE, L"abc", L"ABCD", 4));
	ANSWER(IntlStrEqWorkerW(TRUE, L"abc", L"xbcd", 0));
	ANSWER(IntlStrEqWorkerW(TRUE, L"abc", L"abc", -1));
	ANSWER(IntlStrEqWorkerW(TRUE, L"abc", L"abcd", -1));
	ANSWER(IntlStrEqWorkerW(TRUE, L"\x00e9", L"e\x0301", 2));
	ANSWER(StrSpnA("abcde", "cba"));
	ANSWER(StrSpnA("abcde", ""));
	ANSWER(StrSpnA(NULL, "a"));
	ANSWER(StrSpnW(L"abcde", L"cba"));
	ANSWER(StrSpnW(L"abcde", L"xcba"));
	ANSWER(StrCSpnA("abcde", "ed"));
	ANSWER(StrCSpnA("abcde", "x"));
	ANSWER(StrCSpnA("abcde", "D"));
	ANSWER(StrCSpnW(L"abcde", L"ed"));
	ANSWER(StrCSpnIA("abcde", "D"));
	ANSWER(StrCSpnIA("abcde", ""));
	ANSWER(StrCSpnIW(L"abcde", L"D"));
	ANSWER(StrToIntA(" 12x"));
	ANSWER(StrToIntA("-12"));
	ANSWER(StrToIntA("+12"));
	ANSWER(StrToIntA("0x12"));
	ANSWER(StrToIntA("99999999999"));
	ANSWER(StrToIntA(""));
	ANSWER(StrToIntA(NULL));
	ANSWER(StrToIntW(L" 12x"));
	ANSWER(StrToIntW(L"-12"));
	ANSWER(StrToIntW(L"\t-12"));
	ANSWER(StrToIntW(L"+12"));
	ANSWER(StrToIntW(L"- 12"));
}

/* ---- streams over files ---- */

static WCHAR folder[MAX_PATH], path[MAX_PATH + 32];

static void put_file(const char *bytes, DWORD size)
{
	DWORD done;
	HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	WriteFile(file, bytes, size, &done, NULL);
	CloseHandle(file);
}

static void show_file(void)
{
	char bytes[64] = "";
	DWORD done = 0;
	HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
	const DWORD error = file == INVALID_HANDLE_VALUE ? GetLastError() : 0;
	if (!error) {
		ReadFile(file, bytes, 40, &done, NULL);
		CloseHandle(file);
	}
	note("file %lu, %lu bytes:", error, done);
	for (DWORD at = 0; at < done; ++at)
		note(" %02x", (BYTE)bytes[at]);
	note("\n");
}

static void show_opened(void)
{
	static const DWORD modes[] = {0, 1, 2, 3, 0x10, 0x20, 0x21, 0x30, 0x40, 0x42, 0x50, 0x1000, 0x1001, 0x1012, 0x20000, 0x20001, 0x10000, 0x10002, 0x40000, 0x200000,
		0x400000, 0x100000, 0x4000000, 0x4000002, 0x8000000, 0x21002, 0x80, 0x100};
	for (int at = 0; at < ARRAYSIZE(modes); ++at)
		for (int form = 0; form < 6; ++form) {
			IStream *stream = (IStream *)1;
			HRESULT status;
			STATSTG stat;
			if (form & 1)
				put_file("0123456789", 10);
			else
				DeleteFileW(path);
			if (form < 4)
				status = SHCreateStreamOnFileEx(path, modes[at], FILE_ATTRIBUTE_NORMAL, form > 1, NULL, &stream);
			else
				status = SHCreateStreamOnFileW(path, modes[at], &stream);
			note("open %lx, %d: %08lx", modes[at], form, status);
			if (FAILED(status)) {
				note(" %d\n", stream == NULL);
				continue;
			}
			HANDLE other = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
			note(" reader %ld", other == INVALID_HANDLE_VALUE ? GetLastError() : 0);
			CloseHandle(other);
			other = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
			note(" writer %ld", other == INVALID_HANDLE_VALUE ? GetLastError() : 0);
			if (other != INVALID_HANDLE_VALUE)
				CloseHandle(other);
			status = IStream_Stat(stream, &stat, STATFLAG_DEFAULT);
			note(" stat %08lx %lx", status, stat.grfMode);
			note(" %lu", stat.cbSize.LowPart);
			note(" %d", stat.pwcsName && !lstrcmpiW(stat.pwcsName, PathFindFileNameW(path)));
			note(" %lx %lx %lu\n", stat.grfLocksSupported, stat.grfStateBits, stat.type);
			CoTaskMemFree(stat.pwcsName);
			IStream_Release(stream);
		}
	IStream *stream = (IStream *)1;
	HRESULT status = SHCreateStreamOnFileEx(NULL, 0, 0, FALSE, NULL, &stream);
	note("open nothing %08lx", status);
	note(" %d\n", stream == NULL);
	status = SHCreateStreamOnFileW(NULL, 0, &stream);
	note("open nothing %08lx\n", status);
	status = SHCreateStreamOnFileA(NULL, 0, &stream);
	note("open nothing %08lx\n", status);
	status = SHCreateStreamOnFileW(folder, 0, &stream);
	note("open folder %08lx\n", status);
	status = SHCreateStreamOnFileW(L"", 0, &stream);
	note("open empty %08lx\n", status);
}

static void show_used(DWORD mode)
{
	IStream *stream, *second;
	LARGE_INTEGER move = {{0}};
	ULARGE_INTEGER size = {{0}}, first, more;
	char bytes[32];
	ULONG done;
	HRESULT status;
	put_file("0123456789", 10);
	status = SHCreateStreamOnFileEx(path, mode, FILE_ATTRIBUTE_NORMAL, FALSE, NULL, &stream);
	note("use %lx: %08lx\n", mode, status);
	if (FAILED(status))
		return;
	done = 77;
	status = IStream_Read(stream, bytes, 4, &done);
	note("read 4: %08lx %lu\n", status, done);
	done = 77;
	status = IStream_Read(stream, bytes, 0, &done);
	note("read 0: %08lx %lu\n", status, done);
	status = IStream_Read(stream, bytes, 2, NULL);
	note("read without a count: %08lx\n", status);
	done = 77;
	status = IStream_Read(stream, bytes, 10, &done);
	note("read past the end: %08lx %lu\n", status, done);
	done = 77;
	status = IStream_Read(stream, bytes, 10, &done);
	note("read at the end: %08lx %lu\n", status, done);
	static const int moves[][2] = {{0, 0}, {5, 0}, {-1, 0}, {-2, 1}, {-9, 1}, {0, 1}, {0, 2}, {5, 2}, {-3, 2}, {-13, 2}, {1, 3}, {0, 20}, {20, 0}};
	for (int at = 0; at < ARRAYSIZE(moves); ++at) {
		move.QuadPart = moves[at][0];
		first.QuadPart = 77;
		status = IStream_Seek(stream, move, moves[at][1], &first);
		note("seek %d from %d", moves[at][0], moves[at][1]);
		note(": %08lx %lu\n", status, first.LowPart);
	}
	done = 77;
	status = IStream_Read(stream, bytes, 1, &done);
	note("read far: %08lx %lu\n", status, done);
	move.QuadPart = 2;
	IStream_Seek(stream, move, 0, NULL);
	done = 77;
	status = IStream_Write(stream, "abc", 3, &done);
	note("write: %08lx %lu\n", status, done);
	done = 77;
	status = IStream_Write(stream, "abc", 0, &done);
	note("write 0: %08lx %lu\n", status, done);
	status = IStream_Write(stream, "de", 2, NULL);
	note("write without a count: %08lx\n", status);
	done = 77;
	status = IStream_Read(stream, bytes, 1, &done);
	note("read after: %08lx %lu\n", status, done);
	size.QuadPart = 12;
	status = IStream_SetSize(stream, size);
	note("size 12: %08lx\n", status);
	move.QuadPart = 0;
	status = IStream_Seek(stream, move, 1, &first);
	note("at %lu\n", first.LowPart);
	size.QuadPart = 6;
	status = IStream_SetSize(stream, size);
	note("size 6: %08lx\n", status);
	status = IStream_Seek(stream, move, 1, &first);
	note("at %lu\n", first.LowPart);
	show_file();
	size.QuadPart = 0;
	first.QuadPart = more.QuadPart = 77;
	status = IStream_CopyTo(stream, NULL, size, &first, &more);
	note("copy nowhere: %08lx", status);
	note(" %lu %lu\n", first.LowPart, more.LowPart);
	size.QuadPart = 3;
	IStream_Seek(stream, move, 0, NULL);
	first.QuadPart = more.QuadPart = 77;
	CreateStreamOnHGlobal(NULL, TRUE, &second);
	status = IStream_CopyTo(stream, second, size, &first, &more);
	note("copy 3: %08lx", status);
	note(" %lu %lu\n", first.LowPart, more.LowPart);
	size.QuadPart = 30;
	status = IStream_CopyTo(stream, second, size, &first, &more);
	note("copy 30: %08lx", status);
	note(" %lu %lu\n", first.LowPart, more.LowPart);
	status = IStream_CopyTo(stream, second, size, NULL, NULL);
	note("copy at the end: %08lx\n", status);
	IStream_Release(second);
	status = IStream_Commit(stream, STGC_DEFAULT);
	note("commit: %08lx\n", status);
	status = IStream_Revert(stream);
	note("revert: %08lx\n", status);
	size.QuadPart = 1;
	status = IStream_LockRegion(stream, size, size, LOCK_WRITE);
	note("lock: %08lx\n", status);
	status = IStream_UnlockRegion(stream, size, size, LOCK_WRITE);
	note("unlock: %08lx\n", status);
	second = (IStream *)1;
	status = IStream_Clone(stream, &second);
	note("clone: %08lx", status);
	note(" %d\n", second == (IStream *)1 ? 1 : second ? 2 : 0);
	status = IStream_Stat(stream, NULL, 0);
	note("stat nowhere: %08lx\n", status);
	IUnknown *face;
	status = IStream_QueryInterface(stream, &IID_IPersist, (void **)&face);
	note("another face: %08lx\n", status);
	done = IStream_Release(stream);
	note("release: %lu\n", done);
	show_file();
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	library = LoadLibraryA("shlwapi.dll");
	show_lists();
	show_arrays();
	show_searches();
	show_comparisons();
	GetTempPathW(MAX_PATH, folder);
	lstrcpyW(path, folder);
	lstrcatW(path, L"shlwapi_lists.bin");
	show_opened();
	show_used(STGM_READ | STGM_SHARE_DENY_WRITE);
	show_used(STGM_READWRITE);
	show_used(STGM_WRITE | STGM_SHARE_EXCLUSIVE);
	DeleteFileW(path);
	measured_end();
}
