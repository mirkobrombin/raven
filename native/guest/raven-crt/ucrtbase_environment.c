/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The program's variables: the runtime's own lists of them, in bytes and in wide characters, which it takes from the process once and whose
 * texts getenv answers, and the functions that read and change them. A change goes to the lists and to the process. Included by ucrtbase.c. */

wchar_t **wide_environment;
static SRWLOCK variables_lock = SRWLOCK_INIT;

/* A narrow list or a wide one, told by a size of its characters. */
static size_t variable_length(const void *text, size_t unit) { return unit == 1 ? strlen(text) : wcslen(text); }
static wchar_t variable_letter(const void *text, size_t at, size_t unit) { return unit == 1 ? ((const unsigned char *)text)[at] : ((const wchar_t *)text)[at]; }

/* Where a name stands in a list, or the list's length. */
static size_t variable_place(void *const *list, const void *name, size_t length, size_t unit)
{
	size_t at = 0;
	for (; list[at]; ++at)
		if (!(unit == 1 ? _strnicmp(list[at], name, length) : _wcsnicmp(list[at], name, length)) && variable_letter(list[at], length, unit) == '=')
			break;
	return at;
}

/* Puts NAME=value, which the list keeps, in the place of the one before it or at the end; without one the name leaves the list. */
static int change_variables(void ***list, const void *name, size_t length, void *entry, size_t unit)
{
	void **const variables = *list;
	const size_t at = variable_place(variables, name, length, unit);
	if (!variables[at]) {
		void **const grown = entry ? realloc(variables, (at + 2) * sizeof *grown) : NULL;
		if (!grown)
			return !entry;
		grown[at] = entry;
		grown[at + 1] = NULL;
		*list = grown;
		return 1;
	}
	free(variables[at]);
	if (entry)
		variables[at] = entry;
	else
		for (size_t next = at; variables[next]; ++next)
			variables[next] = variables[next + 1];
	return 1;
}

static void *variables_text(const wchar_t *text, size_t unit)
{
	if (unit == sizeof(wchar_t))
		return _wcsdup(text);
	const int size = WideCharToMultiByte(CP_ACP, 0, text, -1, NULL, 0, NULL, NULL);
	char *const narrow = malloc((size_t)size);
	if (narrow)
		WideCharToMultiByte(CP_ACP, 0, text, -1, narrow, size, NULL, NULL);
	return narrow;
}

/* The process's variables, without the current folders of the drives, whose names begin with an equals sign. */
static void **taken_variables(size_t unit)
{
	wchar_t *const block = GetEnvironmentStringsW();
	size_t count = 0, index = 0;
	for (const wchar_t *at = block; at && *at; at += wcslen(at) + 1)
		count += *at != '=';
	void **const list = malloc((count + 1) * sizeof *list);
	for (const wchar_t *at = block; list && at && *at; at += wcslen(at) + 1)
		if (*at != '=' && !(list[index++] = variables_text(at, unit)))
			break;
	if (list)
		list[index] = NULL;
	if (block)
		FreeEnvironmentStringsW(block);
	return list;
}

static void ***variables_of(size_t unit)
{
	void ***const list = unit == 1 ? (void ***)&environment : (void ***)&wide_environment;
	if (!*list)
		*list = taken_variables(unit);
	return list;
}

CRT int _initialize_narrow_environment(void)
{
	AcquireSRWLockExclusive(&variables_lock);
	void *const list = *variables_of(1);
	ReleaseSRWLockExclusive(&variables_lock);
	return list ? 0 : -1;
}

CRT int _initialize_wide_environment(void)
{
	AcquireSRWLockExclusive(&variables_lock);
	void *const list = *variables_of(sizeof(wchar_t));
	ReleaseSRWLockExclusive(&variables_lock);
	return list ? 0 : -1;
}

CRT char **_get_initial_narrow_environment(void) { return environment; }
CRT wchar_t ***__p__wenviron(void) { return &wide_environment; }
CRT wchar_t **_get_initial_wide_environment(void) { return wide_environment; }

/* The text of a variable inside its entry. One that the program gave the process itself joins the list when it is asked for: the libraries of
 * a program that each have a runtime of their own on Windows share this one, and theirs would have found it when they were loaded. */
static void *variable_value(const void *name, size_t unit)
{
	const size_t length = variable_length(name, unit);
	void *value = NULL;
	AcquireSRWLockExclusive(&variables_lock);
	/* The first question makes the list, also one without a name: OpenColorIO asks that to have _wenviron, and then reads it. */
	void ***const list = variables_of(unit);
	if (!length) {
		ReleaseSRWLockExclusive(&variables_lock);
		return NULL;
	}
	size_t at = *list ? variable_place(*list, name, length, unit) : 0;
	if (*list && !(*list)[at]) {
		const DWORD room = unit == 1 ? GetEnvironmentVariableA(name, NULL, 0) : GetEnvironmentVariableW(name, NULL, 0);
		char *const entry = room ? malloc((length + 1 + room) * unit) : NULL;
		if (entry) {
			memcpy(entry, name, length * unit);
			if (unit == 1) {
				entry[length] = '=';
				GetEnvironmentVariableA(name, entry + length + 1, room);
			} else {
				((wchar_t *)entry)[length] = '=';
				GetEnvironmentVariableW(name, (wchar_t *)entry + length + 1, room);
			}
			if (!change_variables(list, name, length, entry, unit))
				free(entry);
			at = variable_place(*list, name, length, unit);
		}
	}
	if (*list && (*list)[at])
		value = (char *)(*list)[at] + (length + 1) * unit;
	ReleaseSRWLockExclusive(&variables_lock);
	return value;
}

