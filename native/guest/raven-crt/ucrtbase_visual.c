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

/* The exception the catch block that runs on this thread handles; none leaves the pointer empty. */
OWN(void, __ExceptionPtrCurrentException)(exception_pointer *self)
{
	void **const pair = exception_pair();
	raven_crt___ExceptionPtrDestroy(self);
	self->unused = NULL;
	if (pair && pair[0])
		self->kept = keep_exception(pair[0]);
}

/* An object thrown nowhere, with what the compiler says of its type. */
OWN(void, __ExceptionPtrCopyException)(exception_pointer *self, const void *object, const void *info)
{
	EXCEPTION_RECORD record = {CXX_EXCEPTION, EXCEPTION_NONCONTINUABLE};
	record.ExceptionInformation[0] = CXX_MAGIC_FIRST;
	record.ExceptionInformation[1] = (ULONG_PTR)object;
	record.ExceptionInformation[2] = (ULONG_PTR)info;
#ifdef __i386__
	record.NumberParameters = 3;
#else
	void *image = NULL;
	RtlPcToFileHeader((void *)info, &image);
	record.NumberParameters = 4;
	record.ExceptionInformation[3] = (ULONG_PTR)image;
#endif
	raven_crt___ExceptionPtrDestroy(self);
	self->unused = NULL;
	self->kept = keep_exception(&record);
}

/* The object goes on as a copy on this stack: whoever catches it destroys it, and the kept one stays for the next throw. */
OWN(void, __ExceptionPtrRethrow)(const exception_pointer *self)
{
	const kept_exception *const kept = self->kept;
	if (!kept)
		throw_standard(BAD_EXCEPTION, "bad exception");
	ULONG_PTR parameters[EXCEPTION_MAXIMUM_PARAMETERS];
	memcpy(parameters, kept->record.ExceptionInformation, sizeof parameters);
	const cxx_catchable *const type = thrown_type(&kept->record);
	if (type && parameters[1]) {
		void *const copy = __builtin_alloca(type->size + 16);
		copy_thrown(copy, (void *)parameters[1], type, THROWN_BASE(&kept->record));
		parameters[1] = (ULONG_PTR)copy;
		++thread_errors()->throwing;
	}
	RaiseException(kept->record.ExceptionCode, kept->record.ExceptionFlags & EXCEPTION_NONCONTINUABLE, kept->record.NumberParameters, parameters);
}
#define EXCEPTION_POINTER(name32, name64, own) DECORATED("?" #own "@@" name32, "?" #own "@@" name64, "raven_crt_" #own)
EXCEPTION_POINTER("YAXPAX@Z", "YAXPEAX@Z", __ExceptionPtrCreate)
EXCEPTION_POINTER("YAXPAX@Z", "YAXPEAX@Z", __ExceptionPtrDestroy)
EXCEPTION_POINTER("YAXPAX@Z", "YAXPEAX@Z", __ExceptionPtrCurrentException)
EXCEPTION_POINTER("YAXPAXPBX@Z", "YAXPEAXPEBX@Z", __ExceptionPtrCopy)
EXCEPTION_POINTER("YAXPAXPBX@Z", "YAXPEAXPEBX@Z", __ExceptionPtrAssign)
EXCEPTION_POINTER("YAXPAX0@Z", "YAXPEAX0@Z", __ExceptionPtrSwap)
EXCEPTION_POINTER("YA_NPBX@Z", "YA_NPEBX@Z", __ExceptionPtrToBool)
EXCEPTION_POINTER("YA_NPBX0@Z", "YA_NPEBX0@Z", __ExceptionPtrCompare)
EXCEPTION_POINTER("YAXPAXPBX1@Z", "YAXPEAXPEBX1@Z", __ExceptionPtrCopyException)
EXCEPTION_POINTER("YAXPBX@Z", "YAXPEBX@Z", __ExceptionPtrRethrow)

OWN(int, __uncaught_exceptions)(void) { return thread_errors()->throwing; }

/* Whether the exception a filter looks at can be caught as the type. */
OWN(int, _is_exception_typeof)(const type_info *type, EXCEPTION_POINTERS *pointers)
{
	if (!pointers || !pointers->ExceptionRecord)
		terminate();
	const EXCEPTION_RECORD *const record = pointers->ExceptionRecord;
	const cxx_throw_info *const info = thrown_info(record);
	const char *const base __attribute__((unused)) = THROWN_BASE(record);
	if (!info || !info->catchable)
		return 0;
	const cxx_catchables *const types = DESCRIBED(base, info->catchable);
	for (int index = 0; index < types->count; ++index) {
		const cxx_catchable *const one = DESCRIBED(base, types->types[index]);
		const cxx_type *const described = DESCRIBED(base, one->type);
		if (!strcmp(described->mangled, type->mangled))
			return 1;
	}
	return 0;
}
DECORATED("?_is_exception_typeof@@YAHABVtype_info@@PAU_EXCEPTION_POINTERS@@@Z", "?_is_exception_typeof@@YAHAEBVtype_info@@PEAU_EXCEPTION_POINTERS@@@Z",
	"raven_crt__is_exception_typeof")

