/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include <windows.h>
#include <imagehlp.h>
#include <dbghelp.h>

/* Symbols of a program with a program database beside it, its stack, dumps of it, and changes to image files. Returns 0, or the line of
 * the check that failed. */

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

/* In symbol_files_functions.c, which the program database describes in full. */
int described(int count);
int outer(void);
int check_stack(void);

static HANDLE process;
static BYTE room[sizeof(SYMBOL_INFO) + 256];
static SYMBOL_INFO *const found = (SYMBOL_INFO *)room;

static BOOL same(const char *left, const char *right) { return !lstrcmpA(left, right); }

static SYMBOL_INFO *empty(void)
{
	ZeroMemory(room, sizeof room);
	found->SizeOfStruct = sizeof *found;
	found->MaxNameLen = 256;
	return found;
}

static BOOL WINAPI count_symbols(PSYMBOL_INFO about, ULONG size, PVOID context)
{
	++*(int *)context;
	return TRUE;
}

static __declspec(noinline) int exports(void)
{
	DWORD64 distance = 99;
	int count = 0;
	const DWORD64 sleep = (ULONG_PTR)GetProcAddress(GetModuleHandleA("kernel32"), "Sleep");
	IMAGEHLP_MODULE64 module = {.SizeOfStruct = sizeof module};
	CHECK(SymFromAddr(process, sleep, &distance, empty()) && !distance && same(found->Name, "Sleep") && found->Address == sleep);
	CHECK(SymFromName(process, "KERNEL32!Sleep", empty()) && found->Address == sleep);
	CHECK(!SymFromName(process, "kernel32!sleep", empty()) && GetLastError() == ERROR_NOT_FOUND);
	CHECK(!SymFromName(process, "nomodule!Sleep", empty()) && GetLastError() == ERROR_MOD_NOT_FOUND);
	CHECK(!SymFromAddr(process, 16, &distance, empty()) && GetLastError() == ERROR_MOD_NOT_FOUND);
	CHECK(SymEnumSymbols(process, 0, "kernel32!CreateFile?", count_symbols, &count) && count >= 2);
	CHECK(SymGetModuleInfo64(process, sleep, &module) && !lstrcmpiA(module.ModuleName, "kernel32"));
	CHECK(SymGetModuleBase64(process, sleep) == (ULONG_PTR)GetModuleHandleA("kernel32"));
	return 0;
}

static BOOL WINAPI count_lines(PSRCCODEINFO line, PVOID context)
{
	++*(int *)context;
	return TRUE;
}

static int database(void)
{
	const DWORD64 address = (ULONG_PTR)described;
	DWORD64 distance = 0;
	DWORD line_distance = 0;
	int count = 0;
	char name[MAX_PATH];
	IMAGEHLP_LINE64 line = {.SizeOfStruct = sizeof line};
	IMAGEHLP_MODULE64 module = {.SizeOfStruct = sizeof module};
	CHECK(SymGetModuleInfo64(process, address, &module) && module.SymType == SymPdb && module.LineNumbers && module.PdbAge);
	CHECK(SymFromAddr(process, address + 3, &distance, empty()) && distance == 3 && same(found->Name, "described") && found->Size > 20);
	GetModuleFileNameA(NULL, name, sizeof name);
	int start = lstrlenA(name), end;
	while (start && name[start - 1] != '\\')
		--start;
	for (end = start; name[end] && name[end] != '.'; ++end) {}
	name[end] = 0;
	lstrcatA(name, "!described");
	CHECK(SymFromName(process, name + start, empty()) && found->Address == address);
	CHECK(SymGetLineFromAddr64(process, address + 3, &line_distance, &line) && line.LineNumber > 8 && line.LineNumber < 20);
	CHECK(SymMatchFileName(line.FileName, "symbol_files_functions.c", NULL, NULL) || SymMatchFileName(line.FileName, "functions.c", NULL, NULL));
	const DWORD number = line.LineNumber;
	CHECK(SymGetLineNext64(process, &line) && line.LineNumber > number);
	CHECK(SymEnumLines(process, module.BaseOfImage, NULL, NULL, count_lines, &count) && count >= 4);
	return 0;
}

/* Called from outer by way of innermost. */
int check_stack(void)
{
	CONTEXT context;
	STACKFRAME64 frame = {0};
	static const char *const names[] = {"check_stack", "innermost", "outer", "raven_entry"};
	/* In 32-bit code, a function that asks for its registers gets those of its caller. */
	int step = sizeof(void *) == 4;
	RtlCaptureContext(&context);
#ifdef _WIN64
	const DWORD machine = IMAGE_FILE_MACHINE_AMD64;
	frame.AddrPC.Offset = context.Rip;
	frame.AddrFrame.Offset = context.Rbp;
	frame.AddrStack.Offset = context.Rsp;
#else
	const DWORD machine = IMAGE_FILE_MACHINE_I386;
	frame.AddrPC.Offset = context.Eip;
	frame.AddrFrame.Offset = context.Ebp;
	frame.AddrStack.Offset = context.Esp;
#endif
	frame.AddrPC.Mode = frame.AddrFrame.Mode = frame.AddrStack.Mode = AddrModeFlat;
	while (step < 4 && StackWalk64(machine, process, GetCurrentThread(), &frame, &context, NULL, SymFunctionTableAccess64, SymGetModuleBase64, NULL)) {
		CHECK(SymFromAddr(process, frame.AddrPC.Offset, NULL, empty()) && same(found->Name, names[step]));
		++step;
	}
	CHECK(step == 4);
	return 0;
}

static int names(void)
{
	char text[256];
	CHECK(UnDecorateSymbolName("?get@box@@QBEHPBD@Z", text, sizeof text, UNDNAME_COMPLETE) == 51);
	CHECK(same(text, "public: int __thiscall box::get(char const *)const "));
	CHECK(UnDecorateSymbolName("?get@box@@QBEHPBD@Z", text, sizeof text, UNDNAME_NAME_ONLY) && same(text, "box::get"));
	CHECK(UnDecorateSymbolName("plain", text, sizeof text, UNDNAME_COMPLETE) == 5 && same(text, "plain"));
	CHECK(SymMatchString("kernel32", "ker*32", FALSE) && SymMatchString("abbc", "ab+c", TRUE) && !SymMatchString("ac", "ab+c", TRUE));
	return 0;
}

static int WINAPI other_thread(void *event)
{
	return (int)WaitForSingleObject(event, INFINITE);
}
