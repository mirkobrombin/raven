/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: the window of a page. It has the page laid out and painted, scrolls it, and turns what the pointer and the keys do into
 * events and, where their handlers let it, into what links and fields do. */
#include "page.h"

#define VIEW_CLASS L"Internet Explorer_Server"
#define MESSAGES_CLASS L"Raven mshtml messages"

enum { DO_LATER = WM_APP + 1, LINE = 40 };

/* ---- work for later ---- */

static LRESULT CALLBACK messages_proc(HWND handle, UINT message, WPARAM word, LPARAM value)
{
	document *const page = (document *)GetWindowLongPtrW(handle, GWLP_USERDATA);
	if (page && message == DO_LATER) {
		((later)word)(page, (WCHAR *)value);
		release_memory((void *)value);
		object_drop(&page->base.base);
		return 0;
	}
	if (page && message == WM_TIMER) {
		run_timer(page->view, word);
		return 0;
	}
	return DefWindowProcW(handle, message, word, value);
}

HWND messages_of(document *page)
{
	if (!page->messages && (page->messages = CreateWindowExW(0, MESSAGES_CLASS, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, module, NULL)))
		SetWindowLongPtrW(page->messages, GWLP_USERDATA, (LONG_PTR)page);
	return page->messages;
}

void do_later(document *page, later work, WCHAR *text)
{
	const HWND handle = messages_of(page);
	object_add(&page->base.base);
	if (!handle || !PostMessageW(handle, DO_LATER, (WPARAM)work, (LPARAM)text)) {
		release_memory(text);
		object_drop(&page->base.base);
	}
}

/* ---- what the layout asks ---- */

static WCHAR *whole_address(document *page, const char *address, const char *base)
{
	WCHAR *const own = widen(address, -1, CP_UTF8);
	WCHAR *from, *made = NULL;
	DWORD length = 0;
	if (!own)
		return NULL;
	if (!base || !*base) {
		made = join_address(page, own);
	} else if ((from = widen(base, -1, CP_UTF8))) {
		if ((made = allocate(4096 * sizeof *made)) && FAILED(CoInternetCombineUrl(from, own, URL_ESCAPE_SPACES_ONLY, made, 4096, &length, 0)))
			lstrcpynW(made, own, 4096);
		release_memory(from);
	}
	release_memory(own);
	return made;
}

static const picture *asked_picture(void *context, const char *address, const char *base)
{
	WCHAR *const whole = whole_address(context, address, base);
	const picture *const found = whole ? find_picture(context, whole) : NULL;
	release_memory(whole);
	return found && !found->failed ? found : NULL;
}

static BOOL host_picture_size(void *context, const char *address, const char *base, SIZE *size)
{
	const picture *const found = asked_picture(context, address, base);
	if (found)
		*size = found->size;
	return found != NULL;
}

static void host_picture_draw(void *context, const char *address, const char *base, HDC dc, const RECT *box)
{
	const picture *const found = asked_picture(context, address, base);
	if (found)
		draw_picture(found, dc, box);
}

static char *host_style_sheet(void *context, const char *address, const char *base, char **found)
{
	WCHAR *const whole = whole_address(context, address, base), *kind = NULL, *text = NULL;
	DWORD size = 0;
	BYTE *const bytes = whole ? fetch(whole, &size, &kind) : NULL;
	char *made = NULL;
	if (bytes && (text = decode_text(bytes, size, kind, NULL)) && (made = narrow(text, -1)))
		*found = narrow(whole, -1);
	release_memory(text);
	release_memory(bytes);
	release_memory(kind);
	release_memory(whole);
	return made;
}

static node *numbered(document *page, int number) { return number >= 0 && number < page->number_count ? page->numbered[number] : NULL; }

static void host_part_size(void *context, int number, SIZE *size)
{
	node *const field = numbered(context, number);
	size->cx = size->cy = 0;
	if (field)
		field_size(field, size);
}

static void host_part_draw(void *context, int number, HDC dc, const RECT *box)
{
	node *const field = numbered(context, number);
	if (field)
		draw_field(field, dc, box);
}

/* ---- layout ---- */

static BOOL may_scroll(document *page)
{
	const WCHAR *const scrolling = page->frame ? attribute_of(page->frame, L"scrolling") : NULL;
	const node *body = page->base.first;
	DOCHOSTUIINFO info = {sizeof info};
	if (scrolling && !lstrcmpiW(scrolling, L"no"))
		return FALSE;
	if (page->host_ui && SUCCEEDED(IDocHostUIHandler_GetHostInfo(page->host_ui, &info)) && info.dwFlags & DOCHOSTUIFLAG_SCROLL_NO)
		return FALSE;
	while (body && !is_tag(body, L"body"))
		body = node_after((node *)body, &page->base);
	return !body || !attribute_of(body, L"scroll") || lstrcmpiW(attribute_of(body, L"scroll"), L"no");
}

void view_size(document *page, SIZE *size)
{
	RECT box = page->box;
	if (page->window)
		GetWindowRect(page->window, &box);
	size->cx = box.right - box.left;
	size->cy = box.bottom - box.top;
	/* A page nobody shows yet is laid out for a usual window. */
	if (size->cx <= 0 || size->cy <= 0) {
		size->cx = 800;
		size->cy = 600;
	}
}