/* ---- C functions as C++ declares them ---- */

int raven_open_overload(const char *path, int flags, int permission) { return _open(path, flags, permission); }
int raven_open_wide_overload(const wchar_t *path, int flags, int permission) { return _wopen(path, flags, permission); }
int raven_open_shared_overload(const char *path, int flags, int share, int permission) { return _sopen(path, flags, share, permission); }
int raven_open_wide_shared_overload(const wchar_t *path, int flags, int share, int permission) { return _wsopen(path, flags, share, permission); }
void raven_invalid_parameter_overload(const wchar_t *what, const wchar_t *function, const wchar_t *file, unsigned line, uintptr_t reserved)
{
	_invalid_parameter(what, function, file, line, reserved);
}
int raven_swprintf_overload(wchar_t *buffer, size_t count, const wchar_t *text, ...)
{
	va_list list;
	va_start(list, text);
	const int length = _vsnwprintf(buffer, count, text, list);
	va_end(list);
	return length;
}
DECORATED("?_open@@YAHPBDHH@Z", "?_open@@YAHPEBDHH@Z", "raven_open_overload")
DECORATED("?_wopen@@YAHPB_WHH@Z", "?_wopen@@YAHPEB_WHH@Z", "raven_open_wide_overload")
DECORATED("?_sopen@@YAHPBDHHH@Z", "?_sopen@@YAHPEBDHHH@Z", "raven_open_shared_overload")
DECORATED("?_wsopen@@YAHPB_WHHH@Z", "?_wsopen@@YAHPEB_WHHH@Z", "raven_open_wide_shared_overload")
DECORATED("?_invalid_parameter@@YAXPBG00II@Z", "?_invalid_parameter@@YAXPEBG00I_K@Z", "raven_invalid_parameter_overload")
DECORATED("?swprintf@@YAHPAGIPBGZZ", "?swprintf@@YAHPEAG_KPEBGZZ", "raven_swprintf_overload")
DECORATED("?swprintf@@YAHPA_WIPB_WZZ", "?swprintf@@YAHPEA_W_KPEB_WZZ", "raven_swprintf_overload")
DECORATED("?vswprintf@@YAHPA_WIPB_WPAD@Z", "?vswprintf@@YAHPEA_W_KPEB_WPEAD@Z", "_vsnwprintf")

/* ---- helpers the libraries give their own code, and programs that import them ---- */

/* The hooks of the runtime checks belong to the debugger, which has none here. */
OWN(void *, _CRT_RTC_INIT)(void *one, void **two, int three, int four, int five) { return NULL; }
OWN(void *, _CRT_RTC_INITW)(void *one, void **two, int three, int four, int five) { return NULL; }
OWN(void, __telemetry_main_invoke_trigger)(void *module) {}
OWN(void, __telemetry_main_return_trigger)(void *module) {}
OWN(void, __crt_debugger_hook)(int reserved) {}

OWN(void *, _encoded_null)(void) { return EncodePointer(NULL); }
OWN(void *, _encode_pointer)(void *pointer) { return EncodePointer(pointer); }
OWN(void *, _decode_pointer)(void *pointer) { return DecodePointer(pointer); }

OWN(BOOL, __crtInitializeCriticalSectionEx)(CRITICAL_SECTION *section, DWORD spins, DWORD flags)
{
	return InitializeCriticalSectionEx(section, spins, flags);
}
OWN(BOOL, __vcrt_InitializeCriticalSectionEx)(CRITICAL_SECTION *section, DWORD spins, DWORD flags)
{
	return InitializeCriticalSectionEx(section, spins, flags);
}
OWN(int, __crtGetLocaleInfoEx)(const wchar_t *locale, DWORD kind, wchar_t *buffer, int count) { return GetLocaleInfoEx(locale, kind, buffer, count); }
OWN(void, __crtSleep)(DWORD time) { Sleep(time); }
OWN(void, __crtTerminateProcess)(UINT code) { TerminateProcess(GetCurrentProcess(), code); }
OWN(LPTOP_LEVEL_EXCEPTION_FILTER, __crtSetUnhandledExceptionFilter)(LPTOP_LEVEL_EXCEPTION_FILTER filter) { return SetUnhandledExceptionFilter(filter); }
OWN(LONG, __crtUnhandledException)(EXCEPTION_POINTERS *pointers)
{
	SetUnhandledExceptionFilter(NULL);
	return UnhandledExceptionFilter(pointers);
}
OWN(WORD, __crtGetShowWindowMode)(void)
{
	STARTUPINFOW info;
	GetStartupInfoW(&info);
	return info.dwFlags & STARTF_USESHOWWINDOW ? info.wShowWindow : SW_SHOWDEFAULT;
}

#ifdef __x86_64__
OWN(void, __crtCaptureCurrentContext)(CONTEXT *context) { RtlCaptureContext(context); }

/* The registers as the caller of the function that asks will find them again. */
OWN(void, __crtCapturePreviousContext)(CONTEXT *context)
{
	RtlCaptureContext(context);
	for (int frame = 0; frame < 2; ++frame) {
		ULONG64 base, establisher;
		void *data;
		RUNTIME_FUNCTION *const function = RtlLookupFunctionEntry(context->Rip, &base, NULL);
		if (!function)
			break;
		RtlVirtualUnwind(0, base, context->Rip, function, context, &data, &establisher, NULL);
	}
}
#endif

