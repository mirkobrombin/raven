#include <windows.h>
#include <dbghelp.h>

// dbghelp's symbol handler as far as walking a stack needs it (Dart starts one for its crash reports): the options are kept, the
// handler starts and ends, and a code address gives its function table entry and the base of its module. Returns 0, or the number of
// the check that failed.
int raven_entry(void)
{
	if (SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS) != (SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS) ||
		SymGetOptions() != (SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS))
		return 1;
	HANDLE process = GetCurrentProcess();
	if (!SymInitialize(process, NULL, TRUE))
		return 2;
	const DWORD64 code = (DWORD64)(ULONG_PTR)raven_entry;
	const RUNTIME_FUNCTION *function = SymFunctionTableAccess64(process, code);
	const DWORD64 base = SymGetModuleBase64(process, code);
	if (base != (DWORD64)(ULONG_PTR)GetModuleHandleW(NULL))
		return 3;
	if (!function || base + function->BeginAddress > code || base + function->EndAddress <= code)
		return 4;
	// The search path starts as "." without one given, and is kept as set; Java's runtime reads it and adds its own folders.
	char path[MAX_PATH];
	if (!SymGetSearchPath(process, path, sizeof(path)) || lstrcmpA(path, ".") != 0)
		return 8;
	if (!SymSetSearchPath(process, "C:\\symbols;.") || !SymGetSearchPath(process, path, sizeof(path)) || lstrcmpA(path, "C:\\symbols;.") != 0)
		return 9;
	// A base where a module is already known gives nothing, and no error; and a plain name undecorates to itself.
	if (SymLoadModule64(process, NULL, "raven.dll", NULL, base, 0) || GetLastError() != ERROR_SUCCESS)
		return 10;
	char plain[32];
	if (UnDecorateSymbolName("raven_entry", plain, sizeof(plain), UNDNAME_COMPLETE) != 11 || lstrcmpA(plain, "raven_entry") != 0)
		return 11;
	// Without symbol files no address has a symbol or a line; the calls answer so instead of stopping the program.
	char room[sizeof(IMAGEHLP_SYMBOL64) + 64] = {0};
	IMAGEHLP_SYMBOL64 *symbol = (IMAGEHLP_SYMBOL64 *)room;
	symbol->SizeOfStruct = sizeof(IMAGEHLP_SYMBOL64);
	symbol->MaxNameLength = 64;
	DWORD64 displacement = 0;
	DWORD line_displacement = 0;
	IMAGEHLP_LINE64 line = {sizeof(line)};
	if (SymGetSymFromAddr64(process, code, &displacement, symbol) || SymGetLineFromAddr64(process, code, &line_displacement, &line))
		return 12;
	if (!SymCleanup(process))
		return 5;
	// The library's version, as programs that load dbghelp check it before they use it.
	const API_VERSION *version = ImagehlpApiVersion();
	if (!version || version->MajorVersion != 4 || version->MinorVersion != 0 || version->Revision != 2)
		return 6;
	API_VERSION asked = {0};
	if (ImagehlpApiVersionEx(&asked) != &asked || asked.MajorVersion != 4 || asked.Revision != 2 || ImagehlpApiVersionEx(NULL))
		return 7;
	return 0;
}
