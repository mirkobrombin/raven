/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the runtime libraries of Visual C++ .NET to 2013 (msvcr70.dll to msvcr120.dll) and the support library of the later ones
 * (vcruntime140.dll) export beyond msvcrt.dll: the exceptions of the standard library as classes of namespace std, exceptions a program
 * keeps to throw again on another thread, the C++ overloads of a few C functions and the helpers their own code starts with. Those libraries
 * pass every name on to this one. Included by ucrtbase.c, after the other parts, whose helpers it shares. */

/* ---- the exceptions of namespace std ---- */

CLASS_TABLE(standard_exception, "exception@std@@", 1, 0, REFERENCE("raven_base_standard_exception"));
CLASS_TABLE(standard_bad_cast, "bad_cast@std@@", 2, 1, REFERENCE("raven_base_standard_bad_cast") REFERENCE("raven_base_standard_exception"));
CLASS_TABLE(standard_bad_typeid, "bad_typeid@std@@", 2, 1, REFERENCE("raven_base_standard_bad_typeid") REFERENCE("raven_base_standard_exception"));
CLASS_TABLE(standard_bad_exception, "bad_exception@std@@", 2, 1, REFERENCE("raven_base_standard_bad_exception") REFERENCE("raven_base_standard_exception"));
CLASS_TABLE(standard_non_rtti_object, "__non_rtti_object@std@@", 3, 2,
	REFERENCE("raven_base_standard_non_rtti_object") REFERENCE("raven_base_standard_bad_typeid") REFERENCE("raven_base_standard_exception"));

