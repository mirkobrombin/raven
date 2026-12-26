/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wuapi component: what all its objects do with the texts and objects they keep. */
#include "wuapi.h"

HRESULT copy_text(BSTR *out, BSTR text)
{
	if (!out)
		return E_POINTER;
	*out = text ? SysAllocStringLen(text, SysStringLen(text)) : NULL;
	return text && !*out ? E_OUTOFMEMORY : S_OK;
}

HRESULT set_text(BSTR *place, BSTR text)
{
	BSTR made;
	const HRESULT status = copy_text(&made, text);
	if (FAILED(status))
		return status;
	SysFreeString(*place);
	*place = made;
	return S_OK;
}

HRESULT copy_object(IDispatch **out, IDispatch *object)
{
	if (!out)
		return E_POINTER;
	*out = object;
	if (object)
		IDispatch_AddRef(object);
	return S_OK;
}

HRESULT set_object(IDispatch **place, IDispatch *object)
{
	IDispatch *const before = *place;
	if (object)
		IDispatch_AddRef(object);
	*place = object;
	if (before)
		IDispatch_Release(before);
	return S_OK;
}

HRESULT give_new(void *object, IDispatch **out)
{
	*out = object;
	return object ? S_OK : E_OUTOFMEMORY;
}

HRESULT read_service(BSTR text, WCHAR out[37])
{
	WCHAR whole[39] = L"{";
	GUID read;
	if (!text || SysStringLen(text) != 36)
		return HRESULT_FROM_WIN32(RPC_S_INVALID_STRING_UUID);
	lstrcpyW(whole + 1, text);
	whole[37] = '}';
	whole[38] = 0;
	if (FAILED(IIDFromString(whole, &read)))
		return HRESULT_FROM_WIN32(RPC_S_INVALID_STRING_UUID);
	lstrcpyW(out, text);
	CharLowerW(out);
	return S_OK;
}
