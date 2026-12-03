/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Shader linking: ID3D11Module, ID3D11ModuleInstance, ID3D11FunctionLinkingGraph and ID3D11Linker.
 *
 * The objects only keep what they are given: a module its library's bytes, an instance its namespace and bindings, a graph its
 * signatures, calls and passed values, already written the way the runtime reads them. Link sends all of it to the runtime, which reads
 * the libraries and puts the program together (native/shader/link.cpp). */
#include "component.h"

/* A growing list of words and texts, and how many items it holds. */
typedef struct {
	request bytes;
	UINT count;
} list;

static void list_free(list *items)
{
	FREE(items->bytes.data);
	memset(items, 0, sizeof(*items));
}

static void put_list(request *out, const list *items)
{
	put_word(out, items->count);
	put(out, items->bytes.data, items->bytes.size);
	if (items->bytes.failed)
		out->failed = TRUE;
}

static char *copy_text(const char *text)
{
	const size_t length = text ? length_of(text) : 0;
	char *copy = ALLOC(length + 1);
	if (copy && length)
		memcpy(copy, text, length);
	return copy;
}

/* Modules: the library's bytes follow the object. */

typedef struct {
	ID3D11Module iface;
	LONG refs;
	SIZE_T size;
	BYTE *data;
} module;

typedef struct {
	ID3D11ModuleInstance iface;
	LONG refs;
	/* The library the instance binds, held; none for the instance of a graph. */
	module *library;
	char *space;
	list buffers, resources, samplers;
	/* A graph's instance: the graph as it was when the instance was made. */
	request graph;
	BOOL from_graph;
} module_instance;

static const ID3D11ModuleVtbl module_vtbl;
static const ID3D11ModuleInstanceVtbl instance_vtbl;

static HRESULT STDMETHODCALLTYPE module_query(ID3D11Module *iface, REFIID riid, void **out)
{
	if (IsEqualGUID(riid, &IID_ID3D11Module) || IsEqualGUID(riid, &IID_IUnknown)) {
		*out = iface;
		iface->lpVtbl->AddRef(iface);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE module_add_ref(ID3D11Module *iface)
{
	return (ULONG)InterlockedIncrement(&((module *)iface)->refs);
}

static ULONG STDMETHODCALLTYPE module_release(ID3D11Module *iface)
{
	const LONG refs = InterlockedDecrement(&((module *)iface)->refs);
	if (!refs)
		FREE(iface);
	return (ULONG)refs;
}

static module_instance *new_instance(const char *space)
{
	module_instance *object = ALLOC(sizeof(module_instance));
	if (!object)
		return NULL;
	object->iface.lpVtbl = (ID3D11ModuleInstanceVtbl *)&instance_vtbl;
	object->refs = 1;
	if (!(object->space = copy_text(space))) {
		FREE(object);
		return NULL;
	}
	return object;
}

static HRESULT STDMETHODCALLTYPE module_create_instance(ID3D11Module *iface, const char *space, ID3D11ModuleInstance **out)
{
	module_instance *object;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!(object = new_instance(space)))
		return E_OUTOFMEMORY;
	object->library = (module *)iface;
	iface->lpVtbl->AddRef(iface);
	*out = &object->iface;
	return S_OK;
}

static const ID3D11ModuleVtbl module_vtbl = {module_query, module_add_ref, module_release, module_create_instance};

EXPORT HRESULT WINAPI D3DLoadModule(const void *data, SIZE_T size, ID3D11Module **out)
{
	request asked = {0};
	UINT status, handle;
	module *object;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!data || size < 32 || size > 0xffffffffu)
		return E_INVALIDARG;
	put_word(&asked, MODE_LIBRARY);
	put_bytes(&asked, data, size);
	handle = send(&asked, &status, NULL);
	if (handle)
		RavenShaderRelease(handle);
	if (!handle || status != DONE)
		return E_INVALIDARG;
	if (!(object = ALLOC(sizeof(module) + size)))
		return E_OUTOFMEMORY;
	object->iface.lpVtbl = (ID3D11ModuleVtbl *)&module_vtbl;
	object->refs = 1;
	object->size = size;
	object->data = (BYTE *)(object + 1);
	memcpy(object->data, data, size);
	*out = &object->iface;
	return S_OK;
}
