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

int group_header_height(int font_height, BOOL themed)
{
	return label_top + font_height + (themed ? 4 : 12);
}

RECT group_label(const RECT *area, int width, int font_height)
{
	RECT label = {area->left + label_left, area->top + label_top, area->left + label_left + width, area->top + label_top + font_height};
	return label;
}

RECT group_fold_box(const RECT *area)
{
	int middle = (area->top + area->bottom) / 2;
	RECT box = {area->right - label_left - fold_size, middle - fold_size / 2, area->right - label_left, middle + fold_size / 2 + 1};
	return box;
}

static void fill(HDC dc, int left, int top, int right, int bottom, COLORREF color)
{
	RECT area = {left, top, right, bottom};
	HBRUSH brush = CreateSolidBrush(color);
	FillRect(dc, &area, brush);
	DeleteObject(brush);
}

static COLORREF between(COLORREF from, COLORREF to, int part, int whole)
{
	return RGB(GetRValue(from) + (GetRValue(to) - GetRValue(from)) * part / whole, GetGValue(from) + (GetGValue(to) - GetGValue(from)) * part / whole,
		GetBValue(from) + (GetBValue(to) - GetBValue(from)) * part / whole);
}

/* An arrow head that points down over an open group and right at a folded one. */
static void draw_fold(HDC dc, const RECT *box, BOOL folded, COLORREF color)
{
	for (int step = 0; step < fold_size / 2 + 1; step++) {
		if (folded)
			fill(dc, box->left + 2 + step, box->top + step, box->left + 3 + step, box->bottom - step, color);
		else
			fill(dc, box->left + step, box->top + 2 + step, box->right - step, box->top + 3 + step, color);
	}
}

void group_draw(const list_group *group, HDC dc, const RECT *area, HFONT font, int font_height, BOOL themed, COLORREF back)
{
	const COLORREF ink = themed ? RGB(0, 51, 153) : GetSysColor(COLOR_WINDOWTEXT);
	const WCHAR *text = group->header ? group->header : L"";
	RECT label = {area->left + label_left, area->top + label_top, area->right - label_left, area->top + label_top + font_height};
	HFONT bold = NULL;
	LOGFONTW look;
	SIZE size;

	/* The classic header is bold; the themed one has the list's own weight. */
	if (!themed && GetObjectW(font, sizeof(look), &look)) {
		look.lfWeight = FW_BOLD;
		bold = CreateFontIndirectW(&look);
	}
	HGDIOBJ old = SelectObject(dc, bold ? bold : font);
	if (group->state & LVGS_COLLAPSIBLE) {
		const RECT box = group_fold_box(area);
		draw_fold(dc, &box, (group->state & LVGS_COLLAPSED) != 0, ink);
		label.right = box.left - rule_gap;
	}
	GetTextExtentPoint32W(dc, text, lstrlenW(text), &size);
	SetTextColor(dc, ink);
	DrawTextW(dc, text, -1, &label, DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS |
		(group->align & LVGA_HEADER_CENTER ? DT_CENTER : group->align & LVGA_HEADER_RIGHT ? DT_RIGHT : DT_LEFT));
	SelectObject(dc, old);
	if (bold)
		DeleteObject(bold);

	if (themed) {
		int middle = (label.top + label.bottom) / 2, start = label.left + size.cx + rule_gap;
		if (!(group->align & (LVGA_HEADER_CENTER | LVGA_HEADER_RIGHT)) && start < label.right)
			fill(dc, start, middle, label.right, middle + 1, RGB(178, 193, 224));
		return;
	}
	for (int at = 0; at < fade_length; at += fade_step)
		fill(dc, area->left + at, label.bottom + rule_gap, area->left + at + fade_step, label.bottom + rule_gap + 1,
			between(GetSysColor(COLOR_GRADIENTACTIVECAPTION), back, at, fade_length));
}
