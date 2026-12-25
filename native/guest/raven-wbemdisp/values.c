/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wbemdisp component: values between scripts and the instrumentation, and the sets of named values that scripts pass along. */
#include "wbemdisp.h"

/* Scripts take arrays of variants and objects of their own kind. */
HRESULT to_script(VARIANT *value, services *of)
{
	VARTYPE inner;
	SAFEARRAY *from, *made;
	LONG low = 0, high = -1, at;
	HRESULT status = S_OK;
	if (V_VT(value) == VT_UNKNOWN) {
		IWbemClassObject *const real = V_UNKNOWN(value) ? object_behind(V_UNKNOWN(value)) : NULL;
		void *object;
		if (!real)
			return S_OK;
		status = object_new(real, of, &object);
		IWbemClassObject_Release(real);
		if (SUCCEEDED(status)) {
			VariantClear(value);
			V_VT(value) = VT_DISPATCH;
			V_DISPATCH(value) = object;
		}
		return status;
	}
	inner = V_VT(value) & VT_TYPEMASK;
	if (!(V_VT(value) & VT_ARRAY) || inner == VT_VARIANT || !(from = V_ARRAY(value)))
		return S_OK;
	SafeArrayGetLBound(from, 1, &low);
	SafeArrayGetUBound(from, 1, &high);
	if (!(made = SafeArrayCreateVector(VT_VARIANT, low, (ULONG)(high - low + 1))))
		return E_OUTOFMEMORY;
	for (at = low; SUCCEEDED(status) && at <= high; ++at) {
		VARIANT one;
		VariantInit(&one);
		if (SUCCEEDED(status = SafeArrayGetElement(from, &at, &one.byref))) {
			V_VT(&one) = inner;
			if (SUCCEEDED(status = to_script(&one, of)))
				status = SafeArrayPutElement(made, &at, &one);
			VariantClear(&one);
		}
	}
	if (FAILED(status)) {
		SafeArrayDestroy(made);
		return status;
	}
	VariantClear(value);
	V_VT(value) = VT_ARRAY | VT_VARIANT;
	V_ARRAY(value) = made;
	return S_OK;
}

/* The kind all of an array's values are of, or text when they differ. */
static VARTYPE common_kind(SAFEARRAY *from, LONG low, LONG high)
{
	VARTYPE found = VT_EMPTY;
	LONG at;
	for (at = low; at <= high; ++at) {
		VARIANT one;
		VARTYPE kind;
		VariantInit(&one);
		if (FAILED(SafeArrayGetElement(from, &at, &one)))
			continue;
		kind = V_VT(&one) == VT_I2 ? VT_I4 : V_VT(&one) == VT_DISPATCH ? VT_UNKNOWN : V_VT(&one);
		VariantClear(&one);
		found = found == VT_EMPTY || found == kind ? kind : (found == VT_I4 && kind == VT_R8) || (found == VT_R8 && kind == VT_I4) ? VT_R8 : VT_BSTR;
	}
	return found == VT_EMPTY || found == VT_NULL ? VT_BSTR : found;
}
