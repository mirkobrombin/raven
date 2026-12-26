/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The rest of the files, the console and the programs a program starts: the spawn and exec functions with their arguments in the call, the
 * searches along an environment variable, 32-bit times, the older forms of temporary names and lines, and libraries loaded by name.
 * Included by ucrtbase.c after the parts it takes its helpers from. */

/* ---- programs ---- */

static void free_wide_vector(wchar_t **vector)
{
	for (size_t at = 0; vector && vector[at]; ++at)
		free(vector[at]);
	free(vector);
}

static wchar_t **widen_vector(const char *const *vector)
{
	size_t count = 0;
	while (vector[count])
		++count;
	wchar_t **wide = calloc(count + 1, sizeof *wide);
	for (size_t at = 0; wide && at < count; ++at)
		if (!(wide[at] = widen(vector[at]))) {
			free_wide_vector(wide);
			return NULL;
		}
	return wide;
}

static intptr_t spawn_with(int mode, const char *name, const char *const *arguments, const char *const *environment, int search)
{
	if (!environment)
		return spawn_narrow(mode, name, arguments, search);
	if (!name || !arguments) {
		refuse(22);
		return -1;
	}
	wchar_t *wide_name = widen(name), **wide = widen_vector(arguments), **wide_environment = widen_vector(environment);
	intptr_t result = -1;
	if (wide_name && wide && wide_environment)
		result = spawn_program(mode, wide_name, (const wchar_t *const *)wide, (const wchar_t *const *)wide_environment, search);
	else
		set_errno(12);
	free(wide_name);
	free_wide_vector(wide);
	free_wide_vector(wide_environment);
	return result;
}

/* The arguments of a call as a vector, up to and with the null pointer that ends them; what comes after it, for the forms with an
 * environment, goes to `after`. All are pointers, so one reader serves both character sizes. */
static const void **gather(const void *first, va_list arguments, const void **after)
{
	size_t count = 0, room = 16;
	const void **vector = malloc(room * sizeof *vector);
	for (const void *next = first; vector; next = va_arg(arguments, const void *)) {
		if (count == room) {
			const void **grown = realloc(vector, (room *= 2) * sizeof *vector);
			if (!grown) {
				free(vector);
				vector = NULL;
				break;
			}
			vector = grown;
		}
		vector[count++] = next;
		if (!next)
			break;
	}
	if (vector && after)
		*after = va_arg(arguments, const void *);
	if (!vector)
		set_errno(12);
	return vector;
}

