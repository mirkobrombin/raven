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

static int dumps(void)
{
	void *stream;
	ULONG size;
	MINIDUMP_DIRECTORY *directory;
	static const char comment[] = "a comment";
	EXCEPTION_RECORD record = {.ExceptionCode = 0xe0000001, .ExceptionAddress = dumps};
	CONTEXT context;
	RtlCaptureContext(&context);
	EXCEPTION_POINTERS pointers = {&record, &context};
	MINIDUMP_EXCEPTION_INFORMATION exception = {GetCurrentThreadId(), &pointers, FALSE};
	MINIDUMP_USER_STREAM own = {CommentStreamA, sizeof comment, (void *)comment};
	MINIDUMP_USER_STREAM_INFORMATION streams = {1, &own};
	const HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL);
	const HANDLE thread = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)(void *)other_thread, event, 0, NULL);
	const HANDLE file = CreateFileA("symbol-files.dmp", GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
	CHECK(thread && file != INVALID_HANDLE_VALUE);
	CHECK(MiniDumpWriteDump(process, GetCurrentProcessId(), file, MiniDumpNormal, &exception, &streams, NULL));
	const HANDLE map = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, NULL);
	BYTE *view = MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0);
	CHECK(view && ((MINIDUMP_HEADER *)view)->Signature == 0x504d444d);
	CHECK(MiniDumpReadDumpStream(view, SystemInfoStream, &directory, &stream, &size) && size >= sizeof(MINIDUMP_SYSTEM_INFO));
	CHECK(((MINIDUMP_SYSTEM_INFO *)stream)->MajorVersion == 10);
	CHECK(MiniDumpReadDumpStream(view, ThreadListStream, &directory, &stream, &size));
	const MINIDUMP_THREAD_LIST *threads = stream;
	int seen = 0;
	CHECK(threads->NumberOfThreads >= 2);
	for (ULONG i = 0; i < threads->NumberOfThreads; ++i) {
		const MINIDUMP_THREAD *one = &threads->Threads[i];
		CHECK(one->Teb && one->ThreadContext.DataSize >= sizeof(CONTEXT) && one->Stack.Memory.DataSize);
		seen += one->ThreadId == GetCurrentThreadId() && one->Teb == (ULONG_PTR)NtCurrentTeb();
	}
	CHECK(seen == 1);
	CHECK(MiniDumpReadDumpStream(view, ModuleListStream, &directory, &stream, &size));
	const MINIDUMP_MODULE_LIST *modules = stream;
	seen = 0;
	for (ULONG i = 0; i < modules->NumberOfModules; ++i) {
		const MINIDUMP_MODULE *one = &modules->Modules[i];
		const MINIDUMP_STRING *name = (const void *)(view + one->ModuleNameRva);
		WCHAR path[MAX_PATH];
		if (one->BaseOfImage != (ULONG_PTR)GetModuleHandleW(NULL))
			continue;
		GetModuleFileNameW(NULL, path, MAX_PATH);
		seen += !lstrcmpiW(name->Buffer, path) && name->Length == (ULONG)lstrlenW(path) * 2 && one->CvRecord.DataSize > 24;
	}
	CHECK(seen == 1);
	CHECK(MiniDumpReadDumpStream(view, ExceptionStream, &directory, &stream, &size));
	const MINIDUMP_EXCEPTION_STREAM *raised = stream;
	CHECK(raised->ThreadId == GetCurrentThreadId() && raised->ExceptionRecord.ExceptionCode == 0xe0000001);
	CHECK(MiniDumpReadDumpStream(view, CommentStreamA, &directory, &stream, &size) && size == sizeof comment && same(stream, comment));
	CHECK(MiniDumpReadDumpStream(view, MemoryListStream, &directory, &stream, &size) && ((MINIDUMP_MEMORY_LIST *)stream)->NumberOfMemoryRanges >= 2);
	CHECK(!MiniDumpReadDumpStream(view, 77, &directory, &stream, &size) && GetLastError() == ERROR_NOT_FOUND);
	UnmapViewOfFile(view);
	CloseHandle(map);
	CloseHandle(file);
	SetEvent(event);
	CHECK(WaitForSingleObject(thread, 5000) == WAIT_OBJECT_0);
	return 0;
}

