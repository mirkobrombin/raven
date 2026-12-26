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

static void __cdecl share(UINT *flags, UINT *chunk)
{
	UINT begin, end;
	ULONGLONG wide_begin, wide_end;
	/* Loops one after the other without a barrier. */
	for (int turn = 0; turn < 20; ++turn) {
		_vcomp_for_dynamic_init(*flags, 0, COUNT / 20 - 1, 1, *chunk);
		while (_vcomp_for_dynamic_next(&begin, &end))
			for (; begin <= end; ++begin)
				InterlockedIncrement(&hits[turn * (COUNT / 20) + begin]);
	}
	_vcomp_for_dynamic_init_i8(*flags & ~0x40u, 0x100000009, 0x100000000, 1, *chunk);
	while (_vcomp_for_dynamic_next_i8(&wide_begin, &wide_end))
		for (; wide_begin >= wide_end; --wide_begin)
			InterlockedIncrement(&owners[wide_begin - 0x100000000]);
}

static void loops(void)
{
	static const struct {
		UINT flags, chunk;
	} kinds[] = {{0x61, 1}, {0x61, 3}, {0x62, 1}, {0x62, 7}, {0x63, 1}, {0x63, 4}, {0x54, 0}};
	int order[31] = {0};
	UINT guided = 0x63;
	CHECK(split(0, 9, 1, TRUE, "0..2 3..5 6..7 8..9") && split(0, 2, 1, TRUE, "0..0 1..1 2..2 0..-1") && split(9, 0, 1, FALSE, "9..7 6..4 3..2 1..0"));
	CHECK(split(0, 100, 7, TRUE, "0..21 28..49 56..77 84..98") && split(100, 0, 7, FALSE, "100..79 72..51 44..23 16..2"));
	CHECK(split(5, 5, 1, FALSE, "5..5 5..6 5..6 5..6") && split(9, 0, -1, FALSE, "0..1 0..1 0..1 0..1"));
	CHECK(chunks(0, 9, 1, 1, "3 0..0 4 9, 2 3..3 4 9") && chunks(0, 9, 1, 3, "1 0..2 12 9, 1 9..11 12 9"));
	CHECK(chunks(0, 100, 7, 2, "2 0..7 56 98, 2 42..49 56 98") && chunks(10, 0, 1, 2, "2 10..9 -8 0, 1 4..3 -8 0"));
	CHECK(chunks(5, 5, 1, 4, "1 5..5 -77 5, 0 -77..-77 -77 -77") && chunks(10, 0, -1, 2, "0 -77..-77 -77 -77, 0 -77..-77 -77 -77"));
	_vcomp_fork(TRUE, 2, one_chunk_each, &guided, order);
	CHECK(order[0] == 14 && order[1] == 84 && order[2] == 63 && order[3] == 47 && order[4] == 35 && order[13] == 5 && order[14] == 3);
	for (UINT kind = 0; kind < sizeof kinds / sizeof *kinds; ++kind) {
		forget();
		_vcomp_fork(TRUE, 2, share, &kinds[kind].flags, &kinds[kind].chunk);
		CHECK(each_once(COUNT));
		for (int index = 0; index < 10; ++index)
			CHECK(owners[index] == 1);
	}
}

static void __cdecl in_order(UINT *flags, int *order, int *count)
{
	UINT begin, end;
	_vcomp_for_dynamic_init(*flags, 0, 99, 1, 3);
	while (_vcomp_for_dynamic_next(&begin, &end))
		for (; begin <= end; ++begin) {
			/* Not every iteration has an ordered block. */
			if (begin % 3) {
				_vcomp_ordered_begin();
				order[(*count)++] = (int)begin;
				_vcomp_ordered_end();
			}
			_vcomp_ordered_loop_end();
		}
}

static void __cdecl blocks(LONG *singles, LONG *sections, LONG *copied)
{
	int value = 0, section;
	double other[2] = {0};
	for (int turn = 0; turn < 50; ++turn)
		if (_vcomp_single_begin(1))
			InterlockedIncrement(singles);
	_vcomp_sections_init(5);
	while ((section = _vcomp_sections_next()) != -1)
		InterlockedExchangeAdd(sections, 1 << section * 4);
	for (int turn = 1; turn < 20; ++turn) {
		if (_vcomp_single_begin(1)) {
			value = turn;
			other[1] = turn + 0.5;
			_vcomp_copyprivate_broadcast(2, &value, other);
		} else {
			value = *(int *)_vcomp_copyprivate_receive();
			other[1] = ((double *)_vcomp_copyprivate_receive())[1];
			_vcomp_barrier();
		}
		if (value == turn && other[1] == turn + 0.5)
			InterlockedIncrement(copied);
		value = 0;
	}
}

static void *section_word;

static void __cdecl changes(int *counted, LONGLONG *added, double *multiplied, unsigned char *shifted, int *reduced, double *summed)
{
	const int own = omp_get_thread_num();
	for (int turn = 0; turn < 500; ++turn) {
		_vcomp_enter_critsect(&section_word);
		++*counted;
		_vcomp_leave_critsect(section_word);
		_vcomp_atomic_add_i8(added, 0x100000001);
	}
	_vcomp_atomic_mul_r8(multiplied, own + 1);
	_vcomp_atomic_shr_ui1(shifted, 1);
	_vcomp_barrier();
	_vcomp_reduction_i4(0x004, &reduced[0], own);
	_vcomp_reduction_i4(0x204, &reduced[1], own + 1);
	_vcomp_reduction_i4(0x304, &reduced[2], ~(1 << own));
	_vcomp_reduction_i4(0x404, &reduced[3], 1 << own);
	_vcomp_reduction_i4(0x504, &reduced[4], 1 << own);
	_vcomp_reduction_i4(0x604, &reduced[5], own);
	_vcomp_reduction_i4(0x704, &reduced[6], own);
	_vcomp_reduction_r8(0x048, summed, own + 0.25);
}

