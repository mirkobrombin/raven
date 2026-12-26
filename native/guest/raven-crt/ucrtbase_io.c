/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven C runtime component, part two: file streams, descriptors, locale, time formatting, math and the remaining string and
 * conversion entry points that larger programs import. This file is included at the end of ucrtbase.c, so it shares that file's
 * stream type and helpers. */

/* ---- descriptors ---- */
#define MAX_DESCRIPTORS 1024
/* What wide characters are in a file: bytes of the locale, themselves, or a form of Unicode. */
enum { FORM_LOCALE, FORM_RAW, FORM_UTF8, FORM_UTF16 };
typedef struct {
	HANDLE handle;
	int open, text, append, form;
	/* The first half of a pair that waits for the other, one that was written and one that is still to be read. */
	character_state written_half;
	wchar_t half_to_read;
} Descriptor;

static Descriptor descriptors[MAX_DESCRIPTORS];

static void set_errno(int value) { *_errno() = value; }
static int windows_failure(void);

static Descriptor *descriptor_of(int fd)
{
	if (fd < 0 || fd >= MAX_DESCRIPTORS)
		return NULL;
	if (fd <= 2 && !descriptors[fd].open) {
		static const DWORD ids[3] = {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE};
		descriptors[fd].handle = GetStdHandle(ids[fd]);
		descriptors[fd].open = 1;
	}
	return descriptors[fd].open ? &descriptors[fd] : NULL;
}

/* The mode of a file: its text is translated, and what is written goes to its end. */
#define MODE_TEXT 1
#define MODE_APPEND 2
/* A form of Unicode, times this. */
#define MODE_FORM 16

static int allocate_descriptor(HANDLE handle, int mode)
{
	for (int fd = 3; fd < MAX_DESCRIPTORS; ++fd)
		if (!descriptors[fd].open) {
			descriptors[fd].handle = handle;
			descriptors[fd].open = 1;
			descriptors[fd].text = mode & MODE_TEXT;
			descriptors[fd].form = mode / MODE_FORM ? mode / MODE_FORM : mode & MODE_TEXT ? FORM_LOCALE : FORM_RAW;
			descriptors[fd].written_half = (character_state){0};
			descriptors[fd].half_to_read = 0;
			descriptors[fd].append = mode & MODE_APPEND;
			return fd;
		}
	set_errno(24);
	return -1;
}

/* What others may do with a file while it is open (_SH_DENYRW and its neighbours). */
enum { SHARE_ALL = 0x40, SHARE_SECURE = 0x80 };

/* The forms of Unicode a file can be asked to have: that its start tells or else the locale's bytes, and UTF-16 or UTF-8 unless it tells. */
enum { ASKED_WIDE = 0x10000, ASKED_UTF16 = 0x20000, ASKED_UTF8 = 0x40000, ASKED_ANY = 0x70000 };

/* The form a file has by the mark at its start, which one that is empty gets. The position comes to stand behind the mark. */
static int file_form(const wchar_t *path, HANDLE file, int flags)
{
	static const unsigned char utf8_mark[] = {0xef, 0xbb, 0xbf}, utf16_mark[] = {0xff, 0xfe};
	const int fallback = flags & ASKED_UTF8 ? FORM_UTF8 : flags & ASKED_UTF16 ? FORM_UTF16 : FORM_LOCALE, wanted = fallback == FORM_LOCALE ? FORM_UTF16 : fallback;
	unsigned char start[3] = {0};
	LARGE_INTEGER size;
	DWORD done = 0;
	if (GetFileType(file) != FILE_TYPE_DISK || !GetFileSizeEx(file, &size))
		return wanted;
	if (!size.QuadPart) {
		if ((flags & 3) == 0)
			return fallback;
		WriteFile(file, wanted == FORM_UTF8 ? utf8_mark : utf16_mark, wanted == FORM_UTF8 ? 3 : 2, &done, NULL);
		return wanted;
	}
	const BOOL readable = (flags & 3) != 1;
	const HANDLE from = readable ? file : CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	if (from == INVALID_HANDLE_VALUE)
		return fallback;
	ReadFile(from, start, 3, &done, NULL);
	const int form = done >= 3 && !memcmp(start, utf8_mark, 3) ? FORM_UTF8 : done >= 2 && !memcmp(start, utf16_mark, 2) ? FORM_UTF16 : FORM_LOCALE;
	if (readable)
		SetFilePointer(file, form == FORM_UTF8 ? 3 : form == FORM_UTF16 ? 2 : 0, NULL, FILE_BEGIN);
	else
		CloseHandle(from);
	return form == FORM_LOCALE ? fallback : form;
}

static HANDLE open_file(const wchar_t *path, int flags, int share, int *mode)
{
	DWORD others;
	switch (share) {
	case 0x10: others = 0; break;
	case 0x20: others = FILE_SHARE_READ; break;
	case 0x30: others = FILE_SHARE_WRITE; break;
	case SHARE_ALL: others = FILE_SHARE_READ | FILE_SHARE_WRITE; break;
	case SHARE_SECURE: others = flags & 3 ? 0 : FILE_SHARE_READ; break;
	default:
		refuse(22);
		return INVALID_HANDLE_VALUE;
	}
	/* The file is looked for all the same. */
	if ((flags & 3) == 3)
		refuse(22);
	DWORD access = (flags & 3) == 0 ? GENERIC_READ : (flags & 3) == 1 ? GENERIC_WRITE : GENERIC_READ | GENERIC_WRITE;
	DWORD disposition = OPEN_EXISTING;
	if (flags & 0x100)
		disposition = (flags & 0x400) ? CREATE_NEW : (flags & 0x200) ? CREATE_ALWAYS : OPEN_ALWAYS;
	else if (flags & 0x200)
		disposition = TRUNCATE_EXISTING;
	HANDLE handle = CreateFileW(path, access, others, NULL, disposition, FILE_ATTRIBUTE_NORMAL, NULL);
	if (handle == INVALID_HANDLE_VALUE) {
		windows_failure();
		return INVALID_HANDLE_VALUE;
	}
	/* The default translation mode is text unless the flags or the default mode say binary. */
	*mode = (flags & 0x8000) ? 0 : (flags & 0x4000) ? MODE_TEXT : (fmode & 0x8000) ? 0 : MODE_TEXT;
	if (flags & ASKED_ANY)
		*mode = MODE_TEXT | file_form(path, handle, flags) * MODE_FORM;
	if (flags & 8)
		*mode |= MODE_APPEND;
	return handle;
}

static wchar_t *widen_path(const char *path)
{
	size_t length = strlen(path);
	wchar_t *wide = HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(wchar_t));
	if (!wide)
		return NULL;
	MultiByteToWideChar(CP_ACP, 0, path, (int)length + 1, wide, (int)length + 1);
	return wide;
}

static int open_shared_wide(const wchar_t *path, int flags, int share)
{
	int text;
	HANDLE handle = open_file(path, flags, share, &text);
	if (handle == INVALID_HANDLE_VALUE)
		return -1;
	int fd = allocate_descriptor(handle, text);
	if (fd < 0)
		CloseHandle(handle);
	return fd;
}

static int open_shared(const char *path, int flags, int share)
{
	wchar_t *wide = widen_path(path);
	if (!wide)
		return -1;
	const int fd = open_shared_wide(wide, flags, share);
	HeapFree(GetProcessHeap(), 0, wide);
	return fd;
}

/* A wide character as a file has it, without the carriage return that a line feed in bytes gets with the others. */
static int encode_unit(Descriptor *entry, wchar_t c, char *bytes)
{
	const int form = entry ? entry->form : FORM_LOCALE;
	if (form == FORM_RAW || form == FORM_UTF16) {
		const wchar_t units[2] = {'\r', c};
		const BOOL line = c == '\n' && form == FORM_UTF16 && entry->text;
		memcpy(bytes, units + !line, line ? 4 : 2);
		return line ? 4 : 2;
	}
	return form == FORM_UTF8 ? encode_utf8(bytes, c, &entry->written_half) : narrow_character(bytes, c, entry ? &entry->written_half : &(character_state){0});
}

CRT int _open(const char *path, int flags, ...)
{
	EXPECT(path, -1);
	return open_shared(path, flags, SHARE_ALL);
}

CRT int _close(int fd)
{
	Descriptor *entry = descriptor_of(fd);
	if (!entry) {
		refuse(9);
		return -1;
	}
	if (fd > 2)
		CloseHandle(entry->handle);
	entry->open = 0;
	return 0;
}

