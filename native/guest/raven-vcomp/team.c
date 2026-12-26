/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Teams: the threads that run a parallel region together, and how they wait for each other. A thread that starts regions keeps its helpers,
 * so that a thread of a number is the same one from region to region, as variables of a thread need. */
#include "vcomp.h"

typedef struct {
	volatile LONG turn;
	BOOL quit;
	int number;
	team *of;
} worker;

typedef struct {
	place *at;
	int wanted;                 /* for the next region alone */
	worker **workers;
	int worker_count, busy;     /* the first ones run the regions around the one that begins */
} thread;

static DWORD tls = TLS_OUT_OF_INDEXES;
static LONG processors, most, nested, dynamic;
static enum schedule set_schedule = SCHEDULE_SPLIT;
static ULONGLONG set_chunk;

static team alone = {1};

static thread *current(void)
{
	thread *self = TlsGetValue(tls);
	if (!self && (self = ALLOC(sizeof *self)))
		TlsSetValue(tls, self);
	return self;
}

place *here(void)
{
	thread *const self = current();
	if (!self->at) {
		place *const outside = ALLOC(sizeof *outside + sizeof(team));
		outside->of = (team *)(outside + 1);
		*outside->of = alone;
		for (int index = 0; index < SLOTS; ++index)
			outside->of->slots[index].number = -1;
		self->at = outside;
	}
	return self->at;
}

void wait_while(volatile LONG *value, LONG old)
{
	for (int turn = 0; processors > 1 && turn < 2000; ++turn) {
		if (*value != old)
			return;
		YieldProcessor();
	}
	while (*value == old)
		WaitOnAddress(value, &old, sizeof old, INFINITE);
}

void raise_value(volatile LONG *value)
{
	InterlockedIncrement(value);
	WakeByAddressAll((void *)value);
}

void raven_barrier(place *at)
{
	team *const of = at->of;
	const LONG phase = of->phase;
	if (at->in)
		leave_construct(at);
	if (InterlockedIncrement(&of->arrived) < of->count) {
		wait_while(&of->phase, phase);
		return;
	}
	of->arrived = 0;
	raise_value(&of->phase);
}

static void run_part(team *of, int number)
{
	thread *const self = current();
	place *const before = self->at;
	place now = {of, number};
	self->at = &now;
	self->wanted = 0;
	if (of->body)
		of->body(of->context);
	else
		raven_call(of->function, of->argument_count, of->arguments);
	if (now.in)
		leave_construct(&now);
	self->at = before;
}

static DWORD WINAPI work(void *context)
{
	worker *const self = context;
	for (LONG turn = 0;; ++turn) {
		wait_while(&self->turn, turn);
		if (self->quit)
			break;
		team *const of = self->of;
		run_part(of, self->number);
		/* The team is gone as soon as its master sees that nobody runs. */
		volatile LONG *const running = &of->running;
		if (!InterlockedDecrement(running))
			WakeByAddressAll((void *)running);
	}
	FREE(self);
	return 0;
}

/* The helpers there are, up to this many. */
static int gather(thread *self, int wanted)
{
	static LONG held;
	HMODULE own;
	if (wanted <= self->worker_count)
		return wanted;
	worker **const more = ALLOC(wanted * sizeof *more);
	if (!more)
		return self->worker_count;
	/* Helpers wait in this library's code for as long as the program runs. */
	if (!InterlockedExchange(&held, 1))
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (const WCHAR *)work, &own);
	for (int index = 0; index < self->worker_count; ++index)
		more[index] = self->workers[index];
	FREE(self->workers);
	self->workers = more;
	while (self->worker_count < wanted) {
		worker *const made = ALLOC(sizeof *made);
		const HANDLE started = made ? CreateThread(NULL, 0, work, made, 0, NULL) : NULL;
		if (!started) {
			FREE(made);
			break;
		}
		CloseHandle(started);
		more[self->worker_count++] = made;
	}
	return self->worker_count;
}