CRT char *getenv(const char *name)
{
	EXPECT(name, NULL);
	return variable_value(name, 1);
}

CRT wchar_t *_wgetenv(const wchar_t *name)
{
	EXPECT(name, NULL);
	return variable_value(name, sizeof(wchar_t));
}

/* Copies a variable with its end into a buffer; without one only the length is told. */
static int copy_variable(size_t *length, void *buffer, size_t size, const void *name, size_t unit)
{
	if (!length || !buffer != !size)
		return refuse(22);
	const void *const value = name ? variable_value(name, unit) : NULL;
	*length = value ? variable_length(value, unit) + 1 : 0;
	if (buffer)
		memset(buffer, 0, unit);
	if (!value || !buffer)
		return 0;
	if (*length > size)
		return 34;
	memcpy(buffer, value, *length * unit);
	return 0;
}

CRT int getenv_s(size_t *length, char *buffer, size_t size, const char *name) { return copy_variable(length, buffer, size, name, 1); }
CRT int _wgetenv_s(size_t *length, wchar_t *buffer, size_t size, const wchar_t *name) { return copy_variable(length, buffer, size, name, sizeof(wchar_t)); }

static int doubled_variable(void **value, size_t *length, const void *name, size_t unit)
{
	if (!value || !name)
		return refuse(22);
	const void *const found = variable_value(name, unit);
	const size_t size = found ? variable_length(found, unit) + 1 : 0;
	*value = found ? malloc(size * unit) : NULL;
	if (*value)
		memcpy(*value, found, size * unit);
	if (length)
		*length = *value ? size : 0;
	return found && !*value ? 12 : 0;
}

CRT int _dupenv_s(char **value, size_t *length, const char *name) { return doubled_variable((void **)value, length, name, 1); }
CRT int _wdupenv_s(wchar_t **value, size_t *length, const wchar_t *name) { return doubled_variable((void **)value, length, name, sizeof(wchar_t)); }

/* Sets a variable from NAME=value; an empty value removes it. */
static int set_variable(const wchar_t *assignment)
{
	const wchar_t *const equals = wcschr(assignment, '=');
	if (!equals || equals == assignment) {
		*_errno() = 22;
		return -1;
	}
	const size_t length = (size_t)(equals - assignment);
	const wchar_t *const value = equals[1] ? equals + 1 : NULL;
	wchar_t *const name = _wcsdup(assignment);
	int done = 0;
	if (!name)
		return -1;
	name[length] = 0;
	AcquireSRWLockExclusive(&variables_lock);
	/* The list of the other width is made only by a program that asks for it. */
	void ***const narrow = variables_of(1);
	for (size_t unit = 1; unit <= sizeof(wchar_t); unit += sizeof(wchar_t) - 1) {
		void ***const list = unit == 1 ? narrow : (void ***)&wide_environment;
		if (!*list)
			continue;
		void *const names = variables_text(name, unit), *const entry = value ? variables_text(assignment, unit) : NULL;
		done = names && (entry || !value) && change_variables(list, names, variable_length(names, unit), entry, unit);
		free(names);
	}
	if (done && !SetEnvironmentVariableW(name, value) && value)
		done = 0;
	ReleaseSRWLockExclusive(&variables_lock);
	free(name);
	return done ? 0 : -1;
}

CRT int _wputenv(const wchar_t *assignment)
{
	EXPECT(assignment, -1);
	return set_variable(assignment);
}

CRT int _putenv(const char *assignment)
{
	EXPECT(assignment, -1);
	wchar_t *const wide = widen_path(assignment);
	const int result = wide ? set_variable(wide) : -1;
	if (wide)
		HeapFree(GetProcessHeap(), 0, wide);
	return result;
}

CRT int _wputenv_s(const wchar_t *name, const wchar_t *value)
{
	if (!name || !value)
		return refuse(22);
	const size_t length = wcslen(name), size = wcslen(value) + 1;
	wchar_t *const assignment = malloc((length + 1 + size) * sizeof *assignment);
	if (!assignment)
		return 12;
	memcpy(assignment, name, length * sizeof *assignment);
	assignment[length] = '=';
	memcpy(assignment + length + 1, value, size * sizeof *assignment);
	const int result = set_variable(assignment);
	free(assignment);
	return result ? *_errno() : 0;
}

CRT int _putenv_s(const char *name, const char *value)
{
	if (!name || !value)
		return refuse(22);
	wchar_t *const wide_name = widen_path(name), *const wide_value = widen_path(value);
	const int result = wide_name && wide_value ? _wputenv_s(wide_name, wide_value) : 12;
	if (wide_name)
		HeapFree(GetProcessHeap(), 0, wide_name);
	if (wide_value)
		HeapFree(GetProcessHeap(), 0, wide_value);
	return result;
}