static void set_bar(document *page, int bar, int whole, int shown, int at)
{
	SCROLLINFO info = {sizeof info, SIF_RANGE | SIF_PAGE | SIF_POS, 0, whole > 0 ? whole - 1 : 0, shown, at};
	SetScrollInfo(page->window, bar, &info, TRUE);
}

static void clamp_scroll(document *page)
{
	const int most_x = page->extent.cx - page->laid_width, most_y = page->extent.cy - page->laid_height;
	page->scroll_x = max(0, min(page->scroll_x, most_x));
	page->scroll_y = max(0, min(page->scroll_y, most_y));
}

BOOL update_layout(document *page)
{
	const html_host host = {page, host_picture_size, host_picture_draw, host_style_sheet, host_part_size, host_part_draw};
	SIZE size;
	BOOL scrolls, tall, wide;
	int width, height;
	if (page->laying)
		return page->layout != NULL;
	settle(page);
	view_size(page, &size);
	if (page->layout && !page->stale && page->box.right - page->box.left == size.cx && page->box.bottom - page->box.top == size.cy)
		return TRUE;
	page->laying = TRUE;
	if (page->stale || !page->layout) {
		builder text = {0};
		char *markup;
		html_free(page->layout);
		page->layout = NULL;
		page->stale = FALSE;
		write_layout(page, &text);
		if ((markup = narrow(text.text ? text.text : L"", -1)))
			page->layout = html_make(markup, NULL, &host, size.cx, size.cy);
		release_memory(markup);
		release_memory(text.text);
	}
	if (!page->layout) {
		page->laying = FALSE;
		return FALSE;
	}
	SetRect(&page->box, page->box.left, page->box.top, page->box.left + size.cx, page->box.top + size.cy);
	scrolls = may_scroll(page);
	html_layout(page->layout, width = size.cx, height = size.cy, &page->extent);
	/* A bar takes its room from the page, which may then need the other one. */
	if ((tall = scrolls && page->extent.cy > height))
		html_layout(page->layout, width -= GetSystemMetrics(SM_CXVSCROLL), height, &page->extent);
	if ((wide = scrolls && page->extent.cx > width)) {
		height -= GetSystemMetrics(SM_CYHSCROLL);
		if (!tall && page->extent.cy > height) {
			tall = TRUE;
			width -= GetSystemMetrics(SM_CXVSCROLL);
		}
		html_layout(page->layout, width, height, &page->extent);
	}
	page->laid_width = width;
	page->laid_height = height;
	clamp_scroll(page);
	if (page->window) {
		set_bar(page, SB_VERT, tall ? page->extent.cy : 0, tall ? height : 0, page->scroll_y);
		set_bar(page, SB_HORZ, wide ? page->extent.cx : 0, wide ? width : 0, page->scroll_x);
	}
	page->laying = FALSE;
	place_fields(page);
	return TRUE;
}

BOOL element_box(node *element, BOOL inner, RECT *box)
{
	SetRectEmpty(box);
	return update_layout(element->page) && element->number >= 0 && html_box(element->page->layout, element->number, inner, box);
}

BOOL is_shown(node *one)
{
	RECT box;
	return element_box(one, FALSE, &box) && !IsRectEmpty(&box);
}

node *element_at(document *page, int x, int y)
{
	return update_layout(page) ? numbered(page, html_at(page->layout, x + page->scroll_x, y + page->scroll_y)) : NULL;
}

void refresh_view(document *page)
{
	if (page->window)
		InvalidateRect(page->window, NULL, FALSE);
	else if (page->view_sink)
		IAdviseSink_OnViewChange(page->view_sink, DVASPECT_CONTENT, -1);
}

void page_changed(document *page)
{
	if (!page)
		return;
	page->stale = TRUE;
	refresh_view(page);
}

/* ---- scrolling ---- */

void scroll_view_to(document *page, int x, int y)
{
	const int old_x = page->scroll_x, old_y = page->scroll_y;
	if (!update_layout(page))
		return;
	page->scroll_x = x;
	page->scroll_y = y;
	clamp_scroll(page);
	if (page->scroll_x == old_x && page->scroll_y == old_y)
		return;
	if (page->window) {
		SetScrollPos(page->window, SB_VERT, page->scroll_y, TRUE);
		SetScrollPos(page->window, SB_HORZ, page->scroll_x, TRUE);
		place_fields(page);
	}
	refresh_view(page);
	fire_simple(&page->view->base, L"scroll");
}

void scroll_into_view(node *element, BOOL top)
{
	document *const page = element->page;
	RECT box;
	int x = page->scroll_x;
	if (!element_box(element, FALSE, &box))
		return;
	if (box.left < x || box.right > x + page->laid_width)
		x = box.left;
	scroll_view_to(page, x, top ? box.top : box.bottom - page->laid_height);
}

/* Brings an element in without moving the page more than that takes. */
static void reveal(node *element)
{
	document *const page = element->page;
	RECT box;
	if (!element_box(element, FALSE, &box))
		return;
	if (box.top < page->scroll_y)
		scroll_into_view(element, TRUE);
	else if (box.bottom > page->scroll_y + page->laid_height)
		scroll_into_view(element, FALSE);
}

