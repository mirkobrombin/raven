/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dbghelp.h"
#include <psapi.h>
#include <tlhelp32.h>

/* Dumps of a process, as debuggers and crash reporters read them: a list of streams, each a table of threads, modules or pieces of
 * memory that say where in the file the rest of them is. */

/* "MDMP" as the bytes of the file have it. */
#undef MINIDUMP_SIGNATURE
#define MINIDUMP_SIGNATURE 0x504d444d

/* What the headers for programs leave out of the thread's record. */
typedef struct thread_basics {
	NTSTATUS status;
	void *teb;
	CLIENT_ID id;
	ULONG_PTR affinity;
	LONG priority, base_priority;
} thread_basics;

NTSYSAPI NTSTATUS NTAPI RtlGetVersion(RTL_OSVERSIONINFOW *version);

typedef struct dump {
	HANDLE process, file;
	DWORD id, type;
	const MINIDUMP_CALLBACK_INFORMATION *callback;
	/* Whether the program writes the dump itself, given each piece. */
	BOOL by_program, failed;
	HRESULT status;
	ULONG64 at;
	MINIDUMP_DIRECTORY streams[64];
	DWORD stream_count;
	table threads, modules, memory;
	DWORD writer;
	const CONTEXT *own;
} dump;

/* A thread and what it runs with, kept until the lists are written. */
typedef struct thread {
	MINIDUMP_THREAD out;
	HANDLE handle;
	CONTEXT context;
} thread;

static BOOL ask(dump *to, ULONG kind, MINIDUMP_CALLBACK_INPUT *in, MINIDUMP_CALLBACK_OUTPUT *out)
{
	if (!to->callback || !to->callback->CallbackRoutine)
		return FALSE;
	in->ProcessId = to->id;
	in->ProcessHandle = to->process;
	in->CallbackType = kind;
	return to->callback->CallbackRoutine(to->callback->CallbackParam, in, out);
}

static void write_at(dump *to, ULONG64 at, const void *bytes, DWORD size)
{
	DWORD done = 0;
	if (to->failed || !size)
		return;
	if (to->by_program) {
		/* The offset, the bytes and their number stand where the input's other members do. */
		struct {
			ULONG id;
			HANDLE process;
			ULONG kind;
			struct {
				HANDLE file;
				ULONG64 offset;
				const void *bytes;
				ULONG size;
			} io;
		} __attribute__((packed, aligned(4))) in = {to->id, to->process, IoWriteAllCallback, {to->file, at, bytes, size}};
		MINIDUMP_CALLBACK_INPUT whole = {0};
		MINIDUMP_CALLBACK_OUTPUT out = {.Status = S_OK};
		memcpy(&whole, &in, sizeof in);
		to->failed = !to->callback->CallbackRoutine(to->callback->CallbackParam, &whole, &out) || FAILED(out.Status);
		if (to->failed)
			SetLastError(FAILED(out.Status) ? (DWORD)out.Status : ERROR_WRITE_FAULT);
		return;
	}
	LARGE_INTEGER place = {.QuadPart = (LONGLONG)at};
	to->failed = !SetFilePointerEx(to->file, place, NULL, FILE_BEGIN) || !WriteFile(to->file, bytes, size, &done, NULL) || done != size;
}

static RVA put(dump *to, const void *bytes, DWORD size)
{
	const RVA at = (RVA)to->at;
	write_at(to, at, bytes, size);
	/* Every piece starts at a multiple of eight, with zeros in between. */
	static const BYTE zeros[8];
	to->at += size;
	const DWORD rest = (DWORD)(-(LONG64)to->at & 7);
	write_at(to, to->at, zeros, rest);
	to->at += rest;
	return at;
}

static RVA put_text(dump *to, const WCHAR *text)
{
	struct {
		ULONG32 size;
		WCHAR text[MAX_PATH];
	} string;
	copy_wide(string.text, MAX_PATH, text);
	string.size = (ULONG32)lstrlenW(string.text) * 2;
	return put(to, &string, 4 + string.size + 2);
}

static void put_stream(dump *to, DWORD type, const void *bytes, DWORD size)
{
	if (to->stream_count < ARRAYSIZE(to->streams)) {
		const RVA at = put(to, bytes, size);
		to->streams[to->stream_count++] = (MINIDUMP_DIRECTORY){type, {size, at}};
	}
}

/* A count and then the items, without a gap. */
static void put_list(dump *to, DWORD type, const table *list, DWORD size)
{
	const DWORD total = 4 + list->count * size;
	BYTE *bytes = grab(total);
	if (!bytes)
		return;
	memcpy(bytes, &list->count, 4);
	if (list->count)
		memcpy(bytes + 4, list->items, list->count * size);
	put_stream(to, type, bytes, total);
	release(bytes);
}

