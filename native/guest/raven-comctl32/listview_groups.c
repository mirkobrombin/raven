/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "listview_groups.h"

/* The groups of a list view: what a program says of them and how their headers look. Which items a group has and where it lies is the
 * list's own business. */

enum {
	label_left = 10,
	label_top = 2,
	rule_gap = 5,
	fold_size = 9,
	/* The classic header's line fades out over this many pixels, at any scale. */
	fade_length = 300,
	fade_step = 4,
};

int group_index(const list_groups *groups, int id)
{
	for (int index = 0; index < groups->count; index++)
		if (groups->at[index].id == id)
			return index;
	return -1;
}

static WCHAR *copy_header(const WCHAR *text)
{
	int length = text ? lstrlenW(text) + 1 : 1;
	WCHAR *copy = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, length * sizeof(WCHAR));
	if (copy && text)
		CopyMemory(copy, text, length * sizeof(WCHAR));
	return copy;
}

static BOOL readable(const LVGROUP *source)
{
	return source && source->cbSize >= LVGROUP_V5_SIZE;
}

BOOL group_change(list_groups *groups, int index, const LVGROUP *source)
{
	list_group *group = &groups->at[index];
	if (!readable(source))
		return FALSE;
	if (source->mask & LVGF_HEADER) {
		WCHAR *header = copy_header(source->pszHeader);
		if (!header)
			return FALSE;
		HeapFree(GetProcessHeap(), 0, group->header);
		group->header = header;
	}
	if (source->mask & LVGF_STATE)
		group->state = (group->state & ~source->stateMask) | (source->state & source->stateMask);
	if (source->mask & LVGF_ALIGN)
		group->align = source->uAlign;
	if (source->mask & LVGF_GROUPID)
		group->id = source->iGroupId;
	return TRUE;
}
