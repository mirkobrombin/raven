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

/* The older runtime's names for them come after the standard library's: a program built for either catches what is thrown. */
enum { BAD_TYPEID, BAD_CAST, BAD_EXCEPTION, EXCEPTION, OLDER, STANDARD_TYPES = 2 * OLDER };

/* Throws an exception of the standard library derived from std::exception, described here as the compiler would. Each has a description of
 * its own, as one may be thrown while the other is being handled. */
static void __attribute__((noreturn)) throw_standard(int kind, const char *message)
{
	static struct { const void *vtable; char *readable; char mangled[28]; } types[STANDARD_TYPES] = {
		{0, 0, ".?AVbad_typeid@std@@"}, {0, 0, ".?AVbad_cast@std@@"}, {0, 0, ".?AVbad_exception@std@@"}, {0, 0, ".?AVexception@std@@"},
		{0, 0, ".?AVbad_typeid@@"}, {0, 0, ".?AVbad_cast@@"}, {0, 0, ".?AVbad_exception@@"}, {0, 0, ".?AVexception@@"}};
	static cxx_catchable catchable[STANDARD_TYPES];
	static struct { int count; type_reference types[4]; } lists[EXCEPTION];
	static cxx_throw_info infos[EXCEPTION];
	const char *const base __attribute__((unused)) = __ImageBase;
	exception_object object;
	static SRWLOCK lock = SRWLOCK_INIT;
	AcquireSRWLockExclusive(&lock);
	for (int at = 0; at < STANDARD_TYPES; ++at) {
		types[at].vtable = raven_type_info_vtable;
		catchable[at] = (cxx_catchable){0, REFER(base, &types[at]), {0, -1, 0}, sizeof object, REFER(base, raven_exception_copy)};
	}
	lists[kind].count = 4;
	lists[kind].types[0] = REFER(base, &catchable[kind]);
	lists[kind].types[1] = REFER(base, &catchable[EXCEPTION]);
	lists[kind].types[2] = REFER(base, &catchable[OLDER + kind]);
	lists[kind].types[3] = REFER(base, &catchable[OLDER + EXCEPTION]);
	infos[kind].destructor = REFER(base, raven_exception_destroy);
	infos[kind].catchable = REFER(base, &lists[kind]);
	ReleaseSRWLockExclusive(&lock);
	set_message(&object, message);
	raven_cxx_throw(&object, &infos[kind]);
	__builtin_unreachable();
}

/* ---- typeid and dynamic_cast ---- */

OWN(const void *, __RTtypeid)(const void *object)
{
	if (!object)
		throw_standard(BAD_TYPEID, "Attempted a typeid of nullptr pointer!");
	const type_locator *locator = locator_of(object);
	return DESCRIBED(locator_base(locator), locator->type);
}

OWN(void *, __RTCastToVoid)(void *object) { return object ? whole_object(object, locator_of(object)) : NULL; }

static int same_type(const cxx_type *a, const cxx_type *b) { return a == b || !strcmp(a->mangled, b->mangled); }

/* The part of the wanted type: one that holds the given part as a public base, or else the only one a public base of the whole object is,
 * when the given part is public there too. */
OWN(void *, __RTDynamicCast)(void *object, long table_offset, void *from, void *to, int reference)
{
	if (!object)
		return NULL;
	const type_locator *locator = locator_of(object);
	const char *const base __attribute__((unused)) = locator_base(locator);
	const type_hierarchy *hierarchy = DESCRIBED(base, locator->hierarchy);
	const type_reference *bases = DESCRIBED(base, hierarchy->bases);
	char *const whole = whole_object(object, locator), *const part = (char *)object - table_offset;
	void *sibling = NULL;
	int part_public = 0;
	for (unsigned at = 0; at < hierarchy->count; ++at) {
		const type_base *item = DESCRIBED(base, bases[at]);
		const cxx_type *type = DESCRIBED(base, item->type);
		char *const place = adjusted(&item->offsets, whole);
		if (place == part && same_type(type, from) && !(item->attributes & BASE_HIDDEN))
			part_public = 1;
		if (!same_type(type, to))
			continue;
		for (unsigned inner = at; inner <= at + item->contained && inner < hierarchy->count; ++inner) {
			const type_base *held = DESCRIBED(base, bases[inner]);
			if (same_type(DESCRIBED(base, held->type), from) && adjusted(&held->offsets, whole) == (void *)part && !(held->attributes & BASE_PRIVATE))
				return place;
		}
		if (!(item->attributes & (BASE_HIDDEN | BASE_AMBIGUOUS)))
			sibling = place;
	}
	if (sibling && part_public)
		return sibling;
	if (reference)
		throw_standard(BAD_CAST, "Bad dynamic_cast!");
	return NULL;
}