OWN(void, _vacopy)(va_list *to, va_list from) { va_copy(*to, from); }

OWN(int, __swprintf_l)(wchar_t *buffer, const wchar_t *text, void *locale, ...)
{
	va_list list;
	va_start(list, locale);
	const int length = raven_crt__vswprintf_l(buffer, text, locale, list);
	va_end(list);
	return length;
}

/* A number as the C library's long double, which is a double here; the answer says how it went, as the other conversions into place do. */
OWN(int, __STRINGTOLD_L)(double *value, char **end, const char *text, int multiple, void *locale)
{
	errno = 0;
	*value = raven_strtod(text, end);
	return errno == 34 ? (*value ? 3 : 4) : 0;
}

OWN(int, feraiseexcept)(int flags)
{
	raise_flags(raven_crt__statusfp() | ((unsigned)flags & FLOAT_STANDARD));
	return 0;
}

OWN(int, feupdateenv)(const FloatEnvironment *from)
{
	const unsigned raised = raven_crt__statusfp() & FLOAT_STANDARD;
	raven_crt_fesetenv(from);
	return raven_crt_feraiseexcept((int)raised);
}

__asm__(".section .drectve\n\t.ascii \""
	" -export:__clean_type_info_names_internal=raven_type_info_names_clean -export:__create_locale=_create_locale -export:__free_locale=_free_locale"
	" -export:__get_current_locale=_get_current_locale -export:__vswprintf_l=raven_crt__vswprintf_l -export:_calloc_crt=calloc"
	" -export:_malloc_crt=malloc -export:_realloc_crt=realloc"
	"\"\n\t.text");

/* ---- the debug library's names, which msvcrtd.dll has ---- */

/* The heap keeps no marks of its own here, so there is never anything to report, and the settings are only kept. */
OWN(int, _crtDbgFlag);
OWN(long, _crtBreakAlloc);
OWN(long, _crtAssertBusy);
OWN(int *, __p__crtDbgFlag)(void) { return &raven_crt__crtDbgFlag; }
OWN(long *, __p__crtBreakAlloc)(void) { return &raven_crt__crtBreakAlloc; }
OWN(long *, __p__crtAssertBusy)(void) { return &raven_crt__crtAssertBusy; }
OWN(int, _CrtSetDbgFlag)(int flags) { return InterlockedExchange((volatile LONG *)&raven_crt__crtDbgFlag, flags); }
OWN(long, _CrtSetBreakAlloc)(long number) { return InterlockedExchange((volatile LONG *)&raven_crt__crtBreakAlloc, number); }
OWN(void *, _CrtSetDumpClient)(void *client) { return NULL; }
OWN(int, _CrtCheckMemory)(void) { return HeapValidate(GetProcessHeap(), 0, NULL); }
OWN(int, _CrtDumpMemoryLeaks)(void) { return 0; }

static void *report_hook;
static int report_modes[3] = {4, 4, 4};
OWN(void *, _CrtSetReportHook)(void *hook) { return InterlockedExchangePointer(&report_hook, hook); }
/* -1 asks for the mode in effect. */
OWN(int, _CrtSetReportMode)(int kind, int mode)
{
	if (kind < 0 || kind > 2)
		return -1;
	const int before = report_modes[kind];
	if (mode != -1)
		report_modes[kind] = mode;
	return before;
}

/* A report goes to the program's hook and then to the debugger; the answer 1 would ask for a break into it. */
OWN(int, _CrtDbgReport)(int kind, const char *file, int line, const char *module, const char *text, ...)
{
	char said[1024], whole[1200];
	int answer = 0;
	va_list list;
	va_start(list, text);
	said[0] = 0;
	if (text)
		_vsnprintf(said, sizeof said - 1, text, list);
	va_end(list);
	said[sizeof said - 1] = 0;
	_snprintf(whole, sizeof whole - 1, file ? "%s(%d) : %s\n" : "%.0s%.0d%s\n", file ? file : "", file ? line : 0, said);
	whole[sizeof whole - 1] = 0;
	if (report_hook && ((int (__cdecl *)(int, char *, int *))report_hook)(kind, whole, &answer))
		return answer;
	OutputDebugStringA(whole);
	return 0;
}

/* The blocks are ordinary ones, whatever file and line asks for them. */
OWN(void *, _malloc_dbg)(size_t size, int kind, const char *file, int line) { return malloc(size); }
OWN(void *, _calloc_dbg)(size_t count, size_t size, int kind, const char *file, int line) { return calloc(count, size); }
OWN(void *, _realloc_dbg)(void *block, size_t size, int kind, const char *file, int line) { return realloc(block, size); }
OWN(void *, _expand_dbg)(void *block, size_t size, int kind, const char *file, int line) { return _expand(block, size); }
OWN(void, _free_dbg)(void *block, int kind) { free(block); }
OWN(size_t, _msize_dbg)(void *block, int kind) { return _msize(block); }