/* Copies memory of the process a page at a time, since some of a range may be out of reach; that part is left zero. */
static MINIDUMP_LOCATION_DESCRIPTOR copy_memory(dump *to, ULONG64 from, ULONG64 size)
{
	enum { PAGE = 4096, PART = 65536 };
	const MINIDUMP_LOCATION_DESCRIPTOR where = {(ULONG32)size, (RVA)to->at};
	BYTE *part = grab(PART);
	for (ULONG64 done = 0; part && done < size && !to->failed;) {
		DWORD wanted = size - done < PART ? (DWORD)(size - done) : PART;
		SIZE_T read = 0;
		if (!ReadProcessMemory(to->process, (const void *)(ULONG_PTR)(from + done), part, wanted, &read) || read != wanted) {
			memset(part, 0, wanted);
			for (DWORD at = 0; at < wanted;) {
				const DWORD piece = PAGE - (DWORD)((from + done + at) & (PAGE - 1)), length = piece < wanted - at ? piece : wanted - at;
				ReadProcessMemory(to->process, (const void *)(ULONG_PTR)(from + done + at), part + at, length, &read);
				at += length;
			}
		}
		write_at(to, to->at, part, wanted);
		to->at += wanted;
		done += wanted;
	}
	release(part);
	return where;
}

static MINIDUMP_LOCATION_DESCRIPTOR add_memory(dump *to, ULONG64 from, ULONG64 size)
{
	const MINIDUMP_LOCATION_DESCRIPTOR none = {0};
	/* All memory is written once, after everything else. */
	if (!size || size > 0x10000000 || (to->type & MiniDumpWithFullMemory))
		return none;
	const MINIDUMP_LOCATION_DESCRIPTOR where = copy_memory(to, from, size);
	MINIDUMP_MEMORY_DESCRIPTOR *made = append(&to->memory, sizeof *made);
	if (made)
		*made = (MINIDUMP_MEMORY_DESCRIPTOR){from, where};
	return where;
}

