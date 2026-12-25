/* SPDX-License-Identifier: MIT */
#include "msscript.h"

/* msscript.ocx: the script control, with which a program runs scripts of its own, made through COM as MSScriptControl.ScriptControl. */

static const CLSID CLSID_ScriptControl = {0x0e59f1d5, 0x1fbe, 0x11d0, {0x8f, 0xf2, 0x00, 0xa0, 0xd1, 0x00, 0x38, 0xbc}};

static const sr_coclass classes[] = {
	{ &CLSID_ScriptControl, control_new },
	{ NULL },
};

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void **out) { return sr_class_object(classes, clsid, riid, out); }
HRESULT WINAPI DllCanUnloadNow(void) { return sr_can_unload() ? S_OK : S_FALSE; }

/* The class is registered with the rest of the system's; there is nothing to write here. */
HRESULT WINAPI DllRegisterServer(void) { return S_OK; }
HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}

/* What a member called by name tells of its failure is what it left as the thread's error, as the calls of a type library do. */

HRESULT told(sr_object *self, HRESULT hr)
{
	if (SUCCEEDED(hr))
		return hr;
	((msc_object *)self)->failure = hr;
	return DISP_E_EXCEPTION;
}

HRESULT WINAPI msc_Invoke(IDispatch *iface, DISPID id, REFIID riid, LCID lcid, WORD flags, DISPPARAMS *params, VARIANT *result,
	EXCEPINFO *info, UINT *bad)
{
	IErrorInfo *error = NULL;
	SetErrorInfo(0, NULL);
	const HRESULT hr = sr_Invoke(iface, id, riid, lcid, flags, params, result, info, bad);
	if (hr != DISP_E_EXCEPTION || !info)
		return hr;
	ZeroMemory(info, sizeof(*info));
	info->scode = CONTAINING_RECORD(iface, msc_object, base.IDispatch_iface)->failure;
	if (GetErrorInfo(0, &error) == S_OK) {
		IErrorInfo_GetSource(error, &info->bstrSource);
		IErrorInfo_GetDescription(error, &info->bstrDescription);
		IErrorInfo_GetHelpFile(error, &info->bstrHelpFile);
		IErrorInfo_GetHelpContext(error, &info->dwHelpContext);
		IErrorInfo_Release(error);
	}
	return hr;
}

HRESULT msc_failure(HRESULT hr, const WCHAR *source, const WCHAR *text)
{
	ICreateErrorInfo *made;
	IErrorInfo *error;
	if (FAILED(CreateErrorInfo(&made)))
		return hr;
	ICreateErrorInfo_SetSource(made, (LPOLESTR)source);
	ICreateErrorInfo_SetDescription(made, (LPOLESTR)text);
	if (SUCCEEDED(ICreateErrorInfo_QueryInterface(made, &IID_IErrorInfo, (void **)&error))) {
		SetErrorInfo(0, error);
		IErrorInfo_Release(error);
	}
	ICreateErrorInfo_Release(made);
	return hr;
}

HRESULT msc_refuse(HRESULT hr, const WCHAR *text) { return msc_failure(hr, L"ScriptControl", text); }

HRESULT msc_text(const WCHAR *text, BSTR *out)
{
	*out = SysAllocString(text ? text : L"");
	return *out ? S_OK : E_OUTOFMEMORY;
}
