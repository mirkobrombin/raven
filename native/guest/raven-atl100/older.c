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