static void scroll_by_bar(document *page, int bar, int code)
{
	const BOOL tall = bar == SB_VERT;
	const int shown = tall ? page->laid_height : page->laid_width;
	int at = tall ? page->scroll_y : page->scroll_x;
	SCROLLINFO info = {sizeof info, SIF_TRACKPOS};
	switch (code) {
	case SB_LINEUP: at -= LINE; break;
	case SB_LINEDOWN: at += LINE; break;
	case SB_PAGEUP: at -= shown - LINE; break;
	case SB_PAGEDOWN: at += shown - LINE; break;
	case SB_TOP: at = 0; break;
	case SB_BOTTOM: at = tall ? page->extent.cy : page->extent.cx; break;
	case SB_THUMBTRACK:
	case SB_THUMBPOSITION:
		GetScrollInfo(page->window, bar, &info);
		at = info.nTrackPos;
		break;
	default: return;
	}
	scroll_view_to(page, tall ? page->scroll_x : at, tall ? at : page->scroll_y);
}

/* ---- focus ---- */

static BOOL is_frame(const node *one) { return is_tag(one, L"iframe") || is_tag(one, L"frame"); }

BOOL takes_focus(const node *one)
{
	if (!one || one->type != NODE_ELEMENT || is_disabled(one))
		return FALSE;
	if (one->tag->flags & TAG_FIELD)
		return !is_tag(one, L"input") || lstrcmpW(input_type(one), L"hidden");
	return ((is_tag(one, L"a") || is_tag(one, L"area")) && attribute_of(one, L"href")) || attribute_of(one, L"tabindex") || is_frame(one);
}

void set_focus(document *page, node *element)
{
	node *const old = page->active;
	if (element && !takes_focus(element))
		element = NULL;
	if (old == element) {
		if (element && page->window) {
			open_field(element);
			if (element->control)
				SetFocus(element->control);
		}
		return;
	}
	if (element)
		object_add(&element->base);
	page->active = element;
	if (old) {
		WCHAR *const now = field_value(old), *const before = page->before;
		const BOOL typed = old->control && old->changed && !is_tag(old, L"select") && lstrcmpW(now ? now : L"", before ? before : L"");
		page->before = NULL;
		object_add(&old->base);
		if (old->control && GetFocus() == old->control && page->window)
			SetFocus(page->window);
		close_field(old);
		if (typed)
			fire_simple(&old->base, L"change");
		fire_simple(&old->base, L"blur");
		release_memory(before);
		release_memory(now);
		object_drop(&old->base);
	}
	/* A handler may have moved the focus already. */
	if (element && page->active == element) {
		if (element->tag->flags & TAG_FIELD)
			page->before = field_value(element);
		if (page->window) {
			reveal(element);
			SetFocus(page->window);
			open_field(element);
		}
		fire_simple(&element->base, L"focus");
	}
	if (element)
		object_drop(&element->base);
	refresh_view(page);
}

static int tab_place(const node *one)
{
	const WCHAR *const index = attribute_of(one, L"tabindex");
	return index ? StrToIntW(index) : 0;
}

/* The next element in the order of the Tab key: those with a number first, in its order, and then the rest as they come. */
static node *next_focus(document *page, BOOL back)
{
	node *list[2] = {NULL, NULL}, *one;
	node *first = NULL, *last = NULL;
	const node *const now = page->active;
	const int place = now ? tab_place(now) : 0, mine = place ? place : 0x7fffffff;
	BOOL passed = FALSE;
	int first_place = 0, last_place = 0, places[2] = {0};
	for (one = &page->base; one; one = node_after(one, &page->base)) {
		int own;
		if (one == now) {
			passed = TRUE;
			continue;
		}
		if (!takes_focus(one) || (own = tab_place(one)) < 0 || !is_shown(one))
			continue;
		if (!own)
			own = 0x7fffffff;
		if (!first || own < first_place)
			first = one, first_place = own;
		if (!last || own >= last_place)
			last = one, last_place = own;
		if (!now)
			continue;
		if ((own > mine || (own == mine && passed)) && (!list[0] || own < places[0]))
			list[0] = one, places[0] = own;
		if ((own < mine || (own == mine && !passed)) && (!list[1] || own >= places[1]))
			list[1] = one, places[1] = own;
	}
	return back ? (list[1] ? list[1] : last) : list[0] ? list[0] : first;
}

/* ---- what clicks do ---- */

static node *around(node *one, const WCHAR *tag)
{
	while (one && !is_tag(one, tag))
		one = one->parent;
	return one;
}

