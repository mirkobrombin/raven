/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The parts of the WebBrowser control: the control itself in ieframe.c, its members by name in members.c, the page it shows in page.c, the
 * requests that carry a body in request.c, and the runtime's page engine in engine.c. The files of Internet shortcuts are in shortcut.c. */
#ifndef RAVEN_IEFRAME_BROWSER_H
#define RAVEN_IEFRAME_BROWSER_H

#define CINTERFACE
#define COBJMACROS
#define CONST_VTABLE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <ole2.h>
#include <olectl.h>
#include <docobj.h>
#include <exdisp.h>
#include <exdispid.h>
#include <mshtml.h>
#include <mshtmdid.h>
#include <mshtmhst.h>
#include <servprov.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <urlmon.h>
#include <wininet.h>
#include <idispids.h>
#include <stddef.h>
#include "webengine.h"

#define SINKS 8

typedef struct page page;
typedef struct browser browser;

enum { POINT_EVENTS2, POINT_EVENTS, POINT_PROPERTIES, POINT_COUNT };

typedef struct {
	IConnectionPoint IConnectionPoint_iface;
	browser *control;
	IUnknown *sinks[SINKS];
} event_point;

struct browser {
	IWebBrowser2 IWebBrowser2_iface;
	IOleObject IOleObject_iface;
	IOleInPlaceObject IOleInPlaceObject_iface;
	IOleInPlaceActiveObject IOleInPlaceActiveObject_iface;
	IOleControl IOleControl_iface;
	IConnectionPointContainer IConnectionPointContainer_iface;
	IPersistStreamInit IPersistStreamInit_iface;
	IPersistPropertyBag IPersistPropertyBag_iface;
	IOleCommandTarget IOleCommandTarget_iface;
	IServiceProvider IServiceProvider_iface;
	IProvideClassInfo2 IProvideClassInfo2_iface;
	IViewObject2 IViewObject2_iface;
	event_point points[POINT_COUNT];
	LONG refs;
	IOleClientSite *site;
	IOleInPlaceSite *place;
	IOleInPlaceFrame *frame;
	HWND window;
	BOOL ui_active;
	RECT position;
	SIZEL extent;
	BSTR location, title;
	/* The addresses gone through, and the one the control is at. */
	BSTR *visited;
	int visited_count, visited_at;
	/* A navigation is under way, and whether its page was announced. */
	BOOL pending, announced;
	/* The address is shown by the runtime's page engine, not by the page. */
	BOOL on_engine;
	page *shown;
	VARIANT_BOOL visible, silent, offline, register_browser, drop_target, theater, address_bar, resizable, status_bar, menu_bar, full_screen;
	int tool_bar;
	BSTR status_text;
};

/* ieframe.c */
extern HINSTANCE module;
/* The events go to every sink in turn, with the arguments last to first as IDispatch::Invoke takes them. */
void fire(browser *control, DISPID event, VARIANT *arguments, UINT count);
void property_changed(browser *control, DISPID property);
/* The document is there, though perhaps still being read; and it is there whole. */
void announce(browser *control);
void complete(browser *control);
void set_title(browser *control, const WCHAR *title);
void set_status(browser *control, const WCHAR *text);
void show_progress(browser *control, LONG at, LONG of);
/* The keys go to the page, and the host's frame is told so. */
HRESULT take_keys(browser *control);
void leave_keys(browser *control);
HRESULT host_interface(browser *control, REFIID iid, void **out);

/* members.c */
HRESULT member_ids(LPOLESTR *names, UINT count, DISPID *ids);
HRESULT member_call(browser *control, DISPID member, WORD flags, DISPPARAMS *parameters, VARIANT *result, UINT *argument);

/* page.c: the document of the page the control shows, NULL without one. */
HRESULT page_load(browser *control, const WCHAR *address, const VARIANT *data, const VARIANT *headers);
/* Has the page run a script, or go to a place within itself. */
BOOL page_run(browser *control, const WCHAR *script);
BOOL page_go(browser *control, const WCHAR *address);
void page_show(browser *control, BOOL keys);
void page_move(browser *control);
void page_hide(browser *control);
void page_close(browser *control);
HRESULT page_query(browser *control, REFIID iid, void **out);

/* shortcut.c */
extern LONG locks;
HRESULT create_shortcut(REFIID iid, void **out);

/* request.c */
HRESULT request_context(const VARIANT *data, const VARIANT *headers, IBindCtx **out);

#endif
