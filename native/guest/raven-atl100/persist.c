/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The state of a control kept by the map of its properties: in a stream, one after the other, or in a bag, by name. */
#include "atl.h"

static DWORD plain_size(VARTYPE type)
{
	switch (type)
	{
	case VT_I1: case VT_UI1:
		return 1;
	case VT_I2: case VT_UI2: case VT_BOOL:
		return 2;
	case VT_I4: case VT_UI4: case VT_R4: case VT_INT: case VT_UINT: case VT_ERROR:
		return 4;
	case VT_I8: case VT_UI8: case VT_R8: case VT_CY: case VT_DATE:
		return 8;
	}
	return 0;
}

static HRESULT read_all(IStream *stream, void *out, ULONG size)
{
	ULONG done = 0;
	const HRESULT status = IStream_Read(stream, out, size, &done);
	return FAILED(status) ? status : done == size ? S_OK : E_FAIL;
}

/* A text is its size in bytes, with the zero, and then the characters. */
static HRESULT write_text(IStream *stream, BSTR text)
{
	const ULONG size = text ? SysStringByteLen(text) + sizeof(WCHAR) : 0;
	HRESULT status = IStream_Write(stream, &size, sizeof(size), NULL);
	return FAILED(status) || !size ? status : IStream_Write(stream, text, size, NULL);
}

static HRESULT read_text(IStream *stream, BSTR *out)
{
	ULONG size;
	HRESULT status;
	*out = NULL;
	if (FAILED(status = read_all(stream, &size, sizeof(size))) || !size)
		return status;
	if (size < sizeof(WCHAR) || size & 1)
		return E_FAIL;
	if (!(*out = SysAllocStringByteLen(NULL, size - sizeof(WCHAR))))
		return E_OUTOFMEMORY;
	if (FAILED(status = read_all(stream, *out, size)))
	{
		SysFreeString(*out);
		*out = NULL;
	}
	return status;
}

static HRESULT write_value(IStream *stream, VARIANT *value)
{
	const VARTYPE type = V_VT(value);
	const DWORD size = plain_size(type);
	VARIANT text;
	HRESULT status = IStream_Write(stream, &type, sizeof(type), NULL);
	if (FAILED(status))
		return status;
	if (type == VT_UNKNOWN || type == VT_DISPATCH)
	{
		IPersistStream *kept = NULL;
		if (V_UNKNOWN(value) && FAILED(status = IUnknown_QueryInterface(V_UNKNOWN(value), &IID_IPersistStream, (void **)&kept)) &&
			FAILED(status = IUnknown_QueryInterface(V_UNKNOWN(value), &IID_IPersistStreamInit, (void **)&kept)))
			return status;
		if (!kept)
			return WriteClassStm(stream, &CLSID_NULL);
		status = OleSaveToStream(kept, stream);
		IPersistStream_Release(kept);
		return status;
	}
	if (size)
		return IStream_Write(stream, &V_I1(value), size, NULL);
	if (type == VT_EMPTY || type == VT_NULL)
		return S_OK;
	VariantInit(&text);
	if (SUCCEEDED(status = VariantChangeType(&text, value, VARIANT_NOVALUEPROP, VT_BSTR)))
		status = write_text(stream, V_BSTR(&text));
	VariantClear(&text);
	return status;
}

static HRESULT read_value(IStream *stream, VARIANT *out)
{
	VARTYPE type;
	DWORD size;
	HRESULT status;
	VariantInit(out);
	if (FAILED(status = read_all(stream, &type, sizeof(type))))
		return status;
	if (type == VT_UNKNOWN || type == VT_DISPATCH)
	{
		status = OleLoadFromStream(stream, type == VT_DISPATCH ? &IID_IDispatch : &IID_IUnknown, (void **)&V_UNKNOWN(out));
		/* What was nothing comes back as nothing. */
		if (status == REGDB_E_CLASSNOTREG)
			status = S_OK;
		V_VT(out) = type;
		return status;
	}
	if ((size = plain_size(type)))
	{
		V_VT(out) = type;
		return read_all(stream, &V_I1(out), size);
	}
	if (type == VT_EMPTY || type == VT_NULL)
	{
		V_VT(out) = type;
		return S_OK;
	}
	if (SUCCEEDED(status = read_text(stream, &V_BSTR(out))))
	{
		V_VT(out) = VT_BSTR;
		if (type != VT_BSTR)
			status = VariantChangeType(out, out, 0, type);
	}
	return status;
}

/* The object a property is asked of, kept while the next ones are of the same interface. */
typedef struct
{
	const IID *iid;
	IDispatch *object;
} asked;

static HRESULT ask(asked *self, IUnknown *control, const IID *iid)
{
	if (self->object && self->iid && IsEqualGUID(self->iid, iid))
		return S_OK;
	if (self->object)
		IDispatch_Release(self->object);
	self->object = NULL;
	self->iid = iid;
	return IUnknown_QueryInterface(control, iid, (void **)&self->object);
}

static void done_asking(asked *self)
{
	if (self->object)
		IDispatch_Release(self->object);
}

static HRESULT get_property(IDispatch *object, DISPID id, VARIANT *out)
{
	DISPPARAMS none = {NULL, NULL, 0, 0};
	VariantInit(out);
	return IDispatch_Invoke(object, id, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYGET, &none, out, NULL, NULL);
}

static HRESULT put_property(IDispatch *object, DISPID id, VARIANT *value)
{
	DISPID put = DISPID_PROPERTYPUT;
	DISPPARAMS given = {value, &put, 1, 1};
	if (V_VT(value) == VT_UNKNOWN || V_VT(value) == VT_DISPATCH)
	{
		const HRESULT status = IDispatch_Invoke(object, id, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYPUTREF, &given, NULL, NULL, NULL);
		if (SUCCEEDED(status))
			return status;
	}
	return IDispatch_Invoke(object, id, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYPUT, &given, NULL, NULL, NULL);
}

