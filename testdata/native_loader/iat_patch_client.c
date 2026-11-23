#include <windows.h>

// A program redirects one of its own imports, as SKSE does to the game it starts, then loads a library: the redirect must stay, as
// Windows leaves the import tables of the images already loaded alone.
static DWORD WINAPI redirected(void) { return 0x5e5e; }

static ULONG_PTR *slot_of(const char *library, const char *function)
{
	BYTE *base = (BYTE *)GetModuleHandleA(NULL);
	IMAGE_NT_HEADERS *headers = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
	IMAGE_IMPORT_DESCRIPTOR *import = (IMAGE_IMPORT_DESCRIPTOR *)(base +
		headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
	for (; import->Name; ++import) {
		if (lstrcmpiA((const char *)base + import->Name, library))
			continue;
		IMAGE_THUNK_DATA *name = (IMAGE_THUNK_DATA *)(base + import->OriginalFirstThunk);
		IMAGE_THUNK_DATA *address = (IMAGE_THUNK_DATA *)(base + import->FirstThunk);
		for (; name->u1.AddressOfData; ++name, ++address)
			if (!IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal) &&
				!lstrcmpA((const char *)((IMAGE_IMPORT_BY_NAME *)(base + name->u1.AddressOfData))->Name, function))
				return (ULONG_PTR *)&address->u1.Function;
	}
	return NULL;
}

int raven_entry(void)
{
	ULONG_PTR *slot = slot_of("kernel32.dll", "GetCurrentProcessId");
	DWORD old;
	if (!slot || !VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old))
		return 1;
	*slot = (ULONG_PTR)redirected;
	VirtualProtect(slot, sizeof *slot, old, &old);
	if (GetCurrentProcessId() != 0x5e5e)
		return 2;
	char path[MAX_PATH];
	DWORD length = GetModuleFileNameA(NULL, path, MAX_PATH - 32);
	while (length && path[length - 1] != '\\') --length;
	for (const char *name = "iat-patch-library.dll"; *name; ++name) path[length++] = *name;
	path[length] = 0;
	HMODULE library = LoadLibraryA(path);
	if (!library || !GetProcAddress(library, "library_value"))
		return 3;
	return GetCurrentProcessId() == 0x5e5e ? 0 : 4;
}
