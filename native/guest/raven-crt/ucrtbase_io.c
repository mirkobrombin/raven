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
		set_errno(22);
		return INVALID_HANDLE_VALUE;
	}
	DWORD access = (flags & 3) == 0 ? GENERIC_READ : (flags & 3) == 1 ? GENERIC_WRITE : GENERIC_READ | GENERIC_WRITE;
	DWORD disposition = OPEN_EXISTING;
	if (flags & 0x100)
		disposition = (flags & 0x400) ? CREATE_NEW : (flags & 0x200) ? CREATE_ALWAYS : OPEN_ALWAYS;
	else if (flags & 0x200)
		disposition = TRUNCATE_EXISTING;
	HANDLE handle = CreateFileW(path, access, others, NULL, disposition, FILE_ATTRIBUTE_NORMAL, NULL);
	if (handle == INVALID_HANDLE_VALUE) {
		DWORD error = GetLastError();
		*__doserrno() = error;
		set_errno(error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? 2 : error == ERROR_FILE_EXISTS ? 17 : 13);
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

CRT int _open(const char *path, int flags, ...) { return open_shared(path, flags, SHARE_ALL); }

CRT int _close(int fd)
{
	Descriptor *entry = descriptor_of(fd);
	if (!entry) {
		set_errno(9);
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
		set_errno(9);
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
		set_errno(9);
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
		set_errno(9);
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
		set_errno(9);
		return -1;
	}
	const int previous = entry->form == FORM_UTF8 ? ASKED_UTF8 : entry->form == FORM_UTF16 ? ASKED_WIDE : entry->form == FORM_RAW ? 0x8000 : 0x4000;
	switch (mode) {
	case 0x4000: entry->form = FORM_LOCALE; break;
	case 0x8000: entry->form = FORM_RAW; break;
	case ASKED_WIDE: case ASKED_UTF16: entry->form = FORM_UTF16; break;
	case ASKED_UTF8: entry->form = FORM_UTF8; break;
	default:
		_invalid_parameter_noinfo();
		set_errno(22);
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
		set_errno(9);
		return -1;
	}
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
	if (flags < 0) {
		set_errno(22);
		return NULL;
	}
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
	int flags = parse_mode(mode, &text);
	if (!entry || flags < 0) {
		set_errno(9);
		return NULL;
	}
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

CRT int getc(void *stream) { return stream_get(stream); }
CRT int fgetc(void *stream) { return stream_get(stream); }
CRT int ungetc(int c, void *stream)
{
	Stream *file = stream;
	if (c == -1 || file->pushed_count)
		return -1;
	push_byte(file, (unsigned char)c);
	return c & 0xff;
}

CRT char *fgets(char *buffer, int size, void *stream)
{
	int at = 0;
	if (size <= 0)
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
CRT void rewind(void *stream) { fseek(stream, 0, 0); ((Stream *)stream)->error = 0; }
CRT int setvbuf(void *stream, char *buffer, int mode, size_t size) { return 0; }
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
	Stream *file = stream;
	if (!file)
		return -1;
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

CRT int remove(const char *path)
{
	wchar_t *wide = widen_path(path);
	BOOL ok;
	if (!wide)
		return -1;
	ok = DeleteFileW(wide);
	HeapFree(GetProcessHeap(), 0, wide);
	if (!ok)
		set_errno(2);
	return ok ? 0 : -1;
}

/* ---- memory, strings and conversions ---- */
CRT void *_aligned_malloc(size_t size, size_t alignment)
{
	char *raw;
	uintptr_t aligned;
	if (!alignment || (alignment & (alignment - 1)))
		return NULL;
	if (alignment < sizeof(void *))
		alignment = sizeof(void *);
	raw = HeapAlloc(GetProcessHeap(), 0, size + alignment + sizeof(void *));
	if (!raw)
		return NULL;
	aligned = ((uintptr_t)raw + sizeof(void *) + alignment - 1) & ~(uintptr_t)(alignment - 1);
	((void **)aligned)[-1] = raw;
	return (void *)aligned;
}

/* The block's own allocation sits in the pointer-sized slot below it, rounded down for blocks aligned at an offset. */
CRT void _aligned_free(void *block)
{
	if (block)
		HeapFree(GetProcessHeap(), 0, ((void **)((uintptr_t)block & ~(uintptr_t)(sizeof(void *) - 1)))[-1]);
}

CRT void *_aligned_offset_malloc(size_t size, size_t alignment, size_t offset)
{
	char *raw;
	uintptr_t aligned;
	if (!alignment || (alignment & (alignment - 1)) || (size && offset >= size)) {
		set_errno(22);
		return NULL;
	}
	if (alignment < sizeof(void *))
		alignment = sizeof(void *);
	raw = HeapAlloc(GetProcessHeap(), 0, size + alignment + 2 * sizeof(void *));
	if (!raw) {
		set_errno(12);
		return NULL;
	}
	aligned = (((uintptr_t)raw + 2 * sizeof(void *) + offset + alignment - 1) & ~(uintptr_t)(alignment - 1)) - offset;
	((void **)(aligned & ~(uintptr_t)(sizeof(void *) - 1)))[-1] = raw;
	return (void *)aligned;
}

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

CRT int isprint(int c) { return c >= 32 && c < 127; }
CRT int iswctype(wint_t c, unsigned short type)
{
	/* The type values are the classification bits of the C runtime: upper 1, lower 2, digit 4, space 8, punct 16, cntrl 32, blank 64, hex 128, alpha 256. */
	int upper = c >= 'A' && c <= 'Z', lower = c >= 'a' && c <= 'z', digit = c >= '0' && c <= '9';
	int result = 0;
	if (upper) result |= 1;
	if (lower) result |= 2;
	if (digit) result |= 4;
	if (c == ' ' || (c >= 9 && c <= 13)) result |= 8;
	if ((c > 32 && c < 127) && !upper && !lower && !digit) result |= 16;
	if (c < 32 || c == 127) result |= 32;
	if (c == ' ' || c == '\t') result |= 64;
	if (digit || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) result |= 128;
	if (upper || lower || c >= 0xc0) result |= 256;
	return (result & type) != 0;
}

CRT unsigned short wctype(const char *name)
{
	static const struct { const char *name; unsigned short bits; } table[] = {
		{"upper", 1}, {"lower", 2}, {"digit", 4}, {"space", 8}, {"punct", 16}, {"cntrl", 32}, {"blank", 64}, {"xdigit", 128},
		{"alpha", 256}, {"alnum", 256 | 4}, {"graph", 256 | 4 | 16}, {"print", 256 | 4 | 16 | 64}};
	for (size_t at = 0; at < sizeof table / sizeof table[0]; ++at)
		if (!strcmp(name, table[at].name))
			return table[at].bits;
	return 0;
}

CRT int strcoll(const char *a, const char *b) { return strcmp(a, b); }
CRT int wcscoll(const wchar_t *a, const wchar_t *b) { return wcscmp(a, b); }
CRT size_t strxfrm(char *to, const char *from, size_t count)
{
	size_t length = strlen(from);
	if (to && count) {
		size_t copy = length < count - 1 ? length : count - 1;
		memcpy(to, from, copy);
		to[copy] = 0;
	}
	return length;
}
CRT size_t wcsxfrm(wchar_t *to, const wchar_t *from, size_t count)
{
	size_t length = wcslen(from);
	if (to && count) {
		size_t copy = length < count - 1 ? length : count - 1;
		memcpy(to, from, copy * sizeof(wchar_t));
		to[copy] = 0;
	}
	return length;
}

CRT int ___mb_cur_max_func(void) { return 1; }
/* The code page of the locale's multibyte characters: zero is the "C" locale, whose bytes stand for themselves. Older programs
 * and MinGW-w64's own conversion helpers read it straight from msvcrt's __lc_codepage variable. */
unsigned int raven_lc_codepage = 0;
__asm__(".section .drectve\n\t.ascii \" -export:__lc_codepage=raven_lc_codepage,DATA\"\n\t.text");
CRT unsigned int ___lc_codepage_func(void) { return raven_lc_codepage; }
CRT size_t mbrtowc(wchar_t *wide, const char *bytes, size_t count, void *state)
{
	if (!bytes)
		return 0;
	if (!count)
		return (size_t)-2;
	if (wide)
		*wide = (unsigned char)bytes[0];
	return bytes[0] ? 1 : 0;
}
CRT size_t mbrlen(const char *bytes, size_t count, void *state) { return mbrtowc(NULL, bytes, count, state); }
/* The older form: the bytes the character takes, zero for the terminator, -1 when they are not a character. */
CRT int mbtowc(wchar_t *wide, const char *bytes, size_t count)
{
	if (!bytes)
		return 0;
	const size_t taken = mbrtowc(wide, bytes, count, NULL);
	return taken == (size_t)-1 || taken == (size_t)-2 ? -1 : (int)taken;
}

/* The bytes a multibyte character can take in the "C" locale, as a variable older programs read directly. */
int raven_mb_cur_max = 1;
__asm__(".section .drectve\n\t.ascii \" -export:__mb_cur_max=raven_mb_cur_max,DATA\"\n\t.text");
CRT size_t mbsrtowcs(wchar_t *to, const char **from, size_t count, void *state)
{
	size_t done = 0;
	const char *cursor = *from;
	while (!to || done < count) {
		wchar_t c = (unsigned char)*cursor;
		if (to)
			to[done] = c;
		if (!c) {
			if (to)
				*from = NULL;
			return done;
		}
		++cursor;
		++done;
	}
	*from = cursor;
	return done;
}
CRT size_t wcrtomb(char *to, wchar_t c, void *state)
{
	if (!to)
		return 1;
	if (c > 255) {
		set_errno(42);
		return (size_t)-1;
	}
	*to = (char)c;
	return 1;
}

typedef struct {
	char *decimal_point, *thousands_sep, *grouping, *int_curr_symbol, *currency_symbol, *mon_decimal_point, *mon_thousands_sep, *mon_grouping,
		*positive_sign, *negative_sign;
	char int_frac_digits, frac_digits, p_cs_precedes, p_sep_by_space, n_cs_precedes, n_sep_by_space, p_sign_posn, n_sign_posn;
	wchar_t *w_decimal_point, *w_thousands_sep, *w_int_curr_symbol, *w_currency_symbol, *w_mon_decimal_point, *w_mon_thousands_sep,
		*w_positive_sign, *w_negative_sign;
} LocaleConventions;

CRT void *localeconv(void)
{
	static char dot[] = ".", empty[] = "";
	static wchar_t wide_dot[] = L".", wide_empty[] = L"";
	static LocaleConventions conventions;
	conventions = (LocaleConventions){dot, empty, empty, empty, empty, empty, empty, empty, empty, empty,
		127, 127, 127, 127, 127, 127, 127, 127, wide_dot, wide_empty, wide_empty, wide_empty, wide_empty, wide_empty, wide_empty, wide_empty};
	return &conventions;
}

CRT char *setlocale(int category, const char *name)
{
	static char c_locale[] = "C";
	if (name && *name && strcmp(name, "C") && strcmp(name, "POSIX"))
		return NULL;
	return c_locale;
}

CRT char *strerror(int code)
{
	switch (code) {
	case 0: return "No error";
	case 1: return "Operation not permitted";
	case 2: return "No such file or directory";
	case 9: return "Bad file descriptor";
	case 12: return "Not enough space";
	case 13: return "Permission denied";
	case 17: return "File exists";
	case 22: return "Invalid argument";
	case 24: return "Too many open files";
	case 28: return "No space left on device";
	case 33: return "Domain error";
	case 34: return "Result too large";
	case 42: return "Illegal byte sequence";
	default: return "Unknown error";
	}
}

/* _putenv takes "NAME=value" and sets the variable in the process environment that getenv reads; an empty value removes it. */
CRT int _putenv_s(const char *name, const char *value)
{
	if (!name || !*name || !value)
		return 22;
	return SetEnvironmentVariableA(name, *value ? value : NULL) || !*value ? 0 : 22;
}

CRT int _wputenv_s(const wchar_t *name, const wchar_t *value)
{
	if (!name || !*name || !value)
		return 22;
	return SetEnvironmentVariableW(name, *value ? value : NULL) || !*value ? 0 : 22;
}

CRT int _putenv(const char *assignment)
{
	const char *equals = assignment ? strchr(assignment, '=') : NULL;
	char name[1024];
	if (!equals || equals == assignment || (size_t)(equals - assignment) >= sizeof(name))
		return -1;
	memcpy(name, assignment, (size_t)(equals - assignment));
	name[equals - assignment] = 0;
	return _putenv_s(name, equals + 1) ? -1 : 0;
}

CRT int _wputenv(const wchar_t *assignment)
{
	const wchar_t *equals = assignment ? wcschr(assignment, L'=') : NULL;
	wchar_t name[1024];
	if (!equals || equals == assignment || (size_t)(equals - assignment) >= sizeof(name) / sizeof(*name))
		return -1;
	memcpy(name, assignment, (size_t)(equals - assignment) * sizeof(wchar_t));
	name[equals - assignment] = 0;
	return _wputenv_s(name, equals + 1) ? -1 : 0;
}

CRT char *getenv(const char *name)
{
	static struct { char *name, *value; } cache[64];
	size_t slot = 64;
	for (size_t at = 0; at < 64; ++at)
		if (cache[at].name && !strcmp(cache[at].name, name)) {
			slot = at;
			break;
		} else if (!cache[at].name && slot == 64) {
			slot = at;
		}
	if (slot == 64)
		return NULL;
	DWORD needed = GetEnvironmentVariableA(name, NULL, 0);
	if (!needed) {
		if (cache[slot].value) {
			HeapFree(GetProcessHeap(), 0, cache[slot].value);
			cache[slot].value = NULL;
		}
		return NULL;
	}
	char *value = HeapAlloc(GetProcessHeap(), 0, needed);
	if (!value)
		return NULL;
	GetEnvironmentVariableA(name, value, needed);
	if (!cache[slot].name)
		cache[slot].name = _strdup(name);
	if (cache[slot].value)
		HeapFree(GetProcessHeap(), 0, cache[slot].value);
	cache[slot].value = value;
	return value;
}

CRT int rand_s(unsigned int *value)
{
	static unsigned long long state;
	LARGE_INTEGER counter;
	QueryPerformanceCounter(&counter);
	state ^= (unsigned long long)counter.QuadPart * 0x9e3779b97f4a7c15ULL ^ GetCurrentProcessId() ^ ((unsigned long long)GetTickCount() << 32);
	state ^= state << 13;
	state ^= state >> 7;
	state ^= state << 17;
	if (!value)
		return 22;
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
	if (count < 2 || !size)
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

static const char *const day_names[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
static const char *const month_names[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};

/* Where the text of a time goes, in bytes or in wide characters; what does not fit is counted alone. */
typedef struct {
	char *bytes;
	wchar_t *wide;
	size_t used, capacity;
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

static void time_words(TimeText *to, const char *text, size_t limit)
{
	while (*text && limit--)
		time_letter(to, (unsigned char)*text++);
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
		if (to->wide) {
			for (int at = 0; at < 32 && words[at]; ++at)
				time_letter(to, words[at]);
		} else {
			char text[128];
			const int length = WideCharToMultiByte(CP_ACP, 0, words, -1, text, sizeof text, NULL, NULL);
			time_words(to, text, length > 0 ? (size_t)length : 0);
		}
		return;
	}
	const long minutes = -(zone.Bias + (daylight > 0 ? zone.DaylightBias : zone.StandardBias));
	time_letter(to, minutes < 0 ? '-' : '+');
	time_number(to, (minutes < 0 ? -minutes : minutes) / 60 * 100 + (minutes < 0 ? -minutes : minutes) % 60, 4, '0');
}

static void time_parts(TimeText *to, const char *parts, const BrokenTime *time, BOOL older);

/* One conversion of a time's format. With # a number goes without its zeros in front, and the date and the date with the time are the long
 * ones. The runtimes before the Universal CRT write the date with the time in the user's short form. */
static void time_part(TimeText *to, wchar_t letter, BOOL brief, const BrokenTime *time, BOOL older)
{
	const int year = time->year + 1900, two = brief ? 1 : 2, since_monday = (time->wday + 6) % 7;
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
	case 'p': time_words(to, time->hour < 12 ? "AM" : "PM", 2); break;
	case 'a': time_words(to, day_names[time->wday % 7], 3); break;
	case 'A': time_words(to, day_names[time->wday % 7], 32); break;
	case 'b': case 'h': time_words(to, month_names[time->mon % 12], 3); break;
	case 'B': time_words(to, month_names[time->mon % 12], 32); break;
	case 'Z': case 'z': time_zone(to, time->isdst, letter == 'Z'); break;
	case 'F': time_parts(to, "Y-m-d", time, older); break;
	case 'T': case 'X': time_parts(to, "H:M:S", time, older); break;
	case 'R': time_parts(to, "H:M", time, older); break;
	case 'r': time_parts(to, "I:M:S p", time, older); break;
	case 'D': time_parts(to, "m/d/y", time, older); break;
	case 'c': time_parts(to, brief ? "A, B d, Y H:M:S" : older ? "m/d/y H:M:S" : "a b e H:M:S Y", time, older); break;
	case 'x': time_parts(to, brief ? "A, B d, Y" : "m/d/y", time, older); break;
	case 'n': time_letter(to, '\n'); break;
	case 't': time_letter(to, '\t'); break;
	case '%': time_letter(to, '%'); break;
	default: time_letter(to, '%'); time_letter(to, letter); break;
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
	if (!to->capacity)
		return 0;
	for (size_t at = 0;; ++at) {
		wchar_t letter = format ? (unsigned char)format[at] : wide_format[at];
		if (!letter)
			break;
		if (letter != '%') {
			time_letter(to, letter);
			continue;
		}
		letter = format ? (unsigned char)format[++at] : wide_format[++at];
		const BOOL brief = letter == '#';
		if (brief || letter == 'E' || letter == 'O')
			letter = format ? (unsigned char)format[++at] : wide_format[++at];
		if (!letter)
			break;
		time_part(to, letter, brief, time, older);
	}
	const size_t length = to->used < to->capacity ? to->used : 0;
	if (to->wide)
		to->wide[length] = 0;
	else
		to->bytes[length] = 0;
	return length;
}

CRT size_t strftime(char *to, size_t capacity, const char *format, const void *time)
{
	TimeText text = {to, NULL, 0, capacity};
	return time_text(&text, format, NULL, time, FALSE);
}

CRT size_t wcsftime(wchar_t *to, size_t capacity, const wchar_t *format, const void *time)
{
	TimeText text = {NULL, to, 0, capacity};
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
	if (!start)
		return 0;
	start->function = function;
	start->argument = argument;
	thread = CreateThread(security, stack, thread_trampoline, start, flags, &id);
	if (!thread) {
		HeapFree(GetProcessHeap(), 0, start);
		return 0;
	}
	if (identifier)
		*identifier = id;
	return (uintptr_t)thread;
}

CRT void _endthreadex(unsigned code) { ExitThread(code); }
