/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The class every error comes from. Windows keeps it in the C library, and compilers put its code inside programs too. */
#include "base.h"

exception::exception(const char *text) : name(nullptr), owned(0)
{
	if (!text)
		return;
	const size_t size = strlen(text) + 1;
	char *const copy = static_cast<char *>(malloc(size));
	if (!copy)
		return;
	memcpy(copy, text, size);
	name = copy;
	owned = 1;
}

exception &exception::operator=(const exception &other)
{
	if (this == &other)
		return *this;
	if (owned)
		free(const_cast<char *>(name));
	name = other.name;
	owned = 0;
	if (other.owned) {
		const exception copy(other.name);
		name = copy.name;
		owned = copy.owned;
		const_cast<exception &>(copy).owned = 0;
	}
	return *this;
}

exception::~exception()
{
	if (owned)
		free(const_cast<char *>(name));
}

const char *exception::what() const { return name ? name : "Unknown exception"; }
