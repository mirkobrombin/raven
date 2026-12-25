/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The WebBrowser control's members by name and number, for scripts and programs that know it only as IDispatch. */
#include "browser.h"

/* Every getter takes the control and where to put the value; the putters take the value itself, by its type. */
typedef HRESULT(WINAPI *getter)(IWebBrowser2 *iface, void *out);
typedef HRESULT(WINAPI *number_putter)(IWebBrowser2 *iface, LONG value);
typedef HRESULT(WINAPI *flag_putter)(IWebBrowser2 *iface, VARIANT_BOOL value);
typedef HRESULT(WINAPI *text_putter)(IWebBrowser2 *iface, BSTR value);

#define AT(member) offsetof(IWebBrowser2Vtbl, member)
#ifdef _WIN64
#define VT_WINDOW VT_I8
#else
#define VT_WINDOW VT_I4
#endif

static const struct {
	const WCHAR *name;
	DISPID id;
	VARTYPE type;
	WORD get, put;
} properties[] = {
	{L"Name", 0, VT_BSTR, AT(get_Name)},
	{L"Application", 200, VT_DISPATCH, AT(get_Application)},
	{L"Parent", 201, VT_DISPATCH, AT(get_Parent)},
	{L"Container", 202, VT_DISPATCH, AT(get_Container)},
	{L"Document", 203, VT_DISPATCH, AT(get_Document)},
	{L"TopLevelContainer", 204, VT_BOOL, AT(get_TopLevelContainer)},
	{L"Type", 205, VT_BSTR, AT(get_Type)},
	{L"Left", 206, VT_I4, AT(get_Left), AT(put_Left)},
	{L"Top", 207, VT_I4, AT(get_Top), AT(put_Top)},
	{L"Width", 208, VT_I4, AT(get_Width), AT(put_Width)},
	{L"Height", 209, VT_I4, AT(get_Height), AT(put_Height)},
	{L"LocationName", 210, VT_BSTR, AT(get_LocationName)},
	{L"LocationURL", 211, VT_BSTR, AT(get_LocationURL)},
	{L"Busy", 212, VT_BOOL, AT(get_Busy)},
	{L"HWND", DISPID_HWND, VT_WINDOW, AT(get_HWND)},
	{L"FullName", 400, VT_BSTR, AT(get_FullName)},
	{L"Path", 401, VT_BSTR, AT(get_Path)},
	{L"Visible", 402, VT_BOOL, AT(get_Visible), AT(put_Visible)},
	{L"StatusBar", 403, VT_BOOL, AT(get_StatusBar), AT(put_StatusBar)},
	{L"StatusText", 404, VT_BSTR, AT(get_StatusText), AT(put_StatusText)},
	{L"ToolBar", 405, VT_I4, AT(get_ToolBar), AT(put_ToolBar)},
	{L"MenuBar", 406, VT_BOOL, AT(get_MenuBar), AT(put_MenuBar)},
	{L"FullScreen", 407, VT_BOOL, AT(get_FullScreen), AT(put_FullScreen)},
	{L"ReadyState", DISPID_READYSTATE, VT_I4, AT(get_ReadyState)},
	{L"Offline", 550, VT_BOOL, AT(get_Offline), AT(put_Offline)},
	{L"Silent", 551, VT_BOOL, AT(get_Silent), AT(put_Silent)},
	{L"RegisterAsBrowser", 552, VT_BOOL, AT(get_RegisterAsBrowser), AT(put_RegisterAsBrowser)},
	{L"RegisterAsDropTarget", 553, VT_BOOL, AT(get_RegisterAsDropTarget), AT(put_RegisterAsDropTarget)},
	{L"TheaterMode", 554, VT_BOOL, AT(get_TheaterMode), AT(put_TheaterMode)},
	{L"AddressBar", 555, VT_BOOL, AT(get_AddressBar), AT(put_AddressBar)},
	{L"Resizable", 556, VT_BOOL, AT(get_Resizable), AT(put_Resizable)},
};

static const struct {
	const WCHAR *name;
	DISPID id;
	/* The arguments a call must have, and may have. */
	UINT least, most;
} methods[] = {
	{L"GoBack", 100, 0, 0},
	{L"GoForward", 101, 0, 0},
	{L"GoHome", 102, 0, 0},
	{L"GoSearch", 103, 0, 0},
	{L"Navigate", 104, 1, 5},
	{L"Refresh", DISPID_REFRESH, 0, 0},
	{L"Refresh2", 105, 0, 1},
	{L"Stop", 106, 0, 0},
	{L"Quit", 300, 0, 0},
	{L"PutProperty", 302, 2, 2},
	{L"GetProperty", 303, 1, 1},
	{L"Navigate2", 500, 1, 5},
	{L"QueryStatusWB", 501, 1, 1},
	{L"ExecWB", 502, 2, 4},
	{L"ShowBrowserBar", 503, 1, 3},
};

HRESULT member_ids(LPOLESTR *names, UINT count, DISPID *ids)
{
	for (UINT i = 0; i < count; i++)
		ids[i] = DISPID_UNKNOWN;
	if (!count)
		return S_OK;
	for (UINT i = 0; i < ARRAYSIZE(properties); i++)
		if (!lstrcmpiW(names[0], properties[i].name))
			ids[0] = properties[i].id;
	for (UINT i = 0; i < ARRAYSIZE(methods); i++)
		if (!lstrcmpiW(names[0], methods[i].name))
			ids[0] = methods[i].id;
	return ids[0] == DISPID_UNKNOWN || count > 1 ? DISP_E_UNKNOWNNAME : S_OK;
}