CRT int _read(int fd, void *buffer, unsigned count)
{
	Descriptor *entry = descriptor_of(fd);
	DWORD got;
	if (!entry) {
		refuse(9);
		return -1;
	}
	if (!ReadFile(entry->handle, buffer, count, &got, NULL))
		return GetLastError() == ERROR_BROKEN_PIPE ? 0 : -1;
	if (entry->text && entry->form == FORM_UTF16) {
		wchar_t *const units = buffer;
		DWORD kept = 0;
		for (DWORD at = 0; at < got / 2; ++at)
			if (units[at] != '\r' || at + 1 == got / 2 || units[at + 1] != '\n')
				units[kept++] = units[at];
		got = kept * 2;
	} else if (entry->text) {
		/* Text mode drops the carriage return of a CRLF pair and stops at a Ctrl-Z. */
		unsigned char *bytes = buffer;
		DWORD kept = 0;
		for (DWORD at = 0; at < got; ++at) {
			if (bytes[at] == 0x1a) {
				got = kept;
				break;
			}
			if (bytes[at] == '\r' && at + 1 < got && bytes[at + 1] == '\n')
				continue;
			/* The line feed of a pair may be the next byte of the file. */
			char next;
			DWORD more;
			if (bytes[at] == '\r' && at + 1 == got && GetFileType(entry->handle) == FILE_TYPE_DISK && ReadFile(entry->handle, &next, 1, &more, NULL) && more) {
				if (next == '\n')
					bytes[at] = '\n';
				else
					SetFilePointer(entry->handle, -1, NULL, FILE_CURRENT);
			}
			bytes[kept++] = bytes[at];
		}
		got = kept;
	}
	return (int)got;
}

CRT int _write(int fd, const void *buffer, unsigned count)
{
	Descriptor *entry = descriptor_of(fd);
	DWORD done;
	if (!entry) {
		refuse(9);
		return -1;
	}
	if (entry->append)
		SetFilePointer(entry->handle, 0, NULL, FILE_END);
	if (entry->form == FORM_UTF8 || entry->form == FORM_UTF16) {
		/* A file in a form of Unicode takes wide characters. */
		const wchar_t *const units = buffer;
		for (unsigned at = 0; at < count / 2; ++at) {
			char bytes[WIDE_FORM * 2];
			int size = encode_unit(entry, units[at], bytes);
			if (entry->form == FORM_UTF8 && entry->text && units[at] == '\n') {
				bytes[size++] = '\n';
				bytes[size - 2] = '\r';
			}
			if (size > 0 && !WriteFile(entry->handle, bytes, (DWORD)size, &done, NULL))
				return -1;
		}
		return (int)count;
	}
	if (entry->text && fd > 2) {
		const char *bytes = buffer;
		unsigned total = 0;
		while (total < count) {
			char chunk[1024];
			unsigned used = 0, start = total;
			while (total < count && used + 2 <= sizeof chunk) {
				if (bytes[total] == '\n')
					chunk[used++] = '\r';
				chunk[used++] = bytes[total++];
			}
			if (!WriteFile(entry->handle, chunk, used, &done, NULL))
				return -1;
			(void)start;
		}
		return (int)count;
	}
	return WriteFile(entry->handle, buffer, count, &done, NULL) ? (int)done : -1;
}

CRT long long _lseeki64(int fd, long long offset, int origin)
{
	Descriptor *entry = descriptor_of(fd);
	LARGE_INTEGER target, result;
	if (!entry) {
		refuse(9);
		return -1;
	}
	target.QuadPart = offset;
	if (!SetFilePointerEx(entry->handle, target, &result, (DWORD)origin))
		return -1;
	return result.QuadPart;
}

CRT int _setmode(int fd, int mode)
{
	Descriptor *entry = descriptor_of(fd);
	if (!entry) {
		refuse(9);
		return -1;
	}
	const int previous = entry->form == FORM_UTF8 ? ASKED_UTF8 : entry->form == FORM_UTF16 ? ASKED_WIDE : entry->form == FORM_RAW ? 0x8000 : 0x4000;
	switch (mode) {
	case 0x4000: entry->form = FORM_LOCALE; break;
	case 0x8000: entry->form = FORM_RAW; break;
	case ASKED_WIDE: case ASKED_UTF16: entry->form = FORM_UTF16; break;
	case ASKED_UTF8: entry->form = FORM_UTF8; break;
	default:
		refuse(22);
		return -1;
	}
	/* The standard streams never write a carriage return. */
	entry->text = fd > 2 && entry->form != FORM_RAW;
	return previous;
}

typedef struct {
	unsigned st_dev;
	unsigned short st_ino, st_mode;
	short st_nlink, st_uid, st_gid;
	unsigned st_rdev;
	long long st_size, st_atime, st_mtime, st_ctime;
} StatBuffer;

static long long file_time_to_unix(FILETIME time)
{
	unsigned long long value = ((unsigned long long)time.dwHighDateTime << 32) | time.dwLowDateTime;
	return value ? (long long)(value / 10000000ULL) - 11644473600LL : 0;
}

CRT int _fstat64(int fd, void *result)
{
	Descriptor *entry = descriptor_of(fd);
	BY_HANDLE_FILE_INFORMATION info;
	StatBuffer *buffer = result;
	if (!entry) {
		refuse(9);
		return -1;
	}
	EXPECT(buffer, -1);
	memset(buffer, 0, sizeof *buffer);
	DWORD type = GetFileType(entry->handle);
	if (type != FILE_TYPE_DISK) {
		buffer->st_mode = type == FILE_TYPE_CHAR ? 0x2000 : 0x1000;
		buffer->st_nlink = 1;
		return 0;
	}
	if (!GetFileInformationByHandle(entry->handle, &info))
		return -1;
	buffer->st_mode = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 0x4000 | 0x1ed : 0x8000 | ((info.dwFileAttributes & FILE_ATTRIBUTE_READONLY) ? 0x124 : 0x1b6);
	buffer->st_nlink = (short)info.nNumberOfLinks;
	buffer->st_size = ((long long)info.nFileSizeHigh << 32) | info.nFileSizeLow;
	buffer->st_atime = file_time_to_unix(info.ftLastAccessTime);
	buffer->st_mtime = file_time_to_unix(info.ftLastWriteTime);
	buffer->st_ctime = file_time_to_unix(info.ftCreationTime);
	return 0;
}

/* ---- FILE streams ---- */
/* An opened stream is laid out as msvcrt's _FILEX: the FILE, then the critical section that guards it. Programs built against msvcrt
   lock a stream by entering the section right after its FILE, so it has to be there and initialized. The standard streams use numbered
   locks instead. */
static CRITICAL_SECTION *stream_lock(Stream *stream) { return (CRITICAL_SECTION *)(stream + 1); }

static Stream *new_stream(HANDLE handle, int fd, int writable)
{
	Stream *stream = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Stream) + sizeof(CRITICAL_SECTION));
	if (!stream)
		return NULL;
	InitializeCriticalSection(stream_lock(stream));
	stream->handle = handle;
	stream->index = fd;
	stream->writable = writable;
	return stream;
}

static int parse_mode(const char *mode, int *text)
{
	int flags = 0;
	*text = (fmode & 0x8000) ? 0 : 1;
	switch (mode[0]) {
	case 'r': flags = 0; break;
	case 'w': flags = 1 | 0x100 | 0x200; break;
	case 'a': flags = 1 | 0x100 | 8; break;
	default: return -1;
	}
	for (const char *at = mode + 1; *at; ++at) {
		if (*at == '+')
			flags = (flags & ~3) | 2;
		else if (*at == 'b')
			flags = (flags & ~0xc000) | 0x8000, *text = 0;
		else if (*at == 't')
			flags = (flags & ~0xc000) | 0x4000, *text = 1;
		else if (*at == ',') {
			/* The form of Unicode comes last: ", ccs=UTF-8". */
			while (*at == ',' || *at == ' ')
				++at;
			if (_strnicmp(at, "ccs", 3))
				return -1;
			for (at += 3; *at == ' ' || *at == '=';)
				++at;
			const int form = !_strnicmp(at, "UTF-8", 5) ? ASKED_UTF8 : !_strnicmp(at, "UTF-16LE", 8) ? ASKED_UTF16 : !_strnicmp(at, "UNICODE", 7) ? ASKED_WIDE : 0;
			return form ? flags | form : -1;
		}
	}
	return flags;
}

static void *open_stream_wide(const wchar_t *path, const char *mode, int share)
{
	int text;
	int flags = parse_mode(mode, &text);
	EXPECT(flags >= 0, NULL);
	HANDLE handle = open_file(path, flags, share, &text);
	if (handle == INVALID_HANDLE_VALUE)
		return NULL;
	int fd = allocate_descriptor(handle, text);
	if (fd < 0) {
		CloseHandle(handle);
		return NULL;
	}
	Stream *stream = new_stream(handle, fd, (flags & 3) != 0);
	if (!stream) {
		_close(fd);
		return NULL;
	}
	return stream;
}

