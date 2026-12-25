/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Calls the OpenMP runtime of Visual C++ the way its compiler does, and expects what that runtime answers on Windows. */
#include <windows.h>

#define CHECK(condition) check(!!(condition), __LINE__)
#define COUNT 1000

void __cdecl _vcomp_fork(BOOL parallel, int count, void *function, ...);
void __cdecl _vcomp_set_num_threads(int count);
void __cdecl _vcomp_barrier(void);
void __cdecl _vcomp_for_static_simple_init(UINT first, UINT last, int step, BOOL up, UINT *begin, UINT *end);
void __cdecl _vcomp_for_static_init(int first, int last, int step, int chunk, UINT *loops, int *begin, int *end, int *next, int *last_chunk);
void __cdecl _vcomp_for_dynamic_init(UINT flags, UINT first, UINT last, int step, UINT chunk);
int __cdecl _vcomp_for_dynamic_next(UINT *begin, UINT *end);
void __cdecl _vcomp_for_dynamic_init_i8(UINT flags, ULONGLONG first, ULONGLONG last, LONGLONG step, ULONGLONG chunk);
int __cdecl _vcomp_for_dynamic_next_i8(ULONGLONG *begin, ULONGLONG *end);
void __cdecl _vcomp_ordered_begin(void);
void __cdecl _vcomp_ordered_end(void);
void __cdecl _vcomp_ordered_loop_end(void);
void __cdecl _vcomp_sections_init(int count);
int __cdecl _vcomp_sections_next(void);
int __cdecl _vcomp_single_begin(int flags);
void __cdecl _vcomp_copyprivate_broadcast(int count, ...);
void *__cdecl _vcomp_copyprivate_receive(void);
void __cdecl _vcomp_enter_critsect(void **section);
void __cdecl _vcomp_leave_critsect(void *section);
void __cdecl _vcomp_atomic_add_i8(LONGLONG *target, LONGLONG given);
void __cdecl _vcomp_atomic_mul_r8(double *target, double given);
void __cdecl _vcomp_atomic_shr_ui1(unsigned char *target, UINT given);
void __cdecl _vcomp_reduction_i4(UINT flags, int *target, int given);
void __cdecl _vcomp_reduction_r8(UINT flags, double *target, double given);
void __cdecl C2VectParallel(int first, int last, int step, BOOL inclusive, int threads, int shared, void *function, int count, ...);
int __cdecl omp_get_thread_num(void);
int __cdecl omp_get_num_threads(void);
int __cdecl omp_get_max_threads(void);
int __cdecl omp_get_num_procs(void);
int __cdecl omp_in_parallel(void);
void __cdecl omp_set_num_threads(int count);
void __cdecl omp_set_nested(int on);
void __cdecl omp_init_lock(void **lock);
int __cdecl omp_test_lock(void **lock);
void __cdecl omp_unset_lock(void **lock);
void __cdecl omp_init_nest_lock(void **lock);
int __cdecl omp_test_nest_lock(void **lock);
void __cdecl omp_unset_nest_lock(void **lock);
void __cdecl omp_destroy_nest_lock(void **lock);
double __cdecl omp_get_wtime(void);

static int checks, failures;
static LONG hits[COUNT], owners[COUNT];

static void say(const char *text)
{
	DWORD done;
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, lstrlenA(text), &done, NULL);
}

static BOOL check(BOOL fine, int line)
{
	char text[64];
	++checks;
	if (!fine) {
		++failures;
		wsprintfA(text, "FAIL at line %d\r\n", line);
		say(text);
	}
	return fine;
}

static void forget(void)
{
	for (int index = 0; index < COUNT; ++index)
		hits[index] = owners[index] = 0;
}

/* Whether every iteration ran once. */
static BOOL each_once(int count)
{
	for (int index = 0; index < COUNT; ++index)
		if (hits[index] != (index < count))
			return FALSE;
	return TRUE;
}

static void __cdecl who(LONG *seen, DWORD *ids)
{
	const int own = omp_get_thread_num();
	seen[own] = omp_get_num_threads() * 10 + omp_in_parallel();
	ids[own] = GetCurrentThreadId();
}
