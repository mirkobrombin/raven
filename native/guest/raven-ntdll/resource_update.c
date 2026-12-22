/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: kernel32's calls that write resources into an executable file.
 *
 * The file's resources are read into a list, sorted as the resource directory has to be, which UpdateResource changes; the end of the
 * update lays the list out again. The section with the resources grows where it is when only the relocations come after it, as linkers
 * place it, since nothing in the program's code points there; otherwise a section is added after the last one. */
#include "resource_update.h"

int compare_keys(const resource_key *left, const resource_key *right)
{
	/* Names come before numbers. */
	if (!left->text != !right->text)
		return left->text ? -1 : 1;
	return left->text ? CompareStringOrdinal(left->text, -1, right->text, -1, FALSE) - CSTR_EQUAL : (int)left->number - right->number;
}

static int compare_resources(const resource *left, const resource *right)
{
	int order = 0;
	for (int level = 0; level < 3 && !order; ++level)
		order = compare_keys(&left->keys[level], &right->keys[level]);
	return order;
}

static BOOL make_key(resource_key *key, const WCHAR *name, SIZE_T length)
{
	if (!(key->text = allocate((length + 1) * sizeof(WCHAR))))
		return FALSE;
	for (SIZE_T index = 0; index < length; ++index)
		key->text[index] = upper_character(name[index]);
	return TRUE;
}

/* A name as the resource calls take them: a number as it is, as text after #, or a string. */
static BOOL key_of(resource_key *key, const WCHAR *name)
{
	ULONG value = 0;
	*key = (resource_key){NULL, LOWORD(name)};
	if (IS_INTRESOURCE(name))
		return TRUE;
	if (*name == '#') {
		const WCHAR *at = name + 1;
		while (*at >= '0' && *at <= '9' && value <= 0xffff)
			value = value * 10 + *at++ - '0';
		if (!*at && at > name + 1 && value <= 0xffff) {
			key->number = (WORD)value;
			return TRUE;
		}
	}
	return make_key(key, name, lstrlenW(name));
}

static void free_resource(resource *item)
{
	release(item->keys[0].text);
	release(item->keys[1].text);
	release(item->data);
}
