/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* raven-html.dll, how pages look: litehtml lays them out and this library paints them with GDI. It knows nothing of scripts or of objects; the
 * library over it keeps the page's nodes, gives their markup here with a number on each element, and asks where an element came to lie. All text
 * is UTF-8 and all functions of a page are called on one thread. */
#ifndef RAVEN_HTML_H
#define RAVEN_HTML_H

#include <windows.h>

#ifdef HTML_BUILD
#define HTML_API
#else
#define HTML_API __declspec(dllimport)
#endif

/* The attribute with an element's number. */
#define HTML_NODE "raven-node"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct html_page html_page;

/* What a page asks of the library over it. */
typedef struct {
	void *context;
	/* The size of a picture; FALSE while there is none. The base is the address of the style sheet that names it, or empty for the page's own. */
	BOOL (*picture_size)(void *context, const char *address, const char *base, SIZE *size);
	void (*picture_draw)(void *context, const char *address, const char *base, HDC dc, const RECT *box);
	/* The text of a style sheet and the address it was found at, both from HeapAlloc and freed by the page; NULL when there is none. */
	char *(*style_sheet)(void *context, const char *address, const char *base, char **found);
	/* The size an element that draws itself has when no style gives one, and its drawing. */
	void (*part_size)(void *context, int node, SIZE *size);
	void (*part_draw)(void *context, int node, HDC dc, const RECT *box);
} html_host;

/* What markup holds, in its order. A name or value that is not there is NULL. */
typedef struct {
	void (*open)(void *context, const char *tag, int count, const char *const *names, const char *const *values);
	void (*close)(void *context);
	void (*text)(void *context, const char *text);
	void (*comment)(void *context, const char *text);
	void (*doctype)(void *context, const char *name, const char *public_id, const char *system_id);
} html_sink;

/* Walks a whole page, or, with the tag of an element, what is to go into such an element. */
HTML_API BOOL html_walk(const char *markup, size_t length, const char *into, const html_sink *sink, void *context);

/* Makes a page of markup; the styles come after those of the browser and before those of the page. */
HTML_API html_page *html_make(const char *markup, const char *styles, const html_host *host, int width, int height);
HTML_API void html_free(html_page *page);
/* Lays the page out for a window of this size and says how large it came. */
HTML_API void html_layout(html_page *page, int width, int height, SIZE *size);
/* Paints with the page's origin at this place; the clip is in the device's coordinates. */
HTML_API void html_draw(html_page *page, HDC dc, int x, int y, const RECT *clip);
/* The number of the innermost element at a place of the page, or -1. */
HTML_API int html_at(html_page *page, int x, int y);
/* Where an element lies on the page, with its padding and borders, or without them; FALSE when it does not show. */
HTML_API BOOL html_box(html_page *page, int node, BOOL inner, RECT *box);
/* The pointer is over a place of the page, or has left it with -1. TRUE when some element looks different for it. */
HTML_API BOOL html_hover(html_page *page, int x, int y);
/* The value a style property came to have, as text. FALSE for a property this library does not compute. */
HTML_API BOOL html_computed(html_page *page, int node, const char *property, char *out, size_t room);
/* The font an element's text has, which lives as long as the page. */
HTML_API HFONT html_font(html_page *page, int node, COLORREF *color);

#ifdef __cplusplus
}
#endif

#endif