/* The part of a picture's map under the pointer. */
static node *area_at(node *image, int x, int y)
{
	const WCHAR *name = attribute_of(image, L"usemap");
	node *map, *one;
	RECT box;
	if (!name || !element_box(image, TRUE, &box))
		return NULL;
	x -= box.left;
	y -= box.top;
	name += *name == '#';
	for (map = &image->page->base; map; map = node_after(map, &image->page->base))
		if (is_tag(map, L"map") && ((attribute_of(map, L"name") && !lstrcmpiW(attribute_of(map, L"name"), name)) ||
			(attribute_of(map, L"id") && !lstrcmpiW(attribute_of(map, L"id"), name))))
			break;
	for (one = map ? map->first : NULL; one; one = node_after(one, map)) {
		const WCHAR *const shape = attribute_of(one, L"shape"), *at = attribute_of(one, L"coords");
		int numbers[128], count = 0;
		BOOL within = FALSE;
		if (!is_tag(one, L"area"))
			continue;
		while (at && *at && count < ARRAYSIZE(numbers)) {
			at += StrCSpnW(at, L"-0123456789");
			if (!*at)
				break;
			numbers[count++] = StrToIntW(at);
			at += (*at == '-') + StrSpnW(at + (*at == '-'), L"0123456789.");
		}
		if (shape && !StrCmpNIW(shape, L"def", 3)) {
			within = TRUE;
		} else if (shape && !StrCmpNIW(shape, L"circ", 4)) {
			within = count >= 3 && (x - numbers[0]) * (x - numbers[0]) + (y - numbers[1]) * (y - numbers[1]) <= numbers[2] * numbers[2];
		} else if (shape && !StrCmpNIW(shape, L"poly", 4)) {
			int index, before = count / 2 - 1;
			for (index = 0; index < count / 2; before = index++) {
				const int ax = numbers[index * 2], ay = numbers[index * 2 + 1], bx = numbers[before * 2], by = numbers[before * 2 + 1];
				if ((ay > y) != (by > y) && x < MulDiv(bx - ax, y - ay, by - ay) + ax)
					within = !within;
			}
		} else {
			within = count >= 4 && x >= numbers[0] && x < numbers[2] && y >= numbers[1] && y < numbers[3];
		}
		if (within)
			return one;
	}
	return NULL;
}

/* The link an element is in, or lies over. */
static node *link_of(node *element, int x, int y)
{
	node *one;
	if (is_tag(element, L"img") && (one = area_at(element, x, y)))
		return attribute_of(one, L"href") ? one : NULL;
	for (one = element; one; one = one->parent)
		if ((is_tag(one, L"a") || is_tag(one, L"area")) && attribute_of(one, L"href"))
			return one;
	return NULL;
}

static node *labelled(node *element)
{
	node *const label = around(element, L"label");
	node *one;
	if (!label)
		return NULL;
	if (attribute_of(label, L"for"))
		return find_by_id(label->page, attribute_of(label, L"for"), FALSE);
	for (one = label->first; one; one = node_after(one, label))
		if (one->type == NODE_ELEMENT && one->tag->flags & TAG_FIELD)
			return one;
	return NULL;
}

void click_element(node *element, happening *what)
{
	document *const page = element->page;
	node *link, *field = element, *target;
	object_add(&page->base.base);
	object_add(&element->base);
	while (field && !(field->type == NODE_ELEMENT && field->tag->flags & TAG_FIELD))
		field = field->parent;
	if (!(field && is_disabled(field)) && fire(&element->base, what)) {
		if (field) {
			click_field(field);
		} else if ((link = link_of(element, what->x + page->scroll_x, what->y + page->scroll_y))) {
			const WCHAR *const target_name = attribute_of(link, L"target");
			const node *base = target_name ? NULL : &page->base;
			while (base && !(is_tag(base, L"base") && attribute_of(base, L"target")))
				base = node_after((node *)base, &page->base);
			navigate(page, attribute_of(link, L"href"), what->shift ? L"_blank" : base ? attribute_of(base, L"target") : target_name);
		} else if ((target = labelled(element)) && target != element && !is_disabled(target)) {
			happening again = {L"click"};
			set_focus(page, target);
			click_element(target, &again);
		}
	}
	object_drop(&element->base);
	object_drop(&page->base.base);
}

/* ---- the pointer ---- */

static void set_keys(happening *what)
{
	what->shift = GetKeyState(VK_SHIFT) < 0;
	what->control = GetKeyState(VK_CONTROL) < 0;
	what->alt = GetKeyState(VK_MENU) < 0;
}

static BOOL send_pointer(node *to, const WCHAR *type, int x, int y, int button)
{
	happening what = {type, x, y, button};
	set_keys(&what);
	return fire(&to->base, &what);
}

static BOOL holds(node *outer, node *inner) { return outer && inner && node_within(inner, outer); }

/* The words an element shows when the pointer rests on it. */
static const WCHAR *hint_of(const node *one)
{
	for (; one && one->type == NODE_ELEMENT; one = one->parent) {
		if (attribute_of(one, L"title"))
			return attribute_of(one, L"title");
		if (is_tag(one, L"img") && attribute_of(one, L"alt"))
			return attribute_of(one, L"alt");
	}
	return NULL;
}

static void show_hint(document *page, const node *over)
{
	const WCHAR *const text = hint_of(over);
	TTTOOLINFOW tool = {sizeof tool, TTF_IDISHWND | TTF_SUBCLASS, page->window, (UINT_PTR)page->window};
	if (!page->tip) {
		if (!text || !*text)
			return;
		page->tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, 0, 0, 0, 0, page->window, NULL, module, NULL);
		tool.lpszText = (WCHAR *)L"";
		SendMessageW(page->tip, TTM_ADDTOOLW, 0, (LPARAM)&tool);
		SendMessageW(page->tip, TTM_SETMAXTIPWIDTH, 0, 400);
	}
	SendMessageW(page->tip, TTM_POP, 0, 0);
	tool.lpszText = (WCHAR *)(text ? text : L"");
	SendMessageW(page->tip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&tool);
}

