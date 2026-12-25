#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* RtlCaptureContext gives the caller's registers as they are when the call returns: its frame and stack pointers, an instruction inside
   it and the general registers, with the flags of the control, integer and segment parts, as the WinUI runtime asks it on 32 bits. There the
   instruction and the two pointers are the ones the caller itself goes back to, read through its frame. */
static __attribute__((noinline, optimize("no-omit-frame-pointer"))) int capture(void)
{
	CONTEXT context;
	volatile DWORD marker = 0x5a5a5a5a;
	RtlCaptureContext(&context);
	const ULONG_PTR frame = (ULONG_PTR)__builtin_frame_address(0), here = (ULONG_PTR)&marker;
#ifdef _WIN64
	const ULONG_PTR pointer = context.Rip, stack = context.Rsp, base = context.Rbp;
	const DWORD flags = CONTEXT_AMD64 | 0x7;
	if (!context.SegCs || !context.SegSs)
		return 6;
#else
	const ULONG_PTR pointer = context.Eip, stack = context.Esp, base = context.Ebp;
	const DWORD flags = CONTEXT_i386 | 0x7;
	if (!context.SegCs || !context.SegSs || !context.SegFs)
		return 6;
#endif
	if ((context.ContextFlags & flags) != flags)
		return 1;
#ifndef _WIN64
	void **const own = (void **)frame;
	if (base != (ULONG_PTR)own[0] || pointer != (ULONG_PTR)own[1] || stack != frame + 8)
		return 2;
	return marker == 0x5a5a5a5a && here < frame ? 0 : 7;
#endif
	if (base != frame)
		return 2;
	if (pointer <= (ULONG_PTR)capture || pointer >= (ULONG_PTR)capture + 0x200)
		return 3;
	if (stack > frame || stack + 0x1000 < frame)
		return 4;
	if (here < stack || here >= frame)
		return 5;
	return marker == 0x5a5a5a5a ? 0 : 7;
}

int raven_entry(void)
{
	return capture();
}
