/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven itss component: the format of compiled help files. A directory lists names with their places in one of two sections: one as it is, and one
 * compressed with LZX, which starts afresh every few frames so that a page can be reached without all that lies before it. */
#include "chm.h"
#include "../raven-cabinet/format.h"

enum { FRAME = 0x8000, SMALLEST_HEADER = 0x58, DIRECTORY_HEADER = 0x54, LARGEST_CHUNK = 0x100000, LONGEST_NAME = 0x1000 };

struct chm {
	LONG references;
	CRITICAL_SECTION lock;
	HANDLE file;
	ILockBytes *bytes;
	FILETIME time;
	ULONGLONG data;
	entry *entries;
	int count, room;
	/* The compressed section: its place, how much it holds, and the places of its frames. */
	BOOL packed;
	ULONGLONG packed_at, packed_size, plain_size;
	ULONGLONG *frames;
	DWORD frame_count, interval;
	unsigned window_bits;
	struct lzx_decoder *decoder;
	/* The frame that the decoder goes on with, and the one it left in `plain`. */
	DWORD next_frame, held_frame;
	BYTE plain[FRAME], input[FRAME + 6144];
};

static void *take(size_t size, void *context) { return allocate(size); }
static void give(void *block, void *context) { release_memory(block); }

static ULONGLONG get_64(const BYTE *at) { return get_32(at) | (ULONGLONG)get_32(at + 4) << 32; }

static BOOL read_at(HANDLE file, ILockBytes *bytes, ULONGLONG place, void *out, ULONG size)
{
	ULARGE_INTEGER at = {.QuadPart = place};
	DWORD got = 0;
	if (bytes)
		return SUCCEEDED(ILockBytes_ReadAt(bytes, at, out, size, &got)) && got == size;
	{
		OVERLAPPED from = {.Offset = at.LowPart, .OffsetHigh = at.HighPart};
		return ReadFile(file, out, size, &got, &from) && got == size;
	}
}

/* Numbers of seven bits a byte, the highest first. */
static BOOL take_number(const BYTE **at, const BYTE *end, ULONGLONG *out)
{
	int count;
	for (*out = 0, count = 0; *at < end && count < 9; ++count) {
		const BYTE one = *(*at)++;
		*out = *out << 7 | (one & 0x7f);
		if (!(one & 0x80))
			return TRUE;
	}
	return FALSE;
}

static HRESULT add_entries(chm *self, const BYTE *chunk, DWORD size)
{
	const DWORD unused = get_32(chunk + 4);
	const BYTE *at = chunk + 0x14, *const end = chunk + size - min(unused, size);
	while (at < end) {
		ULONGLONG length, section, offset, bytes;
		entry *into;
		int letters;
		if (!take_number(&at, end, &length) || !length || length > LONGEST_NAME || length > (ULONGLONG)(end - at))
			return STG_E_DOCFILECORRUPT;
		if (self->count == self->room) {
			const int room = self->room * 2 + 256;
			entry *const grown = allocate(room * sizeof *grown);
			if (!grown)
				return E_OUTOFMEMORY;
			CopyMemory(grown, self->entries, self->count * sizeof *grown);
			release_memory(self->entries);
			self->entries = grown;
			self->room = room;
		}
		into = self->entries + self->count;
		letters = MultiByteToWideChar(CP_UTF8, 0, (const char *)at, (int)length, NULL, 0);
		if (!(into->name = allocate((letters + 1) * sizeof(WCHAR))))
			return E_OUTOFMEMORY;
		++self->count;
		MultiByteToWideChar(CP_UTF8, 0, (const char *)at, (int)length, into->name, letters);
		at += length;
		if (!take_number(&at, end, &section) || !take_number(&at, end, &offset) || !take_number(&at, end, &bytes))
			return STG_E_DOCFILECORRUPT;
		into->section = (int)min(section, 0x7fffffff);
		into->offset = offset;
		into->size = bytes;
	}
	return S_OK;
}

static int compare_names(const WCHAR *left, const WCHAR *right)
{
	return CompareStringOrdinal(left, -1, right, -1, TRUE) - CSTR_EQUAL;
}

/* A heap in the order of the names, which the file sorts by rules of its own. */
static void sort_entries(chm *self)
{
	int start = self->count / 2, end = self->count;
	while (end > 1) {
		int root, child;
		entry held;
		if (start) {
			held = self->entries[--start];
		} else {
			held = self->entries[--end];
			self->entries[end] = self->entries[0];
		}
		for (root = start; (child = root * 2 + 1) < end; root = child) {
			if (child + 1 < end && compare_names(self->entries[child].name, self->entries[child + 1].name) < 0)
				++child;
			if (compare_names(held.name, self->entries[child].name) >= 0)
				break;
			self->entries[root] = self->entries[child];
		}
		self->entries[root] = held;
	}
}