static void move_over(document *page, node *over, int x, int y)
{
	node *const old = page->hovered;
	node *link, *one;
	happening leaving = {L"mouseout", x, y}, coming = {L"mouseover", x, y};
	if (old == over)
		return;
	set_keys(&leaving);
	set_keys(&coming);
	if (over)
		object_add(&over->base);
	if (old)
		object_add(&old->base);
	page->hovered = over;
	leaving.from = coming.from = old;
	leaving.to = coming.to = over;
	if (old) {
		fire(&old->base, &leaving);
		leaving.type = L"mouseleave";
		for (one = old; one && one->type == NODE_ELEMENT && !holds(one, over); one = one->parent)
			fire(&one->base, &leaving);
	}
	if (over && page->hovered == over) {
		if (fire(&over->base, &coming)) {
			/* What a link leads to shows in the bar below, unless a handler wrote there. */
			WCHAR *const address = (link = link_of(over, x + page->scroll_x, y + page->scroll_y)) ? join_address(page, attribute_of(link, L"href")) : NULL;
			show_status(page, address ? address : page->view->status);
			release_memory(address);
		}
		coming.type = L"mouseenter";
		for (one = over; one && one->type == NODE_ELEMENT && !holds(one, old); one = one->parent)
			fire(&one->base, &coming);
	}
	if (page->window)
		show_hint(page, over);
	if (old)
		object_drop(&old->base);
	if (over)
		object_drop(&over->base);
}

/* A click in the text of a field puts its caret there; the window for it was made under the pointer just now. */
static void place_caret(node *field, int x, int y)
{
	POINT at = {x, y};
	if (!field->control || is_tag(field, L"select"))
		return;
	MapWindowPoints(field->page->window, field->control, &at, 1);
	const int where = LOWORD(SendMessageW(field->control, EM_CHARFROMPOS, 0, MAKELPARAM(at.x, at.y)));
	SendMessageW(field->control, EM_SETSEL, where, where);
}

static node *focus_around(node *one)
{
	while (one && !takes_focus(one))
		one = one->parent;
	return one;
}

BOOL hear_pointer(document *page, UINT message, int x, int y, WPARAM keys)
{
	node *over = element_at(page, x, y), *pressed;
	BOOL stopped = FALSE;
	/* What a frame shows is another page's, with a window of its own. */
	object_add(&page->base.base);
	if (over)
		object_add(&over->base);
	switch (message) {
	case WM_MOUSEMOVE:
		move_over(page, over, x, y);
		if (over)
			stopped = !send_pointer(over, L"mousemove", x, y, keys & MK_LBUTTON ? 1 : keys & MK_RBUTTON ? 2 : keys & MK_MBUTTON ? 4 : 0);
		break;
	case WM_LBUTTONDOWN:
	case WM_LBUTTONDBLCLK:
	case WM_RBUTTONDOWN:
	case WM_MBUTTONDOWN:
		if (!over)
			break;
		stopped = !send_pointer(over, L"mousedown", x, y, message == WM_RBUTTONDOWN ? 2 : message == WM_MBUTTONDOWN ? 4 : 1);
		if (page->pressed)
			object_drop(&page->pressed->base);
		page->pressed = NULL;
		if (message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN || !over->parent)
			break;
		object_add(&over->base);
		page->pressed = over;
		if (message == WM_LBUTTONDBLCLK)
			send_pointer(over, L"dblclick", x, y, 1);
		if (!stopped) {
			node *const focus = focus_around(over);
			const BOOL already = focus && focus->control;
			set_focus(page, focus);
			if (focus && !already) {
				place_caret(focus, x, y);
				if (focus->control && is_tag(focus, L"select"))
					SendMessageW(focus->control, CB_SHOWDROPDOWN, TRUE, 0);
			}
		}
		refresh_view(page);
		break;
	case WM_LBUTTONUP:
		pressed = page->pressed;
		page->pressed = NULL;
		if (over) {
			send_pointer(over, L"mouseup", x, y, 1);
			/* A click is on what both ends of it have in common. */
			node *both = over;
			while (both && !holds(both, pressed))
				both = both->parent;
			if (pressed && both && both->type == NODE_ELEMENT) {
				happening what = {L"click", x, y};
				set_keys(&what);
				click_element(both, &what);
			}
		}
		if (pressed)
			object_drop(&pressed->base);
		refresh_view(page);
		break;
	case WM_RBUTTONUP:
		if (over) {
			send_pointer(over, L"mouseup", x, y, 2);
			if ((stopped = !send_pointer(over, L"contextmenu", x, y, 0)))
				break;
		}
		if (page->host_ui) {
			POINT at = {x, y};
			ClientToScreen(page->window, &at);
			IDocHostUIHandler_ShowContextMenu(page->host_ui, over && is_tag(over, L"img") ? CONTEXT_MENU_IMAGE : over && link_of(over, x, y) ? CONTEXT_MENU_ANCHOR :
				CONTEXT_MENU_DEFAULT, &at, NULL, over ? object_dispatch(&over->base) : NULL);
		}
		break;
	case WM_MBUTTONUP:
		if (over)
			send_pointer(over, L"mouseup", x, y, 4);
		break;
	}
	if (over)
		object_drop(&over->base);
	object_drop(&page->base.base);
	return stopped;
}