OWN(void *, __AdjustPointer)(void *object, const cxx_offsets *offsets) { return adjusted(offsets, object); }

/* ---- type names ---- */

/* The data of a type: its readable name once made, and the decorated one. */
typedef struct { char *readable; char mangled[1]; } type_data;
typedef struct { SLIST_ENTRY link; char text[1]; } made_name;

/* Copies a text as far as there is room, and answers how much of it was copied. */
static size_t put_word(char *out, size_t room, const char *word)
{
	size_t length = strlen(word);
	if (length >= room)
		length = room - 1;
	memcpy(out, word, length);
	out[length] = 0;
	return length;
}

/* Writes the readable form of a plain class, structure, union or enumeration name: ".?AVInner@Outer@@" is "class Outer::Inner". Names with
 * template arguments, functions and pointers keep their decorated form. */
static size_t readable_name(const char *mangled, char *out, size_t room)
{
	static const struct { const char *start, *word; } kinds[] = {{".?AV", "class "}, {".?AU", "struct "}, {".?AT", "union "}, {".?AW4", "enum "}};
	static const struct { char code[4]; const char *word; } plain[] = {{".H", "int"}, {".I", "unsigned int"}, {".D", "char"}, {".E", "unsigned char"},
		{".C", "signed char"}, {".F", "short"}, {".G", "unsigned short"}, {".J", "long"}, {".K", "unsigned long"}, {"._J", "__int64"},
		{"._K", "unsigned __int64"}, {"._N", "bool"}, {"._W", "wchar_t"}, {".M", "float"}, {".N", "double"}, {".O", "long double"}, {".X", "void"}};
	for (size_t at = 0; at < sizeof plain / sizeof *plain; ++at)
		if (!strcmp(mangled, plain[at].code))
			return put_word(out, room, plain[at].word);
	for (size_t at = 0; at < sizeof kinds / sizeof *kinds; ++at) {
		const size_t start = strlen(kinds[at].start), length = strlen(mangled);
		if (strncmp(mangled, kinds[at].start, start) || length < start + 3 || strcmp(mangled + length - 2, "@@") || strchr(mangled + start, '?') ||
			strstr(mangled + start, "@@") != mangled + length - 2)
			continue;
		char *to = out + put_word(out, room, kinds[at].word);
		/* The parts stand innermost first. */
		for (const char *end = mangled + length - 2; end > mangled + start;) {
			const char *part = end;
			while (part > mangled + start && part[-1] != '@')
				--part;
			if (*part >= '0' && *part <= '9')
				break;
			memcpy(to, part, (size_t)(end - part));
			to += end - part;
			if (part == mangled + start) {
				*to = 0;
				return (size_t)(to - out);
			}
			*to++ = ':';
			*to++ = ':';
			end = part - 1;
		}
	}
	return put_word(out, room, *mangled == '.' ? mangled + 1 : mangled);
}

OWN(const char *, __std_type_info_name)(void *described, PSLIST_HEADER made)
{
	type_data *const data = described;
	if (data->readable)
		return data->readable;
	/* Each part takes at most one character more than in the decorated name, and the word before them seven. */
	const size_t room = 2 * strlen(data->mangled) + 24;
	made_name *name = malloc(sizeof *name + room);
	if (!name)
		return NULL;
	readable_name(data->mangled, name->text, room);
	char *const winner = InterlockedCompareExchangePointer((void **)&data->readable, name->text, NULL);
	if (winner) {
		free(name);
		return winner;
	}
	InterlockedPushEntrySList(made, &name->link);
	return name->text;
}

OWN(int, __std_type_info_compare)(const type_data *a, const type_data *b) { return a == b ? 0 : strcmp(a->mangled + 1, b->mangled + 1); }

/* The hash of the public Fowler, Noll and Vo function, at the width of a pointer. */
OWN(size_t, __std_type_info_hash)(const type_data *data)
{
#ifdef _WIN64
	size_t value = 14695981039346656037ULL;
	const size_t prime = 1099511628211ULL;
#else
	size_t value = 2166136261U;
	const size_t prime = 16777619U;
#endif
	for (const char *at = data->mangled + 1; *at; ++at)
		value = (value ^ (unsigned char)*at) * prime;
#ifdef _WIN64
	value ^= value >> 32;
#endif
	return value;
}

/* ---- exceptions ---- */

typedef void (__cdecl *exception_translator)(unsigned, EXCEPTION_POINTERS *);

