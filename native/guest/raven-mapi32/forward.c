/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mapi32 component: each function is the one of the mail client that is installed, or else ours. */
#include <windows.h>
#include "names.h"

typedef ULONG(WINAPI *any_function)(void);

typedef struct {
	const char *name;
	any_function own;
	BOOL simple;
} record;

/* How many words of arguments a function takes is all that matters here; what they are is where it is written. */
#define WORDS_0 void
#define WORDS_1 void *
#define WORDS_2 void *, void *
#define WORDS_3 WORDS_2, void *
#define WORDS_4 WORDS_3, void *
#define WORDS_5 WORDS_4, void *
#define WORDS_6 WORDS_5, void *
#define WORDS_7 WORDS_6, void *
#define WORDS_11 WORDS_7, void *, void *, void *, void *
#define DECLARE(name, words) ULONG WINAPI own_##name(WORDS_##words);
#define NO_DECLARATION(name, words)
/* A record names the function; its entry finds out who has it and goes there with the arguments as they came. */
#define KEEP_SIMPLE(name, words) __attribute__((used)) const record record_##name = {#name, (any_function)(void *)own_##name, TRUE}; ENTRY(name, words, 0)
#define KEEP_OWN(name, words) __attribute__((used)) const record record_##name = {#name, (any_function)(void *)own_##name, FALSE}; ENTRY(name, words, 0)
#define KEEP_REFUSED(name, words) __attribute__((used)) const record record_##name = {#name, NULL, FALSE}; ENTRY(name, words, 0x80040102)
#define KEEP_NOTHING(name, words) __attribute__((used)) const record record_##name = {#name, NULL, FALSE}; ENTRY(name, words, 0)

#ifdef _WIN64
#define ENTRY(name, words, answer) \
	asm(".globl entry_" #name "\nentry_" #name ":\n\tleaq record_" #name "(%rip), %rax\n\tmovl $" #answer ", %r10d\n\tjmp enter_function\n");
/* The arguments wait in the space that the caller keeps for them. */
asm("enter_function:\n"
	"\tmovq %rcx, 8(%rsp)\n\tmovq %rdx, 16(%rsp)\n\tmovq %r8, 24(%rsp)\n\tmovq %r9, 32(%rsp)\n"
	"\tpushq %r10\n\tsubq $32, %rsp\n\tmovq %rax, %rcx\n\tcall find_function\n\taddq $32, %rsp\n\tpopq %r10\n"
	"\tmovq 8(%rsp), %rcx\n\tmovq 16(%rsp), %rdx\n\tmovq 24(%rsp), %r8\n\tmovq 32(%rsp), %r9\n"
	"\ttestq %rax, %rax\n\tjz 1f\n\tjmp *%rax\n1:\tmovl %r10d, %eax\n\tret\n");
#else
#define ENTRY(name, words, answer) \
	asm(".globl _entry_" #name "\n_entry_" #name ":\n\tpushl $_record_" #name "\n\tcall _find_function@4\n\ttestl %eax, %eax\n\tjz 1f\n\tjmp *%eax\n1:\t" \
		"xorl %edx, %edx\n\tmovl $" #answer ", %eax\n\tret $4*" #words "\n");
#endif

FUNCTIONS(DECLARE, DECLARE, NO_DECLARATION, NO_DECLARATION)
FUNCTIONS(KEEP_SIMPLE, KEEP_OWN, KEEP_REFUSED, KEEP_NOTHING)

static HINSTANCE this_library;
/* The library with the simple functions of the client, and the one with all of them. */
static HMODULE simple, extended;
static INIT_ONCE once = INIT_ONCE_STATIC_INIT;

/* One of the libraries of the client that the user or the computer has chosen: its value under Clients\Mail. */
static HMODULE load_client(const WCHAR *value)
{
	static const HKEY roots[] = {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE};
	static const WCHAR clients[] = L"Software\\Clients\\Mail";
	WCHAR key[300], name[200], path[MAX_PATH];
	HMODULE library = NULL;
	int index;
	for (index = 0; index < 2 && !library; ++index) {
		DWORD size = sizeof name;
		if (RegGetValueW(roots[index], clients, NULL, RRF_RT_REG_SZ, NULL, name, &size) || !*name)
			continue;
		wsprintfW(key, L"%s\\%s", clients, name);
		size = sizeof path;
		if (!RegGetValueW(HKEY_LOCAL_MACHINE, key, value, RRF_RT_REG_SZ, NULL, path, &size) && *path)
			library = LoadLibraryW(path);
		/* A client that names this library has none of its own. */
		if (library == this_library)
			library = NULL;
		break;
	}
	return library;
}

static BOOL CALLBACK find_client(INIT_ONCE *given, void *data, void **out)
{
	simple = load_client(L"DLLPath");
	extended = load_client(L"DLLPathEx");
	return TRUE;
}

__attribute__((used)) any_function WINAPI find_function(const record *wanted)
{
	const DWORD error = GetLastError();
	any_function found = NULL;
	InitOnceExecuteOnce(&once, find_client, NULL, NULL);
	if (wanted->simple && simple)
		found = (any_function)(void *)GetProcAddress(simple, wanted->name);
	if (!found && extended)
		found = (any_function)(void *)GetProcAddress(extended, wanted->name);
	SetLastError(error);
	return found ? found : wanted->own;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH) {
		DisableThreadLibraryCalls(instance);
		this_library = instance;
	}
	return TRUE;
}