static HCURSOR cursor_for(document *page)
{
	static const struct {
		const char *name;
		const WCHAR *cursor;
	} cursors[] = {{"pointer", IDC_HAND}, {"hand", IDC_HAND}, {"text", IDC_IBEAM}, {"wait", IDC_WAIT}, {"progress", IDC_APPSTARTING}, {"crosshair", IDC_CROSS},
		{"help", IDC_HELP}, {"move", IDC_SIZEALL}, {"n-resize", IDC_SIZENS}, {"s-resize", IDC_SIZENS}, {"e-resize", IDC_SIZEWE}, {"w-resize", IDC_SIZEWE},
		{"col-resize", IDC_SIZEWE}, {"row-resize", IDC_SIZENS}, {"ne-resize", IDC_SIZENESW}, {"sw-resize", IDC_SIZENESW}, {"nw-resize", IDC_SIZENWSE},
		{"se-resize", IDC_SIZENWSE}, {"not-allowed", IDC_NO}, {"no-drop", IDC_NO}, {"default", IDC_ARROW}};
	char text[64];
	POINT at;
	int index;
	if (!page->hovered || !page->layout)
		return LoadCursorW(NULL, IDC_ARROW);
	if (page->hovered->number >= 0 && html_computed(page->layout, page->hovered->number, "cursor", text, sizeof text))
		for (index = 0; index < ARRAYSIZE(cursors); ++index)
			if (!lstrcmpiA(text, cursors[index].name))
				return LoadCursorW(NULL, cursors[index].cursor);
	GetCursorPos(&at);
	ScreenToClient(page->window, &at);
	return LoadCursorW(NULL, link_of(page->hovered, at.x + page->scroll_x, at.y + page->scroll_y) ? IDC_HAND : IDC_ARROW);
}

/* ---- keys ---- */

static node *keyed(document *page)
{
	node *one = page->active;
	if (one)
		return one;
	for (one = &page->base; one; one = node_after(one, &page->base))
		if (is_tag(one, L"body"))
			return one;
	return &page->base;
}

static BOOL is_push(const node *one)
{
	const WCHAR *const type = is_tag(one, L"input") || is_tag(one, L"button") ? input_type(one) : L"";
	return is_tag(one, L"button") || !lstrcmpW(type, L"button") || !lstrcmpW(type, L"submit") || !lstrcmpW(type, L"reset") || !lstrcmpW(type, L"image") ||
		!lstrcmpW(type, L"file");
}

/* Enter within a form presses the button that sends it, or sends it when one text is all it asks for. */
static BOOL press_enter(document *page)
{
	node *const now = page->active;
	node *const form = now ? form_of(now) : NULL;
	happening click = {L"click"};
	node *one;
	int texts = 0;
	if (!now)
		return FALSE;
	if (is_push(now) || is_tag(now, L"a")) {
		click_element(now, &click);
		return TRUE;
	}
	if (!form || !is_tag(now, L"input"))
		return FALSE;
	for (one = form->first; one; one = node_after(one, form)) {
		const WCHAR *const type = is_tag(one, L"input") || is_tag(one, L"button") ? input_type(one) : L"";
		if ((!lstrcmpW(type, L"submit") || !lstrcmpW(type, L"image")) && !is_disabled(one)) {
			click_element(one, &click);
			return TRUE;
		}
		texts += !lstrcmpW(type, L"text") || !lstrcmpW(type, L"password");
	}
	if (texts == 1 && fire_simple(&form->base, L"submit"))
		submit_form(form, NULL);
	return TRUE;
}

static BOOL key_effect(document *page, WPARAM key)
{
	node *const now = page->active;
	const BOOL typing = now && now->control;
	happening click = {L"click"};
	switch (key) {
	case VK_TAB:
		if (GetKeyState(VK_CONTROL) < 0)
			return FALSE;
		{
			node *const next = next_focus(page, GetKeyState(VK_SHIFT) < 0);
			set_focus(page, next);
			if (next && next->control && !is_tag(next, L"select"))
				SendMessageW(next->control, EM_SETSEL, 0, -1);
		}
		return TRUE;
	case VK_SPACE:
		if (!now || typing)
			return FALSE;
		if (now->tag->flags & TAG_FIELD) {
			click_element(now, &click);
			return TRUE;
		}
		break;
	}
	if (typing)
		return FALSE;
	switch (key) {
	case VK_UP: scroll_by_bar(page, SB_VERT, SB_LINEUP); return TRUE;
	case VK_DOWN: scroll_by_bar(page, SB_VERT, SB_LINEDOWN); return TRUE;
	case VK_LEFT: scroll_by_bar(page, SB_HORZ, SB_LINEUP); return TRUE;
	case VK_RIGHT: scroll_by_bar(page, SB_HORZ, SB_LINEDOWN); return TRUE;
	case VK_PRIOR: scroll_by_bar(page, SB_VERT, SB_PAGEUP); return TRUE;
	case VK_SPACE:
	case VK_NEXT: scroll_by_bar(page, SB_VERT, SB_PAGEDOWN); return TRUE;
	case VK_HOME: scroll_by_bar(page, SB_VERT, SB_TOP); return TRUE;
	case VK_END: scroll_by_bar(page, SB_VERT, SB_BOTTOM); return TRUE;
	}
	return FALSE;
}