static void together(void)
{
	static const UINT kinds[] = {0x72, 0x71, 0x73, 0x54};
	LONG singles = 0, sections = 0, copied = 0;
	LONGLONG added = 0;
	double multiplied = 1, summed = 1;
	unsigned char shifted = 0xf0;
	int counted = 0, reduced[7] = {10, 1, -1, 0, 0, 1, 0};
	void *lock, *nested;
	for (UINT kind = 0; kind < sizeof kinds / sizeof *kinds; ++kind) {
		int order[100], count = 0;
		BOOL sorted = TRUE;
		_vcomp_fork(TRUE, 3, in_order, &kinds[kind], order, &count);
		for (int index = 0; index < count; ++index)
			sorted = sorted && order[index] == index / 2 * 3 + index % 2 + 1;
		CHECK(sorted && count == 66);
	}
	_vcomp_fork(TRUE, 3, blocks, &singles, &sections, &copied);
	CHECK(singles == 50 && sections == 0x11111 && copied == 19 * 4);
	_vcomp_fork(TRUE, 6, changes, &counted, &added, &multiplied, &shifted, reduced, &summed);
	CHECK(counted == 2000 && added == 2000 * 0x100000001ll && multiplied == 24 && shifted == 0x0f && summed == 8);
	CHECK(reduced[0] == 16 && reduced[1] == 24 && reduced[2] == ~15 && reduced[3] == 15 && reduced[4] == 15 && !reduced[5] && reduced[6] == 1);
	omp_init_lock(&lock);
	CHECK(omp_test_lock(&lock) == 1 && !omp_test_lock(&lock));
	omp_unset_lock(&lock);
	CHECK(omp_test_lock(&lock) == 1);
	omp_init_nest_lock(&nested);
	CHECK(omp_test_nest_lock(&nested) == 1 && omp_test_nest_lock(&nested) == 2);
	omp_unset_nest_lock(&nested);
	omp_unset_nest_lock(&nested);
	omp_destroy_nest_lock(&nested);
}

static void __cdecl span(int begin, int end, float scale, LONG *seen, int more, int last)
{
	if (scale == 2.5f && more == 6 && last == 7)
		for (; begin < end; ++begin)
			InterlockedIncrement(&seen[begin]);
}

static void __cdecl ends(int begin, int end, int *told)
{
	told[omp_get_thread_num() * 2] = begin;
	told[omp_get_thread_num() * 2 + 1] = end;
}

static void vectors(void)
{
	static const union {
		float value;
		int bits;
	} scale = {2.5f};
	int told[8] = {0};
	for (int shared = 0; shared < 2; ++shared) {
		forget();
		C2VectParallel(0, 777, 1, FALSE, 4, shared, span, 6, scale.bits, hits, 6, 7);
		CHECK(each_once(777));
	}
	C2VectParallel(0, 100, 16, FALSE, 4, 0, ends, 3, told);
	CHECK(told[0] == 0 && told[1] == 17 && told[2] == 32 && told[3] == 49 && told[6] == 96 && told[7] == 97);
	C2VectParallel(0, 100, 1, TRUE, 4, 0, ends, 3, told);
	CHECK(told[0] == 0 && told[1] == 25 && told[2] == 26 && told[3] == 50 && told[6] == 76 && told[7] == 100);
	C2VectParallel(100, 0, -1, FALSE, 4, 0, ends, 3, told);
	CHECK(told[0] == 100 && told[1] == 75 && told[2] == 75 && told[3] == 50 && told[6] == 25 && told[7] == 0);
}

static DWORD WINAPI elsewhere(void *context)
{
	LONG seen[4] = {0};
	DWORD ids[4];
	_vcomp_fork(TRUE, 2, who, seen, ids);
	return seen[0] == 41 && seen[3] == 41 && ids[0] == GetCurrentThreadId();
}

static void two_masters(void)
{
	HANDLE threads[3];
	for (int index = 0; index < 3; ++index)
		threads[index] = CreateThread(NULL, 0, elsewhere, NULL, 0, NULL);
	CHECK(WaitForMultipleObjects(3, threads, TRUE, 30000) == WAIT_OBJECT_0);
	for (int index = 0; index < 3; ++index) {
		DWORD code = 0;
		CHECK(GetExitCodeThread(threads[index], &code) && code == 1);
		CloseHandle(threads[index]);
	}
}

#ifdef __i386__
#define ENTRY __attribute__((force_align_arg_pointer))
#else
#define ENTRY
#endif

ENTRY void raven_entry(void)
{
	/* Names of the older runtimes for the same functions. */
	static const char *const older[] = {"vcomp.dll", "vcomp90.dll", "vcomp100.dll", "vcomp110.dll", "vcomp120.dll"};
	char text[64];
	const double start = omp_get_wtime();
	teams();
	loops();
	together();
	vectors();
	two_masters();
	for (int index = 0; index < 5; ++index) {
		const HMODULE library = LoadLibraryA(older[index]);
		CHECK(library && GetProcAddress(library, "_vcomp_fork") && GetProcAddress(library, "omp_get_wtime"));
	}
	CHECK(omp_get_wtime() > start);
	wsprintfA(text, failures ? "FAIL: %d of %d\r\n" : "%d checks passed\r\n", failures ? failures : checks, checks);
	say(text);
	ExitProcess(failures != 0);
}