void run_team(team *what, int count, BOOL parallel)
{
	thread *const self = current();
	const BOOL inside = here()->of->inside;
	if (!count)
		count = self->wanted ? self->wanted : most;
	if (!parallel || (inside && !nested))
		count = 1;
	const int busy = self->busy, helpers = count > 1 ? gather(self, busy + count - 1) - busy : 0;
	worker **const own = self->workers + busy;
	what->count = helpers + 1;
	what->inside = inside || helpers;
	what->running = helpers;
	for (int index = 0; index < SLOTS; ++index)
		what->slots[index].number = -1;
	for (int index = 0; index < helpers; ++index) {
		own[index]->of = what;
		own[index]->number = index + 1;
		raise_value(&own[index]->turn);
	}
	self->busy = busy + helpers;
	run_part(what, 0);
	self->busy = busy;
	for (LONG left; (left = what->running);)
		wait_while(&what->running, left);
}

void __cdecl _vcomp_fork(BOOL parallel, int count, void *function, ...)
{
	va_list arguments;
	team own = {0};
	va_start(arguments, function);
	own.function = function;
	own.argument_count = count;
	own.arguments = (void **)arguments;
	run_team(&own, 0, parallel);
	va_end(arguments);
}

/* ---- waiting ---- */

void __cdecl _vcomp_barrier(void)
{
	place *const at = here();
	at->received = 0;
	raven_barrier(at);
}

/* The master waits for the others, which go on. */
void __cdecl _vcomp_master_barrier(void)
{
	place *const at = here();
	team *const of = at->of;
	++at->master_barriers;
	if (at->number) {
		raise_value(&of->signed_in);
		return;
	}
	const LONG wanted = at->master_barriers * (of->count - 1);
	for (LONG seen; (seen = of->signed_in) - wanted < 0;)
		wait_while(&of->signed_in, seen);
}

BOOL __cdecl _vcomp_master_begin(void) { return !here()->number; }
void __cdecl _vcomp_master_end(void) {}
void __cdecl _vcomp_flush(void) { MemoryBarrier(); }

/* The thread that ran a single block waits until the others have copied its values, which lie on its stack. */
void __cdecl _vcomp_copyprivate_broadcast(int count, ...)
{
	va_list values;
	place *const at = here();
	va_start(values, count);
	at->of->shared = (void **)values;
	raven_barrier(at);
	raven_barrier(at);
	va_end(values);
}

void *__cdecl _vcomp_copyprivate_receive(void)
{
	place *const at = here();
	if (!at->received)
		raven_barrier(at);
	return at->of->shared[at->received++];
}

/* ---- what programs set and ask ---- */

void __cdecl _vcomp_set_num_threads(int count)
{
	if (count > 0)
		current()->wanted = count;
}

int __cdecl _vcomp_get_thread_num(void) { return here()->number; }
int __cdecl omp_get_thread_num(void) { return here()->number; }
int __cdecl omp_get_num_threads(void) { return here()->of->count; }
int __cdecl omp_in_parallel(void) { return here()->of->inside; }
int __cdecl omp_get_num_procs(void) { return processors; }
int __cdecl omp_get_max_threads(void) { return most; }
int __cdecl omp_get_dynamic(void) { return dynamic; }
int __cdecl omp_get_nested(void) { return nested; }
void __cdecl omp_set_dynamic(int on) { dynamic = !!on; }
void __cdecl omp_set_nested(int on) { nested = !!on; }

void __cdecl omp_set_num_threads(int count)
{
	if (count > 0)
		most = count;
}

double __cdecl omp_get_wtick(void)
{
	LARGE_INTEGER rate;
	QueryPerformanceFrequency(&rate);
	return 1.0 / (double)rate.QuadPart;
}

double __cdecl omp_get_wtime(void)
{
	LARGE_INTEGER now, rate;
	QueryPerformanceCounter(&now);
	QueryPerformanceFrequency(&rate);
	return (double)now.QuadPart / (double)rate.QuadPart;
}

void default_schedule(enum schedule *kind, ULONGLONG *chunk)
{
	*kind = set_schedule;
	*chunk = set_chunk;
}

/* ---- the environment ---- */

static ULONG number_in(const WCHAR *text)
{
	ULONG value = 0;
	while (*text == ' ')
		++text;
	for (; *text >= '0' && *text <= '9' && value < 100000; ++text)
		value = value * 10 + (*text - '0');
	return value;
}

