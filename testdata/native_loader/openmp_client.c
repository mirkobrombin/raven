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

static void __cdecl nest(LONG *total)
{
	LONG seen[4] = {0};
	DWORD ids[4];
	_vcomp_set_num_threads(3);
	_vcomp_fork(TRUE, 2, who, seen, ids);
	InterlockedExchangeAdd(total, seen[0] + seen[1] + seen[2]);
}

static void teams(void)
{
	LONG seen[4] = {0}, total = 0;
	DWORD ids[4], again[4];
	CHECK(omp_get_max_threads() == omp_get_num_procs() && omp_get_num_threads() == 1 && !omp_in_parallel() && !omp_get_thread_num());
	omp_set_num_threads(4);
	omp_set_num_threads(0);
	CHECK(omp_get_max_threads() == 4);
	_vcomp_fork(TRUE, 2, who, seen, ids);
	CHECK(seen[0] == 41 && seen[1] == 41 && seen[2] == 41 && seen[3] == 41 && ids[0] == GetCurrentThreadId() && ids[1] != ids[2] && ids[2] != ids[3]);
	/* A number stays with its thread, and so do that thread's own variables. */
	_vcomp_fork(TRUE, 2, who, seen, again);
	CHECK(ids[1] == again[1] && ids[2] == again[2] && ids[3] == again[3]);
	_vcomp_fork(FALSE, 2, who, seen, ids);
	CHECK(seen[0] == 10);
	_vcomp_set_num_threads(2);
	_vcomp_fork(TRUE, 2, who, seen, ids);
	CHECK(seen[0] == 21 && seen[1] == 21 && omp_get_max_threads() == 4);
	_vcomp_set_num_threads(2);
	_vcomp_fork(TRUE, 1, nest, &total);
	CHECK(total == 22);
	total = 0;
	omp_set_nested(1);
	_vcomp_set_num_threads(2);
	_vcomp_fork(TRUE, 1, nest, &total);
	omp_set_nested(0);
	CHECK(total == 2 * 3 * 31);
}

static void __cdecl even(int *range)
{
	const int own = omp_get_thread_num();
	_vcomp_for_static_simple_init(range[0], range[1], range[2], range[3], (UINT *)range + 4 + own * 2, (UINT *)range + 5 + own * 2);
}

static void __cdecl parts(int *asked, int *told)
{
	told += omp_get_thread_num() * 5;
	_vcomp_for_static_init(asked[0], asked[1], asked[2], asked[3], (UINT *)told, told + 1, told + 2, told + 3, told + 4);
}

static BOOL split(int first, int last, int step, BOOL up, const char *expected)
{
	int range[12] = {first, last, step, up};
	char text[128];
	_vcomp_fork(TRUE, 1, even, range);
	wsprintfA(text, "%d..%d %d..%d %d..%d %d..%d", range[4], range[5], range[6], range[7], range[8], range[9], range[10], range[11]);
	return !lstrcmpA(text, expected);
}

static BOOL chunks(int first, int last, int step, int chunk, const char *expected)
{
	int asked[4] = {first, last, step, chunk}, told[20];
	char text[256];
	for (int index = 0; index < 20; ++index)
		told[index] = -77;
	_vcomp_fork(TRUE, 2, parts, asked, told);
	wsprintfA(text, "%d %d..%d %d %d, %d %d..%d %d %d", told[0], told[1], told[2], told[3], told[4], told[15], told[16], told[17], told[18], told[19]);
	return !lstrcmpA(text, expected);
}

static void __cdecl one_chunk_each(UINT *flags, int *order)
{
	UINT begin, end;
	_vcomp_for_dynamic_init(*flags, 0, 999, 3, 5);
	/* The first thread takes them all, so that the sizes are known. */
	Sleep(omp_get_thread_num() ? 200 : 20);
	while (_vcomp_for_dynamic_next(&begin, &end)) {
		if (!omp_get_thread_num() && order[0] < 30)
			order[++order[0]] = (int)((end - begin) / 3 + 1);
	}
}