CRT void *_fsopen(const char *path, const char *mode, int share)
{
	EXPECT(path && mode && *mode, NULL);
	if (!*path) {
		set_errno(22);
		return NULL;
	}
	wchar_t *wide = widen_path(path);
	if (!wide)
		return NULL;
	void *stream = open_stream_wide(wide, mode, share);
	HeapFree(GetProcessHeap(), 0, wide);
	return stream;
}

CRT void *fopen(const char *path, const char *mode) { return _fsopen(path, mode, SHARE_ALL); }

CRT void *_wfsopen(const wchar_t *path, const wchar_t *mode, int share)
{
	EXPECT(path && mode && *mode, NULL);
	if (!*path) {
		set_errno(22);
		return NULL;
	}
	char narrow[40];
	size_t at = 0;
	while (mode[at] && at + 1 < sizeof narrow) {
		narrow[at] = mode[at] < 128 ? (char)mode[at] : '?';
		++at;
	}
	narrow[at] = 0;
	return open_stream_wide(path, narrow, share);
}

CRT void *_wfopen(const wchar_t *path, const wchar_t *mode) { return _wfsopen(path, mode, SHARE_ALL); }

CRT void *_fdopen(int fd, const char *mode)
{
	Descriptor *entry = descriptor_of(fd);
	int text;
	EXPECT(mode, NULL);
	int flags = parse_mode(mode, &text);
	if (!entry) {
		refuse(9);
		return NULL;
	}
	EXPECT(flags >= 0, NULL);
	return new_stream(entry->handle, fd, (flags & 3) != 0);
}

/* Pending read-ahead is returned to the file position before anything else touches it. */
static void discard_read_ahead(Stream *stream)
{
	if (stream->buffer_position < stream->buffer_length) {
		LARGE_INTEGER back, ignored;
		back.QuadPart = -(long long)(stream->buffer_length - stream->buffer_position);
		SetFilePointerEx(stream->handle, back, &ignored, FILE_CURRENT);
	}
	stream->buffer_length = stream->buffer_position = 0;
}

static BOOL stream_text(const Stream *stream)
{
	const Descriptor *const entry = descriptor_of(stream->index);
	return entry && entry->text;
}

static BOOL stream_holds_units(const Stream *stream)
{
	const Descriptor *const entry = descriptor_of(stream->index);
	return entry && entry->form == FORM_UTF16;
}

/* Whether what is written is wide characters for the console, which takes them as they are. */
static BOOL stream_shows_wide(const Stream *stream)
{
	const Descriptor *const entry = descriptor_of(stream->index);
	DWORD mode;
	return entry && entry->form >= FORM_UTF8 && GetConsoleMode(stream->handle, &mode);
}

static int encode_wide(Stream *stream, wchar_t c, char *bytes)
{
	if (stream_shows_wide(stream)) {
		memcpy(bytes, &c, 2);
		return 2;
	}
	return encode_unit(descriptor_of(stream->index), c, bytes);
}

static void stream_prepare_write(Stream *stream)
{
	if (stream->index > 2 || stream->buffer_length)
		discard_read_ahead(stream);
	stream->pushed_count = 0;
	const Descriptor *const entry = descriptor_of(stream->index);
	if (entry && entry->append)
		SetFilePointer(stream->handle, 0, NULL, FILE_END);
}

static BOOL fill_stream(Stream *stream)
{
	DWORD got = 0;
	stream->buffer_position = stream->buffer_length = 0;
	if (!stream->buffer && !(stream->buffer = HeapAlloc(GetProcessHeap(), 0, STREAM_BUFFER))) {
		stream->error = 1;
		return FALSE;
	}
	if (!ReadFile(stream->handle, stream->buffer, STREAM_BUFFER, &got, NULL) || !got) {
		if (GetLastError() != ERROR_BROKEN_PIPE && got == 0 && GetLastError() != 0 && GetLastError() != ERROR_HANDLE_EOF)
			stream->error = 1;
		stream->end_of_file = 1;
		return FALSE;
	}
	stream->buffer_length = got;
	return TRUE;
}

/* Bytes put back, of which the last comes first. */
static void push_byte(Stream *stream, unsigned char byte)
{
	stream->pushed = stream->pushed << 8 | byte;
	++stream->pushed_count;
	stream->end_of_file = 0;
}

static int take_pushed(Stream *stream)
{
	const int byte = stream->pushed & 0xff;
	stream->pushed >>= 8;
	--stream->pushed_count;
	return byte;
}

/* A byte as the file has it. */
static int stream_byte(Stream *stream)
{
	if (stream->pushed_count)
		return take_pushed(stream);
	return stream->buffer_position == stream->buffer_length && !fill_stream(stream) ? -1 : stream->buffer[stream->buffer_position++];
}

static int stream_get(Stream *stream)
{
	const BOOL text = stream_text(stream);
	if (stream->pushed_count)
		return take_pushed(stream);
	for (;;) {
		if (stream->buffer_position == stream->buffer_length && !fill_stream(stream))
			return -1;
		int value = stream->buffer[stream->buffer_position++];
		if (text) {
			/* The line feed of a pair may be the first of the next bytes; when nothing follows, the end is told by the next call. */
			if (value == '\r' && stream->buffer_position == stream->buffer_length && !fill_stream(stream)) {
				stream->end_of_file = 0;
				return value;
			}
			if (value == '\r' && stream->buffer[stream->buffer_position] == '\n')
				continue;
			if (value == 0x1a) {
				stream->end_of_file = 1;
				return -1;
			}
		}
		return value;
	}
}

CRT int getc(void *stream)
{
	EXPECT(stream, -1);
	return stream_get(stream);
}

CRT int fgetc(void *stream)
{
	EXPECT(stream, -1);
	return stream_get(stream);
}

CRT int ungetc(int c, void *stream)
{
	EXPECT(stream, -1);
	Stream *file = stream;
	if (c == -1 || file->pushed_count)
		return -1;
	push_byte(file, (unsigned char)c);
	return c & 0xff;
}

CRT char *fgets(char *buffer, int size, void *stream)
{
	int at = 0;
	EXPECT(stream && size >= 0 && (buffer || !size), NULL);
	if (!size)
		return NULL;
	while (at + 1 < size) {
		int c = stream_get(stream);
		if (c < 0)
			break;
		buffer[at++] = (char)c;
		if (c == '\n')
			break;
	}
	if (!at)
		return NULL;
	buffer[at] = 0;
	return buffer;
}

CRT size_t fread(void *data, size_t size, size_t count, void *stream)
{
	unsigned char *bytes = data;
	size_t total = size * count, done = 0;
	if (!size || !count)
		return 0;
	EXPECT(data && stream && count <= (size_t)-1 / size, 0);
	while (done < total) {
		int c = stream_get(stream);
		if (c < 0)
			break;
		bytes[done++] = (unsigned char)c;
	}
	return done / size;
}

CRT int putc(int c, void *stream) { return fputc(c, stream); }

CRT wint_t fputwc(wchar_t c, void *stream)
{
	EXPECT(stream, 0xffff);
	char bytes[WIDE_FORM];
	const int size = encode_wide(stream, c, bytes);
	return size < 0 || (size && write_stream(stream, bytes, (size_t)size) < 0) ? 0xffff : c;
}
CRT wint_t putwc(wchar_t c, void *stream) { return fputwc(c, stream); }

/* A unit of a file that holds wide characters; a line's end in text comes as one. */
static wint_t read_raw_unit(Stream *stream, BOOL text)
{
	const int low = stream_byte(stream), high = low < 0 ? -1 : stream_byte(stream);
	const wint_t unit = (wint_t)(low | high << 8);
	if (high < 0)
		return 0xffff;
	if (text && unit == '\r') {
		const int next = stream_byte(stream), rest = next < 0 ? -1 : stream_byte(stream);
		if (next == '\n' && !rest)
			return '\n';
		if (rest >= 0)
			push_byte(stream, (unsigned char)rest);
		if (next >= 0)
			push_byte(stream, (unsigned char)next);
	}
	if (text && unit == 0x1a) {
		stream->end_of_file = 1;
		return 0xffff;
	}
	return unit;
}

/* A character of UTF-8. Bytes that are none read as the character that stands for them, and an end inside one is an error. */
static wint_t read_utf8_unit(Stream *stream, Descriptor *entry)
{
	char bytes[4];
	size_t count = 0;
	unsigned value = 0;
	if (entry->half_to_read) {
		const wchar_t half = entry->half_to_read;
		entry->half_to_read = 0;
		return half;
	}
	for (;;) {
		const int next = stream_get(stream);
		if (next < 0) {
			stream->error |= count != 0;
			return 0xffff;
		}
		bytes[count++] = (char)next;
		character_state state = {0};
		const int taken = read_utf8(&value, bytes, count, &state);
		if (taken >= 0)
			break;
		if (taken == -1) {
			if (count > 1)
				push_byte(stream, (unsigned char)next);
			return 0xfffd;
		}
	}
	if (value < 0x10000)
		return (wint_t)value;
	entry->half_to_read = (wchar_t)(0xdc00 + (value & 0x3ff));
	return (wint_t)(0xd800 + ((value - 0x10000) >> 10));
}

