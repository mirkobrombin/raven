// The splay and AVL generic tables of ntdll, as WinUI's composition libraries keep their objects in them: each key once, found again,
// removed, and walked in key order. The exit code names the first check that failed.
#include <windows.h>

typedef enum { order_less, order_more, order_match } order;
// Room for RTL_GENERIC_TABLE and RTL_AVL_TABLE, which are smaller than this on both widths.
typedef struct { void *slots[32]; } table_shape;

static order WINAPI compare(void *table, void *first, void *second)
{
	const int left = *(int *)first, right = *(int *)second;
	return left < right ? order_less : left > right ? order_more : order_match;
}

static void *WINAPI allocate(void *table, ULONG size) { return HeapAlloc(GetProcessHeap(), 0, size); }
static void WINAPI release(void *table, void *block) { HeapFree(GetProcessHeap(), 0, block); }
static void *native(const char *name) { return (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), name); }

static int check(const char *initialize_name, const char *insert_name, const char *lookup_name, const char *delete_name,
	const char *count_name, const char *walk_name, int base)
{
	void (WINAPI *initialize)(table_shape *, void *, void *, void *, void *) = native(initialize_name);
	void *(WINAPI *insert)(table_shape *, void *, ULONG, BOOLEAN *) = native(insert_name);
	void *(WINAPI *lookup)(table_shape *, void *) = native(lookup_name);
	BOOLEAN (WINAPI *remove)(table_shape *, void *) = native(delete_name);
	ULONG (WINAPI *count)(table_shape *) = native(count_name);
	void *(WINAPI *walk)(table_shape *, void **) = native(walk_name);
	if (!initialize || !insert || !lookup || !remove || !count || !walk)
		return base + 1;
	table_shape table;
	initialize(&table, (void *)compare, (void *)allocate, (void *)release, NULL);
	BOOLEAN created = FALSE;
	for (int value = 1; value <= 9; ++value) {
		int key = value * 7 % 10;
		if (!insert(&table, &key, sizeof key, &created) || !created)
			return base + 2;
	}
	int again = 7;
	if (*(int *)insert(&table, &again, sizeof again, &created) != 7 || created || count(&table) != 9)
		return base + 3;
	int wanted = 3;
	if (!lookup(&table, &wanted) || *(int *)lookup(&table, &wanted) != 3 || !remove(&table, &wanted) || lookup(&table, &wanted) || count(&table) != 8)
		return base + 4;
	void *restart = NULL;
	int previous = 0, seen = 0;
	for (int *entry = walk(&table, &restart); entry; entry = walk(&table, &restart), ++seen)
		if (*entry <= previous)
			return base + 5;
		else
			previous = *entry;
	return seen == 8 ? 0 : base + 6;
}

int raven_entry(void)
{
	const int splay = check("RtlInitializeGenericTable", "RtlInsertElementGenericTable", "RtlLookupElementGenericTable",
		"RtlDeleteElementGenericTable", "RtlNumberGenericTableElements", "RtlEnumerateGenericTableWithoutSplaying", 0);
	if (splay)
		return splay;
	return check("RtlInitializeGenericTableAvl", "RtlInsertElementGenericTableAvl", "RtlLookupElementGenericTableAvl",
		"RtlDeleteElementGenericTableAvl", "RtlNumberGenericTableElementsAvl", "RtlEnumerateGenericTableWithoutSplayingAvl", 10);
}