/* The constructors do the work of the older class and then make the object one of the newer. */
#define STANDARD(own, name, defaults) \
	exception_object *THISCALL raven_standard_##own##_construct(exception_object *self, const char *message) \
	{ \
		raven_exception_construct_message(self, &message); \
		self->vtable = raven_standard_##own##_vtable; \
		return self; \
	} \
	exception_object *THISCALL raven_standard_##own##_construct_from(exception_object *self, const char *const *message) \
	{ \
		return raven_standard_##own##_construct(self, *message); \
	} \
	exception_object *THISCALL raven_standard_##own##_copy(exception_object *self, const exception_object *other) \
	{ \
		raven_exception_copy(self, other); \
		self->vtable = raven_standard_##own##_vtable; \
		return self; \
	} \
	void THISCALL raven_standard_##own##_default(exception_object *self) { raven_standard_##own##_construct(self, defaults); } \
	DECORATED("??0" name "@std@@QAE@ABV01@@Z", "??0" name "@std@@QEAA@AEBV01@@Z", "raven_standard_" #own "_copy") \
	DECORATED("??1" name "@std@@UAE@XZ", "??1" name "@std@@UEAA@XZ", "raven_exception_destroy") \
	DECORATED("??4" name "@std@@QAEAAV01@ABV01@@Z", "??4" name "@std@@QEAAAEAV01@AEBV01@@Z", "raven_exception_assign") \
	DECORATED("??_7" name "@std@@6B@", "??_7" name "@std@@6B@", "raven_standard_" #own "_vtable,DATA")
STANDARD(exception, "exception", NULL)
STANDARD(bad_cast, "bad_cast", "bad cast")
STANDARD(bad_typeid, "bad_typeid", "bad typeid")
STANDARD(non_rtti_object, "__non_rtti_object", "no RTTI data")
DECORATED("??0bad_cast@std@@QAE@PBD@Z", "??0bad_cast@std@@QEAA@PEBD@Z", "raven_standard_bad_cast_construct")
DECORATED("??0bad_cast@std@@AAE@PBQBD@Z", "??0bad_cast@std@@AEAA@PEBQEBD@Z", "raven_standard_bad_cast_construct_from")
DECORATED("??0bad_typeid@std@@QAE@PBD@Z", "??0bad_typeid@std@@QEAA@PEBD@Z", "raven_standard_bad_typeid_construct")
DECORATED("??0__non_rtti_object@std@@QAE@PBD@Z", "??0__non_rtti_object@std@@QEAA@PEBD@Z", "raven_standard_non_rtti_object_construct")
DECORATED("??_Fbad_cast@std@@QAEXXZ", "??_Fbad_cast@std@@QEAAXXZ", "raven_standard_bad_cast_default")
DECORATED("??_Fbad_typeid@std@@QAEXXZ", "??_Fbad_typeid@std@@QEAAXXZ", "raven_standard_bad_typeid_default")

exception_object *THISCALL raven_standard_exception_construct_none(exception_object *self)
{
	raven_exception_construct(self);
	self->vtable = raven_standard_exception_vtable;
	return self;
}

/* The message is the caller's, which keeps it. */
exception_object *THISCALL raven_standard_exception_construct_shared(exception_object *self, const char *const *message, int unused)
{
	raven_exception_construct_message_shared(self, message, unused);
	self->vtable = raven_standard_exception_vtable;
	return self;
}
DECORATED("??0exception@std@@QAE@XZ", "??0exception@std@@QEAA@XZ", "raven_standard_exception_construct_none")
DECORATED("??0exception@std@@QAE@ABQBD@Z", "??0exception@std@@QEAA@AEBQEBD@Z", "raven_standard_exception_construct_from")
DECORATED("??0exception@std@@QAE@ABQBDH@Z", "??0exception@std@@QEAA@AEBQEBDH@Z", "raven_standard_exception_construct_shared")
DECORATED("?what@exception@std@@UBEPBDXZ", "?what@exception@std@@UEBAPEBDXZ", "raven_exception_what")

/* ---- type_info ---- */

/* The names made for a program's types go on its own list, which it has the runtime free when it ends. */
const char *THISCALL raven_type_info_name_listed(void *self, PSLIST_HEADER made) { return raven_crt___std_type_info_name(self, made); }
void raven_type_info_names_clean(PSLIST_HEADER made) { raven_std_type_info_destroy_list(made); }
#ifdef __i386__
DECORATED("??8type_info@@QBE_NABV0@@Z", "", "raven_type_info_equal")
DECORATED("??9type_info@@QBE_NABV0@@Z", "", "raven_type_info_unequal")
DECORATED("?before@type_info@@QBE_NABV1@@Z", "", "raven_type_info_before")
#else
DECORATED("", "??8type_info@@QEBA_NAEBV0@@Z", "raven_type_info_equal")
DECORATED("", "??9type_info@@QEBA_NAEBV0@@Z", "raven_type_info_unequal")
DECORATED("", "?before@type_info@@QEBA_NAEBV1@@Z", "raven_type_info_before")
#endif
DECORATED("?name@type_info@@QBEPBDPAU__type_info_node@@@Z", "?name@type_info@@QEBAPEBDPEAU__type_info_node@@@Z", "raven_type_info_name_listed")
DECORATED("?_name_internal_method@type_info@@QBEPBDPAU__type_info_node@@@Z", "?_name_internal_method@type_info@@QEBAPEBDPEAU__type_info_node@@@Z",
	"raven_type_info_name_listed")

/* ---- exceptions kept to be thrown again ---- */

/* std::exception_ptr as the libraries lay it out: what was thrown, with a copy of its object, and how many hold it. */
typedef struct {
	EXCEPTION_RECORD record;
	volatile LONG holders;
	void *object[1];
} kept_exception;
typedef struct { kept_exception *kept; void *unused; } exception_pointer;

/* The image the description of a thrown type counts from. */
#ifdef __i386__
#define THROWN_BASE(record) ((const char *)NULL)
#else
#define THROWN_BASE(record) ((const char *)(record)->ExceptionInformation[3])
#endif

static const cxx_throw_info *thrown_info(const EXCEPTION_RECORD *record)
{
	return record->ExceptionCode == CXX_EXCEPTION && record->NumberParameters >= 3 ? (const cxx_throw_info *)record->ExceptionInformation[2] : NULL;
}

/* The description of the thrown type itself, the first of those it can be caught as. */
static const cxx_catchable *thrown_type(const EXCEPTION_RECORD *record)
{
	const cxx_throw_info *const info = thrown_info(record);
	const char *const base __attribute__((unused)) = THROWN_BASE(record);
	if (!info || !info->catchable)
		return NULL;
	const cxx_catchables *const types = DESCRIBED(base, info->catchable);
	return types->count > 0 ? DESCRIBED(base, types->types[0]) : NULL;
}

/* Copies a thrown object by the description of its type. */
static void copy_thrown(void *to, void *from, const cxx_catchable *type, const char *base)
{
	void *const copy = type->copy ? (void *)DESCRIBED(base, type->copy) : NULL;
	if ((type->flags & TYPE_SIMPLE) || !copy)
		memcpy(to, from, type->size);
	else if (type->flags & TYPE_VIRTUAL_BASE)
		((void (THISCALL *)(void *, void *, int))copy)(to, from, 1);
	else
		((void (THISCALL *)(void *, void *))copy)(to, from);
}

static kept_exception *keep_exception(const EXCEPTION_RECORD *record)
{
	const cxx_catchable *const type = thrown_type(record);
	kept_exception *const kept = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *kept + (type ? type->size : 0));
	if (!kept)
		return NULL;
	kept->record = *record;
	kept->record.ExceptionRecord = NULL;
	kept->holders = 1;
	if (type && record->ExceptionInformation[1]) {
		copy_thrown(kept->object, (void *)record->ExceptionInformation[1], type, THROWN_BASE(record));
		kept->record.ExceptionInformation[1] = (ULONG_PTR)kept->object;
	}
	return kept;
}

OWN(void, __ExceptionPtrCreate)(exception_pointer *self) { self->kept = self->unused = NULL; }

OWN(void, __ExceptionPtrDestroy)(exception_pointer *self)
{
	kept_exception *const kept = self->kept;
	self->kept = NULL;
	if (!kept || InterlockedDecrement(&kept->holders))
		return;
	const cxx_throw_info *const info = thrown_info(&kept->record);
	const char *const base __attribute__((unused)) = THROWN_BASE(&kept->record);
	if (info && info->destructor && kept->record.ExceptionInformation[1])
		((void (THISCALL *)(void *))DESCRIBED(base, info->destructor))(kept->object);
	HeapFree(GetProcessHeap(), 0, kept);
}

OWN(void, __ExceptionPtrCopy)(exception_pointer *self, const exception_pointer *other)
{
	*self = *other;
	if (self->kept)
		InterlockedIncrement(&self->kept->holders);
}

OWN(void, __ExceptionPtrAssign)(exception_pointer *self, const exception_pointer *other)
{
	exception_pointer taken;
	raven_crt___ExceptionPtrCopy(&taken, other);
	raven_crt___ExceptionPtrDestroy(self);
	*self = taken;
}

OWN(void, __ExceptionPtrSwap)(exception_pointer *a, exception_pointer *b)
{
	const exception_pointer kept = *a;
	*a = *b;
	*b = kept;
}

OWN(BYTE, __ExceptionPtrToBool)(const exception_pointer *self) { return self->kept != NULL; }
OWN(BYTE, __ExceptionPtrCompare)(const exception_pointer *a, const exception_pointer *b) { return a->kept == b->kept; }