CRT wint_t fgetwc(void *stream)
{
	EXPECT(stream, 0xffff);
	Descriptor *const entry = descriptor_of(((Stream *)stream)->index);
	const int form = entry ? entry->form : FORM_LOCALE;
	if (form == FORM_RAW || form == FORM_UTF16)
		return read_raw_unit(stream, form == FORM_UTF16 && entry->text);
	if (form == FORM_UTF8)
		return read_utf8_unit(stream, entry);
	char bytes[2];
	const int first = stream_get(stream);
	size_t count = 1;
	if (first < 0)
		return 0xffff;
	bytes[0] = (char)first;
	if (isleadbyte(first)) {
		const int second = stream_get(stream);
		if (second >= 0)
			bytes[count++] = (char)second;
	}
	/* A character of UTF-8 with more than two bytes fails here, and comes with the next call, whose bytes go on with it. */
	wchar_t wide = 0;
	return mbtowc(&wide, bytes, count) < 0 ? 0xffff : wide;
}
CRT wint_t getwc(void *stream) { return fgetwc(stream); }

CRT wint_t ungetwc(wint_t c, void *stream)
{
	EXPECT(stream, 0xffff);
	Descriptor *const entry = descriptor_of(((Stream *)stream)->index);
	const int form = entry ? entry->form : FORM_LOCALE;
	char bytes[WIDE_FORM];
	character_state state = {0};
	const wchar_t unit = (wchar_t)c;
	int size = 2;
	if (c == 0xffff || ((Stream *)stream)->pushed_count)
		return 0xffff;
	if (form == FORM_RAW || form == FORM_UTF16)
		memcpy(bytes, &unit, 2);
	else
		size = form == FORM_UTF8 ? encode_utf8(bytes, unit, &state) : narrow_character(bytes, unit, &state);
	if (size <= 0)
		return 0xffff;
	while (size)
		push_byte(stream, (unsigned char)bytes[--size]);
	return c;
}

/* Where the next character comes from. A line's end put back in text mode takes the carriage return before it along. */
CRT long long _ftelli64(void *stream)
{
	EXPECT(stream, -1);
	Stream *file = stream;
	LARGE_INTEGER zero, position;
	zero.QuadPart = 0;
	if (!SetFilePointerEx(file->handle, zero, &position, FILE_CURRENT))
		return -1;
	const unsigned at = file->buffer_position;
	const int with_return = stream_text(file) && file->pushed_count == 1 && file->pushed == '\n' && at > 1 && file->buffer[at - 1] == '\n' && file->buffer[at - 2] == '\r';
	return position.QuadPart - (long long)(file->buffer_length - at) - file->pushed_count - with_return;
}

CRT int _fseeki64(void *stream, long long offset, int origin)
{
	EXPECT(stream && origin >= 0 && origin <= 2, -1);
	Stream *file = stream;
	LARGE_INTEGER target, ignored;
	if (origin == 1) {
		const long long at = _ftelli64(file);
		if (at < 0 && file->buffer_length)
			return -1;
		if (at >= 0)
			offset += at, origin = 0;
	}
	target.QuadPart = offset;
	file->buffer_length = file->buffer_position = 0;
	file->pushed_count = 0;
	file->end_of_file = 0;
	return SetFilePointerEx(file->handle, target, &ignored, (DWORD)origin) ? 0 : -1;
}

CRT int fseek(void *stream, long offset, int origin) { return _fseeki64(stream, offset, origin); }

CRT long ftell(void *stream) { return (long)_ftelli64(stream); }
CRT void rewind(void *stream)
{
	EXPECT(stream, );
	fseek(stream, 0, 0);
	((Stream *)stream)->error = 0;
}
/* Streams keep their own buffer, so what is asked for is only checked: in full or by lines of 2 bytes to 2 GB, or none. */
CRT int setvbuf(void *stream, char *buffer, int mode, size_t size)
{
	EXPECT(stream && (mode == 4 || ((mode == 0 || mode == 0x40) && size >= 2 && size <= 0x7fffffff)), -1);
	return 0;
}
CRT void _lock_file(void *stream)
{
	if (stream && ((Stream *)stream)->index > 2)
		EnterCriticalSection(stream_lock(stream));
}

CRT void _unlock_file(void *stream)
{
	if (stream && ((Stream *)stream)->index > 2)
		LeaveCriticalSection(stream_lock(stream));
}

CRT int fclose(void *stream)
{
	EXPECT(stream, -1);
	Stream *file = stream;
	if (file->index > 2) {
		int fd = file->index;
		discard_read_ahead(file);
		_close(fd);
		if (file->buffer)
			HeapFree(GetProcessHeap(), 0, file->buffer);
		DeleteCriticalSection(stream_lock(file));
		HeapFree(GetProcessHeap(), 0, file);
	}
	return 0;
}

CRT int _unlink(const char *path);
CRT int remove(const char *path) { return _unlink(path); }

/* ---- memory, strings and conversions ---- */
/* In front of an aligned block, in the last pointer that fits whole: where its allocation begins and how many bytes were asked for. */
typedef struct {
	void *allocation;
	size_t size;
} AlignedBlock;

static AlignedBlock *aligned_record(void *block) { return (AlignedBlock *)((uintptr_t)block & ~(uintptr_t)(sizeof(void *) - 1)) - 1; }

CRT void _aligned_free(void *block)
{
	if (block)
		HeapFree(GetProcessHeap(), 0, aligned_record(block)->allocation);
}

/* The byte at the offset stands on the alignment, not the block's first. */
CRT void *_aligned_offset_malloc(size_t size, size_t alignment, size_t offset)
{
	EXPECT(alignment && !(alignment & (alignment - 1)) && (!offset || offset < size), NULL);
	if (alignment < sizeof(void *))
		alignment = sizeof(void *);
	const size_t room = sizeof(AlignedBlock) + sizeof(void *) + alignment - 1;
	char *const allocation = size + room < size ? NULL : HeapAlloc(GetProcessHeap(), 0, size + room);
	if (!allocation) {
		set_errno(12);
		return NULL;
	}
	char *const block = (char *)((((uintptr_t)allocation + sizeof(AlignedBlock) + sizeof(void *) - 1 + offset + alignment - 1) & ~(uintptr_t)(alignment - 1)) - offset);
	*aligned_record(block) = (AlignedBlock){allocation, size};
	return block;
}

CRT void *_aligned_malloc(size_t size, size_t alignment) { return _aligned_offset_malloc(size, alignment, 0); }


CRT char *_strdup(const char *text)
{
	if (!text)
		return NULL;
	size_t length = strlen(text) + 1;
	char *copy = malloc(length);
	if (copy)
		memcpy(copy, text, length);
	return copy;
}

CRT size_t strnlen(const char *text, size_t limit)
{
	size_t length = 0;
	while (length < limit && text[length])
		++length;
	return length;
}

CRT size_t wcsnlen(const wchar_t *text, size_t limit)
{
	size_t length = 0;
	while (length < limit && text[length])
		++length;
	return length;
}

CRT char *strncat(char *to, const char *from, size_t count)
{
	char *end = to + strlen(to);
	while (count-- && *from)
		*end++ = *from++;
	*end = 0;
	return to;
}

CRT long long strtoll(const char *text, char **end, int base) { return _strtoi64(text, end, base); }
CRT unsigned long long strtoull(const char *text, char **end, int base) { return whole_number(text, end, base, ~0ULL, 0); }

/* The words of an error; those from 100 on came with the Universal CRT. */
CRT char *strerror(int code)
{
	static const char *const words[] = {"No error", "Operation not permitted", "No such file or directory", "No such process", "Interrupted function call",
		"Input/output error", "No such device or address", "Arg list too long", "Exec format error", "Bad file descriptor", "No child processes",
		"Resource temporarily unavailable", "Not enough space", "Permission denied", "Bad address", NULL, "Resource device", "File exists", "Improper link",
		"No such device", "Not a directory", "Is a directory", "Invalid argument", "Too many open files in system", "Too many open files",
		"Inappropriate I/O control operation", NULL, "File too large", "No space left on device", "Invalid seek", "Read-only file system", "Too many links",
		"Broken pipe", "Domain error", "Result too large", NULL, "Resource deadlock avoided", NULL, "Filename too long", "No locks available",
		"Function not implemented", "Directory not empty", "Illegal byte sequence"};
	static const char *const later[] = {"address in use", "address not available", "address family not supported", "connection already in progress",
		"bad message", "operation canceled", "connection aborted", "connection refused", "connection reset", "destination address required",
		"host unreachable", "identifier removed", "operation in progress", "already connected", "too many symbolic link levels", "message size",
		"network down", "network reset", "network unreachable", "no buffer space", "no message available", "no link", "no message", "no protocol option",
		"no stream resources", "not a stream", "not connected", "state not recoverable", "not a socket", "not supported", "operation not supported", NULL,
		"value too large", "owner dead", "protocol error", "protocol not supported", "wrong protocol type", "stream timeout", "timed out", "text file busy",
		"operation would block"};
	const char *const found = code >= 0 && code < (int)ARRAYSIZE(words) ? words[code] :
		code >= 100 && code < 100 + (int)ARRAYSIZE(later) ? later[code - 100] : NULL;
	return (char *)(found ? found : "Unknown error");
}

