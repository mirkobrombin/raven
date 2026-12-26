/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The trees, bitmaps, sums and extended processor contexts that ntdll.dll keeps for the programs that call it themselves. */
#include <windows.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "native_structures_answers.inc"
#endif

typedef LONG NTSTATUS;
static HMODULE library;
#define NATIVE(result, name, arguments) result (NTAPI *const name) arguments = (void *)GetProcAddress(library, #name)
#define HAS(name) (name ? TRUE : (note("no " #name "\n"), FALSE))

static UINT random_state = 12345;
static UINT any(UINT limit)
{
	random_state = random_state * 1103515245 + 12345;
	return (random_state >> 16) % limit;
}

enum { NODES = 64 };

/* Splay trees: a root is its own parent. */
typedef struct links { struct links *parent, *left, *right; } links;
static links nodes[NODES];
static int number(const links *node) { return node ? (int)(node - nodes) : -1; }
static UINT shape(const links *node, UINT sum)
{
	sum = (sum ^ (UINT)(number(node) + 1)) * 16777619u;
	if (!node)
		return sum;
	sum = (sum ^ (UINT)number(node->parent)) * 16777619u;
	return shape(node->right, shape(node->left, sum));
}

static links *add(links *root, int index)
{
	links *const node = &nodes[index];
	node->left = node->right = NULL;
	if (!root)
		return node->parent = node;
	links *at = root;
	for (;;) {
		links **const next = node < at ? &at->left : &at->right;
		if (!*next) {
			*next = node;
			node->parent = at;
			return root;
		}
		at = *next;
	}
}

static void splay_trees(void)
{
	NATIVE(links *, RtlSplay, (links *));
	NATIVE(links *, RtlDelete, (links *));
	NATIVE(void, RtlDeleteNoSplay, (links *, links **));
	NATIVE(links *, RtlSubtreeSuccessor, (links *));
	NATIVE(links *, RtlSubtreePredecessor, (links *));
	NATIVE(links *, RtlRealSuccessor, (links *));
	NATIVE(links *, RtlRealPredecessor, (links *));
	if (!HAS(RtlSplay) || !HAS(RtlDelete) || !HAS(RtlDeleteNoSplay) || !HAS(RtlSubtreeSuccessor) || !HAS(RtlSubtreePredecessor) || !HAS(RtlRealSuccessor) || !HAS(RtlRealPredecessor))
		return;
	for (int kind = 0; kind < 2; ++kind) {
		links *root = NULL;
		BOOL in[NODES] = {0};
		for (int step = 0; step < 400; ++step) {
			const int index = (int)any(NODES);
			if (!in[index]) {
				root = add(root, index);
				if (kind == 0)
					root = RtlSplay(&nodes[index]);
			} else if (any(3)) {
				root = RtlSplay(&nodes[index]);
				in[index] = FALSE;
			} else if (kind == 0) {
				root = RtlDelete(&nodes[index]);
			} else {
				RtlDeleteNoSplay(&nodes[index], &root);
			}
			in[index] = !in[index];
			note("splay %d", kind);
			note(" %d", step);
			note(": %d", index);
			note(" root %d", number(root));
			note(" %x", shape(root, 2166136261u));
			note("\n");
		}
		for (int index = 0; index < NODES; ++index)
			if (in[index])
				{
					note("around %d", index);
					note(": %d", number(RtlSubtreePredecessor(&nodes[index])));
					note(" %d", number(RtlSubtreeSuccessor(&nodes[index])));
					note(" %d", number(RtlRealPredecessor(&nodes[index])));
					note(" %d", number(RtlRealSuccessor(&nodes[index])));
					note("\n");
				}
	}
}

/* Red and black trees: the color is the lowest bit of the parent. */
typedef struct balanced { struct balanced *children[2]; ULONG_PTR parent; } balanced;
typedef struct { balanced *root, *least; } balanced_tree;
static balanced leaves[NODES];
static int leaf(ULONG_PTR value) { balanced *const node = (balanced *)(value & ~(ULONG_PTR)3); return node ? (int)(node - leaves) : -1; }
static UINT balanced_shape(const balanced *node, UINT sum)
{
	sum = (sum ^ (UINT)(leaf((ULONG_PTR)node) + 1)) * 16777619u;
	if (!node)
		return sum;
	sum = (sum ^ (UINT)leaf(node->parent)) * 16777619u;
	sum = (sum ^ (UINT)(node->parent & 3)) * 16777619u;
	return balanced_shape(node->children[1], balanced_shape(node->children[0], sum));
}

