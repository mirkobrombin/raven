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