CRT char *raven_msvcrt_strerror(int code) { return strerror(code < 100 ? code : -1); }

CRT int rand_s(unsigned int *value)
{
	if (!value)
		return refuse(22);
	static unsigned long long state;
	LARGE_INTEGER counter;
	QueryPerformanceCounter(&counter);
	state ^= (unsigned long long)counter.QuadPart * 0x9e3779b97f4a7c15ULL ^ GetCurrentProcessId() ^ ((unsigned long long)GetTickCount() << 32);
	state ^= state << 13;
	state ^= state >> 7;
	state ^= state << 17;
	*value = (unsigned int)(state >> 16);
	return 0;
}

/* ---- sorting ---- */
static void swap_bytes(unsigned char *a, unsigned char *b, size_t size)
{
	while (size--) {
		unsigned char t = *a;
		*a++ = *b;
		*b++ = t;
	}
}

static void sift_down(unsigned char *base, size_t size, size_t start, size_t count, int (__cdecl *compare)(const void *, const void *))
{
	for (size_t root = start;;) {
		size_t child = root * 2 + 1;
		if (child >= count)
			return;
		if (child + 1 < count && compare(base + child * size, base + (child + 1) * size) < 0)
			++child;
		if (compare(base + root * size, base + child * size) >= 0)
			return;
		swap_bytes(base + root * size, base + child * size, size);
		root = child;
	}
}

CRT void qsort(void *data, size_t count, size_t size, int (__cdecl *compare)(const void *, const void *))
{
	unsigned char *base = data;
	if (!data && !count)
		return;
	EXPECT(data && size && compare, );
	if (count < 2)
		return;
	for (size_t start = count / 2; start-- > 0;)
		sift_down(base, size, start, count, compare);
	for (size_t end = count - 1; end > 0; --end) {
		swap_bytes(base, base + end * size, size);
		sift_down(base, size, 0, end, compare);
	}
}

/* ---- time formatting ---- */
typedef struct {
	int sec, min, hour, mday, mon, year, wday, yday, isdst;
} BrokenTime;

/* Where the text of a time goes, in bytes or in wide characters; what does not fit is counted alone. */
typedef struct {
	char *bytes;
	wchar_t *wide;
	size_t used, capacity;
	const TimeNames *names;
	/* A conversion there is none of, or a field no time has. */
	BOOL refused;
} TimeText;

static void time_letter(TimeText *to, wchar_t letter)
{
	if (to->used < to->capacity) {
		if (to->wide)
			to->wide[to->used] = letter;
		else
			to->bytes[to->used] = (char)letter;
	}
	++to->used;
}

/* A character of a name or a format, which in bytes takes the form it has in the code page of the locale's times. */
static void time_wide_letter(TimeText *to, wchar_t letter)
{
	char bytes[8];
	if (to->wide || letter < 0x80) {
		time_letter(to, letter);
		return;
	}
	const int length = WideCharToMultiByte(locale_now()->times->page, 0, &letter, 1, bytes, sizeof bytes, NULL, NULL);
	for (int at = 0; at < length; ++at)
		time_letter(to, (unsigned char)bytes[at]);
}

static void time_name(TimeText *to, const wchar_t *name)
{
	while (*name)
		time_wide_letter(to, *name++);
}

/* A number with at least `digits` digits, filled up in front with `fill`. */
static void time_number(TimeText *to, int value, int digits, char fill)
{
	char text[16];
	int length = 0;
	do {
		text[length++] = (char)('0' + value % 10);
		value /= 10;
	} while (value && length < 15);
	while (length < digits && length < 15)
		text[length++] = fill;
	/* A number is written whole or not at all. */
	if (to->used + (size_t)length > to->capacity) {
		to->used = to->capacity;
		return;
	}
	while (length)
		time_letter(to, (unsigned char)text[--length]);
}

static int year_days(int year) { return 365 + ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0); }

/* The week of ISO 8601, which starts on Monday and belongs to the year its Thursday is in. */
static int iso_week(const BrokenTime *time, int *year)
{
	const int monday = time->yday - (time->wday + 6) % 7;
	*year = time->year + 1900;
	if (monday + 3 < 0)
		return (monday + year_days(--*year) + 10) / 7;
	if (monday + 3 < year_days(*year))
		return (monday + 10) / 7;
	++*year;
	return 1;
}

/* The name of the time zone and its distance from UTC, for %Z and %z. */
static void time_zone(TimeText *to, int daylight, BOOL name)
{
	TIME_ZONE_INFORMATION zone;
	GetTimeZoneInformation(&zone);
	if (name) {
		const wchar_t *const words = daylight > 0 ? zone.DaylightName : zone.StandardName;
		for (int at = 0; at < 32 && words[at]; ++at)
			time_wide_letter(to, words[at]);
		return;
	}
	const long minutes = -(zone.Bias + (daylight > 0 ? zone.DaylightBias : zone.StandardBias));
	time_letter(to, minutes < 0 ? '-' : '+');
	time_number(to, (minutes < 0 ? -minutes : minutes) / 60 * 100 + (minutes < 0 ? -minutes : minutes) % 60, 4, '0');
}

static void time_parts(TimeText *to, const char *parts, const BrokenTime *time, BOOL older);

/* A date or a time in a format of the locale, where a letter that repeats asks for a longer form and a text between quotes stands for itself. */
static void time_format(TimeText *to, const wchar_t *format, const BrokenTime *time)
{
	const TimeNames *const names = to->names;
	const int year = time->year + 1900, month = time->mon % 12, day = time->wday % 7, noon = time->hour >= 12, hour = time->hour % 12 ? time->hour % 12 : 12;
	for (const wchar_t *at = format; *at;) {
		const wchar_t letter = *at;
		int count = 1;
		if (letter == '\'') {
			for (++at; *at && (*at != '\'' || at[1] == '\''); ++at) {
				at += *at == '\'';
				time_wide_letter(to, *at);
			}
			at += *at != 0;
			continue;
		}
		while (at[count] == letter)
			++count;
		at += count;
		switch (letter) {
		case 'd': count > 2 ? time_name(to, count == 3 ? names->_W_wday_abbr[day] : names->_W_wday[day]) : time_number(to, time->mday, count, '0'); break;
		case 'M': count > 2 ? time_name(to, count == 3 ? names->_W_month_abbr[month] : names->_W_month[month]) : time_number(to, time->mon + 1, count, '0'); break;
		case 'y': count > 2 ? time_number(to, year, 4, '0') : time_number(to, year % 100, count, '0'); break;
		case 'H': time_number(to, time->hour, count > 1 ? 2 : 1, '0'); break;
		case 'h': time_number(to, hour, count > 1 ? 2 : 1, '0'); break;
		case 'm': time_number(to, time->min, count > 1 ? 2 : 1, '0'); break;
		case 's': time_number(to, time->sec, count > 1 ? 2 : 1, '0'); break;
		case 't':
			if (count > 1)
				time_name(to, names->_W_ampm[noon]);
			else if (*names->_W_ampm[noon])
				time_wide_letter(to, *names->_W_ampm[noon]);
			break;
		case 'g': break;
		default:
			while (count--)
				time_wide_letter(to, letter);
		}
	}
}

/* The date, which a locale with a calendar of its own has the system write. */
static void time_date(TimeText *to, const wchar_t *format, const BrokenTime *time)
{
	const int calendar = to->names->ww_caltype;
	if (calendar <= CAL_GREGORIAN_US || (calendar >= CAL_GREGORIAN_ME_FRENCH && calendar <= CAL_GREGORIAN_XLIT_FRENCH)) {
		time_format(to, format, time);
		return;
	}
	const SYSTEMTIME date = {(WORD)(time->year + 1900), (WORD)(time->mon + 1), (WORD)time->wday, (WORD)time->mday};
	wchar_t text[256];
	if (GetDateFormatEx(to->names->_W_ww_locale_name, 0, &date, format, text, ARRAYSIZE(text), NULL))
		time_name(to, text);
}

