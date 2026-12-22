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
