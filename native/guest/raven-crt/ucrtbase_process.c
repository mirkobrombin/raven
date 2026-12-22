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
		set_errno(22);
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