/* Whether the fields a conversion reads are within what a time can have. */
static BOOL fields_hold(wchar_t letter, const BrokenTime *time)
{
	static const struct { char field; const char *letters; } readers[] = {{'y', "CyYGgVcxDF"}, {'m', "bBhmcxDF"}, {'d', "decxDF"}, {'w', "aAwuUWGgVc"},
		{'j', "jUWGgV"}, {'H', "HIpcXrRT"}, {'M', "McXrRT"}, {'S', "ScXrT"}};
	for (size_t at = 0; at < ARRAYSIZE(readers); ++at) {
		const char *letters = readers[at].letters;
		while (*letters && *letters != letter)
			++letters;
		if (!*letters)
			continue;
		switch (readers[at].field) {
		case 'y': if (time->year < -1900 || time->year > 8099) return FALSE; break;
		case 'm': if (time->mon < 0 || time->mon > 11) return FALSE; break;
		case 'd': if (time->mday < 1 || time->mday > 31) return FALSE; break;
		case 'w': if (time->wday < 0 || time->wday > 6) return FALSE; break;
		case 'j': if (time->yday < 0 || time->yday > 365) return FALSE; break;
		case 'H': if (time->hour < 0 || time->hour > 23) return FALSE; break;
		case 'M': if (time->min < 0 || time->min > 59) return FALSE; break;
		case 'S': if (time->sec < 0 || time->sec > 60) return FALSE; break;
		}
	}
	return TRUE;
}

/* The conversions there were before the Universal CRT. */
static BOOL older_conversion(wchar_t letter)
{
	for (const char *letters = "aAbBcdHIjmMpSUwWxXyYzZ%"; *letters; ++letters)
		if (*letters == letter)
			return TRUE;
	return FALSE;
}

/* One conversion of a time's format. With # a number goes without its zeros in front, and the date and the date with the time are the long
 * ones. The Universal CRT writes the date with the time of the C locale in a form of its own, the runtimes before it do not. */
static void time_part(TimeText *to, wchar_t letter, BOOL brief, const BrokenTime *time, BOOL older)
{
	if (!fields_hold(letter, time) || (older && (!older_conversion(letter) || (time->sec > 59 && (letter == 'S' || letter == 'X' || letter == 'c'))))) {
		refuse(22);
		to->refused = TRUE;
		return;
	}
	const TimeNames *const names = to->names;
	const int year = time->year + 1900, two = brief ? 1 : 2, since_monday = (time->wday + 6) % 7, plain = names == &c_times;
	int week_year;
	switch (letter) {
	case 'Y': time_number(to, year, brief ? 1 : 4, '0'); break;
	case 'C': time_number(to, year / 100, two, '0'); break;
	case 'y': time_number(to, year % 100, two, '0'); break;
	case 'm': time_number(to, time->mon + 1, two, '0'); break;
	case 'd': time_number(to, time->mday, two, '0'); break;
	case 'e': time_number(to, time->mday, two, ' '); break;
	case 'H': time_number(to, time->hour, two, '0'); break;
	case 'I': time_number(to, time->hour % 12 ? time->hour % 12 : 12, two, '0'); break;
	case 'M': time_number(to, time->min, two, '0'); break;
	case 'S': time_number(to, time->sec, two, '0'); break;
	case 'j': time_number(to, time->yday + 1, brief ? 1 : 3, '0'); break;
	case 'U': time_number(to, (time->yday + 7 - time->wday) / 7, two, '0'); break;
	case 'W': time_number(to, (time->yday + 7 - since_monday) / 7, two, '0'); break;
	case 'V': time_number(to, iso_week(time, &week_year), two, '0'); break;
	case 'G':
		iso_week(time, &week_year);
		time_number(to, week_year, brief ? 1 : 4, '0');
		break;
	case 'g':
		iso_week(time, &week_year);
		time_number(to, week_year % 100, two, '0');
		break;
	case 'w': time_number(to, time->wday, 1, '0'); break;
	case 'u': time_number(to, since_monday + 1, 1, '0'); break;
	case 'p': time_name(to, names->_W_ampm[time->hour >= 12]); break;
	case 'a': time_name(to, names->_W_wday_abbr[time->wday % 7]); break;
	case 'A': time_name(to, names->_W_wday[time->wday % 7]); break;
	case 'b': case 'h': time_name(to, names->_W_month_abbr[time->mon % 12]); break;
	case 'B': time_name(to, names->_W_month[time->mon % 12]); break;
	case 'Z': case 'z': time_zone(to, time->isdst, letter == 'Z'); break;
	case 'F': time_parts(to, "Y-m-d", time, older); break;
	case 'X': time_format(to, names->_W_ww_timefmt, time); break;
	case 'T': time_parts(to, "H:M:S", time, older); break;
	case 'R': time_parts(to, "H:M", time, older); break;
	case 'r': plain ? time_parts(to, "I:M:S p", time, older) : time_format(to, names->_W_ww_timefmt, time); break;
	case 'D': time_parts(to, "m/d/y", time, older); break;
	case 'c':
		if (plain && !brief && !older) {
			time_parts(to, "a b e H:M:S Y", time, older);
			break;
		}
		time_date(to, brief ? names->_W_ww_ldatefmt : names->_W_ww_sdatefmt, time);
		time_letter(to, ' ');
		time_format(to, names->_W_ww_timefmt, time);
		break;
	case 'x': time_date(to, brief ? names->_W_ww_ldatefmt : names->_W_ww_sdatefmt, time); break;
	case 'n': time_letter(to, '\n'); break;
	case 't': time_letter(to, '\t'); break;
	case '%': time_letter(to, '%'); break;
	default: to->refused = TRUE; break;
	}
}

/* Conversions in a row, each named by its letter, with what stands between them. */
static void time_parts(TimeText *to, const char *parts, const BrokenTime *time, BOOL older)
{
	for (; *parts; ++parts)
		if (*parts == ' ' || *parts == ',' || *parts == '/' || *parts == ':' || *parts == '-')
			time_letter(to, *parts);
		else
			time_part(to, *parts, FALSE, time, older);
}

/* One of the two formats is null. The answer is the length, or 0 with an empty text when it does not fit. */
static size_t time_text(TimeText *to, const char *format, const wchar_t *wide_format, const BrokenTime *time, BOOL older)
{
	EXPECT((to->bytes || to->wide) && to->capacity, 0);
	if (to->wide)
		to->wide[0] = 0;
	else
		to->bytes[0] = 0;
	EXPECT((format || wide_format) && (time || older), 0);
	for (size_t at = 0; !to->refused; ++at) {
		wchar_t letter = format ? (unsigned char)format[at] : wide_format[at];
		if (!letter)
			break;
		if (letter != '%') {
			time_letter(to, letter);
			continue;
		}
		letter = format ? (unsigned char)format[++at] : wide_format[++at];
		const BOOL brief = letter == '#';
		if (brief || (!older && (letter == 'E' || letter == 'O')))
			letter = format ? (unsigned char)format[++at] : wide_format[++at];
		EXPECT(time, 0);
		time_part(to, letter, brief, time, older);
	}
	const size_t length = !to->refused && to->used < to->capacity ? to->used : 0;
	if (to->wide)
		to->wide[length] = 0;
	else
		to->bytes[length] = 0;
	if (to->refused)
		refuse(22);
	else if (to->used >= to->capacity)
		set_errno(34);
	return length;
}

CRT size_t strftime(char *to, size_t capacity, const char *format, const void *time)
{
	TimeText text = {to, NULL, 0, capacity, locale_now()->times};
	return time_text(&text, format, NULL, time, FALSE);
}

CRT size_t wcsftime(wchar_t *to, size_t capacity, const wchar_t *format, const void *time)
{
	TimeText text = {NULL, to, 0, capacity, locale_now()->times};
	return time_text(&text, NULL, format, time, FALSE);
}

/* ---- floating point ---- */
static double raven_exp(double x)
{
	static const double ln2 = 0.69314718055994530942;
	long long k;
	double r, term = 1, sum = 1, scale;
	union { double d; unsigned long long bits; } power;
	if (x > 709.0) return 1.0 / 0.0 * 1.0;
	if (x < -745.0) return 0.0;
	k = (long long)(x / ln2 + (x >= 0 ? 0.5 : -0.5));
	r = x - (double)k * ln2;
	for (int n = 1; n < 18; ++n) {
		term *= r / n;
		sum += term;
	}
	power.bits = (unsigned long long)(k + 1023) << 52;
	scale = power.d;
	return sum * scale;
}

static double raven_log(double x)
{
	static const double ln2 = 0.69314718055994530942;
	union { double d; unsigned long long bits; } value;
	long long exponent;
	double mantissa, f, f2, sum = 0, term;
	if (x <= 0)
		return x == 0 ? -1.0 / 0.0 : 0.0 / 0.0;
	value.d = x;
	exponent = (long long)((value.bits >> 52) & 0x7ff) - 1023;
	value.bits = (value.bits & 0x000fffffffffffffULL) | 0x3ff0000000000000ULL;
	mantissa = value.d;
	if (mantissa > 1.4142135623730951) {
		mantissa *= 0.5;
		++exponent;
	}
	f = (mantissa - 1) / (mantissa + 1);
	f2 = f * f;
	term = f;
	for (int n = 1; n < 40; n += 2) {
		sum += term / n;
		term *= f2;
	}
	return 2 * sum + (double)exponent * ln2;
}