/* The functions with the arguments in the call: with or without an environment after them, and with a search along PATH. */
#define SPAWN_LISTED(suffix, letters, start, character, has_environment, search) \
	OWN(intptr_t, letters##spawn##suffix)(int mode, const character *name, const character *first, ...) \
	{ \
		va_list arguments; \
		const void *environment = NULL; \
		va_start(arguments, first); \
		const void **vector = gather(first, arguments, has_environment ? &environment : NULL); \
		va_end(arguments); \
		const intptr_t result = vector ? start(mode, name, (const character *const *)vector, environment, search) : -1; \
		free(vector); \
		return result; \
	}
#define EXEC_LISTED(suffix, letters, start, character, has_environment, search) \
	OWN(intptr_t, letters##exec##suffix)(const character *name, const character *first, ...) \
	{ \
		va_list arguments; \
		const void *environment = NULL; \
		va_start(arguments, first); \
		const void **vector = gather(first, arguments, has_environment ? &environment : NULL); \
		va_end(arguments); \
		const intptr_t result = vector ? start(SPAWN_OVERLAY, name, (const character *const *)vector, environment, search) : -1; \
		free(vector); \
		return result; \
	}

SPAWN_LISTED(l, _, spawn_with, char, 0, 0)
SPAWN_LISTED(le, _, spawn_with, char, 1, 0)
SPAWN_LISTED(lpe, _, spawn_with, char, 1, 1)
SPAWN_LISTED(l, _w, spawn_program, wchar_t, 0, 0)
SPAWN_LISTED(le, _w, spawn_program, wchar_t, 1, 0)
SPAWN_LISTED(lp, _w, spawn_program, wchar_t, 0, 1)
SPAWN_LISTED(lpe, _w, spawn_program, wchar_t, 1, 1)
EXEC_LISTED(l, _, spawn_with, char, 0, 0)
EXEC_LISTED(le, _, spawn_with, char, 1, 0)
EXEC_LISTED(lp, _, spawn_with, char, 0, 1)
EXEC_LISTED(lpe, _, spawn_with, char, 1, 1)
EXEC_LISTED(l, _w, spawn_program, wchar_t, 0, 0)
EXEC_LISTED(le, _w, spawn_program, wchar_t, 1, 0)
EXEC_LISTED(lp, _w, spawn_program, wchar_t, 0, 1)
EXEC_LISTED(lpe, _w, spawn_program, wchar_t, 1, 1)

typedef const char *const *narrow_vector;
typedef const wchar_t *const *wide_vector;
OWN(intptr_t, _spawnv)(int mode, const char *name, narrow_vector arguments) { return spawn_with(mode, name, arguments, NULL, 0); }
OWN(intptr_t, _spawnve)(int mode, const char *name, narrow_vector arguments, narrow_vector values) { return spawn_with(mode, name, arguments, values, 0); }
OWN(intptr_t, _spawnvpe)(int mode, const char *name, narrow_vector arguments, narrow_vector values) { return spawn_with(mode, name, arguments, values, 1); }
OWN(intptr_t, _wspawnvpe)(int mode, const wchar_t *name, wide_vector arguments, wide_vector values) { return spawn_program(mode, name, arguments, values, 1); }
OWN(intptr_t, _execv)(const char *name, narrow_vector arguments) { return spawn_with(SPAWN_OVERLAY, name, arguments, NULL, 0); }
OWN(intptr_t, _execve)(const char *name, narrow_vector arguments, narrow_vector values) { return spawn_with(SPAWN_OVERLAY, name, arguments, values, 0); }
OWN(intptr_t, _execvp)(const char *name, narrow_vector arguments) { return spawn_with(SPAWN_OVERLAY, name, arguments, NULL, 1); }
OWN(intptr_t, _execvpe)(const char *name, narrow_vector arguments, narrow_vector values) { return spawn_with(SPAWN_OVERLAY, name, arguments, values, 1); }
OWN(intptr_t, _wexecvp)(const wchar_t *name, wide_vector arguments) { return spawn_program(SPAWN_OVERLAY, name, arguments, NULL, 1); }
OWN(intptr_t, _wexecvpe)(const wchar_t *name, wide_vector arguments, wide_vector values) { return spawn_program(SPAWN_OVERLAY, name, arguments, values, 1); }

OWN(void *, _wpopen)(const wchar_t *command, const wchar_t *mode)
{
	char kind[4] = {mode ? (char)mode[0] : 0, mode && mode[0] ? (char)mode[1] : 0};
	const int size = command ? WideCharToMultiByte(CP_ACP, 0, command, -1, NULL, 0, NULL, NULL) : 0;
	char *narrow = size ? malloc((size_t)size) : NULL;
	if (!narrow) {
		set_errno(size ? 12 : 22);
		return NULL;
	}
	WideCharToMultiByte(CP_ACP, 0, command, -1, narrow, size, NULL, NULL);
	void *stream = _popen(narrow, kind);
	free(narrow);
	return stream;
}

OWN(intptr_t, _loaddll)(char *name) { return (intptr_t)LoadLibraryA(name); }
OWN(int, _unloaddll)(intptr_t library) { return FreeLibrary((HMODULE)library) ? 0 : (int)GetLastError(); }
OWN(void *, _getdllprocaddr)(intptr_t library, char *name, intptr_t ordinal)
{
	return (void *)GetProcAddress((HMODULE)library, name ? name : (const char *)(ordinal & 0xffff));
}
OWN(void, _beep)(unsigned frequency, unsigned duration) { Beep(frequency, duration); }
OWN(void, _sleep)(unsigned long duration) { Sleep(duration ? duration : 1); }
OWN(void, _seterrormode)(int mode) { SetErrorMode((UINT)mode); }

/* ---- searches ---- */

/* The file itself, or in one of the folders a variable lists; an empty path when there is none. */
OWN(int, _wsearchenv_s)(const wchar_t *file, const wchar_t *variable, wchar_t *path, size_t size)
{
	if (!path || !size || !file) {
		if (path && size)
			*path = 0;
		return refuse(22);
	}
	*path = 0;
	const wchar_t *folders = *file && GetFileAttributesW(file) == INVALID_FILE_ATTRIBUTES && variable ? _wgetenv(variable) : NULL;
	wchar_t found[MAX_PATH];
	DWORD length = 0;
	if (*file && GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES)
		length = GetFullPathNameW(file, MAX_PATH, found, NULL);
	else if (*file && folders)
		length = SearchPathW(folders, file, NULL, MAX_PATH, found, NULL);
	const int error = !length || length >= MAX_PATH ? 2 : length >= size ? 34 : 0;
	if (error)
		set_errno(error);
	else
		memcpy(path, found, (length + 1) * sizeof *path);
	return error;
}

OWN(void, _wsearchenv)(const wchar_t *file, const wchar_t *variable, wchar_t *path) { raven_crt__wsearchenv_s(file, variable, path, MAX_PATH); }

OWN(int, _searchenv_s)(const char *file, const char *variable, char *path, size_t size)
{
	wchar_t found[MAX_PATH], *wide_file, *wide_variable;
	if (!path || !size)
		return refuse(22);
	if (!file) {
		*path = 0;
		return refuse(22);
	}
	wide_file = widen(file);
	wide_variable = variable ? widen(variable) : NULL;
	int error = raven_crt__wsearchenv_s(wide_file, wide_variable, found, MAX_PATH);
	free(wide_file);
	free(wide_variable);
	if (error || !WideCharToMultiByte(CP_ACP, 0, found, -1, path, (int)size, NULL, NULL)) {
		*path = 0;
		error = error ? error : 34;
	}
	if (error)
		set_errno(error);
	return error;
}

OWN(void, _searchenv)(const char *file, const char *variable, char *path) { raven_crt__searchenv_s(file, variable, path, MAX_PATH); }

/* The finds with 32-bit times: attributes, three times, the size and the name. */
#define FOUND_WITH(name, time_type, size_type, character) \
	typedef struct { \
		unsigned attributes; \
		time_type created, accessed, written; \
		size_type size; \
		character name_text[260]; \
	} name;
FOUND_WITH(FoundLong, long, unsigned long, char)
FOUND_WITH(FoundLongWide, long, unsigned long, wchar_t)
FOUND_WITH(FoundWide64i32, long long, unsigned long, wchar_t)
FOUND_WITH(FoundLong64, long, long long, char)
FOUND_WITH(FoundLongWide64, long, long long, wchar_t)

#define FIND_WITH(suffix, letters, found_type, data_type, first, next) \
	static void fill_##found_type(found_type *out, const data_type *data) \
	{ \
		out->attributes = data->dwFileAttributes; \
		out->created = file_time_to_unix(data->ftCreationTime); \
		out->accessed = file_time_to_unix(data->ftLastAccessTime); \
		out->written = file_time_to_unix(data->ftLastWriteTime); \
		out->size = (__typeof__(out->size))((ULONGLONG)data->nFileSizeHigh << 32 | data->nFileSizeLow); \
		memcpy(out->name_text, data->cFileName, sizeof out->name_text); \
	} \
	OWN(intptr_t, letters##findfirst##suffix)(const void *pattern, found_type *out) \
	{ \
		data_type data; \
		const HANDLE search = pattern && out ? first(pattern, &data) : INVALID_HANDLE_VALUE; \
		if (search == INVALID_HANDLE_VALUE) { \
			if (pattern && out) \
				windows_failure(); \
			else \
				set_errno(22); \
			return -1; \
		} \
		fill_##found_type(out, &data); \
		return (intptr_t)search; \
	} \
	OWN(int, letters##findnext##suffix)(intptr_t search, found_type *out) \
	{ \
		data_type data; \
		if (!out || !next((HANDLE)search, &data)) { \
			set_errno(out ? 2 : 22); \
			return -1; \
		} \
		fill_##found_type(out, &data); \
		return 0; \
	}
FIND_WITH(32, _, FoundLong, WIN32_FIND_DATAA, FindFirstFileA, FindNextFileA)
FIND_WITH(32, _w, FoundLongWide, WIN32_FIND_DATAW, FindFirstFileW, FindNextFileW)
FIND_WITH(64i32, _w, FoundWide64i32, WIN32_FIND_DATAW, FindFirstFileW, FindNextFileW)
FIND_WITH(32i64, _, FoundLong64, WIN32_FIND_DATAA, FindFirstFileA, FindNextFileA)
FIND_WITH(32i64, _w, FoundLongWide64, WIN32_FIND_DATAW, FindFirstFileW, FindNextFileW)

/* struct _stat32: the fields of _stat64 with a 32-bit size and 32-bit times. */
typedef struct {
	unsigned device;
	unsigned short node, mode;
	short links, user, group;
	unsigned special_device;
	long size, accessed, written, changed;
} StatBuffer32;

static int short_stat(int failed, const StatBuffer *from, StatBuffer32 *to)
{
	if (failed)
		return -1;
	*to = (StatBuffer32){from->st_dev, from->st_ino, from->st_mode, from->st_nlink, from->st_uid, from->st_gid, from->st_rdev, (long)from->st_size,
		(long)from->st_atime, (long)from->st_mtime, (long)from->st_ctime};
	return 0;
}

OWN(int, _stat32)(const char *path, StatBuffer32 *out) { StatBuffer full; return short_stat(_stat64(path, &full), &full, out); }
OWN(int, _wstat32)(const wchar_t *path, StatBuffer32 *out) { StatBuffer full; return short_stat(_wstat64(path, &full), &full, out); }
OWN(int, _fstat32)(int fd, StatBuffer32 *out) { StatBuffer full; return short_stat(_fstat64(fd, &full), &full, out); }
OWN(int, _fstat32i64)(int fd, StatBuffer32i64 *out)
{
	StatBuffer full;
	if (_fstat64(fd, &full))
		return -1;
	short_time_stat(&full, out);
	return 0;
}

/* ---- files ---- */

OWN(int, _wcreat)(const wchar_t *path, int permission) { return _wopen(path, 0x0001 | 0x0100 | 0x0200, permission); }

OWN(void *, _wfdopen)(int fd, const wchar_t *mode)
{
	char narrow[8] = {0};
	for (size_t at = 0; mode && mode[at] && at + 1 < sizeof narrow; ++at)
		narrow[at] = mode[at] < 128 ? (char)mode[at] : '?';
	return _fdopen(fd, narrow);
}

OWN(char *, _getdcwd)(int drive, char *buffer, int size)
{
	wchar_t wide[MAX_PATH];
	if (!_wgetdcwd(drive, wide, MAX_PATH))
		return NULL;
	const int needed = WideCharToMultiByte(CP_ACP, 0, wide, -1, NULL, 0, NULL, NULL);
	if (buffer && needed > size) {
		set_errno(34);
		return NULL;
	}
	if (!buffer && !(buffer = malloc((size_t)(needed > size ? needed : size)))) {
		set_errno(12);
		return NULL;
	}
	WideCharToMultiByte(CP_ACP, 0, wide, -1, buffer, needed, NULL, NULL);
	return buffer;
}

OWN(wchar_t *, _wmktemp)(wchar_t *name)
{
	const size_t length = name ? wcslen(name) : 0;
	if (length < 6 || memcmp(name + length - 6, L"XXXXXX", 12)) {
		refuse(22);
		return NULL;
	}
	wchar_t *suffix = name + length - 6;
	unsigned long number = GetCurrentThreadId() % 100000;
	for (size_t at = 5; at; --at, number /= 10)
		suffix[at] = (wchar_t)('0' + number % 10);
	for (wchar_t letter = 'a'; letter <= 'z'; ++letter) {
		suffix[0] = letter;
		if (GetFileAttributesW(name) == INVALID_FILE_ATTRIBUTES)
			return name;
	}
	name[0] = 0;
	set_errno(17);
	return NULL;
}

/* The size is the buffer's, and the template has to end inside it. */
OWN(int, _wmktemp_s)(wchar_t *name, size_t size)
{
	if (name && wcsnlen(name, size) < size)
		return raven_crt__wmktemp(name) ? 0 : *_errno();
	if (name && size)
		*name = 0;
	return refuse(22);
}

OWN(int, _mktemp_s)(char *name, size_t size)
{
	if (name && strnlen(name, size) < size)
		return _mktemp(name) ? 0 : *_errno();
	if (name && size)
		*name = 0;
	return refuse(22);
}

OWN(int, _wtmpnam_s)(wchar_t *buffer, size_t size)
{
	wchar_t name[MAX_PATH];
	const int made = buffer && size && _wtmpnam(name), error = made ? (wcslen(name) < size ? 0 : 34) : 22;
	if (!error)
		memcpy(buffer, name, (wcslen(name) + 1) * sizeof *buffer);
	else if (buffer && size)
		*buffer = 0;
	if (error)
		set_errno(error);
	return error;
}

OWN(int, tmpfile_s)(void **out)
{
	if (!out) {
		return refuse(22);
	}
	*out = tmpfile();
	return *out ? 0 : 13;
}

/* The files of tmpfile go when they are closed, and no stream is listed apart from its owner: neither function finds any. */
OWN(int, _rmtmp)(void) { return 0; }
OWN(int, _fcloseall)(void) { return 0; }

/* ---- lines, words and the console ---- */

static size_t read_line(void *text, size_t room, int wide)
{
	size_t count = 0;
	for (;;) {
		const int c = wide ? (int)fgetwc(__acrt_iob_func(0)) : fgetc(__acrt_iob_func(0));
		if (c == (wide ? 0xffff : -1))
			return count ? count : (size_t)-1;
		if (c == '\n')
			return count;
		if (count + 1 >= room)
			return (size_t)-2;
		if (wide)
			((wchar_t *)text)[count++] = (wchar_t)c;
		else
			((char *)text)[count++] = (char)c;
	}
}

OWN(char *, gets_s)(char *text, size_t size)
{
	const size_t count = text && size ? read_line(text, size, 0) : (size_t)-2;
	if (text && size)
		text[count >= (size_t)-2 ? 0 : count] = 0;
	if (count == (size_t)-2)
		set_errno(text && size ? 34 : 22);
	return count >= (size_t)-2 ? NULL : text;
}

OWN(wchar_t *, _getws)(wchar_t *text)
{
	const size_t count = text ? read_line(text, (size_t)-1 / 4, 1) : (size_t)-1;
	if (count >= (size_t)-2)
		return NULL;
	text[count] = 0;
	return text;
}

OWN(char *, gets)(char *text) { return raven_crt_gets_s(text, (size_t)-1 / 4); }
OWN(wint_t, getwchar)(void) { return fgetwc(__acrt_iob_func(0)); }
OWN(wint_t, putwchar)(wchar_t c) { return fputwc(c, __acrt_iob_func(1)); }

OWN(int, _getw)(void *stream)
{
	int value;
	return fread(&value, sizeof value, 1, stream) == 1 ? value : -1;
}
OWN(int, _putw)(int value, void *stream) { return fwrite(&value, sizeof value, 1, stream) == 1 ? value : -1; }

/* The first byte of the buffer is its size, the second becomes the length, and the line comes after them. */
OWN(char *, _cgets)(char *buffer)
{
	if (!buffer || !buffer[0]) {
		refuse(22);
		return NULL;
	}
	const unsigned room = (unsigned char)buffer[0];
	unsigned count = 0;
	for (int c = _getche(); c != '\r' && c != '\n' && c != -1; c = _getche())
		if (c == '\b')
			count -= count != 0;
		else if (count + 1 < room)
			buffer[2 + count++] = (char)c;
	buffer[1] = (char)count;
	buffer[2 + count] = 0;
	return buffer + 2;
}

OWN(int, _cputws)(const wchar_t *text)
{
	if (!text) {
		refuse(22);
		return -1;
	}
	for (; *text; ++text)
		if (_putwch(*text) == 0xffff)
			return -1;
	return 0;
}

/* Formats for the console, whatever the standard output is. */
OWN(int, __conio_common_vcwprintf)(unsigned long long options, const wchar_t *format, void *locale, va_list arguments)
{
	va_list copy;
	va_copy(copy, arguments);
	const int length = format ? __stdio_common_vswprintf(options, NULL, 0, format, locale, copy) : -1;
	va_end(copy);
	wchar_t *text = length >= 0 ? malloc(((size_t)length + 1) * sizeof *text) : NULL;
	if (!text)
		return -1;
	__stdio_common_vswprintf(options, text, (size_t)length + 1, format, locale, arguments);
	const int failed = raven_crt__cputws(text);
	free(text);
	return failed ? -1 : length;
}

OWN(int, __conio_common_vcprintf)(unsigned long long options, const char *format, void *locale, va_list arguments)
{
	va_list copy;
	va_copy(copy, arguments);
	const int length = format ? __stdio_common_vsprintf(options, NULL, 0, format, locale, copy) : -1;
	va_end(copy);
	char *text = length >= 0 ? malloc((size_t)length + 1) : NULL;
	if (!text)
		return -1;
	__stdio_common_vsprintf(options, text, (size_t)length + 1, format, locale, arguments);
	const int failed = _cputs(text);
	free(text);
	return failed ? -1 : length;
}