/* What turns the other exceptions of a thread into C++ ones: it throws, and the function that asked catches what it threw. */
OWN(exception_translator, _set_se_translator)(exception_translator translator)
{
	const exception_translator previous = (exception_translator)thread_errors()->translator;
	thread_errors()->translator = (void *)translator;
	return previous;
}

OWN(int *, __processing_throw)(void) { return &thread_errors()->throwing; }

/* The objects that catch blocks hold on this thread, innermost first: one that an outer block holds too is not the inner one's to
 * destroy. */
typedef struct held_object {
	void *object;
	struct held_object *outer;
} held_object;

OWN(held_object *, _CreateFrameInfo)(held_object *held, void *object)
{
	held->object = object;
	held->outer = thread_errors()->held;
	thread_errors()->held = held;
	return held;
}

OWN(void, _FindAndUnlinkFrame)(held_object *held)
{
	for (held_object **at = &thread_errors()->held; *at; at = &(*at)->outer)
		if (*at == held) {
			*at = held->outer;
			return;
		}
}

OWN(int, _IsExceptionObjectToBeDestroyed)(const void *object)
{
	for (const held_object *at = thread_errors()->held; at; at = at->outer)
		if (at->object == object)
			return 0;
	return 1;
}

static int cxx_record(const EXCEPTION_RECORD *record)
{
	return record && record->ExceptionCode == CXX_EXCEPTION && record->NumberParameters >= 3 && record->ExceptionInformation[0] >= CXX_MAGIC_FIRST &&
		record->ExceptionInformation[0] <= CXX_MAGIC_LAST;
}

OWN(void, __DestructExceptionObject)(EXCEPTION_RECORD *record, int may_not_throw)
{
	const cxx_throw_info *info = cxx_record(record) ? (const cxx_throw_info *)record->ExceptionInformation[2] : NULL;
	if (!info || !info->destructor || !record->ExceptionInformation[1])
		return;
#ifdef _WIN64
	const char *const base = (const char *)record->ExceptionInformation[3];
#endif
	((void (THISCALL *)(void *))DESCRIBED(base, info->destructor))((void *)record->ExceptionInformation[1]);
}

/* A library's callback for memory the Windows Runtime could not get. */
static void *volatile memory_callback;
OWN(void *, _SetWinRTOutOfMemoryExceptionCallback)(void *callback) { return InterlockedExchangePointer(&memory_callback, callback); }

/* ---- structured exceptions of older 32-bit programs ---- */

#ifdef __i386__

/* The frame of the first compilers: the scope table and the current level after the link, both in the clear, and -1 for no level. */
typedef struct { void *stack; EXCEPTION_POINTERS *pointers; cxx_registration link; const seh4_scope *scopes; int level; } seh3_frame;

static seh3_frame *seh3_of(cxx_registration *link) { return (seh3_frame *)((char *)link - offsetof(seh3_frame, link)); }

OWN(void, _global_unwind2)(cxx_registration *link) { raven_unwind(link, NULL, NULL, NULL); }

/* Runs the __finally blocks between the frame's level and the one asked for. */
OWN(void, _local_unwind2)(cxx_registration *link, int level)
{
	seh3_frame *frame = seh3_of(link);
	while (frame->level != -1 && frame->level != level) {
		const seh4_scope *scope = &frame->scopes[frame->level];
		frame->level = scope->enclosing;
		if (!scope->filter)
			raven_call_with_frame(scope->handler, frame + 1);
	}
}

OWN(void, _local_unwind4)(const UINT_PTR *cookie, cxx_registration *link, int level)
{
	seh4_frame *frame = (seh4_frame *)((char *)link - offsetof(seh4_frame, link));
	seh4_local_unwind(frame, (const seh4_table *)(frame->table ^ *cookie), level, (char *)(frame + 1));
}

/* Registers a C++ function's frame: the handler comes in EAX, and the function goes on with EBP set, the link and the state -1 in place. */
__asm__(".section .drectve\n\t.ascii \" -export:_EH_prolog -export:_chkesp\"\n"
	".text\n"
	".globl __EH_prolog\n"
	"__EH_prolog:\n\t"
	"pushl $-1\n\t"
	"pushl %eax\n\t"
	"movl %fs:0, %eax\n\t"
	"pushl %eax\n\t"
	"movl %esp, %fs:0\n\t"
	"movl 12(%esp), %eax\n\t"
	"movl %ebp, 12(%esp)\n\t"
	"leal 12(%esp), %ebp\n\t"
	"pushl %eax\n\t"
	"ret\n"
	/* Debug builds compare the stack pointer around each call, and come here with the result in the flags. */
	".globl __chkesp\n"
	"__chkesp:\n\t"
	"jnz 1f\n\t"
	"ret\n"
	"1:\tcall _abort\n");

#endif