static BOOL WINAPI add_length(DIGEST_HANDLE context, PBYTE bytes, DWORD size)
{
	*(DWORD *)context += size;
	return TRUE;
}

static int images(void)
{
	static struct {
		WIN_CERTIFICATE header;
		BYTE rest[20];
	} certificate = {{8 + 16, WIN_CERT_REVISION_2_0, WIN_CERT_TYPE_PKCS_SIGNED_DATA}}, back;
	static const char copy[] = "symbol-files-copy.exe";
	char path[MAX_PATH];
	LOADED_IMAGE image;
	DWORD stored = 0, computed = 0, count = 9, index = 9, size = sizeof back, covered = 0;
	ULONG old_size, new_size;
	ULONG64 old_base, base = 0x30000000;
	GetModuleFileNameA(NULL, path, MAX_PATH);
	CHECK(CopyFileA(path, copy, FALSE));
	CHECK(MapAndLoad(copy, NULL, &image, FALSE, TRUE) && image.FileHeader->Signature == IMAGE_NT_SIGNATURE && image.NumberOfSections);
	CHECK(image.fReadOnly && image.Sections[0].VirtualAddress && UnMapAndLoad(&image));
	CHECK(MapFileAndCheckSumA(copy, &stored, &computed) == CHECKSUM_SUCCESS && stored == computed && computed);
	HANDLE file = CreateFileA(copy, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
	const DWORD before = GetFileSize(file, NULL);
	CHECK(ImageEnumerateCertificates(file, CERT_SECTION_TYPE_ANY, &count, NULL, 0) && !count);
	BYTE *const signature = (BYTE *)&certificate + FIELD_OFFSET(WIN_CERTIFICATE, bCertificate);
	for (int i = 0; i < 16; ++i)
		signature[i] = (BYTE)(i + 1);
	CHECK(ImageAddCertificate(file, &certificate.header, &index) && !index);
	CHECK(ImageEnumerateCertificates(file, CERT_SECTION_TYPE_ANY, &count, NULL, 0) && count == 1);
	CHECK(ImageGetCertificateData(file, 0, &back.header, &size) && size == sizeof back && back.header.dwLength == 24 && ((BYTE *)&back)[23] == 16);
	CHECK(ImageGetDigestStream(file, 0, add_length, &covered) && covered && covered < before);
	CHECK(ImageRemoveCertificate(file, 0) && ImageEnumerateCertificates(file, CERT_SECTION_TYPE_ANY, &count, NULL, 0) && !count);
	CloseHandle(file);
	CHECK(MapFileAndCheckSumA(copy, &stored, &computed) == CHECKSUM_SUCCESS && stored == computed);
	/* The toolchain has no import of it for 32 bits. */
	BOOL (WINAPI *const rebase)(PCSTR, PCSTR, BOOL, BOOL, BOOL, ULONG, ULONG *, ULONG64 *, ULONG *, ULONG64 *, ULONG) =
		(void *)GetProcAddress(GetModuleHandleA("imagehlp"), "ReBaseImage64");
	CHECK(rebase && rebase(copy, NULL, FALSE, FALSE, FALSE, 0, &old_size, &old_base, &new_size, &base, 0) && new_size == (old_size + 0xffff) / 0x10000 * 0x10000);
	CHECK(DeleteFileA(copy));
	CHECK(!ImageLoad("no-such-library.dll", NULL) && GetLastError() == ERROR_FILE_NOT_FOUND);
	return 0;
}

int raven_entry(void)
{
	process = GetCurrentProcess();
	SymSetOptions(SYMOPT_UNDNAME | SYMOPT_LOAD_LINES);
	if (!SymInitialize(process, NULL, TRUE))
		return __LINE__;
	int line = exports();
	if (!line) line = database();
	if (!line) line = outer();
	if (!line) line = names();
	if (!line) line = dumps();
	if (!line) line = images();
	SymCleanup(process);
	return line;
}
