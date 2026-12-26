/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: the block of parameters a process is made with, one piece of memory with every text behind its own fields. */
#include "ntdll_private.h"

#define CURRENT_FOLDERS 32
#define NORMALIZED 1
#define FOLDER_ROOM (MAX_PATH * sizeof(WCHAR))

typedef struct {
	ULONG MaximumLength, Length, Flags, DebugFlags;
	HANDLE ConsoleHandle;
	ULONG ConsoleFlags;
	HANDLE StandardInput, StandardOutput, StandardError;
	UNICODE_STRING CurrentDirectory;
	HANDLE CurrentDirectoryHandle;
	UNICODE_STRING DllPath, ImagePathName, CommandLine;
	WCHAR *Environment;
	ULONG StartingX, StartingY, CountX, CountY, CountCharsX, CountCharsY, FillAttribute, WindowFlags, ShowWindowFlags;
	UNICODE_STRING WindowTitle, DesktopInfo, ShellInfo, RuntimeData;
	struct {
		USHORT Flags, Length;
		ULONG TimeStamp;
		ANSI_STRING DosPath;
	} CurrentDirectories[CURRENT_FOLDERS];
	SIZE_T EnvironmentSize, EnvironmentVersion;
	void *PackageDependencyData;
	ULONG ProcessGroupId, LoaderThreads;
	UNICODE_STRING RedirectionDllName, HeapPartitionName;
	void *DefaultThreadpoolCpuSetMasks;
	ULONG DefaultThreadpoolCpuSetMaskCount, DefaultThreadpoolThreadMaximum, HeapMemoryTypeMask, Reserved;
} process_parameters;

/* The start of the process block, up to the parameters the process was itself made with. */
typedef struct {
	BYTE Flags[4];
	HANDLE Mutant;
	void *ImageBaseAddress, *Ldr;
	process_parameters *ProcessParameters;
} process_block;

NATIVE(void *) RtlGetCurrentPeb(void);

static SIZE_T aligned(SIZE_T size) { return (size + sizeof(void *) - 1) & ~(sizeof(void *) - 1); }

/* The text goes to the next free place of the block, with room for a longer one if asked. */
static void put(UNICODE_STRING *target, BYTE **place, const UNICODE_STRING *source, SIZE_T room)
{
	target->Length = source->Length;
	target->MaximumLength = (USHORT)room;
	target->Buffer = room ? (WCHAR *)*place : NULL;
	if (source->Length)
		CopyMemory(*place, source->Buffer, source->Length);
	*place += aligned(room);
}

static SIZE_T room_of(const UNICODE_STRING *text) { return text->Length + sizeof(WCHAR); }

static void move(UNICODE_STRING *text, ULONG_PTR by)
{
	if (text->Buffer)
		text->Buffer = (WCHAR *)((ULONG_PTR)text->Buffer + by);
}

static void move_all(process_parameters *all, ULONG_PTR by)
{
	UNICODE_STRING *const texts[] = {&all->CurrentDirectory, &all->DllPath, &all->ImagePathName, &all->CommandLine, &all->WindowTitle, &all->DesktopInfo, &all->ShellInfo,
		&all->RuntimeData, &all->RedirectionDllName, &all->HeapPartitionName};
	for (int index = 0; index < ARRAYSIZE(texts); ++index)
		move(texts[index], by);
}

/* The places of the texts as addresses. */
NATIVE(process_parameters *) RtlNormalizeProcessParams(process_parameters *all)
{
	if (all && !(all->Flags & NORMALIZED)) {
		move_all(all, (ULONG_PTR)all);
		all->Flags |= NORMALIZED;
	}
	return all;
}

/* The places of the texts as distances from the block, which then means the same wherever it is copied. */
NATIVE(process_parameters *) RtlDeNormalizeProcessParams(process_parameters *all)
{
	if (all && all->Flags & NORMALIZED) {
		move_all(all, 0 - (ULONG_PTR)all);
		all->Flags &= ~NORMALIZED;
	}
	return all;
}

/* What isn't given comes from the process that asks, but for the texts of its window, which are then empty. */
NATIVE(NTSTATUS) RtlCreateProcessParametersEx(process_parameters **made, const UNICODE_STRING *image, const UNICODE_STRING *libraries, const UNICODE_STRING *folder,
	const UNICODE_STRING *command, WCHAR *environment, const UNICODE_STRING *title, const UNICODE_STRING *desktop, const UNICODE_STRING *shell, const UNICODE_STRING *runtime,
	ULONG flags)
{
	static const UNICODE_STRING empty = {0, sizeof(WCHAR), (WCHAR *)L""}, none = {0, 0, NULL};
	const process_parameters *const own = ((const process_block *)RtlGetCurrentPeb())->ProcessParameters;
	WCHAR current[MAX_PATH + 1];
	UNICODE_STRING here = {0, 0, current};
	if (!made || !image || flags & ~NORMALIZED)
		return STATUS_INVALID_PARAMETER;
	if (!folder) {
		DWORD length = GetCurrentDirectoryW(MAX_PATH, current);
		if (length >= MAX_PATH)
			length = 0;
		if (length && current[length - 1] != '\\')
			current[length++] = '\\';
		here.Length = (USHORT)(length * sizeof(WCHAR));
		folder = &here;
	}
	if (!libraries)
		libraries = own ? &own->DllPath : &none;
	if (!command)
		command = image;
	if (!title)
		title = &empty;
	if (!desktop)
		desktop = &empty;
	if (!shell)
		shell = &empty;
	if (!runtime)
		runtime = &none;
	const SIZE_T folder_room = max(room_of(folder), FOLDER_ROOM), runtime_room = runtime->Buffer ? room_of(runtime) : 0;
	const SIZE_T size = aligned(sizeof **made) + aligned(folder_room) + aligned(room_of(libraries)) + aligned(room_of(image)) + aligned(room_of(command)) +
		aligned(room_of(title)) + aligned(room_of(desktop)) + aligned(room_of(shell)) + aligned(runtime_room);
	process_parameters *const all = allocate(size);
	if (!all)
		return STATUS_NO_MEMORY;
	BYTE *place = (BYTE *)all + aligned(sizeof *all);
	all->MaximumLength = all->Length = (ULONG)size;
	all->Flags = NORMALIZED;
	all->Environment = environment ? environment : own ? own->Environment : NULL;
	put(&all->CurrentDirectory, &place, folder, folder_room);
	put(&all->DllPath, &place, libraries, room_of(libraries));
	put(&all->ImagePathName, &place, image, room_of(image));
	put(&all->CommandLine, &place, command, room_of(command));
	put(&all->WindowTitle, &place, title, room_of(title));
	put(&all->DesktopInfo, &place, desktop, room_of(desktop));
	put(&all->ShellInfo, &place, shell, room_of(shell));
	put(&all->RuntimeData, &place, runtime, runtime_room);
	*made = flags & NORMALIZED ? all : RtlDeNormalizeProcessParams(all);
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlCreateProcessParameters(process_parameters **made, const UNICODE_STRING *image, const UNICODE_STRING *libraries, const UNICODE_STRING *folder,
	const UNICODE_STRING *command, WCHAR *environment, const UNICODE_STRING *title, const UNICODE_STRING *desktop, const UNICODE_STRING *shell, const UNICODE_STRING *runtime)
{
	return RtlCreateProcessParametersEx(made, image, libraries, folder, command, environment, title, desktop, shell, runtime, 0);
}

NATIVE(NTSTATUS) RtlDestroyProcessParameters(process_parameters *all)
{
	release(all);
	return STATUS_SUCCESS;
}