static HRESULT read_directory(chm *self, ULONGLONG at, ULONGLONG size)
{
	BYTE header[DIRECTORY_HEADER], *chunk;
	DWORD start, length, count, index;
	HRESULT status = S_OK;
	if (size < sizeof header || !read_at(self->file, self->bytes, at, header, sizeof header) || get_32(header) != 0x50535449)
		return STG_E_DOCFILECORRUPT;
	start = get_32(header + 8);
	length = get_32(header + 0x10);
	count = get_32(header + 0x2c);
	if (length < 0x20 || length > LARGEST_CHUNK || start > size || (size - start) / length < count)
		return STG_E_DOCFILECORRUPT;
	if (!(chunk = allocate(length)))
		return E_OUTOFMEMORY;
	/* The chunks that list names; the others only lead to them. */
	for (index = 0; index < count && SUCCEEDED(status); ++index)
		if (!read_at(self->file, self->bytes, at + start + (ULONGLONG)index * length, chunk, length))
			status = STG_E_READFAULT;
		else if (get_32(chunk) == 0x4c474d50)
			status = add_entries(self, chunk, length);
	release_memory(chunk);
	if (SUCCEEDED(status))
		sort_entries(self);
	return status;
}

/* What the compressed section says of itself lies in files whose names begin with two colons. */
static HRESULT find_packed(chm *self)
{
	static const WCHAR section[] = L"::DataSpace/Storage/MSCompressed/";
	static const WCHAR *const parts[] = {L"Content", L"ControlData", L"Transform/{7FC28940-9D31-11D0-9B27-00A0C91E9C7C}/InstanceData/ResetTable"};
	const entry *found[3];
	BYTE control[0x20], *table;
	DWORD index, version, window, header;
	ULONG got;
	HRESULT status = S_OK;
	for (index = 0; index < 3; ++index) {
		WCHAR name[128];
		lstrcpyW(name, section);
		lstrcatW(name, parts[index]);
		if (!(found[index] = chm_find(self, name)) || found[index]->section)
			return S_OK;
	}
	if (found[1]->size < 0x18 || found[2]->size < 0x28 || found[2]->size > 0x10000000)
		return STG_E_DOCFILECORRUPT;
	if (FAILED(status = chm_read(self, found[1], 0, control, (ULONG)min(found[1]->size, sizeof control), &got)))
		return status;
	version = get_32(control + 8);
	self->interval = get_32(control + 0xc);
	window = get_32(control + 0x10);
	/* The first version counts bytes, the second frames. */
	if (get_32(control + 4) != 0x43585a4c || (version != 1 && version != 2))
		return STG_E_DOCFILECORRUPT;
	if (version == 1) {
		self->interval /= FRAME;
		window /= FRAME;
	}
	for (self->window_bits = 15; self->window_bits < 21 && FRAME << (self->window_bits - 15) < (int)min(window, 64) * FRAME; ++self->window_bits)
		;
	if (!(table = allocate((size_t)found[2]->size)))
		return E_OUTOFMEMORY;
	if (SUCCEEDED(status = chm_read(self, found[2], 0, table, (ULONG)found[2]->size, &got))) {
		self->frame_count = get_32(table + 4);
		header = get_32(table + 0xc);
		self->plain_size = get_64(table + 0x10);
		self->packed_size = min(get_64(table + 0x18), found[0]->size);
		if (!self->interval || header > got || (got - header) / 8 < self->frame_count || get_64(table + 0x20) != FRAME ||
			self->plain_size > (ULONGLONG)self->frame_count * FRAME)
			status = STG_E_DOCFILECORRUPT;
		else if (!(self->frames = allocate((self->frame_count + 1) * sizeof *self->frames)))
			status = E_OUTOFMEMORY;
	}
	for (index = 0; SUCCEEDED(status) && index < self->frame_count; ++index)
		self->frames[index] = get_64(table + header + index * 8);
	release_memory(table);
	if (SUCCEEDED(status)) {
		self->frames[self->frame_count] = self->packed_size;
		self->packed_at = self->data + found[0]->offset;
		self->held_frame = self->next_frame = ~0u;
		self->packed = TRUE;
	}
	return status;
}

static HRESULT read_header(chm *self)
{
	BYTE header[0x60];
	ULONGLONG at, size;
	DWORD version;
	HRESULT status;
	if (!read_at(self->file, self->bytes, 0, header, SMALLEST_HEADER) || get_32(header) != 0x46535449)
		return STG_E_INVALIDHEADER;
	version = get_32(header + 4);
	at = get_64(header + 0x48);
	size = get_64(header + 0x50);
	self->data = at + size;
	if (version >= 3) {
		if (!read_at(self->file, self->bytes, SMALLEST_HEADER, header + SMALLEST_HEADER, 8))
			return STG_E_INVALIDHEADER;
		self->data = get_64(header + SMALLEST_HEADER);
	}
	status = read_directory(self, at, size);
	return SUCCEEDED(status) ? find_packed(self) : status;
}