BOOL translate_key(document *page, MSG *message)
{
	happening what = {message->message == WM_CHAR ? L"keypress" : message->message == WM_KEYUP || message->message == WM_SYSKEYUP ? L"keyup" : L"keydown"};
	BOOL done;
	what.key = (int)message->wParam;
	set_keys(&what);
	object_add(&page->base.base);
	done = !fire(&keyed(page)->base, &what);
	/* A handler that leaves no key takes it away. */
	if (!done && message->message != WM_KEYUP && !what.key)
		done = TRUE;
	message->wParam = what.key;
	if (!done && message->message == WM_KEYDOWN)
		done = key_effect(page, message->wParam);
	else if (!done && message->message == WM_CHAR && message->wParam == '\r')
		done = press_enter(page);
	else if (!done && message->message == WM_CHAR && message->wParam == '\t')
		done = TRUE;
	object_drop(&page->base.base);
	return done;
}

/* ---- painting ---- */

void draw_page(document *page, HDC dc, const RECT *box, const RECT *clip)
{
	const int saved = SaveDC(dc);
	RECT part;
	if (!page->window) {
		/* Without a window the page takes the shape of what it is drawn into. */
		if (page->box.right - page->box.left != box->right - box->left || page->box.bottom - page->box.top != box->bottom - box->top) {
			page->box = *box;
			page->laid_width = -1;
			html_free(page->layout);
			page->layout = NULL;
		}
	}
	IntersectRect(&part, box, clip);
	IntersectClipRect(dc, part.left, part.top, part.right, part.bottom);
	FillRect(dc, &part, GetSysColorBrush(COLOR_WINDOW));
	if (update_layout(page))
		html_draw(page->layout, dc, box->left - page->scroll_x, box->top - page->scroll_y, &part);
	RestoreDC(dc, saved);
}

static void paint(document *page)
{
	PAINTSTRUCT paint;
	RECT client, clip;
	HDC dc, memory;
	HBITMAP bitmap;
	/* The layout comes first: it may show a scroll bar, which changes what is to be painted. */
	update_layout(page);
	dc = BeginPaint(page->window, &paint);
	GetClientRect(page->window, &client);
	clip = paint.rcPaint;
	memory = CreateCompatibleDC(dc);
	bitmap = CreateCompatibleBitmap(dc, client.right, client.bottom);
	if (memory && bitmap && !IsRectEmpty(&clip)) {
		const HGDIOBJ old = SelectObject(memory, bitmap);
		draw_page(page, memory, &client, &clip);
		BitBlt(dc, clip.left, clip.top, clip.right - clip.left, clip.bottom - clip.top, memory, clip.left, clip.top, SRCCOPY);
		SelectObject(memory, old);
	}
	if (bitmap)
		DeleteObject(bitmap);
	if (memory)
		DeleteDC(memory);
	EndPaint(page->window, &paint);
}

/* ---- the window ---- */