/* The start of the block of readable memory an address is in, and its end. */
static BOOL readable_region(const dump *of, ULONG64 address, ULONG64 *start, ULONG64 *end)
{
	MEMORY_BASIC_INFORMATION about;
	if (!VirtualQueryEx(of->process, (const void *)(ULONG_PTR)address, &about, sizeof about) || about.State != MEM_COMMIT || (about.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
		return FALSE;
	*start = (ULONG_PTR)about.BaseAddress;
	*end = *start + about.RegionSize;
	return TRUE;
}

#ifdef _WIN64
#define STACK_OF(context) ((context).Rsp)
#define PC_OF(context) ((context).Rip)
#else
#define STACK_OF(context) ((context).Esp)
#define PC_OF(context) ((context).Eip)
#endif

static void take_threads(dump *to)
{
	enum { AROUND = 128 };
	THREADENTRY32 entry = {.dwSize = sizeof entry};
	const BOOL own = to->id == GetCurrentProcessId();
	const HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	table found = {0};
	for (BOOL more = list != INVALID_HANDLE_VALUE && Thread32First(list, &entry); more; more = Thread32Next(list, &entry)) {
		MINIDUMP_CALLBACK_INPUT in = {0};
		MINIDUMP_CALLBACK_OUTPUT out = {.ThreadWriteFlags = 0x7f};
		if (entry.th32OwnerProcessID != to->id)
			continue;
		in.IncludeThread.ThreadId = entry.th32ThreadID;
		if (to->callback && !(ask(to, IncludeThreadCallback, &in, &out) || out.ThreadWriteFlags == 0x7f))
			continue;
		thread *made = append(&found, sizeof *made);
		if (made) {
			made->out.ThreadId = entry.th32ThreadID;
			made->out.Priority = (ULONG32)entry.tpBasePri;
			made->handle = OpenThread(THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME | THREAD_QUERY_INFORMATION, FALSE, entry.th32ThreadID);
		}
	}
	if (list != INVALID_HANDLE_VALUE)
		CloseHandle(list);
	thread *threads = found.items;
	/* Another process stands still until its stacks are copied. The own one's threads could hold a lock this needs, so each stops only
	 * for its registers to be read. */
	for (DWORD i = 0; i < found.count; ++i) {
		thread *one = &threads[i];
		thread_basics about;
		if (!one->handle)
			continue;
		if (NT_SUCCESS(NtQueryInformationThread(one->handle, (THREADINFOCLASS)0, &about, sizeof about, NULL)))
			one->out.Teb = (ULONG_PTR)about.teb;
		one->context.ContextFlags = CONTEXT_FULL | CONTEXT_SEGMENTS | CONTEXT_FLOATING_POINT | CONTEXT_DEBUG_REGISTERS;
		if (one->out.ThreadId == to->writer && own) {
			one->context = *to->own;
			continue;
		}
		const DWORD count = SuspendThread(one->handle);
		one->out.SuspendCount = count == (DWORD)-1 ? 0 : count;
		if (!GetThreadContext(one->handle, &one->context))
			one->context.ContextFlags = 0;
		if (own && count != (DWORD)-1)
			ResumeThread(one->handle);
	}
	for (DWORD i = 0; i < found.count; ++i) {
		thread *one = &threads[i];
		ULONG64 start = 0, end = 0;
		MINIDUMP_CALLBACK_INPUT in = {0};
		MINIDUMP_CALLBACK_OUTPUT out = {.ThreadWriteFlags = ThreadWriteThread | ThreadWriteStack | ThreadWriteContext | ThreadWriteInstructionWindow};
		NT_TIB block;
		if (one->out.Teb && ReadProcessMemory(to->process, (const void *)(ULONG_PTR)one->out.Teb, &block, sizeof block, NULL)) {
			end = (ULONG_PTR)block.StackBase;
			start = one->context.ContextFlags ? STACK_OF(one->context) : (ULONG_PTR)block.StackLimit;
			if (start >= end || start < (ULONG_PTR)block.StackLimit)
				start = (ULONG_PTR)block.StackLimit;
		}
		in.Thread.ThreadId = one->out.ThreadId;
		in.Thread.ThreadHandle = one->handle;
		in.Thread.Context = one->context;
		in.Thread.SizeOfContext = sizeof one->context;
		in.Thread.StackBase = end;
		in.Thread.StackEnd = start;
		if (to->callback && !ask(to, ThreadCallback, &in, &out))
			out.ThreadWriteFlags = 0;
		if (out.ThreadWriteFlags & ThreadWriteThread) {
			if (out.ThreadWriteFlags & ThreadWriteContext)
				one->out.ThreadContext = (MINIDUMP_LOCATION_DESCRIPTOR){sizeof one->context, put(to, &one->context, sizeof one->context)};
			if ((out.ThreadWriteFlags & ThreadWriteStack) && start < end) {
				one->out.Stack.StartOfMemoryRange = start;
				one->out.Stack.Memory = add_memory(to, start, end - start);
			}
			if ((out.ThreadWriteFlags & ThreadWriteInstructionWindow) && one->context.ContextFlags && readable_region(to, PC_OF(one->context), &start, &end)) {
				const ULONG64 pc = PC_OF(one->context), first = pc - start > AROUND ? pc - AROUND : start, last = end - pc > AROUND ? pc + AROUND : end;
				add_memory(to, first, last - first);
			}
			MINIDUMP_THREAD *made = append(&to->threads, sizeof *made);
			if (made)
				*made = one->out;
		}
	}
	for (DWORD i = 0; i < found.count; ++i)
		if (threads[i].handle) {
			if (!own)
				ResumeThread(threads[i].handle);
			CloseHandle(threads[i].handle);
		}
	release(found.items);
	put_list(to, ThreadListStream, &to->threads, sizeof(MINIDUMP_THREAD));
}

/* The fixed part of a module's version, from its resources: type 16, name 1, any language. */
static void read_version(const image *from, VS_FIXEDFILEINFO *out)
{
	const IMAGE_DATA_DIRECTORY *where = &from->directories[IMAGE_DIRECTORY_ENTRY_RESOURCE];
	DWORD at = 0;
	for (int level = 0; level < 3; ++level) {
		IMAGE_RESOURCE_DIRECTORY folder;
		IMAGE_RESOURCE_DIRECTORY_ENTRY entry;
		if (!where->VirtualAddress || !image_read(from, where->VirtualAddress + at, &folder, sizeof folder))
			return;
		const DWORD count = folder.NumberOfNamedEntries + folder.NumberOfIdEntries;
		DWORD next = 0;
		for (DWORD i = 0; i < count && !next; ++i)
			if (image_read(from, where->VirtualAddress + at + sizeof folder + i * sizeof entry, &entry, sizeof entry) && (level || entry.Name == 16))
				next = entry.OffsetToData;
		if (!next || !(next & 0x80000000) != (level == 2))
			return;
		at = next & 0x7fffffff;
	}
	IMAGE_RESOURCE_DATA_ENTRY data;
	BYTE start[128];
	if (!image_read(from, where->VirtualAddress + at, &data, sizeof data) || data.Size < 92)
		return;
	const DWORD size = data.Size < sizeof start ? data.Size : sizeof start;
	if (!image_read(from, data.OffsetToData, start, size))
		return;
	for (DWORD i = 0; i + sizeof *out <= size; i += 4) {
		DWORD signature;
		memcpy(&signature, start + i, 4);
		if (signature == 0xfeef04bd) {
			memcpy(out, start + i, sizeof *out);
			return;
		}
	}
}

static void take_modules(dump *to)
{
	HMODULE handles[1024];
	DWORD needed = 0;
	if (!K32EnumProcessModulesEx(to->process, handles, sizeof handles, &needed, LIST_MODULES_ALL))
		needed = 0;
	for (DWORD i = 0; i < needed / sizeof *handles && i < ARRAYSIZE(handles); ++i) {
		WCHAR path[MAX_PATH] = L"";
		MINIDUMP_MODULE one = {.BaseOfImage = (ULONG_PTR)handles[i]};
		MINIDUMP_CALLBACK_INPUT in = {0};
		MINIDUMP_CALLBACK_OUTPUT out = {.ModuleWriteFlags = 0x7f};
		image from = {.process = to->process, .base = one.BaseOfImage};
		BYTE record[24 + MAX_PATH];
		DWORD record_size = 0;
		in.IncludeModule.BaseOfImage = one.BaseOfImage;
		if (to->callback && !(ask(to, IncludeModuleCallback, &in, &out) || out.ModuleWriteFlags == 0x7f))
			continue;
		K32GetModuleFileNameExW(to->process, handles[i], path, MAX_PATH);
		if (image_open(&from)) {
			const IMAGE_DATA_DIRECTORY *where = &from.directories[IMAGE_DIRECTORY_ENTRY_DEBUG];
			IMAGE_DEBUG_DIRECTORY entry;
			one.SizeOfImage = from.size;
			one.CheckSum = from.checksum;
			one.TimeDateStamp = from.stamp;
			read_version(&from, &one.VersionInfo);
			for (DWORD at = 0; at + sizeof entry <= where->Size && image_read(&from, where->VirtualAddress + at, &entry, sizeof entry); at += sizeof entry)
				if (entry.Type == IMAGE_DEBUG_TYPE_CODEVIEW && entry.AddressOfRawData && !record_size) {
					const DWORD size = entry.SizeOfData < sizeof record ? entry.SizeOfData : sizeof record;
					if (image_read(&from, entry.AddressOfRawData, record, size))
						record_size = size;
				}
		}
		in.Module = (MINIDUMP_MODULE_CALLBACK){.FullPath = path, .BaseOfImage = one.BaseOfImage, .SizeOfImage = one.SizeOfImage, .CheckSum = one.CheckSum,
			.TimeDateStamp = one.TimeDateStamp, .VersionInfo = one.VersionInfo, .CvRecord = record_size ? record : NULL, .SizeOfCvRecord = record_size};
		out.ModuleWriteFlags = ModuleWriteModule | ModuleWriteMiscRecord | ModuleWriteCvRecord | (to->type & MiniDumpWithDataSegs ? ModuleWriteDataSeg : 0) |
			(to->type & MiniDumpWithCodeSegs ? ModuleWriteCodeSegs : 0);
		if (to->callback && !ask(to, ModuleCallback, &in, &out))
			out.ModuleWriteFlags = 0;
		if (!(out.ModuleWriteFlags & ModuleWriteModule))
			continue;
		one.ModuleNameRva = put_text(to, to->type & MiniDumpFilterModulePaths ? file_part(path) : path);
		if (record_size && (out.ModuleWriteFlags & ModuleWriteCvRecord))
			one.CvRecord = (MINIDUMP_LOCATION_DESCRIPTOR){record_size, put(to, record, record_size)};
		for (WORD part = 0; part < from.section_count; ++part) {
			IMAGE_SECTION_HEADER section;
			if (!image_read(&from, from.sections + part * (DWORD)sizeof section, &section, sizeof section))
				break;
			if ((section.Characteristics & IMAGE_SCN_MEM_WRITE && out.ModuleWriteFlags & ModuleWriteDataSeg) ||
				(section.Characteristics & IMAGE_SCN_MEM_EXECUTE && out.ModuleWriteFlags & ModuleWriteCodeSegs))
				add_memory(to, one.BaseOfImage + section.VirtualAddress, section.Misc.VirtualSize);
		}
		MINIDUMP_MODULE *made = append(&to->modules, sizeof *made);
		if (made)
			*made = one;
	}
	put_list(to, ModuleListStream, &to->modules, sizeof(MINIDUMP_MODULE));
}
