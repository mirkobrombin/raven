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

int group_insert(list_groups *groups, int index, const LVGROUP *source)
{
	if (!readable(source) || !(source->mask & LVGF_GROUPID) || group_index(groups, source->iGroupId) >= 0)
		return -1;
	if (groups->count == groups->capacity) {
		int capacity = groups->capacity ? 2 * groups->capacity : 8;
		list_group *grown = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, capacity * sizeof(*grown));
		if (!grown)
			return -1;
		CopyMemory(grown, groups->at, groups->count * sizeof(*grown));
		HeapFree(GetProcessHeap(), 0, groups->at);
		groups->at = grown;
		groups->capacity = capacity;
	}
	if (index < 0 || index > groups->count)
		index = groups->count;
	MoveMemory(groups->at + index + 1, groups->at + index, (groups->count - index) * sizeof(*groups->at));
	ZeroMemory(groups->at + index, sizeof(*groups->at));
	groups->count++;
	if (group_change(groups, index, source))
		return index;
	group_remove(groups, index);
	return -1;
}

BOOL group_tell(const list_group *group, LVGROUP *target)
{
	if (!readable(target))
		return FALSE;
	if ((target->mask & LVGF_HEADER) && target->pszHeader && target->cchHeader > 0)
		lstrcpynW(target->pszHeader, group->header ? group->header : L"", target->cchHeader);
	if (target->mask & LVGF_STATE)
		target->state = group->state & target->stateMask;
	if (target->mask & LVGF_ALIGN)
		target->uAlign = group->align;
	if (target->mask & LVGF_GROUPID)
		target->iGroupId = group->id;
	if ((target->mask & LVGF_ITEMS) && target->cbSize >= sizeof(*target))
		target->cItems = group->shown;
	return TRUE;
}

void group_remove(list_groups *groups, int index)
{
	HeapFree(GetProcessHeap(), 0, groups->at[index].header);
	groups->count--;
	MoveMemory(groups->at + index, groups->at + index + 1, (groups->count - index) * sizeof(*groups->at));
}

void group_move(list_groups *groups, int from, int to)
{
	list_group moved = groups->at[from];
	to = to < 0 || to >= groups->count ? groups->count - 1 : to;
	if (to > from)
		MoveMemory(groups->at + from, groups->at + from + 1, (to - from) * sizeof(moved));
	else
		MoveMemory(groups->at + to + 1, groups->at + to, (from - to) * sizeof(moved));
	groups->at[to] = moved;
}

void group_sort(list_groups *groups, PFNLVGROUPCOMPARE compare, void *data)
{
	for (int index = 1; index < groups->count; index++) {
		int to = index;
		while (to > 0 && compare(groups->at[to - 1].id, groups->at[index].id, data) > 0)
			to--;
		if (to != index)
			group_move(groups, index, to);
	}
}

void groups_release(list_groups *groups)
{
	while (groups->count)
		group_remove(groups, groups->count - 1);
	HeapFree(GetProcessHeap(), 0, groups->at);
	ZeroMemory(groups, sizeof(*groups));
}
