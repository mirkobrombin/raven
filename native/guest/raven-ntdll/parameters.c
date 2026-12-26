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
