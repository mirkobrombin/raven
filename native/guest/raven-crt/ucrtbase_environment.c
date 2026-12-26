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
