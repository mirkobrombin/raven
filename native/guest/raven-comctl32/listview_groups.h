/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#ifndef RAVEN_LISTVIEW_GROUPS_H
#define RAVEN_LISTVIEW_GROUPS_H

#include <windows.h>
#include <commctrl.h>
#include <uxtheme.h>

typedef struct {
	int id;
	UINT state, align;
	WCHAR *header;
	/* How many items show under it, and its place below the column headers before scrolling, header included. */
	int shown, top, bottom;
} list_group;

typedef struct {
	list_group *at;
	int count, capacity;
} list_groups;

/* The index of the group with an id, or -1. */
int group_index(const list_groups *groups, int id);
/* Adds a group before index, or last for -1; answers its index, or -1 when it cannot be or its id is taken. */
int group_insert(list_groups *groups, int index, const LVGROUP *source);
BOOL group_change(list_groups *groups, int index, const LVGROUP *source);
BOOL group_tell(const list_group *group, LVGROUP *target);
void group_remove(list_groups *groups, int index);
void group_move(list_groups *groups, int from, int to);
void group_sort(list_groups *groups, PFNLVGROUPCOMPARE compare, void *data);
void groups_release(list_groups *groups);

/* The height of a header over a list with letters of the given height, themed or classic. */
int group_header_height(int font_height, BOOL themed);
/* Where the name goes in a header, for a name that wide in the list's own font. */
RECT group_label(const RECT *area, int width, int font_height);
/* The square at the right end of a header that folds and unfolds a collapsible group. */
RECT group_fold_box(const RECT *area);
void group_draw(const list_group *group, HDC dc, const RECT *area, HFONT font, int font_height, BOOL themed, COLORREF back);

#endif
