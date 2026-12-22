/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What compiled C++ asks the runtime about types and exceptions: dynamic_cast and typeid from the descriptions the compiler keeps before
 * each table of virtual functions, readable type names, the exceptions the two throw, and the bookkeeping of catch blocks that programs
 * with structured exceptions do themselves. Included by ucrtbase.c after the parts it takes its helpers from. */

/* The descriptions refer to each other by pointer in 32-bit programs, and by the distance from the image's base in 64-bit ones. */
#ifdef __i386__
typedef const void *type_reference;
#define DESCRIBED(base, reference) ((const void *)(reference))
#define REFER(base, object) ((void *)(object))
#else
typedef unsigned type_reference;
#define DESCRIBED(base, reference) ((const void *)((base) + (reference)))
#define REFER(base, object) ((unsigned)((const char *)(object) - (base)))
#endif

typedef struct {
	unsigned signature, offset, constructor_offset;
	type_reference type, hierarchy;
#ifdef __x86_64__
	unsigned self;
#endif
} type_locator;
typedef struct { unsigned signature, attributes, count; type_reference bases; } type_hierarchy;
typedef struct { type_reference type; unsigned contained; cxx_offsets offsets; unsigned attributes; } type_base;

#define BASE_HIDDEN 1
#define BASE_AMBIGUOUS 2
#define BASE_PRIVATE 8

extern const char __ImageBase[];

static const type_locator *locator_of(const void *object) { return (*(const type_locator *const *const *)object)[-1]; }

static const char *locator_base(const type_locator *locator)
{
#ifdef __i386__
	return NULL;
#else
	/* A locator of the second form knows its own place; the first form leaves it to the loader. */
	void *image = NULL;
	if (locator->signature)
		return (const char *)locator - locator->self;
	return RtlPcToFileHeader((void *)locator, &image);
#endif
}

/* The whole object that the part at `object` belongs to. */
static char *whole_object(const void *object, const type_locator *locator)
{
	char *whole = (char *)object - locator->offset;
	return locator->constructor_offset ? whole - *(const int *)((const char *)object - locator->constructor_offset) : whole;
}

/* ---- the exceptions of the casts ---- */

/* Throws an exception of the standard library derived from std::exception, described here as the compiler would. */
static void __attribute__((noreturn)) throw_standard(const char *name, const char *message)
{
	static struct { const void *vtable; char *readable; char mangled[32]; } types[2] = {{0}, {0, 0, ".?AVexception@std@@"}};
	static cxx_catchable catchable[2];
	static struct { int count; type_reference types[2]; } list;
	static cxx_throw_info info;
	const char *const base __attribute__((unused)) = __ImageBase;
	exception_object object;
	static SRWLOCK lock = SRWLOCK_INIT;
	AcquireSRWLockExclusive(&lock);
	strcpy(types[0].mangled, name);
	list.count = 2;
	for (int at = 0; at < 2; ++at) {
		types[at].vtable = raven_type_info_vtable;
		catchable[at] = (cxx_catchable){0, REFER(base, &types[at]), {0, -1, 0}, sizeof object, REFER(base, raven_exception_copy)};
		list.types[at] = REFER(base, &catchable[at]);
	}
	info.destructor = REFER(base, raven_exception_destroy);
	info.catchable = REFER(base, &list);
	ReleaseSRWLockExclusive(&lock);
	set_message(&object, message);
	raven_cxx_throw(&object, &info);
	__builtin_unreachable();
}

/* ---- typeid and dynamic_cast ---- */

OWN(const void *, __RTtypeid)(const void *object)
{
	if (!object)
		throw_standard(".?AVbad_typeid@std@@", "Attempted a typeid of nullptr pointer!");
	const type_locator *locator = locator_of(object);
	return DESCRIBED(locator_base(locator), locator->type);
}

OWN(void *, __RTCastToVoid)(void *object) { return object ? whole_object(object, locator_of(object)) : NULL; }

static int same_type(const cxx_type *a, const cxx_type *b) { return a == b || !strcmp(a->mangled, b->mangled); }
