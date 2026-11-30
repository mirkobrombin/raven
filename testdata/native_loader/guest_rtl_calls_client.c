// Calls Windows answers in user mode, which a program makes many times over: locating the parts of a context's processor state,
// telling the system the new end of a code generator's function table, and LocalAlloc, GlobalAlloc and the functions on their blocks.
// They are answered in the process and never reach the runtime, as the profile of the runtime's calls shows. The exit code names the
// first check that failed.
#include <windows.h>

NTSYSAPI VOID NTAPI RtlGrowFunctionTable(PVOID table, DWORD count);

int raven_entry(void)
{
	static CONTEXT context;
	context.ContextFlags = CONTEXT_FULL;
	for (int round = 0; round < 300; ++round) {
		DWORD length = 0;
		BYTE *legacy = LocateXStateFeature(&context, 0, &length);
		if (legacy != (BYTE *)&context.FltSave || length != 512)
			return 1;
		BYTE *vectors = LocateXStateFeature(&context, 1, &length);
		if (vectors != (BYTE *)&context.FltSave + 160 || length != 256)
			return 2;
		// A context without extended state has no place for AVX.
		if (LocateXStateFeature(&context, 2, &length))
			return 3;
		RtlGrowFunctionTable((PVOID)0x7010, (DWORD)round);
		char *fixed = LocalAlloc(LMEM_ZEROINIT, 40);
		if (!fixed || fixed[39] || LocalSize(fixed) != 40 || LocalLock(fixed) != fixed || LocalHandle(fixed) != fixed)
			return 4;
		fixed[0] = 'r';
		char *grown = LocalReAlloc(fixed, 4000, 0);
		if (!grown || grown[0] != 'r' || LocalSize(grown) != 4000 || LocalFree(grown))
			return 5;
		// A movable block keeps its handle when it moves, and its data leads back to the handle.
		HGLOBAL movable = GlobalAlloc(GMEM_MOVEABLE, 16);
		char *data = movable ? GlobalLock(movable) : NULL;
		if (!data)
			return 6;
		data[0] = 'v';
		GlobalUnlock(movable);
		if (GlobalReAlloc(movable, 9000, GMEM_MOVEABLE) != movable || GlobalSize(movable) != 9000)
			return 7;
		data = GlobalLock(movable);
		if (!data || data[0] != 'v' || GlobalHandle(data) != movable)
			return 8;
		GlobalUnlock(movable);
		// Without bytes a movable block is discarded: it keeps its handle and has nothing to lock.
		if (GlobalReAlloc(movable, 0, GMEM_MOVEABLE) != movable || GlobalLock(movable) || GetLastError() != ERROR_DISCARDED)
			return 9;
		if (GlobalFree(movable) || LocalFree((HLOCAL)0x7000) != (HLOCAL)0x7000 || GetLastError() != ERROR_INVALID_HANDLE)
			return 10;
	}
	return 0;
}