static void read_environment(void)
{
	static const struct {
		WCHAR name[8];
		enum schedule kind;
	} kinds[] = {{L"static", SCHEDULE_STATIC}, {L"dynamic", SCHEDULE_DYNAMIC}, {L"guided", SCHEDULE_GUIDED}};
	WCHAR text[64];
	if (GetEnvironmentVariableW(L"OMP_NUM_THREADS", text, 64) - 1 < 63)
		omp_set_num_threads((int)number_in(text));
	if (GetEnvironmentVariableW(L"OMP_DYNAMIC", text, 64) - 1 < 63)
		dynamic = !lstrcmpiW(text, L"true");
	if (GetEnvironmentVariableW(L"OMP_NESTED", text, 64) - 1 < 63)
		nested = !lstrcmpiW(text, L"true");
	if (GetEnvironmentVariableW(L"OMP_SCHEDULE", text, 64) - 1 >= 63)
		return;
	WCHAR *end = text;
	while (*end && *end != ',' && *end != ' ')
		++end;
	WCHAR *chunk = end;
	while (*chunk == ' ' || *chunk == ',')
		*chunk++ = 0;
	set_chunk = number_in(chunk);
	for (UINT index = 0; index < sizeof kinds / sizeof *kinds; ++index)
		if (!lstrcmpiW(text, kinds[index].name))
			set_schedule = kinds[index].kind == SCHEDULE_STATIC && !set_chunk ? SCHEDULE_SPLIT : kinds[index].kind;
}

static void forget_thread(void)
{
	thread *const self = TlsGetValue(tls);
	if (!self)
		return;
	for (int index = 0; index < self->worker_count; ++index) {
		self->workers[index]->quit = TRUE;
		raise_value(&self->workers[index]->turn);
	}
	FREE(self->workers);
	FREE(self->at);
	FREE(self);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	SYSTEM_INFO system;
	if (reason == DLL_PROCESS_ATTACH) {
		if ((tls = TlsAlloc()) == TLS_OUT_OF_INDEXES)
			return FALSE;
		GetSystemInfo(&system);
		processors = most = (LONG)system.dwNumberOfProcessors;
		read_environment();
	} else if (reason == DLL_THREAD_DETACH) {
		forget_thread();
	} else if (reason == DLL_PROCESS_DETACH && !reserved) {
		forget_thread();
		TlsFree(tls);
	}
	return TRUE;
}

/* ---- calling a function with a count of arguments known only now ---- */

#ifdef __x86_64__
/* A number with a fraction may be one of the first four, which the registers for those carry. */
__asm__(".text\n.globl raven_call\n.def raven_call; .scl 2; .type 32; .endef\n.seh_proc raven_call\nraven_call:\n"
	"	pushq %rbp\n	.seh_pushreg %rbp\n	pushq %rsi\n	.seh_pushreg %rsi\n	pushq %rdi\n	.seh_pushreg %rdi\n"
	"	movq %rsp, %rbp\n	.seh_setframe %rbp, 0\n	.seh_endprologue\n"
	"	movq %rcx, %r11\n	movq %r8, %rsi\n	movl %edx, %ecx\n"
	"	leaq 47(,%rcx,8), %rax\n	andq $-16, %rax\n	subq %rax, %rsp\n"
	"	movq %rsp, %rdi\n	rep movsq\n"
	"	movq (%rsp), %rcx\n	movq 8(%rsp), %rdx\n	movq 16(%rsp), %r8\n	movq 24(%rsp), %r9\n"
	"	movq %rcx, %xmm0\n	movq %rdx, %xmm1\n	movq %r8, %xmm2\n	movq %r9, %xmm3\n"
	"	call *%r11\n	movq %rbp, %rsp\n	popq %rdi\n	popq %rsi\n	popq %rbp\n	ret\n.seh_endproc\n");
#else
__asm__(".text\n.globl _raven_call\n.def _raven_call; .scl 2; .type 32; .endef\n_raven_call:\n"
	"	pushl %ebp\n	movl %esp, %ebp\n	pushl %esi\n	pushl %edi\n"
	"	movl 12(%ebp), %ecx\n	movl 16(%ebp), %esi\n	leal 0(,%ecx,4), %eax\n	subl %eax, %esp\n	andl $-16, %esp\n"
	"	movl %esp, %edi\n	rep movsl\n	call *8(%ebp)\n	leal -8(%ebp), %esp\n	popl %edi\n	popl %esi\n	popl %ebp\n	ret\n");
#endif
