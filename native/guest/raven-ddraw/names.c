/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The numbers by which the old versions of Direct3D name textures, materials and matrices. */
#include "direct3d.h"

typedef struct {
	named_kind kind;
	void *what;
} named;

static named *all;
static DWORD count;

DWORD name_object(named_kind kind, void *what)
{
	DWORD at = 0;
	while (at < count && all[at].kind != NAMED_NOTHING && !(all[at].kind == kind && all[at].what == what))
		++at;
	for (DWORD later = at; later < count; ++later)
		if (all[later].kind == kind && all[later].what == what)
			return later + 1;
	if (at == count) {
		const DWORD room = count ? count * 2 : 64;
		named *const more = grab(room * sizeof *more);
		if (!more)
			return 0;
		if (count)
			memcpy(more, all, count * sizeof *more);
		release(all);
		all = more;
		count = room;
	}
	all[at] = (named){kind, what};
	return at + 1;
}

void *named_object(DWORD name, named_kind kind) { return name && name <= count && all[name - 1].kind == kind ? all[name - 1].what : NULL; }
void forget_name(DWORD name)
{
	if (name && name <= count)
		all[name - 1] = (named){NAMED_NOTHING, NULL};
}
void forget_object(const void *what)
{
	for (DWORD at = 0; at < count; ++at)
		if (all[at].what == what)
			all[at] = (named){NAMED_NOTHING, NULL};
}
void swap_textures(const void *a, const void *b)
{
	for (DWORD at = 0; at < count; ++at)
		if (all[at].kind == NAMED_TEXTURE && (all[at].what == a || all[at].what == b))
			all[at].what = (void *)(all[at].what == a ? b : a);
}