static LRESULT handle_message(document *page, UINT message, WPARAM word, LPARAM value)
{
	const HWND handle = page->window;
	switch (message) {
	case WM_PAINT:
		paint(page);
		return 0;
	case WM_PRINTCLIENT: {
		RECT client;
		GetClientRect(handle, &client);
		draw_page(page, (HDC)word, &client, &client);
		return 0;
	}
	case WM_ERASEBKGND:
		return 1;
	case WM_SIZE:
		if (page->laying)
			return 0;
		refresh_view(page);
		fire_simple(&page->view->base, L"resize");
		return 0;
	case WM_VSCROLL:
	case WM_HSCROLL:
		scroll_by_bar(page, message == WM_VSCROLL ? SB_VERT : SB_HORZ, LOWORD(word));
		return 0;
	case WM_MOUSEWHEEL: {
		UINT lines = 3;
		const int before = page->scroll_y;
		SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
		scroll_view_to(page, page->scroll_x, page->scroll_y - MulDiv(GET_WHEEL_DELTA_WPARAM(word), lines == WHEEL_PAGESCROLL ? page->laid_height : (int)lines * LINE,
			WHEEL_DELTA));
		/* A frame that has nothing more to show lets the page around it move. */
		if (page->scroll_y == before && page->outer && page->outer->window)
			return SendMessageW(page->outer->window, message, word, value);
		return 0;
	}
	case WM_MOUSEMOVE: {
		TRACKMOUSEEVENT track = {sizeof track, TME_LEAVE, handle};
		TrackMouseEvent(&track);
		if (update_layout(page) && html_hover(page->layout, (short)LOWORD(value) + page->scroll_x, (short)HIWORD(value) + page->scroll_y))
			refresh_view(page);
		hear_pointer(page, message, (short)LOWORD(value), (short)HIWORD(value), word);
		return 0;
	}
	case WM_MOUSELEAVE:
		if (page->layout && html_hover(page->layout, -1, -1))
			refresh_view(page);
		move_over(page, NULL, -1, -1);
		return 0;
	case WM_LBUTTONDOWN:
	case WM_LBUTTONDBLCLK:
		SetCapture(handle);
		if (GetFocus() != handle)
			SetFocus(handle);
		/* fall through */
	case WM_RBUTTONDOWN:
	case WM_RBUTTONUP:
	case WM_MBUTTONDOWN:
	case WM_MBUTTONUP:
		hear_pointer(page, message, (short)LOWORD(value), (short)HIWORD(value), word);
		return 0;
	case WM_LBUTTONUP:
		if (GetCapture() == handle)
			ReleaseCapture();
		hear_pointer(page, message, (short)LOWORD(value), (short)HIWORD(value), word);
		return 0;
	case WM_SETCURSOR:
		if ((HWND)word != handle || LOWORD(value) != HTCLIENT)
			break;
		SetCursor(cursor_for(page));
		return TRUE;
	case WM_MOUSEACTIVATE:
		ole_activate(page);
		break;
	case WM_SETFOCUS:
		if (page->active && page->active->control)
			SetFocus(page->active->control);
		else
			fire_simple(&page->view->base, L"focus");
		refresh_view(page);
		return 0;
	case WM_KILLFOCUS:
		if (!IsChild(handle, (HWND)word))
			fire_simple(&page->view->base, L"blur");
		refresh_view(page);
		return 0;
	case WM_GETDLGCODE:
		return DLGC_WANTALLKEYS | DLGC_WANTARROWS | DLGC_WANTCHARS;
	case WM_KEYDOWN:
	case WM_KEYUP:
	case WM_CHAR: {
		MSG key = {handle, message, word, value};
		if (translate_key(page, &key))
			return 0;
		break;
	}
	case WM_COMMAND:
		if (value)
			field_command(page, (HWND)value, HIWORD(word));
		return 0;
	case WM_CTLCOLOREDIT:
	case WM_CTLCOLORLISTBOX:
	case WM_CTLCOLORSTATIC:
		SetTextColor((HDC)word, GetSysColor(COLOR_WINDOWTEXT));
		SetBkColor((HDC)word, GetSysColor(COLOR_WINDOW));
		return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
	}
	return DefWindowProcW(handle, message, word, value);
}

/* A program that finds the window asks it for the page itself: the answer goes through oleacc.dll, which the program takes it back with. */
static BOOL lend_document(document *page, WPARAM word, LRESULT *out)
{
	const HMODULE accessibility = LoadLibraryW(L"oleacc.dll");
	LRESULT (WINAPI *const lend)(REFIID, WPARAM, IUnknown *) =
		accessibility ? (LRESULT (WINAPI *)(REFIID, WPARAM, IUnknown *))(void *)GetProcAddress(accessibility, "LresultFromObject") : NULL;
	IUnknown *own = NULL;
	if (!lend || FAILED(object_query(&page->base.base, &IID_IUnknown, (void **)&own)))
		return FALSE;
	*out = lend(&IID_IUnknown, word, own);
	IUnknown_Release(own);
	return TRUE;
}

static LRESULT CALLBACK view_proc(HWND handle, UINT message, WPARAM word, LPARAM value)
{
	static UINT ask_document;
	document *page = (document *)GetWindowLongPtrW(handle, GWLP_USERDATA);
	LRESULT result;
	if (!ask_document)
		ask_document = RegisterWindowMessageW(L"WM_HTML_GETOBJECT");
	if (message == WM_NCCREATE) {
		page = ((const CREATESTRUCTW *)value)->lpCreateParams;
		SetWindowLongPtrW(handle, GWLP_USERDATA, (LONG_PTR)page);
		page->window = handle;
	}
	if (!page)
		return DefWindowProcW(handle, message, word, value);
	if (message == WM_NCDESTROY) {
		SetWindowLongPtrW(handle, GWLP_USERDATA, 0);
		page->window = page->tip = NULL;
		return DefWindowProcW(handle, message, word, value);
	}
	if (message == ask_document && lend_document(page, word, &result))
		return result;
	object_add(&page->base.base);
	result = handle_message(page, message, word, value);
	object_drop(&page->base.base);
	return result;
}

HRESULT show_view(document *page, HWND parent, const RECT *box)
{
	if (!page->window) {
		const HWND made = CreateWindowExW(0, VIEW_CLASS, NULL, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, box->left, box->top, box->right - box->left,
			box->bottom - box->top, parent, NULL, module, page);
		if (!made)
			return HRESULT_FROM_WIN32(GetLastError());
	} else {
		if (GetParent(page->window) != parent)
			SetParent(page->window, parent);
		SetWindowPos(page->window, NULL, box->left, box->top, box->right - box->left, box->bottom - box->top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
	}
	return S_OK;
}

void hide_view(document *page)
{
	node *const active = page->active;
	if (active && active->control)
		close_field(active);
	if (page->window)
		DestroyWindow(page->window);
}

BOOL register_views(void)
{
	WNDCLASSW view = {CS_DBLCLKS, view_proc, 0, 0, module, NULL, NULL, NULL, NULL, VIEW_CLASS};
	WNDCLASSW messages = {0, messages_proc, 0, 0, module, NULL, NULL, NULL, NULL, MESSAGES_CLASS};
	return RegisterClassW(&view) && RegisterClassW(&messages);
}