static void balanced_trees(const char *title, const char *insert_name, const char *remove_name)
{
	void (NTAPI *const insert)(balanced_tree *, balanced *, BOOLEAN, balanced *) = (void *)GetProcAddress(library, insert_name);
	void (NTAPI *const erase)(balanced_tree *, balanced *) = (void *)GetProcAddress(library, remove_name);
	balanced_tree tree = {NULL, NULL};
	BOOL in[NODES] = {0};
	if (!insert || !erase) {
		note("no %s\n", insert_name);
		return;
	}
	for (int step = 0; step < 600; ++step) {
		const int index = (int)any(NODES);
		balanced *const node = &leaves[index];
		if (in[index])
			erase(&tree, node);
		else {
			balanced *at = tree.root, *parent = NULL;
			BOOLEAN right = FALSE;
			while (at) {
				parent = at;
				right = node > at;
				at = at->children[right];
			}
			insert(&tree, parent, right, node);
		}
		in[index] = !in[index];
		note("%s", title);
		note(" %d", step);
		note(": %d", index);
		note(" root %d", leaf((ULONG_PTR)tree.root));
		note(" least %d", leaf((ULONG_PTR)tree.least));
		note(" %x", balanced_shape(tree.root, 2166136261u));
		note("\n");
	}
}

static void sums(void)
{
	NATIVE(ULONG, RtlCrc32, (const void *, SIZE_T, ULONG));
	NATIVE(ULONGLONG, RtlCrc64, (const void *, SIZE_T, ULONGLONG));
	NATIVE(ULONG, RtlComputeCrc32, (ULONG, const void *, ULONG));
	NATIVE(BOOLEAN, RtlIsZeroMemory, (const void *, SIZE_T));
	static const char text[] = "123456789 and some more of it";
	static BYTE zeros[40];
	for (int size = 0; size < (int)sizeof text; size += 9)
		for (int start = 0; start < 3; ++start) {
			const ULONG first = start == 1 ? 0xffffffff : start;
			const ULONGLONG wide = RtlCrc64 ? RtlCrc64(text, size, start == 1 ? ~0ull : (ULONGLONG)start) : 0;
			note("sum %d", size);
			note(" %d", start);
			note(": %x", RtlCrc32 ? RtlCrc32(text, size, first) : 0);
			note(" %x%08x", (UINT)(wide >> 32), (UINT)wide);
			note(" %x\n", RtlComputeCrc32 ? RtlComputeCrc32(first, text, size) : 0);
		}
	if (HAS(RtlIsZeroMemory))
		for (int size = 0; size <= 40; size += 5) {
			zeros[37] = 0;
			note("zero %d", size);
			note(": %d", RtlIsZeroMemory(zeros, size));
			zeros[37] = 1;
			note(" %d\n", RtlIsZeroMemory(zeros + 1, size > 1 ? size - 1 : 0));
		}
}

/* The states of the processor that a context may carry. The machine's own are masked, so that every machine gives the same lines. */
static BYTE __attribute__((aligned(64))) room[2][8192];
static void show_status(const char *title, NTSTATUS status) { note("%s %x", title, status); }

