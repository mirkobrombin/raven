/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The module of ATL 3, the atl.dll of Windows: one structure for the objects, the windows and the type library of a program. */
#include "atl.h"

/* Programs of ATL 2 end the structure before this, and their objects have no categories and no main function. */
#define FIRST_SIZE FIELD_OFFSET(atl_old_module, build)

static BOOL is_first(const atl_old_module *module)
{
	return module->size == FIRST_SIZE;
}

static atl_object_entry *next_object(const atl_old_module *module, atl_object_entry *entry)
{
	return is_first(module) ? (atl_object_entry *)((BYTE *)entry + FIELD_OFFSET(atl_object_entry, categories)) : entry + 1;
}

#define EACH_OBJECT(module, entry) for (entry = (module)->objects; entry && entry->clsid; entry = next_object(module, entry))

HRESULT WINAPI AtlModuleInit(atl_old_module *module, atl_object_entry *objects, HINSTANCE instance)
{
	atl_object_entry *entry;
	if (!module || module->size < FIRST_SIZE)
		return E_INVALIDARG;
	module->objects = objects;
	module->instance = module->resources = module->type_library_module = instance;
	module->locks = 0;
	module->heap = NULL;
	InitializeCriticalSection(&module->static_lock);
	InitializeCriticalSection(&module->window_lock);
	InitializeCriticalSection(&module->object_lock);
	if (is_first(module))
		return S_OK;
	module->windows = NULL;
	module->destroy_heap = TRUE;
	module->heap_mask = 0;
	module->heaps = NULL;
	module->heap_count = 0;
	module->terms = NULL;
	EACH_OBJECT(module, entry)
		if (entry->object_main)
			entry->object_main(TRUE);
	return S_OK;
}

HRESULT WINAPI AtlModuleTerm(atl_old_module *module)
{
	atl_object_entry *entry;
	if (!module)
		return E_INVALIDARG;
	if (!module->instance)
		return S_OK;
	EACH_OBJECT(module, entry)
	{
		if (ATL_CACHE(entry)->factory)
			IUnknown_Release(ATL_CACHE(entry)->factory);
		ATL_CACHE(entry)->factory = NULL;
		if (!is_first(module) && entry->object_main)
			entry->object_main(FALSE);
	}
	DeleteCriticalSection(&module->static_lock);
	DeleteCriticalSection(&module->window_lock);
	DeleteCriticalSection(&module->object_lock);
	if (!is_first(module))
	{
		/* The last added goes first, and the pointer to the list stays. */
		atl_term_entry *term = module->terms;
		while (term)
		{
			atl_term_entry *const next = term->next;
			term->function(term->argument);
			atl_free(term);
			term = next;
		}
		if (module->heap && module->destroy_heap)
			HeapDestroy(module->heap);
	}
	return S_OK;
}

HRESULT WINAPI AtlOldModuleAddTermFunc(atl_old_module *module, void (WINAPI *function)(DWORD_PTR), DWORD_PTR argument)
{
	atl_term_entry *entry;
	if (!module || is_first(module))
		return E_INVALIDARG;
	if (!(entry = atl_alloc(sizeof(*entry))))
		return E_OUTOFMEMORY;
	entry->function = function;
	entry->argument = argument;
	EnterCriticalSection(&module->static_lock);
	entry->next = module->terms;
	module->terms = entry;
	LeaveCriticalSection(&module->static_lock);
	return S_OK;
}