static double raven_cos(double x)
{
	static const double two_pi = 6.28318530717958647692;
	double r, term = 1, sum = 1;
	long long turns = (long long)(x / two_pi + (x >= 0 ? 0.5 : -0.5));
	r = x - (double)turns * two_pi;
	for (int n = 1; n < 14; ++n) {
		term *= -r * r / ((2 * n - 1) * (2 * n));
		sum += term;
	}
	return sum;
}

static double raven_sin(double x)
{
	static const double two_pi = 6.28318530717958647692;
	double r, term, sum;
	long long turns = (long long)(x / two_pi + (x >= 0 ? 0.5 : -0.5));
	r = x - (double)turns * two_pi;
	term = sum = r;
	for (int n = 1; n < 14; ++n) {
		term *= -r * r / ((2 * n) * (2 * n + 1));
		sum += term;
	}
	return sum;
}

CRT float cosf(float x) { return (float)raven_cos(x); }
CRT float sinf(float x) { return (float)raven_sin(x); }
CRT float fmaxf(float a, float b) { return a != a ? b : b != b ? a : a > b ? a : b; }
CRT float fminf(float a, float b) { return a != a ? b : b != b ? a : a < b ? a : b; }
CRT long lroundf(float x) { return (long)(x >= 0 ? (double)x + 0.5 : (double)x - 0.5); }

static double raven_pow(double base, double exponent)
{
	if (exponent == 0 || base == 1)
		return 1.0;
	if (base == 0)
		return exponent > 0 ? 0.0 : 1.0 / 0.0;
	/* A whole exponent multiplies by squaring, which keeps powers of small whole numbers exact. */
	if (exponent >= -1024 && exponent <= 1024 && (double)(int)exponent == exponent) {
		int count = (int)exponent;
		double result = 1.0, factor = base;
		for (unsigned left = (unsigned)(count < 0 ? -count : count); left; left >>= 1) {
			if (left & 1)
				result *= factor;
			factor *= factor;
		}
		return count < 0 ? 1.0 / result : result;
	}
	if (base < 0) {
		long long whole = (long long)exponent;
		if ((double)whole != exponent)
			return 0.0 / 0.0;
		double magnitude = raven_exp(exponent * raven_log(-base));
		return (whole & 1) ? -magnitude : magnitude;
	}
	return raven_exp(exponent * raven_log(base));
}

/* Values from 2^52 up, infinities and NaN have no fraction: they are their own floor and ceiling. */
CRT double floor(double x)
{
	if (!(x > -4503599627370496.0 && x < 4503599627370496.0))
		return x;
	double whole = (double)(long long)x;
	return whole > x ? whole - 1 : whole;
}

CRT double ceil(double x)
{
	if (!(x > -4503599627370496.0 && x < 4503599627370496.0))
		return x;
	double whole = (double)(long long)x;
	return whole < x ? whole + 1 : whole;
}

CRT double fabs(double x) { return x < 0 || (x == 0 && 1 / x < 0) ? -x : x; }

/* The remainder with the sign of x: multiples of y, doubled while they fit, come off exactly. */
CRT double fmod(double x, double y)
{
	double rest = fabs(x), step = fabs(y);
	if (y == 0 || x != x || y != y || rest == 1.0 / 0.0)
		return 0.0 / 0.0;
	while (rest >= step) {
		double part = step;
		while (part <= rest / 2)
			part *= 2;
		rest -= part;
	}
	return x < 0 ? -rest : rest;
}

/* The square root and the arc tangents come from the processor: SSE2 on 64 bits, the x87 unit for the rest. */
CRT double sqrt(double x)
{
	double root;
#ifdef __x86_64__
	__asm__("sqrtsd %1, %0" : "=x"(root) : "x"(x));
#else
	__asm__("fsqrt" : "=t"(root) : "0"(x));
#endif
	return root;
}

CRT double atan2(double y, double x)
{
	long double result;
	__asm__("fpatan" : "=t"(result) : "0"((long double)x), "u"((long double)y) : "st(1)");
	return (double)result;
}

CRT double atan(double x) { return atan2(x, 1.0); }

CRT double tan(double x)
{
	long double result, one;
	__asm__("fptan" : "=t"(one), "=u"(result) : "0"((long double)x));
	(void)one;
	return (double)result;
}

CRT double _hypot(double x, double y)
{
	x = fabs(x);
	y = fabs(y);
	double larger = x > y ? x : y, smaller = x > y ? y : x;
	if (larger == 0 || larger == 1.0 / 0.0)
		return larger;
	double ratio = smaller / larger;
	return larger * sqrt(1 + ratio * ratio);
}

/* The mantissa in [0.5, 1) and the power of two; and the fraction with the whole part apart, both with the sign of x. */
CRT double frexp(double x, int *exponent)
{
	union { double d; unsigned long long bits; } value = {x};
	int raw = (int)((value.bits >> 52) & 0x7ff);
	*exponent = 0;
	if (x == 0 || x != x || raw == 0x7ff)
		return x;
	if (!raw) {
		value.d = x * 18014398509481984.0; /* 2^54 */
		raw = (int)((value.bits >> 52) & 0x7ff);
		*exponent = -54;
	}
	*exponent += raw - 1022;
	value.bits = (value.bits & 0x800fffffffffffffULL) | 0x3fe0000000000000ULL;
	return value.d;
}

CRT double modf(double x, double *whole)
{
	if (!(x > -4503599627370496.0 && x < 4503599627370496.0)) {
		*whole = x;
		return x != x ? x : (x < 0 ? -0.0 : 0.0);
	}
	*whole = (double)(long long)x;
	return x - *whole;
}

CRT float floorf(float x) { return (float)floor(x); }
CRT float ceilf(float x) { return (float)ceil(x); }

CRT double log(double x) { return raven_log(x); }
CRT double log10(double x) { return raven_log(x) / 2.30258509299404568402; }
CRT double exp(double x) { return raven_exp(x); }

/* e^x - 1 and log(1 + x) near zero, where the plain forms lose every digit: the rounding error of the inner step is divided back out
 * (Kahan's method), so the result keeps the precision of exp and log. */
CRT double expm1(double x)
{
	if (x != x || x == 0)
		return x;
	double u = raven_exp(x);
	if (u == 1)
		return x;
	if (u - 1 == -1)
		return -1;
	if (u == 1.0 / 0.0)
		return u;
	return (u - 1) * x / raven_log(u);
}

CRT double log1p(double x)
{
	if (x != x || x == 0)
		return x;
	double u = 1 + x;
	if (u == 1)
		return x;
	if (u == 0)
		return -1.0 / 0.0;
	if (u < 0)
		return (x - x) / (x - x);
	return raven_log(u) * x / (u - 1);
}

CRT float expm1f(float x) { return (float)expm1(x); }
CRT float log1pf(float x) { return (float)log1p(x); }

CRT float powf(float x, float y) { return (float)raven_pow(x, y); }
CRT double pow(double x, double y) { return raven_pow(x, y); }
CRT double cos(double x) { return raven_cos(x); }
CRT double sin(double x) { return raven_sin(x); }
CRT float sqrtf(float x) { return (float)sqrt(x); }

/* The inverse functions through atan2, which keeps both ends exact; outside [-1, 1] the result is not a number. */
CRT double asin(double x) { return x < -1 || x > 1 ? (x - x) / (x - x) : atan2(x, sqrt((1 - x) * (1 + x))); }
CRT double acos(double x) { return x < -1 || x > 1 ? (x - x) / (x - x) : atan2(sqrt((1 - x) * (1 + x)), x); }

/* The hyperbolic functions from the exponential; near zero, where the difference of exponentials loses its digits, from their series. */
CRT double sinh(double x)
{
	if (x > -0.5 && x < 0.5) {
		const double square = x * x;
		return x * (1 + square / 6 * (1 + square / 20 * (1 + square / 42 * (1 + square / 72))));
	}
	const double grown = raven_exp(x);
	return (grown - 1 / grown) / 2;
}

CRT double cosh(double x)
{
	const double grown = raven_exp(x);
	return (grown + 1 / grown) / 2;
}

CRT double tanh(double x)
{
	if (x > 20)
		return 1;
	if (x < -20)
		return -1;
	if (x > -0.5 && x < 0.5)
		return sinh(x) / cosh(x);
	const double grown = raven_exp(2 * x);
	return (grown - 1) / (grown + 1);
}

CRT float asinf(float x) { return (float)asin(x); }
CRT float acosf(float x) { return (float)acos(x); }
CRT float atanf(float x) { return (float)atan(x); }
CRT float atan2f(float y, float x) { return (float)atan2(y, x); }
CRT float tanf(float x) { return (float)tan(x); }
CRT float fmodf(float x, float y) { return (float)fmod(x, y); }