static void contexts(void)
{
	NATIVE(NTSTATUS, RtlGetExtendedContextLength, (ULONG, ULONG *));
	NATIVE(NTSTATUS, RtlGetExtendedContextLength2, (ULONG, ULONG *, ULONGLONG));
	NATIVE(NTSTATUS, RtlInitializeExtendedContext, (void *, ULONG, LONG **));
	NATIVE(NTSTATUS, RtlInitializeExtendedContext2, (void *, ULONG, LONG **, ULONGLONG));
	NATIVE(void *, RtlLocateLegacyContext, (LONG *, ULONG *));
	NATIVE(void *, RtlLocateExtendedFeature, (LONG *, ULONG, ULONG *));
	NATIVE(ULONGLONG, RtlGetExtendedFeaturesMask, (LONG *));
	NATIVE(void, RtlSetExtendedFeaturesMask, (LONG *, ULONGLONG));
	NATIVE(ULONGLONG, RtlGetEnabledExtendedFeatures, (ULONGLONG));
	NATIVE(NTSTATUS, RtlCopyExtendedContext, (LONG *, ULONG, LONG *));
	NATIVE(NTSTATUS, RtlCopyContext, (void *, ULONG, void *));
	static const ULONG machines[] = {0x10000, 0x100000, 0x200000, 0x400000, 0};
	if (!HAS(RtlGetExtendedContextLength) || !HAS(RtlGetExtendedContextLength2) || !HAS(RtlInitializeExtendedContext) || !HAS(RtlInitializeExtendedContext2) ||
		!HAS(RtlLocateLegacyContext) || !HAS(RtlLocateExtendedFeature) || !HAS(RtlGetExtendedFeaturesMask) || !HAS(RtlSetExtendedFeaturesMask) ||
		!HAS(RtlGetEnabledExtendedFeatures) || !HAS(RtlCopyExtendedContext))
		return;
	note("enabled %x", (UINT)RtlGetEnabledExtendedFeatures(1));
	note(" %x", (UINT)RtlGetEnabledExtendedFeatures(7));
	note(" %x", (UINT)RtlGetEnabledExtendedFeatures(0));
	note("\n");
	for (int machine = 0; machine < ARRAYSIZE(machines); ++machine)
		for (int bit = -1; bit < 32; ++bit) {
			const ULONG flags = machines[machine] | (bit < 0 ? 0 : 1u << bit);
			ULONG length = 0xdead, narrow = 0xdead;
			note("length %x:", flags);
			const BOOL whole = (flags & 0x40) != 0;
			NTSTATUS status = RtlGetExtendedContextLength(flags, &length);
			note(" %x %x", status, whole && !status ? 0 : length);
			status = RtlGetExtendedContextLength2(flags, &narrow, 4);
			note(" %x %x", status, narrow);
			narrow = 0xdead;
			status = RtlGetExtendedContextLength2(flags, &narrow, 0);
			note(" %x %x\n", status, narrow);
		}
	for (int machine = 0; machine < 2; ++machine) {
		static const ULONG parts[] = {1, 2, 4, 8, 0x10, 0x20, 0x7, 0xb, 0x3f, 0x40, 0x41, 0x48, 0x4b, 0x7f};
		for (int part = 0; part < ARRAYSIZE(parts); ++part)
			for (int offset = 0; offset < 70; offset = offset * 4 + 3) {
				const ULONG flags = machines[machine] | parts[part];
				LONG *more = NULL;
				ULONG length = 0;
				memset(room[0], 0xcc, sizeof room[0]);
				const NTSTATUS status = RtlInitializeExtendedContext2(room[0] + offset, flags, &more, 4);
				note("made %x %d: %x", flags, offset, status);
				if (status) {
					note("\n");
					continue;
				}
				const int at = (int)((BYTE *)more - room[0]);
				note(" at %d", at);
				for (int index = 0; index < 6; ++index)
					note(" %d", more[index]);
				BYTE *const legacy = RtlLocateLegacyContext(more, &length);
				note(" legacy %d %d", legacy ? (int)(legacy - room[0]) : -1, length);
				note(" flags %x", *(ULONG *)(legacy + (machine ? 0x30 : 0)));
				for (int feature = 0; feature < 5; ++feature) {
					length = 7;
					BYTE *const place = RtlLocateExtendedFeature(more, feature, &length);
					note(" [%d %d]", place ? (int)(place - room[0]) : -1, length);
				}
				/* Windows itself reads nowhere for a context without the extended states. */
				if (flags & 0x40)
					note(" mask %x", (UINT)RtlGetExtendedFeaturesMask(more));
				int touched = 0;
				UINT sum = 2166136261u;
				for (int index = 0; index < (int)sizeof room[0]; ++index)
					if (room[0][index] != 0xcc) {
						++touched;
						sum = ((sum ^ index) * 16777619u ^ room[0][index]) * 16777619u;
					}
				note(" touched %d %x", touched, sum);
				if (parts[part] & 0x40) {
					RtlSetExtendedFeaturesMask(more, ~0ull);
					note(" all %x", (UINT)RtlGetExtendedFeaturesMask(more) & 4);
					RtlSetExtendedFeaturesMask(more, 3);
					note(" old %x", (UINT)RtlGetExtendedFeaturesMask(more));
				}
				note("\n");
			}
		/* Copies of each part, from a context that is full of numbers into one that is full of others. */
		for (int part = 0; part < ARRAYSIZE(parts); ++part)
			for (int kind = 0; kind < 4; ++kind) {
				LONG *from = NULL, *to = NULL;
				const ULONG all = machines[machine] | (machine ? 0x5f : 0x7f), flags = machines[machine] | parts[part];
				RtlInitializeExtendedContext2(room[0], all, &from, 4);
				RtlInitializeExtendedContext2(room[1], kind & 1 ? all & ~0x40u : all, &to, 4);
				BYTE *const first = RtlLocateLegacyContext(from, NULL), *const second = RtlLocateLegacyContext(to, NULL);
				const UINT place = machine ? 0x30 : 0, size = machine ? 0x4d0 : 0x2cc;
				for (UINT index = 0; index < size; ++index)
					if (index < place || index >= place + 4) {
						first[index] = (BYTE)(index * 7 + 1);
						second[index] = 0xcc;
					}
				for (int row = 0; row < 2; ++row) {
					BYTE *const high = RtlLocateExtendedFeature(row ? to : from, 2, NULL);
					if (high)
						memset(high, row ? 0x33 : 0x55, 256);
				}
				if (kind & 2)
					RtlSetExtendedFeaturesMask(from, 4);
				const NTSTATUS status = RtlCopyExtendedContext(to, flags, from);
				note("copy %x %d:", flags, kind);
				show_status("", status);
				note(" flags %x ranges", *(ULONG *)(second + place));
				for (UINT index = 0, start = 0; index <= size; ++index) {
					const BOOL same = index < size && (index < place || index >= place + 4) && second[index] == (BYTE)(index * 7 + 1) && second[index] != 0xcc;
					if (same && !start)
						start = index + 1;
					else if (!same && start) {
						if (index + 1 - start > 2)
							note(" %x-%x", start - 1, index);
						start = 0;
					}
				}
				BYTE *const high = RtlLocateExtendedFeature(to, 2, NULL);
				note(" high %x", high ? high[5] : 0);
				note(" mask %x", high ? (UINT)RtlGetExtendedFeaturesMask(to) : 0);
				note("\n");
			}
	}
	/* The plain copy takes contexts by themselves; what each has says how much goes over. */
	if (!HAS(RtlCopyContext))
		return;
	static const ULONG held[] = {0, 1, 0xb, 0x40, 0x4b, 0x5f};
	for (int machine = 0; machine < 2; ++machine)
		for (int first = 0; first < ARRAYSIZE(held); ++first)
			for (int second = 0; second < ARRAYSIZE(held); ++second)
				for (int part = 0; part < ARRAYSIZE(held); ++part) {
					LONG *from = NULL, *to = NULL;
					memset(room[0], 0xcc, sizeof room[0]);
					memset(room[1], 0x11, sizeof room[1]);
					RtlInitializeExtendedContext2(room[0], machines[machine] | held[first], &from, 4);
					RtlInitializeExtendedContext2(room[1], machines[machine] | held[second], &to, 4);
					if (held[first] & 0x40) {
						RtlSetExtendedFeaturesMask(from, 4);
						memset(RtlLocateExtendedFeature(from, 2, NULL), 0xcc, 256);
					}
					BYTE *const source = RtlLocateLegacyContext(from, NULL), *const target = RtlLocateLegacyContext(to, NULL);
					const NTSTATUS status = RtlCopyContext(target, machines[machine] | held[part], source);
					note("plain %x %x %x:", machines[machine] | held[first], held[second], held[part]);
					show_status("", status);
					note(" flags %x", *(ULONG *)(target + (machine ? 0x30 : 0)));
					UINT legacy = 0, extended = 0;
					for (UINT index = 0; index < sizeof room[1]; ++index)
						if (room[1][index] == 0xcc) {
							if (room[1] + index < (BYTE *)to)
								++legacy;
							else
								++extended;
						}
					note(" changed %d %d\n", legacy, extended);
				}
}