HRESULT WINAPI AtlModuleGetClassObject(atl_old_module *module, REFCLSID clsid, REFIID riid, void **out)
{
	atl_object_entry *entry;
	if (!module)
		return E_INVALIDARG;
	if (!module->objects)
		return CLASS_E_CLASSNOTAVAILABLE;
	if (!out)
		return E_POINTER;
	*out = NULL;
	EACH_OBJECT(module, entry)
	{
		HRESULT status = S_OK;
		if (!entry->get_class_object || !IsEqualGUID(entry->clsid, clsid))
			continue;
		EnterCriticalSection(&module->object_lock);
		if (!ATL_CACHE(entry)->factory)
			status = entry->get_class_object(entry->create_instance, &IID_IUnknown, (void **)&ATL_CACHE(entry)->factory);
		LeaveCriticalSection(&module->object_lock);
		return ATL_CACHE(entry)->factory ? IUnknown_QueryInterface(ATL_CACHE(entry)->factory, riid, out) : status;
	}
	return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI AtlModuleRegisterClassObjects(atl_old_module *module, DWORD context, DWORD flags)
{
	atl_object_entry *entry;
	HRESULT status = S_OK;
	if (!module)
		return E_INVALIDARG;
	EACH_OBJECT(module, entry)
	{
		IUnknown *factory;
		if (!entry->get_class_object)
			continue;
		if (FAILED(status = entry->get_class_object(entry->create_instance, &IID_IUnknown, (void **)&factory)))
			break;
		status = CoRegisterClassObject(entry->clsid, factory, context, flags, &ATL_CACHE(entry)->registered);
		IUnknown_Release(factory);
		if (FAILED(status))
			break;
	}
	return status;
}

HRESULT WINAPI AtlModuleRevokeClassObjects(atl_old_module *module)
{
	atl_object_entry *entry;
	HRESULT status = S_OK;
	if (!module)
		return E_INVALIDARG;
	EACH_OBJECT(module, entry)
		if (entry->get_class_object && FAILED(status = CoRevokeClassObject(ATL_CACHE(entry)->registered)))
			break;
	return status;
}

HRESULT WINAPI AtlModuleLoadTypeLib(atl_old_module *module, const WCHAR *index, BSTR *path, ITypeLib **out)
{
	return module ? AtlLoadTypeLib(module->type_library_module, index, path, out) : E_INVALIDARG;
}

HRESULT WINAPI AtlModuleRegisterTypeLib(atl_old_module *module, const WCHAR *index)
{
	return module ? atl_register_library(module->type_library_module, index) : E_INVALIDARG;
}

HRESULT WINAPI AtlModuleUnRegisterTypeLib(atl_old_module *module, const WCHAR *index)
{
	return module ? atl_unregister_library(module->type_library_module, index) : E_INVALIDARG;
}

/* An object with a description is one that programs cannot make by class: it goes to the registry only when asked for by itself. */
static HRESULT register_objects(atl_old_module *module, const CLSID *clsid, BOOL registering)
{
	atl_object_entry *entry;
	EACH_OBJECT(module, entry)
	{
		const atl_category_entry *categories;
		HRESULT status;
		if (clsid && !IsEqualGUID(entry->clsid, clsid))
			continue;
		if (!clsid && entry->description && entry->description())
			continue;
		categories = !is_first(module) && entry->categories ? entry->categories() : NULL;
		if (!registering && categories)
			AtlRegisterClassCategoriesHelper(entry->clsid, categories, FALSE);
		if (entry->update_registry && FAILED(status = entry->update_registry(registering)))
			return status;
		if (registering && categories && FAILED(status = AtlRegisterClassCategoriesHelper(entry->clsid, categories, TRUE)))
			return status;
	}
	return S_OK;
}

HRESULT WINAPI AtlModuleRegisterServer(atl_old_module *module, BOOL type_library, const CLSID *clsid)
{
	HRESULT status;
	if (!module || !module->instance)
		return E_INVALIDARG;
	status = register_objects(module, clsid, TRUE);
	return SUCCEEDED(status) && type_library ? AtlModuleRegisterTypeLib(module, NULL) : status;
}

HRESULT WINAPI AtlModuleUnregisterServerEx(atl_old_module *module, BOOL type_library, const CLSID *clsid)
{
	HRESULT status;
	if (!module || !module->instance)
		return E_INVALIDARG;
	status = register_objects(module, clsid, FALSE);
	return SUCCEEDED(status) && type_library ? AtlModuleUnRegisterTypeLib(module, NULL) : status;
}

HRESULT WINAPI AtlModuleUnregisterServer(atl_old_module *module, const CLSID *clsid)
{
	return AtlModuleUnregisterServerEx(module, FALSE, clsid);
}

HRESULT WINAPI AtlModuleUpdateRegistryFromResourceD(atl_old_module *module, const WCHAR *name, BOOL registering, const atl_replacement *map, atl_registrar *given)
{
	return module ? AtlUpdateRegistryFromResourceD(module->instance, name, registering, map, given) : E_INVALIDARG;
}

void WINAPI AtlModuleAddCreateWndData(atl_old_module *module, atl_create_data *data, void *object)
{
	data->object = object;
	data->thread = GetCurrentThreadId();
	EnterCriticalSection(&module->window_lock);
	data->next = module->windows;
	module->windows = data;
	LeaveCriticalSection(&module->window_lock);
}

void *WINAPI AtlModuleExtractCreateWndData(atl_old_module *module)
{
	atl_create_data **link;
	void *object = NULL;
	EnterCriticalSection(&module->window_lock);
	for (link = &module->windows; *link; link = &(*link)->next)
		if ((*link)->thread == GetCurrentThreadId())
		{
			object = (*link)->object;
			*link = (*link)->next;
			break;
		}
	LeaveCriticalSection(&module->window_lock);
	return object;
}

ATOM WINAPI AtlModuleRegisterWndClassInfoW(atl_old_module *module, atl_class_w *info, WNDPROC *over)
{
	ATOM atom;
	EnterCriticalSection(&module->window_lock);
	atom = atl_register_W(info, module->instance, over);
	LeaveCriticalSection(&module->window_lock);
	return atom;
}

ATOM WINAPI AtlModuleRegisterWndClassInfoA(atl_old_module *module, atl_class_a *info, WNDPROC *over)
{
	ATOM atom;
	EnterCriticalSection(&module->window_lock);
	atom = atl_register_A(info, module->instance, over);
	LeaveCriticalSection(&module->window_lock);
	return atom;
}
