/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The desktop keeps wide window procedures only. A procedure that takes narrow characters is given to it behind a face that takes wide ones,
 * and a program that asks for a wide procedure through a narrow function gets a face that takes narrow ones. A face is a small piece of code
 * in memory of its own that says which one it is and goes on to face_answer. */
#include "ansi_faces.h"

/* Room for every face a program can want: they are kept for good, one for each procedure and kind. */
#define FACES 16384
#define BUCKETS 256

/* What the runtime looks for behind a procedure's address to know a face by (see procedure_face in the runtime's desktop). */
#define FACE_MARK 0x5241564e46414345ull

struct face {
	BYTE code[32];
	ULONGLONG mark;
	ULONGLONG kind;
	ULONGLONG wide;
	ULONGLONG narrow;
};

static struct face *faces;
static LONG face_count;
static struct { USHORT next; } links[FACES];
static USHORT buckets[2][BUCKETS];
static SRWLOCK face_lock = SRWLOCK_INIT;

/* The system's procedures that exist in both kinds. */
static struct { WNDPROC wide, narrow; } twins[16];
static UINT twin_count;

LRESULT CALLBACK DefDlgProcA(HWND window, UINT message, WPARAM wide, LPARAM lengthy);
LRESULT CALLBACK DefDlgProcW(HWND window, UINT message, WPARAM wide, LPARAM lengthy);

#ifdef _WIN64
void face_entry(void);
__asm__(
	".text\n"
	".globl face_entry\n"
	".def face_entry; .scl 2; .type 32; .endef\n"
	".seh_proc face_entry\n"
	"face_entry:\n"
	"	subq $0x38, %rsp\n"
	"	.seh_stackalloc 0x38\n"
	"	.seh_endprologue\n"
	"	movq %r10, 0x20(%rsp)\n"
	"	call face_answer\n"
	"	addq $0x38, %rsp\n"
	"	ret\n"
	"	.seh_endproc\n");

LRESULT face_answer(HWND window, UINT message, WPARAM wide, LPARAM lengthy, const struct face *face)
{
	return face_convert(face->kind == FACE_TAKES_WIDE, (WNDPROC)(ULONG_PTR)(face->kind == FACE_TAKES_WIDE ? face->narrow : face->wide), window, message, wide, lengthy);
}

LRESULT call_window_procedure(WNDPROC procedure, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	return procedure(window, message, wide, lengthy);
}

static void write_code(struct face *face)
{
	/* mov r10, face; mov rax, face_entry; jmp rax */
	static const BYTE shape[] = {0x49, 0xba, 0, 0, 0, 0, 0, 0, 0, 0, 0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xe0};
	CopyMemory(face->code, shape, sizeof shape);
	*(ULONGLONG *)(face->code + 2) = (ULONG_PTR)face;
	*(ULONGLONG *)(face->code + 12) = (ULONG_PTR)face_entry;
}

static void write_jump(struct face *face, WNDPROC target)
{
	static const BYTE shape[] = {0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xe0};
	CopyMemory(face->code, shape, sizeof shape);
	*(ULONGLONG *)(face->code + 2) = (ULONG_PTR)target;
}
#else
LRESULT WINAPI face_answer(const struct face *face, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	return face_convert(face->kind == FACE_TAKES_WIDE, (WNDPROC)(ULONG_PTR)(face->kind == FACE_TAKES_WIDE ? face->narrow : face->wide), window, message, wide, lengthy);
}

/* Programs have procedures that leave their arguments on the stack or change registers they should keep, which the system puts up with. */
LRESULT call_window_procedure(WNDPROC procedure, HWND window, UINT message, WPARAM wide, LPARAM lengthy);
__asm__(
	".text\n"
	".globl _call_window_procedure\n"
	"_call_window_procedure:\n"
	"	pushl %ebp\n"
	"	movl %esp, %ebp\n"
	"	pushl %edi\n"
	"	pushl %esi\n"
	"	pushl %ebx\n"
	"	subl $12, %esp\n"
	"	pushl 24(%ebp)\n"
	"	pushl 20(%ebp)\n"
	"	pushl 16(%ebp)\n"
	"	pushl 12(%ebp)\n"
	"	call *8(%ebp)\n"
	"	leal -12(%ebp), %esp\n"
	"	popl %ebx\n"
	"	popl %esi\n"
	"	popl %edi\n"
	"	popl %ebp\n"
	"	ret\n");

static void write_code(struct face *face)
{
	/* pop eax; push face; push eax; mov eax, face_answer; jmp eax */
	static const BYTE shape[] = {0x58, 0x68, 0, 0, 0, 0, 0x50, 0xb8, 0, 0, 0, 0, 0xff, 0xe0};
	CopyMemory(face->code, shape, sizeof shape);
	*(DWORD *)(face->code + 2) = (ULONG_PTR)face;
	*(DWORD *)(face->code + 8) = (ULONG_PTR)face_answer;
}

static void write_jump(struct face *face, WNDPROC target)
{
	static const BYTE shape[] = {0xb8, 0, 0, 0, 0, 0xff, 0xe0};
	CopyMemory(face->code, shape, sizeof shape);
	*(DWORD *)(face->code + 1) = (ULONG_PTR)target;
}
#endif

/* The face that begins at the address, or nothing when the procedure is one of the program's or the system's. */
static const struct face *face_at(WNDPROC procedure)
{
	const ULONG_PTR offset = (ULONG_PTR)procedure - (ULONG_PTR)faces;
	return faces && offset < (ULONG_PTR)FACES * sizeof *faces && !(offset % sizeof *faces) && (LONG)(offset / sizeof *faces) < face_count ? &faces[offset / sizeof *faces] : NULL;
}

