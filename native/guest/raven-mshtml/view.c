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