/* The version of the library comes first, and a later one's streams are refused. */
HRESULT WINAPI AtlIPersistStreamInit_Load(IStream *stream, const atl_property *map, void *object, IUnknown *control)
{
	asked from = {NULL, NULL};
	DWORD version;
	HRESULT status;
	if (!stream || !map || !object || !control)
		return E_INVALIDARG;
	if (FAILED(status = read_all(stream, &version, sizeof(version))))
		return status;
	if (version > ATL_NUMBER)
		return E_FAIL;
	for (; map->page && SUCCEEDED(status); map++)
	{
		if (!map->name)
			continue;
		if (map->size)
		{
			void *const place = (BYTE *)object + map->offset;
			if (map->type == VT_BSTR)
			{
				BSTR text;
				if (SUCCEEDED(status = read_text(stream, &text)))
				{
					SysFreeString(*(BSTR *)place);
					*(BSTR *)place = text;
				}
			}
			else
				status = read_all(stream, place, map->size);
		}
		else
		{
			VARIANT value;
			if (SUCCEEDED(status = read_value(stream, &value)) && SUCCEEDED(status = ask(&from, control, map->interface_id)))
				status = put_property(from.object, map->id, &value);
			VariantClear(&value);
		}
	}
	done_asking(&from);
	return status;
}

HRESULT WINAPI AtlIPersistStreamInit_Save(IStream *stream, BOOL clear, const atl_property *map, void *object, IUnknown *control)
{
	const DWORD version = ATL_NUMBER;
	asked from = {NULL, NULL};
	HRESULT status;
	if (!stream || !map || !object || !control)
		return E_INVALIDARG;
	status = IStream_Write(stream, &version, sizeof(version), NULL);
	for (; map->page && SUCCEEDED(status); map++)
	{
		if (!map->name)
			continue;
		if (map->size)
		{
			const void *const place = (const BYTE *)object + map->offset;
			status = map->type == VT_BSTR ? write_text(stream, *(const BSTR *)place) : IStream_Write(stream, place, map->size, NULL);
		}
		else
		{
			VARIANT value;
			VariantInit(&value);
			if (SUCCEEDED(status = ask(&from, control, map->interface_id)) && SUCCEEDED(status = get_property(from.object, map->id, &value)))
				status = write_value(stream, &value);
			VariantClear(&value);
		}
	}
	done_asking(&from);
	return status;
}

/* A bag gives what it has: a property it lacks stays as it is. */
HRESULT WINAPI AtlIPersistPropertyBag_Load(IPropertyBag *bag, IErrorLog *log, const atl_property *map, void *object, IUnknown *control)
{
	asked from = {NULL, NULL};
	HRESULT status = S_OK;
	if (!bag || !map || !object || !control)
		return E_INVALIDARG;
	for (; map->page && SUCCEEDED(status); map++)
	{
		VARIANT value;
		VariantInit(&value);
		if (!map->name)
			continue;
		if (map->size)
		{
			void *const place = (BYTE *)object + map->offset;
			const DWORD size = plain_size(map->type);
			V_VT(&value) = map->type;
			if (map->type == VT_BSTR)
				V_BSTR(&value) = NULL;
			if (SUCCEEDED(IPropertyBag_Read(bag, map->name, &value, log)) && SUCCEEDED(VariantChangeType(&value, &value, 0, map->type)))
			{
				if (map->type == VT_BSTR)
				{
					SysFreeString(*(BSTR *)place);
					*(BSTR *)place = V_BSTR(&value);
					V_VT(&value) = VT_EMPTY;
				}
				else
					memcpy(place, &V_I1(&value), min(size, map->size));
			}
		}
		else if (SUCCEEDED(status = ask(&from, control, map->interface_id)))
		{
			/* What it is now says of which type it is to be. */
			if (FAILED(get_property(from.object, map->id, &value)))
			{
				status = E_FAIL;
				break;
			}
			if (V_VT(&value) == VT_UNKNOWN || V_VT(&value) == VT_DISPATCH)
			{
				const VARTYPE type = V_VT(&value);
				VariantClear(&value);
				V_VT(&value) = type;
				V_UNKNOWN(&value) = NULL;
			}
			if (SUCCEEDED(IPropertyBag_Read(bag, map->name, &value, log)))
				status = put_property(from.object, map->id, &value);
		}
		VariantClear(&value);
	}
	done_asking(&from);
	return status;
}

HRESULT WINAPI AtlIPersistPropertyBag_Save(IPropertyBag *bag, BOOL clear, BOOL all, const atl_property *map, void *object, IUnknown *control)
{
	asked from = {NULL, NULL};
	HRESULT status = S_OK;
	if (!bag || !map || !object || !control)
		return E_INVALIDARG;
	for (; map->page && SUCCEEDED(status); map++)
	{
		VARIANT value;
		VariantInit(&value);
		if (!map->name)
			continue;
		if (map->size)
		{
			const void *const place = (const BYTE *)object + map->offset;
			V_VT(&value) = map->type;
			if (map->type == VT_BSTR)
				V_BSTR(&value) = SysAllocString(*(const BSTR *)place);
			else
				memcpy(&V_I1(&value), place, min(plain_size(map->type), map->size));
			status = IPropertyBag_Write(bag, map->name, &value);
		}
		else if (SUCCEEDED(status = ask(&from, control, map->interface_id)) && SUCCEEDED(status = get_property(from.object, map->id, &value)))
			status = IPropertyBag_Write(bag, map->name, &value);
		VariantClear(&value);
	}
	done_asking(&from);
	return status;
}
