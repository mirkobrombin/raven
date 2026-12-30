/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dbgeng.h"

/* The names, source lines and modules of the process looked at. */

typedef struct named {
	SYMBOL_INFO about;
	char room[MAX_SYM_NAME];
} named;

static BOOL module_at(ULONG64 address, IMAGEHLP_MODULE64 *about)
{
	about->SizeOfStruct = sizeof *about;
	return SymGetModuleInfo64(looked_at.process, address, about);
}

/* MODULE!NAME of what lies at the address or before it; the module alone where it names nothing there. */
static METHOD name_at(face *this, ULONG64 address, char *buffer, ULONG size, ULONG *needed, ULONG64 *distance)
{
	IMAGEHLP_MODULE64 module;
	if (!looked_at.ready)
		return E_UNEXPECTED;
	if (!module_at(address, &module))
		return E_FAIL;
	named *const found = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *found + sizeof module.ModuleName);
	if (!found)
		return E_OUTOFMEMORY;
	DWORD64 after = address - module.BaseOfImage;
	found->about.SizeOfStruct = sizeof found->about;
	found->about.MaxNameLen = MAX_SYM_NAME;
	const BOOL has = SymFromAddr(looked_at.process, address, &after, &found->about);
	const int length = lstrlenA(module.ModuleName);
	/* The name moves up to leave room for the module's before it. */
	char *const text = found->about.Name;
	if (has) {
		MoveMemory(text + length + 1, text, (size_t)lstrlenA(text) + 1);
		text[length] = '!';
	} else {
		after = address - module.BaseOfImage;
		text[length] = 0;
	}
	CopyMemory(text, module.ModuleName, (size_t)length);
	const HRESULT result = give_text(text, buffer, size, needed);
	if (distance)
		*distance = after;
	HeapFree(GetProcessHeap(), 0, found);
	return result;
}

static METHOD named_at(face *this, const char *name, ULONG64 *address)
{
	if (!looked_at.ready)
		return E_UNEXPECTED;
	if (!name || !address)
		return E_INVALIDARG;
	named *const found = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *found);
	if (!found)
		return E_OUTOFMEMORY;
	found->about.SizeOfStruct = sizeof found->about;
	found->about.MaxNameLen = MAX_SYM_NAME;
	const HRESULT result = SymFromName(looked_at.process, name, &found->about) ? S_OK : E_FAIL;
	if (SUCCEEDED(result))
		*address = found->about.Address;
	HeapFree(GetProcessHeap(), 0, found);
	return result;
}

static METHOD line_at(face *this, ULONG64 address, ULONG *number, char *buffer, ULONG size, ULONG *needed, ULONG64 *distance)
{
	IMAGEHLP_LINE64 line = {.SizeOfStruct = sizeof line};
	DWORD after = 0;
	if (!looked_at.ready)
		return E_UNEXPECTED;
	if (!SymGetLineFromAddr64(looked_at.process, address, &after, &line))
		return E_FAIL;
	if (number)
		*number = line.LineNumber;
	if (distance)
		*distance = after;
	return give_text(line.FileName, buffer, size, needed);
}

static METHOD at_line(face *this, ULONG number, const char *file, ULONG64 *address)
{
	IMAGEHLP_LINE64 line = {.SizeOfStruct = sizeof line};
	LONG away = 0;
	if (!looked_at.ready)
		return E_UNEXPECTED;
	if (!file || !address)
		return E_INVALIDARG;
	if (!SymGetLineFromName64(looked_at.process, NULL, file, number, &away, &line))
		return E_FAIL;
	*address = line.Address;
	return S_OK;
}

/* The modules in the order the symbols list them, looked through for one: by its place, its name, or an address it holds. */
typedef struct wanted {
	ULONG index, start;
	const char *name;
	ULONG64 address, base;
	ULONG count;
	BOOL found;
} wanted;

static BOOL CALLBACK look(const char *name, DWORD64 base, void *context)
{
	wanted *const ask = context;
	IMAGEHLP_MODULE64 about;
	const ULONG at = ask->count++;
	if (ask->found || at < ask->start)
		return TRUE;
	if (ask->name ? !lstrcmpiA(name, ask->name) : ask->address ? module_at(base, &about) && ask->address - base < about.ImageSize : at == ask->index) {
		ask->found = TRUE;
		ask->index = at;
		ask->base = base;
	}
	return TRUE;
}

static HRESULT look_for(wanted *ask)
{
	if (!looked_at.ready)
		return E_UNEXPECTED;
	SymEnumerateModules64(looked_at.process, look, ask);
	return ask->found ? S_OK : E_FAIL;
}

static METHOD module_count(face *this, ULONG *loaded, ULONG *unloaded)
{
	wanted all = {.index = DEBUG_ANY_ID};
	if (look_for(&all) == E_UNEXPECTED)
		return E_UNEXPECTED;
	if (loaded)
		*loaded = all.count;
	if (unloaded)
		*unloaded = 0;
	return S_OK;
}

static METHOD module_by_index(face *this, ULONG index, ULONG64 *base)
{
	wanted ask = {.index = index};
	const HRESULT result = base ? look_for(&ask) : E_INVALIDARG;
	if (SUCCEEDED(result))
		*base = ask.base;
	return result;
}

static HRESULT give_module(wanted *ask, ULONG *index, ULONG64 *base)
{
	const HRESULT result = look_for(ask);
	if (SUCCEEDED(result) && index)
		*index = ask->index;
	if (SUCCEEDED(result) && base)
		*base = ask->base;
	return result;
}

static METHOD module_by_name(face *this, const char *name, ULONG start, ULONG *index, ULONG64 *base)
{
	wanted ask = {.name = name, .start = start};
	return name ? give_module(&ask, index, base) : E_INVALIDARG;
}

static METHOD module_by_address(face *this, ULONG64 address, ULONG start, ULONG *index, ULONG64 *base)
{
	wanted ask = {.address = address, .start = start};
	return address ? give_module(&ask, index, base) : E_INVALIDARG;
}