CRT float modff(float x, float *whole)
{
	double part;
	const double fraction = modf(x, &part);
	*whole = (float)part;
	return (float)fraction;
}

#ifdef __i386__
/* The x87 forms the 32-bit compiler calls: the arguments on the floating point stack, the first one deeper, and the result left there. */
#define ONE_ARGUMENT(name) \
	".globl __CI" #name "\n__CI" #name ":\n	subl $8, %esp\n	fstpl (%esp)\n	call _" #name "\n	addl $8, %esp\n	ret\n"
#define TWO_ARGUMENTS(name) \
	".globl __CI" #name "\n__CI" #name ":\n	subl $16, %esp\n	fstpl 8(%esp)\n	fstpl (%esp)\n	call _" #name "\n	addl $16, %esp\n	ret\n"
__asm__(
	".section .drectve\n"
	".ascii \" -export:_ftol -export:_ftol2 -export:_ftol2_sse -export:_CIsqrt -export:_CIsin -export:_CIcos -export:_CItan -export:_CIatan -export:_CIexp -export:_CIlog -export:_CIlog10\"\n"
	".ascii \" -export:_CIasin -export:_CIacos -export:_CIsinh -export:_CIcosh -export:_CItanh -export:_CIpow -export:_CIatan2 -export:_CIfmod\"\n"
	".text\n"
	ONE_ARGUMENT(sqrt) ONE_ARGUMENT(sin) ONE_ARGUMENT(cos) ONE_ARGUMENT(tan) ONE_ARGUMENT(atan) ONE_ARGUMENT(exp) ONE_ARGUMENT(log)
	ONE_ARGUMENT(log10) ONE_ARGUMENT(asin) ONE_ARGUMENT(acos) ONE_ARGUMENT(sinh) ONE_ARGUMENT(cosh) ONE_ARGUMENT(tanh) TWO_ARGUMENTS(pow)
	TWO_ARGUMENTS(atan2) TWO_ARGUMENTS(fmod)
	/* _ftol: the value on the floating point stack, truncated towards zero, in edx:eax. _ftol2 and _ftol2_sse, which newer compilers
	   call, take and answer it the same way. */
	".globl __ftol\n.globl __ftol2\n.globl __ftol2_sse\n__ftol:\n__ftol2:\n__ftol2_sse:\n	subl $12, %esp\n	fnstcw 8(%esp)\n	movw 8(%esp), %ax\n	orw $0x0c00, %ax\n	movw %ax, 10(%esp)\n"
	"	fldcw 10(%esp)\n	fistpll (%esp)\n	fldcw 8(%esp)\n	movl (%esp), %eax\n	movl 4(%esp), %edx\n	addl $12, %esp\n	ret\n");
#undef ONE_ARGUMENT
#undef TWO_ARGUMENTS
#endif

/* ---- non-local jumps and threads ---- */
#ifdef __x86_64__
__asm__(
	".section .drectve\n"
	".ascii \" -export:__intrinsic_setjmp -export:longjmp\"\n"
	".text\n"
	".globl __intrinsic_setjmp\n"
	"__intrinsic_setjmp:\n"
	"	movq %rcx, %rax\n"
	"	movq %rdx, 0(%rcx)\n"      /* frame */
	"	movq %rbx, 8(%rcx)\n"
	"	leaq 8(%rsp), %rdx\n"
	"	movq %rdx, 16(%rcx)\n"     /* stack pointer after the return */
	"	movq %rbp, 24(%rcx)\n"
	"	movq %rsi, 32(%rcx)\n"
	"	movq %rdi, 40(%rcx)\n"
	"	movq %r12, 48(%rcx)\n"
	"	movq %r13, 56(%rcx)\n"
	"	movq %r14, 64(%rcx)\n"
	"	movq %r15, 72(%rcx)\n"
	"	movq (%rsp), %rdx\n"
	"	movq %rdx, 80(%rcx)\n"     /* return address */
	"	stmxcsr 88(%rcx)\n"
	"	fnstcw 92(%rcx)\n"
	"	movdqa %xmm6, 96(%rcx)\n"
	"	movdqa %xmm7, 112(%rcx)\n"
	"	movdqa %xmm8, 128(%rcx)\n"
	"	movdqa %xmm9, 144(%rcx)\n"
	"	movdqa %xmm10, 160(%rcx)\n"
	"	movdqa %xmm11, 176(%rcx)\n"
	"	movdqa %xmm12, 192(%rcx)\n"
	"	movdqa %xmm13, 208(%rcx)\n"
	"	movdqa %xmm14, 224(%rcx)\n"
	"	movdqa %xmm15, 240(%rcx)\n"
	"	xorl %eax, %eax\n"
	"	ret\n"
	".globl longjmp\n"
	"longjmp:\n"
	"	movl %edx, %eax\n"
	"	testl %eax, %eax\n"
	"	jnz 1f\n"
	"	movl $1, %eax\n"
	"1:	movq 8(%rcx), %rbx\n"
	"	movq 24(%rcx), %rbp\n"
	"	movq 32(%rcx), %rsi\n"
	"	movq 40(%rcx), %rdi\n"
	"	movq 48(%rcx), %r12\n"
	"	movq 56(%rcx), %r13\n"
	"	movq 64(%rcx), %r14\n"
	"	movq 72(%rcx), %r15\n"
	"	ldmxcsr 88(%rcx)\n"
	"	fldcw 92(%rcx)\n"
	"	movdqa 96(%rcx), %xmm6\n"
	"	movdqa 112(%rcx), %xmm7\n"
	"	movdqa 128(%rcx), %xmm8\n"
	"	movdqa 144(%rcx), %xmm9\n"
	"	movdqa 160(%rcx), %xmm10\n"
	"	movdqa 176(%rcx), %xmm11\n"
	"	movdqa 192(%rcx), %xmm12\n"
	"	movdqa 208(%rcx), %xmm13\n"
	"	movdqa 224(%rcx), %xmm14\n"
	"	movdqa 240(%rcx), %xmm15\n"
	"	movq 16(%rcx), %rsp\n"
	"	jmp *80(%rcx)\n"
);
#else
/* The 32-bit buffer keeps the callee-saved registers, the stack pointer after the return and the return address. */
__asm__(
	".section .drectve\n"
	".ascii \" -export:_setjmp3 -export:_setjmp=_setjmp3 -export:longjmp\"\n"
	".text\n"
	".globl __setjmp3\n"
	"__setjmp3:\n"
	"	movl 4(%esp), %edx\n"
	"	movl %ebp, 0(%edx)\n"
	"	movl %ebx, 4(%edx)\n"
	"	movl %edi, 8(%edx)\n"
	"	movl %esi, 12(%edx)\n"
	"	leal 4(%esp), %eax\n"
	"	movl %eax, 16(%edx)\n"
	"	movl (%esp), %eax\n"
	"	movl %eax, 20(%edx)\n"
	"	xorl %eax, %eax\n"
	"	ret\n"
	".globl _longjmp\n"
	"_longjmp:\n"
	"	movl 4(%esp), %edx\n"
	"	movl 8(%esp), %eax\n"
	"	testl %eax, %eax\n"
	"	jnz 1f\n"
	"	movl $1, %eax\n"
	"1:	movl 0(%edx), %ebp\n"
	"	movl 4(%edx), %ebx\n"
	"	movl 8(%edx), %edi\n"
	"	movl 12(%edx), %esi\n"
	"	movl 16(%edx), %esp\n"
	"	jmp *20(%edx)\n"
);
#endif

typedef struct {
	unsigned (__stdcall *function)(void *);
	void *argument;
} ThreadStart;

static DWORD WINAPI thread_trampoline(void *parameter)
{
	ThreadStart start = *(ThreadStart *)parameter;
	HeapFree(GetProcessHeap(), 0, parameter);
	return start.function(start.argument);
}

CRT uintptr_t _beginthreadex(void *security, unsigned stack, unsigned (__stdcall *function)(void *), void *argument, unsigned flags, unsigned *identifier)
{
	ThreadStart *start = HeapAlloc(GetProcessHeap(), 0, sizeof *start);
	DWORD id = 0;
	HANDLE thread;
	if (!function) {
		HeapFree(GetProcessHeap(), 0, start);
		refuse(22);
		return 0;
	}
	if (!start)
		return 0;
	start->function = function;
	start->argument = argument;
	thread = CreateThread(security, stack, thread_trampoline, start, flags, &id);
	if (!thread) {
		HeapFree(GetProcessHeap(), 0, start);
		windows_failure();
		return 0;
	}
	if (identifier)
		*identifier = id;
	return (uintptr_t)thread;
}

CRT void _endthreadex(unsigned code) { ExitThread(code); }