static UINT bucket_of(WNDPROC procedure)
{
	return (UINT)((ULONG_PTR)procedure >> 4 ^ (ULONG_PTR)procedure >> 12) % BUCKETS;
}

/* The face of a kind for a procedure, made the first time it is asked for. */
static WNDPROC face_for(UINT kind, WNDPROC procedure, WNDPROC jump)
{
	const UINT bucket = bucket_of(procedure);
	WNDPROC answer = NULL;
	AcquireSRWLockExclusive(&face_lock);
	for (UINT place = buckets[kind][bucket]; place && !answer; place = links[place - 1].next)
		if ((kind == FACE_TAKES_WIDE ? faces[place - 1].narrow : faces[place - 1].wide) == (ULONG_PTR)procedure)
			answer = (WNDPROC)(void *)&faces[place - 1];
	if (!answer && !faces)
		faces = VirtualAlloc(NULL, FACES * sizeof *faces, MEM_RESERVE, PAGE_EXECUTE_READWRITE);
	if (!answer && faces && face_count < FACES) {
		struct face *const made = &faces[face_count];
		if (VirtualAlloc(made, sizeof *made, MEM_COMMIT, PAGE_EXECUTE_READWRITE)) {
			made->mark = FACE_MARK;
			made->kind = kind;
			made->wide = (ULONG_PTR)(kind == FACE_TAKES_WIDE ? jump : procedure);
			made->narrow = (ULONG_PTR)(kind == FACE_TAKES_WIDE ? procedure : NULL);
			if (jump)
				write_jump(made, jump);
			else
				write_code(made);
			FlushInstructionCache(GetCurrentProcess(), made, sizeof *made);
			links[face_count].next = buckets[kind][bucket];
			buckets[kind][bucket] = (USHORT)(face_count + 1);
			InterlockedIncrement(&face_count);
			answer = (WNDPROC)(void *)made;
		}
	}
	ReleaseSRWLockExclusive(&face_lock);
	/* Without memory the procedure itself is better than none. */
	return answer ? answer : procedure;
}

static void add_twin(WNDPROC wide, WNDPROC narrow)
{
	if (wide && narrow && twin_count < ARRAYSIZE(twins)) {
		twins[twin_count].wide = wide;
		twins[twin_count++].narrow = narrow;
	}
}

void ansi_own_procedure(WNDPROC wide)
{
	add_twin(wide, wide == DefDlgProcW ? DefDlgProcA : face_for(FACE_TAKES_NARROW, wide, NULL));
}

/* The default procedures are the runtime's: a program knows them by the addresses user32.dll gives. */
static void find_defaults(void)
{
	static LONG state;
	if (state == 2)
		return;
	if (InterlockedCompareExchange(&state, 1, 0) == 0) {
		const HMODULE user = GetModuleHandleW(L"user32.dll");
		add_twin((WNDPROC)GetProcAddress(user, "DefWindowProcW"), (WNDPROC)GetProcAddress(user, "DefWindowProcA"));
		add_twin((WNDPROC)GetProcAddress(user, "DefMDIChildProcW"), (WNDPROC)GetProcAddress(user, "DefMDIChildProcA"));
		InterlockedExchange(&state, 2);
	} else
		while (InterlockedCompareExchange(&state, 2, 2) != 2)
			SwitchToThread();
}

WNDPROC face_taking_wide(WNDPROC narrow)
{
	const struct face *const face = face_at(narrow);
	if (!narrow || face && face->kind == FACE_TAKES_WIDE)
		return narrow;
	find_defaults();
	for (UINT index = 0; index < twin_count; ++index)
		if (twins[index].narrow == narrow)
			return face_for(FACE_TAKES_WIDE, narrow, twins[index].wide);
	return face ? (WNDPROC)(ULONG_PTR)face->wide : face_for(FACE_TAKES_WIDE, narrow, NULL);
}

WNDPROC face_taking_narrow(WNDPROC wide)
{
	const struct face *const face = face_at(wide);
	if (!wide || face)
		return face && face->kind == FACE_TAKES_WIDE ? (WNDPROC)(ULONG_PTR)face->narrow : wide;
	find_defaults();
	for (UINT index = 0; index < twin_count; ++index)
		if (twins[index].wide == wide)
			return twins[index].narrow;
	return face_for(FACE_TAKES_NARROW, wide, NULL);
}

BOOL face_hides_narrow(WNDPROC procedure, BOOL *system)
{
	const struct face *const face = face_at(procedure);
	if (!face || face->kind != FACE_TAKES_WIDE)
		return FALSE;
	if (system)
		*system = face->wide != 0;
	return TRUE;
}

WNDPROC face_behind(WNDPROC procedure, BOOL narrow)
{
	const struct face *const face = face_at(procedure);
	if (!face)
		return procedure;
	if (narrow)
		return face->kind == FACE_TAKES_WIDE ? (WNDPROC)(ULONG_PTR)face->narrow : procedure;
	return face->wide ? (WNDPROC)(ULONG_PTR)face->wide : procedure;
}

WNDPROC face_marked(WNDPROC wide)
{
	find_defaults();
	for (UINT index = 0; index < twin_count; ++index)
		if (twins[index].wide == wide)
			return face_for(FACE_TAKES_WIDE, twins[index].narrow, wide);
	return NULL;
}