HRESULT chm_open(const WCHAR *path, ILockBytes *bytes, chm **out)
{
	chm *const self = allocate(sizeof *self);
	HRESULT status;
	*out = NULL;
	if (!self)
		return E_OUTOFMEMORY;
	self->references = 1;
	InitializeCriticalSection(&self->lock);
	self->file = INVALID_HANDLE_VALUE;
	if ((self->bytes = bytes)) {
		ILockBytes_AddRef(bytes);
	} else {
		self->file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
		if (self->file == INVALID_HANDLE_VALUE) {
			const DWORD problem = GetLastError();
			chm_drop(self);
			return problem == ERROR_ACCESS_DENIED || problem == ERROR_SHARING_VIOLATION ? STG_E_ACCESSDENIED : STG_E_FILENOTFOUND;
		}
		GetFileTime(self->file, NULL, NULL, &self->time);
	}
	if (FAILED(status = read_header(self)))
		chm_drop(self);
	else
		*out = self;
	return status;
}

BOOL chm_is_one(const WCHAR *path, ILockBytes *bytes)
{
	const HANDLE file = bytes ? INVALID_HANDLE_VALUE : CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	BYTE first[4];
	const BOOL one = (bytes || file != INVALID_HANDLE_VALUE) && read_at(file, bytes, 0, first, sizeof first) && get_32(first) == 0x46535449;
	if (file != INVALID_HANDLE_VALUE)
		CloseHandle(file);
	return one;
}

void chm_add(chm *self) { InterlockedIncrement(&self->references); }

void chm_drop(chm *self)
{
	int index;
	if (!self || InterlockedDecrement(&self->references))
		return;
	for (index = 0; index < self->count; ++index)
		release_memory(self->entries[index].name);
	release_memory(self->entries);
	release_memory(self->frames);
	lzx_destroy(self->decoder, give, NULL);
	if (self->file != INVALID_HANDLE_VALUE)
		CloseHandle(self->file);
	if (self->bytes)
		ILockBytes_Release(self->bytes);
	DeleteCriticalSection(&self->lock);
	release_memory(self);
}

/* The first entry that does not come before the name. */
static int lower_bound(const chm *self, const WCHAR *name)
{
	int low = 0, high = self->count;
	while (low < high) {
		const int middle = (low + high) / 2;
		if (compare_names(self->entries[middle].name, name) < 0)
			low = middle + 1;
		else
			high = middle;
	}
	return low;
}

const entry *chm_find(chm *self, const WCHAR *name)
{
	const int at = lower_bound(self, name);
	return at < self->count && !compare_names(self->entries[at].name, name) ? self->entries + at : NULL;
}

int chm_first(chm *self, const WCHAR *prefix) { return lower_bound(self, prefix); }

const entry *chm_entry(chm *self, int index) { return index >= 0 && index < self->count ? self->entries + index : NULL; }

const FILETIME *chm_time(const chm *self) { return &self->time; }

/* Has the frame in `plain`, from the last one the decoder made or from where it starts afresh. */
static HRESULT reach_frame(chm *self, DWORD frame)
{
	DWORD at;
	if (self->held_frame == frame)
		return S_OK;
	if (frame >= self->frame_count)
		return STG_E_READFAULT;
	at = frame - frame % self->interval;
	if (self->next_frame > frame || self->next_frame < at)
		self->next_frame = at;
	for (self->held_frame = ~0u; self->next_frame <= frame; ++self->next_frame) {
		const ULONGLONG from = self->frames[self->next_frame], to = self->frames[self->next_frame + 1];
		const ULONGLONG left = self->plain_size - (ULONGLONG)self->next_frame * FRAME;
		if (!(self->next_frame % self->interval)) {
			lzx_destroy(self->decoder, give, NULL);
			if (!(self->decoder = lzx_create(self->window_bits, take, NULL)))
				return E_OUTOFMEMORY;
		}
		if (to < from || to - from > sizeof self->input || to > self->packed_size || !self->decoder ||
			!read_at(self->file, self->bytes, self->packed_at + from, self->input, (ULONG)(to - from)) ||
			!lzx_decode(self->decoder, self->input, (size_t)(to - from), self->plain, (size_t)min(left, FRAME))) {
			self->next_frame = ~0u;
			return STG_E_READFAULT;
		}
	}
	self->held_frame = frame;
	return S_OK;
}

HRESULT chm_read(chm *self, const entry *from, ULONGLONG offset, void *out, ULONG size, ULONG *got)
{
	HRESULT status = S_OK;
	*got = 0;
	if (offset >= from->size)
		return S_OK;
	size = (ULONG)min(size, from->size - offset);
	offset += from->offset;
	if (!from->section) {
		if (!read_at(self->file, self->bytes, self->data + offset, out, size))
			return STG_E_READFAULT;
		*got = size;
		return S_OK;
	}
	if (from->section != 1 || !self->packed || offset > self->plain_size || size > self->plain_size - offset)
		return STG_E_DOCFILECORRUPT;
	EnterCriticalSection(&self->lock);
	while (size && SUCCEEDED(status = reach_frame(self, (DWORD)(offset / FRAME)))) {
		const DWORD start = (DWORD)(offset % FRAME), part = min(size, FRAME - start);
		CopyMemory((BYTE *)out + *got, self->plain + start, part);
		*got += part;
		offset += part;
		size -= part;
	}
	LeaveCriticalSection(&self->lock);
	return status;
}
