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

static HRESULT put_property(IWebBrowser2 *iface, VARTYPE type, void *put, VARIANT *given)
{
	VARIANT value;
	VariantInit(&value);
	HRESULT status = VariantChangeType(&value, given, 0, type);
	if (FAILED(status))
		return status;
	if (type == VT_BOOL)
		status = ((flag_putter)put)(iface, V_BOOL(&value));
	else if (type == VT_BSTR)
		status = ((text_putter)put)(iface, V_BSTR(&value));
	else
		status = ((number_putter)put)(iface, V_I4(&value));
	VariantClear(&value);
	return status;
}

static HRESULT call_method(IWebBrowser2 *iface, DISPID member, DISPPARAMS *parameters, VARIANT *result)
{
	VARIANT *given[5] = {0}, text, number;
	HRESULT status = S_OK;
	const UINT count = parameters->cArgs;
	for (UINT i = 0; i < count; i++) {
		given[i] = &parameters->rgvarg[count - 1 - i];
		if (V_VT(given[i]) == VT_ERROR)
			given[i] = NULL;
	}
	VariantInit(&text);
	VariantInit(&number);
	switch (member) {
	case 100:
		return IWebBrowser2_GoBack(iface);
	case 101:
		return IWebBrowser2_GoForward(iface);
	case 102:
		return IWebBrowser2_GoHome(iface);
	case 103:
		return IWebBrowser2_GoSearch(iface);
	case 105:
		return IWebBrowser2_Refresh2(iface, given[0]);
	case 106:
		return IWebBrowser2_Stop(iface);
	case 300:
		return IWebBrowser2_Quit(iface);
	case DISPID_REFRESH:
		return IWebBrowser2_Refresh(iface);
	case 500:
		return given[0] ? IWebBrowser2_Navigate2(iface, given[0], given[1], given[2], given[3], given[4]) : E_INVALIDARG;
	case 503:
		return IWebBrowser2_ShowBrowserBar(iface, given[0], given[1], given[2]);
	case 104:
	case 302:
	case 303:
		if (!given[0] || FAILED(status = VariantChangeType(&text, given[0], 0, VT_BSTR)))
			return given[0] ? status : E_INVALIDARG;
		if (member == 104)
			status = IWebBrowser2_Navigate(iface, V_BSTR(&text), given[1], given[2], given[3], given[4]);
		else if (member == 302)
			status = given[1] ? IWebBrowser2_PutProperty(iface, V_BSTR(&text), *given[1]) : E_INVALIDARG;
		else
			status = IWebBrowser2_GetProperty(iface, V_BSTR(&text), result ? result : &number);
		VariantClear(&text);
		VariantClear(&number);
		return status;
	case 501:
	case 502: {
		OLECMDF state = 0;
		if (!given[0] || FAILED(status = VariantChangeType(&number, given[0], 0, VT_I4)))
			return given[0] ? status : E_INVALIDARG;
		const OLECMDID command = V_I4(&number);
		if (member == 501) {
			status = IWebBrowser2_QueryStatusWB(iface, command, &state);
			if (result) {
				V_VT(result) = VT_I4;
				V_I4(result) = state;
			}
			return status;
		}
		if (given[1] && FAILED(status = VariantChangeType(&number, given[1], 0, VT_I4)))
			return status;
		return IWebBrowser2_ExecWB(iface, command, given[1] ? V_I4(&number) : OLECMDEXECOPT_DODEFAULT, given[2], given[3]);
	}
	}
	return DISP_E_MEMBERNOTFOUND;
}

HRESULT member_call(browser *control, DISPID member, WORD flags, DISPPARAMS *parameters, VARIANT *result, UINT *argument)
{
	IWebBrowser2 *iface = &control->IWebBrowser2_iface;
	const BYTE *functions = (const BYTE *)iface->lpVtbl;
	if (result)
		VariantInit(result);
	for (UINT i = 0; i < ARRAYSIZE(properties); i++) {
		if (properties[i].id != member)
			continue;
		if (flags & (DISPATCH_PROPERTYPUT | DISPATCH_PROPERTYPUTREF)) {
			if (!properties[i].put || parameters->cArgs != 1)
				return properties[i].put ? DISP_E_BADPARAMCOUNT : DISP_E_MEMBERNOTFOUND;
			return put_property(iface, properties[i].type, *(void *const *)(functions + properties[i].put), &parameters->rgvarg[0]);
		}
		if (parameters->cArgs)
			return DISP_E_BADPARAMCOUNT;
		VARIANT value;
		VariantInit(&value);
		V_I8(&value) = 0;
		const HRESULT status = (*(const getter *)(functions + properties[i].get))(iface, &V_I8(&value));
		if (FAILED(status))
			return status;
		V_VT(&value) = properties[i].type;
		if (result)
			*result = value;
		else
			VariantClear(&value);
		return S_OK;
	}
	for (UINT i = 0; i < ARRAYSIZE(methods); i++)
		if (methods[i].id == member) {
			if (parameters->cArgs < methods[i].least || parameters->cArgs > methods[i].most)
				return DISP_E_BADPARAMCOUNT;
			return call_method(iface, member, parameters, result);
		}
	return DISP_E_MEMBERNOTFOUND;
}