/* The same states under their Win32 names, which take the context rather than what describes its parts. */
static void contexts_of_programs(void)
{
	const HMODULE kernel = GetModuleHandleA("kernel32.dll");
	BOOL (WINAPI *const make)(void *, DWORD, CONTEXT **, DWORD *, ULONGLONG) = (void *)GetProcAddress(kernel, "InitializeContext2");
	BOOL (WINAPI *const get_mask)(CONTEXT *, DWORD64 *) = (void *)GetProcAddress(kernel, "GetXStateFeaturesMask");
	BOOL (WINAPI *const set_mask)(CONTEXT *, DWORD64) = (void *)GetProcAddress(kernel, "SetXStateFeaturesMask");
	void *(WINAPI *const locate)(CONTEXT *, DWORD, DWORD *) = (void *)GetProcAddress(kernel, "LocateXStateFeature");
	BOOL (WINAPI *const copy)(CONTEXT *, DWORD, CONTEXT *) = (void *)GetProcAddress(kernel, "CopyContext");
	static const DWORD parts[] = {0, 1, 2, 3, 8, 0x20, 0x40, 0x4b, 0x80};
	if (!make || !get_mask || !set_mask || !locate || !copy) {
		note("no functions of programs\n");
		return;
	}
	for (int machine = 0; machine < 2; ++machine)
		for (int part = 0; part < ARRAYSIZE(parts); ++part) {
			const DWORD flags = (machine ? 0x100000 : 0x10000) | parts[part];
			CONTEXT *context = (CONTEXT *)8;
			DWORD length = 0;
			SetLastError(7);
			BOOL done = make(NULL, flags, &context, &length, 4);
			note("program %x: %d", flags, done);
			note(" %d", GetLastError());
			note(" %d", length);
			SetLastError(7);
			--length;
			done = make(room[0], flags, &context, &length, 4);
			note(" short %d", done);
			note(" %d", GetLastError());
			note(" %d", length);
			SetLastError(7);
			length = 5000;
			memset(room[0], 0xcc, sizeof room[0]);
			done = make(room[0] + 1, flags, &context, &length, 4);
			note(" made %d", done);
			note(" %d", GetLastError());
			note(" %d", length);
			note("\n");
			if (!done)
				continue;
			DWORD *const kept = (DWORD *)((BYTE *)context + (machine ? 0x30 : 0));
			note("at %d flags %x", (int)((BYTE *)context - room[0]), *kept);
			for (int feature = 0; feature < 4; ++feature) {
				length = 7;
				BYTE *const place = locate(context, feature, &length);
				note(" [%d %d]", place ? (int)(place - (BYTE *)context) : -1, length);
			}
			DWORD64 mask = 99;
			done = get_mask(context, &mask);
			note(" mask %d %d", done, (UINT)mask);
			for (int wanted = 0; wanted < 8; ++wanted) {
				SetLastError(7);
				*kept = flags;
				done = set_mask(context, wanted);
				note(" | %d", done);
				note(" %d", GetLastError());
				note(" %x", *kept);
				mask = 99;
				done = get_mask(context, &mask);
				note(" %d %d", done, (UINT)mask);
			}
			note("\n");
			*kept = flags;
			for (int other = 0; other < ARRAYSIZE(parts); ++other) {
				CONTEXT *second = NULL;
				const DWORD wanted = (machine ? 0x100000 : 0x10000) | parts[other];
				length = 5000;
				memset(room[1], 0x11, sizeof room[1]);
				make(room[1], (machine ? 0x100000 : 0x10000) | 0x4b, &second, &length, 4);
				if (!second)
					continue;
				SetLastError(7);
				done = copy(second, wanted, context);
				note("program copy %x %x: %d", flags, wanted, done);
				note(" %d", GetLastError());
				UINT changed = 0;
				for (int index = 0; index < 4096; ++index)
					changed += room[1][index] == 0xcc;
				note(" flags %x changed %d\n", *(DWORD *)((BYTE *)second + (machine ? 0x30 : 0)), changed);
			}
		}
}

__declspec(dllexport) void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	library = GetModuleHandleA("ntdll.dll");
	splay_trees();
	balanced_trees("colors", "RtlRbInsertNodeEx", "RtlRbRemoveNode");
	balanced_trees("heights", "RtlAvlInsertNodeEx", "RtlAvlRemoveNode");
	sums();
	contexts();
	contexts_of_programs();
	measured_end();
}
