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

static METHOD module_names(face *this, ULONG index, ULONG64 base, char *image, ULONG image_size, ULONG *image_needed, char *module,
	ULONG module_size, ULONG *module_needed, char *loaded, ULONG loaded_size, ULONG *loaded_needed)
{
	IMAGEHLP_MODULE64 about;
	wanted ask = {.index = index};
	if (index != DEBUG_ANY_ID) {
		const HRESULT found = look_for(&ask);
		if (FAILED(found))
			return found;
		base = ask.base;
	}
	if (!looked_at.ready)
		return E_UNEXPECTED;
	if (!module_at(base, &about))
		return E_FAIL;
	const HRESULT first = give_text(about.ImageName, image, image_size, image_needed);
	const HRESULT second = give_text(about.ModuleName, module, module_size, module_needed);
	const HRESULT third = give_text(about.LoadedImageName, loaded, loaded_size, loaded_needed);
	return first == S_OK && second == S_OK ? third : S_FALSE;
}

static METHOD options(face *this, ULONG *out) { return out ? *out = SymGetOptions(), S_OK : E_INVALIDARG; }
static METHOD add_options(face *this, ULONG more) { return SymSetOptions(SymGetOptions() | more), S_OK; }
static METHOD remove_options(face *this, ULONG less) { return SymSetOptions(SymGetOptions() & ~less), S_OK; }
static METHOD set_options(face *this, ULONG all) { return SymSetOptions(all), S_OK; }

static METHOD search_path(face *this, char *buffer, ULONG size, ULONG *needed)
{
	char path[4096];
	if (!looked_at.ready)
		return E_UNEXPECTED;
	return SymGetSearchPath(looked_at.process, path, sizeof path) ? give_text(path, buffer, size, needed) : last_failure();
}

static METHOD set_search_path(face *this, const char *path)
{
	return !looked_at.ready ? E_UNEXPECTED : SymSetSearchPath(looked_at.process, path) ? S_OK : last_failure();
}

/* What was loaded since is looked for, whatever the module named. */
static METHOD reload(face *this, const char *module)
{
	return !looked_at.ready ? E_UNEXPECTED : SymRefreshModuleList(looked_at.process) ? S_OK : last_failure();
}

const void *const symbol_methods[] = {
	FACE_METHODS,
	(const void *)options, (const void *)add_options, (const void *)remove_options, (const void *)set_options, (const void *)name_at,
	(const void *)named_at, NONE(GetNearNameByOffset, 8), (const void *)line_at, (const void *)at_line, (const void *)module_count,
	(const void *)module_by_index, (const void *)module_by_name, (const void *)module_by_address, (const void *)module_names,
	NONE(GetModuleParameters, 5), NONE(GetSymbolModule, 3), NONE(GetTypeName, 7), NONE(GetTypeId, 5), NONE(GetTypeSize, 5), NONE(GetFieldOffset, 6),
	NONE(GetSymbolTypeId, 4), NONE(GetOffsetTypeId, 5), NONE(ReadTypedDataVirtual, 9), NONE(WriteTypedDataVirtual, 9), NONE(OutputTypedDataVirtual, 8),
	NONE(ReadTypedDataPhysical, 9), NONE(WriteTypedDataPhysical, 9), NONE(OutputTypedDataPhysical, 8), NONE(GetScope, 5), NONE(SetScope, 6),
	NONE(ResetScope, 1), NONE(GetScopeSymbolGroup, 4), NONE(CreateSymbolGroup, 2), NONE(StartSymbolMatch, 3), NONE(GetNextSymbolMatch, 7),
	NONE(EndSymbolMatch, 3), (const void *)reload, (const void *)search_path, (const void *)set_search_path, NONE(AppendSymbolPath, 2),
	NONE(GetImagePath, 4), NONE(SetImagePath, 2), NONE(AppendImagePath, 2), NONE(GetSourcePath, 4), NONE(GetSourcePathElement, 5),
	NONE(SetSourcePath, 2), NONE(AppendSourcePath, 2), NONE(FindSourceFile, 8), NONE(GetSourceFileLineOffsets, 5),
};
