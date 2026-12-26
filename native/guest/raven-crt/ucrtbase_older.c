/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What only msvcrt.dll and the C runtimes before it export: names whose times and sizes have the width of the program, variables that
 * programs read themselves, the exceptions of the first C++ library, and the entry points of crtdll.dll, msvcrt20.dll and msvcrt40.dll,
 * which the runtime also serves from here. Included by ucrtbase.c. */

/* ---- names that follow the width of the program ---- */

#ifdef _WIN64
__asm__(".section .drectve\n\t.ascii \""
	" -export:ctime=_ctime64 -export:difftime=_difftime64 -export:gmtime=_gmtime64 -export:localtime=_localtime64 -export:mktime=_mktime64"
	" -export:_mkgmtime=_mkgmtime64 -export:_wctime=_wctime64 -export:_ftime=_ftime64 -export:_futime=_futime64 -export:_utime=_utime64"
	" -export:_wutime=_wutime64 -export:_fstat=_fstat64i32 -export:_fstati64=_fstat64 -export:_wstati64=_wstat64"
	" -export:_findfirst=_findfirst64i32 -export:_findnext=_findnext64i32 -export:_findfirsti64=_findfirst64 -export:_findnexti64=_findnext64"
	" -export:_wfindfirst=raven_crt__wfindfirst64i32 -export:_wfindnext=raven_crt__wfindnext64i32 -export:_wfindfirsti64=_wfindfirst64"
	" -export:_wfindnexti64=_wfindnext64 -export:_setjmpex=__intrinsic_setjmp -export:setjmp=__intrinsic_setjmp"
	"\"\n\t.text");
#else
__asm__(".section .drectve\n\t.ascii \""
	" -export:ctime=_ctime32 -export:difftime=_difftime32 -export:gmtime=_gmtime32 -export:localtime=_localtime32 -export:mktime=_mktime32"
	" -export:_mkgmtime=_mkgmtime32 -export:_wctime=_wctime32 -export:_ftime=_ftime32 -export:_futime=_futime32 -export:_utime=_utime32"
	" -export:_wutime=_wutime32 -export:_fstat=raven_crt__fstat32 -export:_fstati64=raven_crt__fstat32i64 -export:_wstati64=_wstat32i64"
	" -export:_findfirst=raven_crt__findfirst32 -export:_findnext=raven_crt__findnext32 -export:_findfirsti64=raven_crt__findfirst32i64"
	" -export:_findnexti64=raven_crt__findnext32i64 -export:_wfindfirst=raven_crt__wfindfirst32 -export:_wfindnext=raven_crt__wfindnext32"
	" -export:_wfindfirsti64=raven_crt__wfindfirst32i64 -export:_wfindnexti64=raven_crt__wfindnext32i64"
	"\"\n\t.text");
#endif

/* The same functions under their older names. */
__asm__(".section .drectve\n\t.ascii \""
	" -export:_strcmpi=_stricmp -export:_mbscat=strcat -export:_mbscpy=strcpy -export:_mbsncoll=raven_crt__mbsncmp"
	" -export:_mbsnicoll=raven_crt__mbsnicmp -export:_mbsncoll_l=raven_crt__mbsncmp -export:_mbsnicoll_l=raven_crt__mbsnicmp"
	" -export:__CppXcptFilter=raven_crt__XcptFilter"
	"\"\n\t.text");

/* ---- variables ---- */

/* The public headers name these through accessor macros. */
#undef _osver
#undef _winver
#undef _winmajor
#undef _winminor
#undef _osplatform
#undef _fileinfo
#undef _amblksiz
#undef _HUGE
#undef _pgmptr
#undef _wpgmptr
#undef _pctype
#undef _pwctype
#undef _ctype
#undef _mbctype
#undef _environ
#undef _wenviron
#undef __lc_handle
#undef __lc_collate_cp
#undef __setlc_active
#undef __unguarded_readlc_active
#undef _aexit_rtn

#define VARIABLE(type, name, ...) \
	__asm__(".section .drectve\n\t.ascii \" -export:" #name "=raven_crt_" #name ",DATA\"\n\t.text"); \
	type raven_crt_##name __VA_ARGS__;
/* A variable, and the function that tells where it is. */
#define TOLD_VARIABLE(type, name, ...) \
	VARIABLE(type, name, __VA_ARGS__) \
	OWN(type *, __p_##name)(void) { return &raven_crt_##name; }
/* One of the fields of the version: the variable, its place, and its checked reader. */
#define VERSION_VARIABLE(name) \
	TOLD_VARIABLE(unsigned, name) \
	OWN(int, _get##name)(unsigned *out) \
	{ \
		if (!out) \
			return set_errno(22), 22; \
		*out = raven_crt_##name; \
		return 0; \
	}

VERSION_VARIABLE(_osver)
VERSION_VARIABLE(_winver)
VERSION_VARIABLE(_winmajor)
VERSION_VARIABLE(_winminor)
VARIABLE(unsigned, _osplatform)
OWN(int, _get_osplatform)(unsigned *out)
{
	if (!out)
		return set_errno(22), 22;
	*out = raven_crt__osplatform;
	return 0;
}

TOLD_VARIABLE(int, _fileinfo, = -1)
TOLD_VARIABLE(unsigned, _amblksiz, = 16)
VARIABLE(double, _HUGE, = __builtin_inf())
VARIABLE(char *, _pgmptr)
VARIABLE(wchar_t *, _wpgmptr)
TOLD_VARIABLE(const unsigned short *, _pctype, = raven_character_classes + 1)
TOLD_VARIABLE(const unsigned short *, _pwctype, = raven_wide_classes + 1)
__asm__(".section .drectve\n\t.ascii \" -export:_ctype=raven_character_classes,DATA -export:_mbctype=raven_byte_classes,DATA"
	" -export:_environ=environment,DATA -export:_wenviron=wide_environment,DATA\"\n\t.text");

OWN(long *, __p__timezone)(void) { return &_timezone; }
OWN(long *, __p__dstbias)(void) { return &_dstbias; }
OWN(int *, __p__daylight)(void) { return &_daylight; }
OWN(char **, __p__tzname)(void) { return _tzname; }
OWN(wchar_t ***, __p___winitenv)(void) { return &__winitenv; }

OWN(int, _get_environ)(char ***out)
{
	if (!out)
		return set_errno(22), 22;
	*out = environment;
	return 0;
}

OWN(int, _get_wenviron)(wchar_t ***out)
{
	if (!out)
		return set_errno(22), 22;
	*out = wide_environment;
	return 0;
}

/* The other case of each letter of one byte, by the code page. */
OWN(unsigned char *, __p__mbcasemap)(void)
{
	static unsigned char table[256];
	for (unsigned c = 0; c < 256; ++c) {
		const char byte = (char)c;
		char small = byte, capital = byte;
		LCMapStringA(LOCALE_USER_DEFAULT, LCMAP_LOWERCASE, &byte, 1, &small, 1);
		LCMapStringA(LOCALE_USER_DEFAULT, LCMAP_UPPERCASE, &byte, 1, &capital, 1);
		table[c] = (unsigned char)(small != byte ? small : capital != byte ? capital : 0);
	}
	return table;
}

/* ---- the locale the older runtime keeps ---- */

/* What setting the program's locale changes of it. */
VARIABLE(LCID, __lc_handle, [6])
VARIABLE(unsigned, __lc_collate_cp)
VARIABLE(int, __setlc_active)
VARIABLE(int, __unguarded_readlc_active)
__asm__(".section .drectve\n\t.ascii \" -export:__lc_collate=raven_crt___lc_handle,DATA\"\n\t.text");
OWN(int, ___setlc_active_func)(void) { return raven_crt___setlc_active; }
OWN(int *, ___unguarded_readlc_active_add_func)(void) { return &raven_crt___unguarded_readlc_active; }

OWN(int, __crtCompareStringA)(LCID locale, DWORD flags, const char *a, int a_length, const char *b, int b_length)
{
	return CompareStringA(locale, flags, a, a_length, b, b_length);
}
OWN(int, __crtCompareStringW)(LCID locale, DWORD flags, const wchar_t *a, int a_length, const wchar_t *b, int b_length)
{
	return CompareStringW(locale, flags, a, a_length, b, b_length);
}
OWN(int, __crtGetLocaleInfoW)(LCID locale, LCTYPE type, wchar_t *out, int size) { return GetLocaleInfoW(locale, type, out, size); }
OWN(BOOL, __crtGetStringTypeW)(DWORD kept, DWORD type, const wchar_t *text, int length, WORD *out) { return GetStringTypeW(type, text, length, out); }
OWN(int, __crtLCMapStringW)(LCID locale, DWORD flags, const wchar_t *text, int length, wchar_t *out, int size, unsigned page, int errors)
{
	return LCMapStringW(locale, flags, text, length, out, size);
}
OWN(int, __crtLCMapStringA)(LCID locale, DWORD flags, const char *text, int length, char *out, int size, unsigned page, int errors)
{
	const int wide_length = MultiByteToWideChar(page, errors ? MB_ERR_INVALID_CHARS : 0, text, length, NULL, 0);
	wchar_t *const wide = wide_length ? malloc((size_t)wide_length * 2 * sizeof *wide) : NULL;
	int result = 0;
	if (wide) {
		MultiByteToWideChar(page, 0, text, length, wide, wide_length);
		if (flags & LCMAP_SORTKEY)
			result = LCMapStringW(locale, flags, wide, wide_length, (wchar_t *)out, size);
		else if ((result = LCMapStringW(locale, flags, wide, wide_length, wide + wide_length, wide_length)))
			result = WideCharToMultiByte(page, 0, wide + wide_length, result, out, size, NULL, NULL);
		free(wide);
	}
	return result;
}

/* ---- single bytes of multibyte text ---- */

static int byte_kana(unsigned c) { return mb_japanese() && c >= 0xa6 && c <= 0xdf; }
static int byte_kana_mark(unsigned c) { return mb_japanese() && c >= 0xa1 && c <= 0xa5; }
#define BYTE_CLASS(name, answer) \
	OWN(int, name)(unsigned value) { const unsigned c = value & 0xff; return answer; } \
	OWN(int, name##_l)(unsigned value, void *locale) { return raven_crt_##name(value); }
#define ONE_BYTE(classes) (c < 0x80 && (raven_character_classes[c + 1] & (classes)))
BYTE_CLASS(_ismbbalnum, ONE_BYTE(0x107) || byte_kana(c))
BYTE_CLASS(_ismbbalpha, ONE_BYTE(0x103) || byte_kana(c))
BYTE_CLASS(_ismbbgraph, ONE_BYTE(0x117) || byte_kana(c) || byte_kana_mark(c))
BYTE_CLASS(_ismbbprint, ONE_BYTE(0x117) || c == ' ' || byte_kana(c) || byte_kana_mark(c))
BYTE_CLASS(_ismbbpunct, ONE_BYTE(0x10) || byte_kana_mark(c))
BYTE_CLASS(_ismbbblank, c == ' ' || c == '\t')
BYTE_CLASS(_ismbbkalnum, byte_kana(c))
BYTE_CLASS(_ismbbkprint, byte_kana(c) || byte_kana_mark(c))
BYTE_CLASS(_ismbbkpunct, byte_kana_mark(c))

/* ---- memory and settings of the heap that programs no longer have a say in ---- */

OWN(int, _heapadd)(void *block, size_t size) { set_errno(40); return -1; }
OWN(int, _heapset)(unsigned fill) { return _heapchk(); }
OWN(size_t, _heapused)(size_t *used, size_t *committed) { set_errno(40); return 0; }
OWN(size_t, _get_sbh_threshold)(void) { return 0; }
OWN(int, _set_sbh_threshold)(size_t threshold) { return !threshold; }

/* Whether the exponent of a number has two digits when it can. */
OWN(unsigned, _get_output_format)(void) { return output_format; }
OWN(unsigned, _set_output_format)(unsigned format)
{
	const unsigned previous = output_format;
	output_format = format;
	return previous;
}

OWN(void, _invalid_parameter)(const wchar_t *expression, const wchar_t *function, const wchar_t *file, unsigned line, uintptr_t kept)
{
	if (current_invalid_parameter_handler)
		current_invalid_parameter_handler(expression, function, file, line, kept);
}

OWN(float, frexpf)(float value, int *exponent) { return (float)frexp(value, exponent); }

/* A number in the format of the processor's registers. */
OWN(int, __STRINGTOLD)(unsigned char *out, char **end, const char *text, int many)
{
	const double value = raven_strtod(text, end);
	__asm__ volatile("fldl %1\n\tfstpt %0" : "=m"(*(unsigned char(*)[10])out) : "m"(value));
	return 0;
}

/* The handler of an arithmetic exception is asked only by programs that turn those exceptions on; the exception stays with the others. */
OWN(int, _fpieee_flt)(unsigned long code, EXCEPTION_POINTERS *pointers, void *handler) { return EXCEPTION_CONTINUE_SEARCH; }

/* ---- the exceptions of the C++ runtime before namespaces ---- */

#ifdef __i386__
#define DECORATED(name32, name64, target) __asm__(".section .drectve\n\t.ascii \" -export:" name32 "=" target "\"\n\t.text");
#else
#define DECORATED(name32, name64, target) __asm__(".section .drectve\n\t.ascii \" -export:" name64 "=" target "\"\n\t.text");
#endif

/* An exception derived from exception with nothing of its own but its table of virtual functions. */
#define DERIVED(own, name, defaults) \
	exception_object *THISCALL raven_##own##_construct(exception_object *self, const char *message) \
	{ \
		set_message(self, message); \
		self->vtable = raven_##own##_vtable; \
		return self; \
	} \
	exception_object *THISCALL raven_##own##_construct_from(exception_object *self, const char *const *message) \
	{ \
		return raven_##own##_construct(self, *message); \
	} \
	exception_object *THISCALL raven_##own##_copy(exception_object *self, const exception_object *other) \
	{ \
		raven_exception_copy(self, other); \
		self->vtable = raven_##own##_vtable; \
		return self; \
	} \
	void THISCALL raven_##own##_default(exception_object *self) { raven_##own##_construct(self, defaults); } \
	DECORATED("??0" name "@@QAE@PBD@Z", "??0" name "@@QEAA@PEBD@Z", "raven_" #own "_construct") \
	DECORATED("??0" name "@@QAE@ABV0@@Z", "??0" name "@@QEAA@AEBV0@@Z", "raven_" #own "_copy") \
	DECORATED("??1" name "@@UAE@XZ", "??1" name "@@UEAA@XZ", "raven_exception_destroy") \
	DECORATED("??4" name "@@QAEAAV0@ABV0@@Z", "??4" name "@@QEAAAEAV0@AEBV0@@Z", "raven_exception_assign") \
	DECORATED("??_7" name "@@6B@", "??_7" name "@@6B@", "raven_" #own "_vtable,DATA") \
	DECORATED("??_E" name "@@UAEPAXI@Z", "??_E" name "@@UEAAPEAXI@Z", "raven_exception_delete") \
	DECORATED("??_G" name "@@UAEPAXI@Z", "??_G" name "@@UEAAPEAXI@Z", "raven_exception_delete")
CLASS_TABLE(bad_cast, "bad_cast@@", 2, 1, REFERENCE("raven_base_bad_cast") REFERENCE("raven_base_exception"));
CLASS_TABLE(bad_typeid, "bad_typeid@@", 2, 1, REFERENCE("raven_base_bad_typeid") REFERENCE("raven_base_exception"));
CLASS_TABLE(non_rtti_object, "__non_rtti_object@@", 3, 2,
	REFERENCE("raven_base_non_rtti_object") REFERENCE("raven_base_bad_typeid") REFERENCE("raven_base_exception"));
DERIVED(bad_cast, "bad_cast", "bad cast")
DERIVED(bad_typeid, "bad_typeid", "bad typeid")
DERIVED(non_rtti_object, "__non_rtti_object", "no RTTI data")
DECORATED("??0bad_cast@@QAE@ABQBD@Z", "??0bad_cast@@QEAA@AEBQEBD@Z", "raven_bad_cast_construct_from")
DECORATED("??0bad_cast@@AAE@PBQBD@Z", "??0bad_cast@@AEAA@PEBQEBD@Z", "raven_bad_cast_construct_from")
DECORATED("??_Fbad_cast@@QAEXXZ", "??_Fbad_cast@@QEAAXXZ", "raven_bad_cast_default")
DECORATED("??_Fbad_typeid@@QAEXXZ", "??_Fbad_typeid@@QEAAXXZ", "raven_bad_typeid_default")
DECORATED("??_Gexception@@UAEPAXI@Z", "??_Gexception@@UEAAPEAXI@Z", "raven_exception_delete")

void *raven_operator_new_debug(size_t size, int kind, const char *file, int line) { return raven_operator_new(size); }
OWN(void, unexpected)(void)
{
	raven_crt__get_unexpected()();
	terminate();
}
/* Programs can only take the handler away this way. */
terminate_handler raven_set_new_handler_none(terminate_handler handler)
{
	_set_new_handler(NULL);
	return NULL;
}
DECORATED("??2@YAPAXIHPBDH@Z", "??2@YAPEAX_KHPEBDH@Z", "raven_operator_new_debug")
DECORATED("??_U@YAPAXIHPBDH@Z", "??_U@YAPEAX_KHPEBDH@Z", "raven_operator_new_debug")
#ifdef __i386__
DECORATED("??_U@YAPAXI@Z", "", "raven_operator_new")
DECORATED("??_V@YAXPAX@Z", "", "raven_operator_delete")
#endif
DECORATED("?_query_new_handler@@YAP6AHI@ZXZ", "?_query_new_handler@@YAP6AH_K@ZXZ", "raven_crt__query_new_handler")
DECORATED("?_query_new_mode@@YAHXZ", "?_query_new_mode@@YAHXZ", "_query_new_mode")
DECORATED("?_set_se_translator@@YAP6AXIPAU_EXCEPTION_POINTERS@@@ZP6AXI0@Z@Z", "?_set_se_translator@@YAP6AXIPEAU_EXCEPTION_POINTERS@@@ZP6AXI0@Z@Z",
	"raven_crt__set_se_translator")
DECORATED("?before@type_info@@QBEHABV1@@Z", "?before@type_info@@QEBAHAEBV1@@Z", "raven_type_info_before")
DECORATED("?set_new_handler@@YAP6AXXZP6AXXZ@Z", "?set_new_handler@@YAP6AXXZP6AXXZ@Z", "raven_set_new_handler_none")
DECORATED("?set_terminate@@YAP6AXXZP6AXXZ@Z", "?set_terminate@@YAP6AXXZP6AXXZ@Z", "set_terminate")
DECORATED("?set_unexpected@@YAP6AXXZP6AXXZ@Z", "?set_unexpected@@YAP6AXXZP6AXXZ@Z", "raven_crt_set_unexpected")
DECORATED("?unexpected@@YAXXZ", "?unexpected@@YAXXZ", "raven_crt_unexpected")
#ifdef _WIN64
DECORATED("", "?_set_new_handler@@YAP6AH_K@ZP6AH0@Z@Z", "_set_new_handler")
#endif

/* ---- C++ exceptions that a program catches as structured ones ---- */

/* Whether the exception is the one being handled, thrown on. */
OWN(int, __CxxDetectRethrow)(EXCEPTION_POINTERS *pointers)
{
	return pointers && cxx_record(pointers->ExceptionRecord) && !pointers->ExceptionRecord->ExceptionInformation[2];
}

/* The bookkeeping of one such handler: the object it holds. */
typedef struct {
	held_object held;
	void *kept[5];
} seh_catch;
OWN(int, __CxxQueryExceptionSize)(void) { return sizeof(seh_catch); }

OWN(int, __CxxRegisterExceptionObject)(EXCEPTION_POINTERS **pointers, seh_catch *place)
{
	const EXCEPTION_RECORD *const record = pointers && *pointers ? (*pointers)->ExceptionRecord : NULL;
	raven_crt__CreateFrameInfo(&place->held, cxx_record(record) ? (void *)record->ExceptionInformation[1] : NULL);
	place->kept[0] = cxx_record(record) ? (void *)record : NULL;
	if (thread_errors()->throwing > 0)
		--thread_errors()->throwing;
	return 1;
}

OWN(void, __CxxUnregisterExceptionObject)(seh_catch *place, int thrown_on)
{
	raven_crt__FindAndUnlinkFrame(&place->held);
	if (!thrown_on && place->kept[0] && raven_crt__IsExceptionObjectToBeDestroyed(place->held.object))
		raven_crt___DestructExceptionObject(place->kept[0], 1);
}

/* Takes an exception of the wanted type, any when none is given, and a copy of its object. */
OWN(int, __CxxExceptionFilter)(EXCEPTION_POINTERS *pointers, const cxx_type *wanted, unsigned flags, void *copy)
{
	const EXCEPTION_RECORD *const record = pointers ? pointers->ExceptionRecord : NULL;
	if (!cxx_record(record) || !record->ExceptionInformation[2])
		return EXCEPTION_CONTINUE_SEARCH;
	const cxx_throw_info *const info = (const cxx_throw_info *)record->ExceptionInformation[2];
	void *const object = (void *)record->ExceptionInformation[1];
	if (wanted) {
#ifdef __i386__
		const cxx_catch block = {.flags = flags & ~CATCH_REFERENCE, .type = wanted, .offset = 0};
		const cxx_catchable *const type = caught_type(info, &block);
		cxx_frame *const frame = (cxx_frame *)((char *)copy - offsetof(cxx_frame, ebp));
		if (type && copy)
			copy_object(object, frame, &block, type);
#else
		const cxx_catch block = {.flags = flags & ~CATCH_REFERENCE};
		const cxx_catchable *const type = caught_type(info, record->ExceptionInformation[3], wanted, flags);
		if (type && copy)
			copy_object(object, (ULONG64)copy, &block, type, record->ExceptionInformation[3]);
#endif
		if (!type)
			return EXCEPTION_CONTINUE_SEARCH;
	}
	return EXCEPTION_EXECUTE_HANDLER;
}

/* ---- structured exceptions ---- */

/* The compiler gives a __finally block the answer itself; only code written by hand asks this. */
OWN(int, _abnormal_termination)(void) { return 0; }

#ifdef _WIN64
OWN(void, _local_unwind)(void *frame, void *target) { RtlUnwind(frame, target, NULL, NULL); }
#else
/* The handler of the frames the first compilers made, whose tables _except_handler3's have the layout of. */
OWN(EXCEPTION_DISPOSITION, _except_handler2)(EXCEPTION_RECORD *record, cxx_registration *link, CONTEXT *context, void *dispatcher)
{
	seh3_frame *const frame = seh3_of(link);
	if (record->ExceptionFlags & (EXCEPTION_UNWINDING | EXCEPTION_EXIT_UNWIND)) {
		raven_crt__local_unwind2(link, -1);
		return ExceptionContinueSearch;
	}
	EXCEPTION_POINTERS pointers = {record, context};
	frame->pointers = &pointers;
	for (int level = frame->level; level != -1; level = frame->scopes[level].enclosing) {
		const seh4_scope *const scope = &frame->scopes[level];
		const int verdict = scope->filter ? (int)(INT_PTR)raven_call_with_frame(scope->filter, frame + 1) : 0;
		if (verdict < 0)
			return ExceptionContinueExecution;
		if (!verdict)
			continue;
		raven_unwind(link, NULL, record, NULL);
		raven_crt__local_unwind2(link, level);
		frame->level = scope->enclosing;
		raven_enter_block(scope->handler, (char *)(frame + 1));
	}
	return ExceptionContinueSearch;
}

/* ---- divisions that worked around the first Pentium, and the processor's ports ---- */

#define ROUTINE(name, body) __asm__(".section .drectve\n\t.ascii \" -export:" #name "\"\n\t.text\n\t.globl _" #name "\n_" #name ":\n\t" body "\n");
/* A jump out of these frames leaves nothing to undo that the unwinding did not. */
ROUTINE(__CxxLongjmpUnwind, "ret $4")
ROUTINE(_seh_longjmp_unwind, "ret $4")
ROUTINE(_seh_longjmp_unwind4, "ret $4")
ROUTINE(_adj_fdiv_m32, "fdivs 4(%esp)\n\tret $4")
ROUTINE(_adj_fdiv_m64, "fdivl 4(%esp)\n\tret $8")
ROUTINE(_adj_fdiv_m16i, "fidivs 4(%esp)\n\tret $4")
ROUTINE(_adj_fdiv_m32i, "fidivl 4(%esp)\n\tret $4")
ROUTINE(_adj_fdivr_m32, "fdivrs 4(%esp)\n\tret $4")
ROUTINE(_adj_fdivr_m64, "fdivrl 4(%esp)\n\tret $8")
ROUTINE(_adj_fdivr_m16i, "fidivrs 4(%esp)\n\tret $4")
ROUTINE(_adj_fdivr_m32i, "fidivrl 4(%esp)\n\tret $4")
ROUTINE(_adj_fdiv_r, "ret")
ROUTINE(_adj_fpatan, "fpatan\n\tret")
ROUTINE(_adj_fprem, "fprem\n\tret")
ROUTINE(_adj_fprem1, "fprem1\n\tret")
ROUTINE(_adj_fptan, "fptan\n\tret")
/* st(1) by st(0), which goes, and the other way round. */
ROUTINE(_safe_fdiv, ".byte 0xde, 0xf9\n\tret")
ROUTINE(_safe_fdivr, ".byte 0xde, 0xf1\n\tret")
ROUTINE(_safe_fprem, "fprem\n\tret")
ROUTINE(_safe_fprem1, "fprem1\n\tret")
ROUTINE(_inp, "movw 4(%esp), %dx\n\txorl %eax, %eax\n\tinb %dx, %al\n\tret")
ROUTINE(_inpw, "movw 4(%esp), %dx\n\txorl %eax, %eax\n\tinw %dx, %ax\n\tret")
ROUTINE(_inpd, "movw 4(%esp), %dx\n\tinl %dx, %eax\n\tret")
ROUTINE(_outp, "movw 4(%esp), %dx\n\tmovl 8(%esp), %eax\n\toutb %al, %dx\n\tret")
ROUTINE(_outpw, "movw 4(%esp), %dx\n\tmovl 8(%esp), %eax\n\toutw %ax, %dx\n\tret")
ROUTINE(_outpd, "movw 4(%esp), %dx\n\tmovl 8(%esp), %eax\n\toutl %eax, %dx\n\tret")

/* ---- crtdll.dll, msvcrt20.dll and msvcrt40.dll ---- */

OWN(void, _mtlock)(CRITICAL_SECTION *section) { EnterCriticalSection(section); }
OWN(void, _mtunlock)(CRITICAL_SECTION *section) { LeaveCriticalSection(section); }
OWN(int, _matherr)(void *exception) { return 0; }

OWN(void, __GetMainArgs)(int *count, char ***vector, char ***environment_out, int wildcard)
{
	int startup = 0;
	__getmainargs(count, vector, environment_out, wildcard, &startup);
}

/* crtdll's variables have names of their own, and are what the others are. */
VARIABLE(unsigned, _baseversion_dll)
VARIABLE(unsigned, _basemajor_dll)
VARIABLE(unsigned, _baseminor_dll)
VARIABLE(unsigned, _osversion_dll)
VARIABLE(unsigned, _osmajor_dll)
VARIABLE(unsigned, _osminor_dll)
VARIABLE(unsigned, _osmode_dll, = 1)
VARIABLE(unsigned, _cpumode_dll, = 1)
__asm__(".section .drectve\n\t.ascii \""
	" -export:_HUGE_dll=raven_crt__HUGE,DATA -export:__argc_dll=__argc,DATA -export:__argv_dll=__argv,DATA -export:_acmdln_dll=_acmdln,DATA"
	" -export:__mb_cur_max_dll=raven_mb_cur_max,DATA -export:_commode_dll=_commode,DATA -export:_fmode_dll=_fmode,DATA"
	" -export:_daylight_dll=_daylight,DATA -export:_timezone_dll=_timezone,DATA -export:_environ_dll=environment,DATA"
	" -export:_osver_dll=raven_crt__osver,DATA -export:_winver_dll=raven_crt__winver,DATA -export:_winmajor_dll=raven_crt__winmajor,DATA"
	" -export:_winminor_dll=raven_crt__winminor,DATA -export:_pctype_dll=raven_crt__pctype,DATA -export:_pgmptr_dll=raven_crt__pgmptr,DATA"
	" -export:_aexit_rtn_dll=raven_exit_routine,DATA -export:_sys_nerr_dll=_sys_nerr,DATA"
	/* The text functions of either width, narrow and by characters here. */
	" -export:_tccpy=raven_crt__mbccpy -export:_tclen=_mbclen -export:_tcschr=_mbschr -export:_tcsclen=raven_crt__mbslen -export:_tcscmp=_mbscmp"
	" -export:_tcscspn=_mbscspn -export:_tcsdec=_mbsdec -export:_tcsicmp=_mbsicmp -export:_tcsinc=_mbsinc -export:_tcslwr=raven_crt__mbslwr"
	" -export:_tcsnbcnt=raven_crt__mbsnbcnt -export:_tcsncat=raven_crt__mbsnbcat -export:_tcsnccat=raven_crt__mbsncat"
	" -export:_tcsnccmp=raven_crt__mbsncmp -export:_tcsnccnt=raven_crt__mbsnccnt -export:_tcsnccpy=raven_crt__mbsncpy"
	" -export:_tcsncicmp=raven_crt__mbsnicmp -export:_tcsncmp=_mbsnbcmp -export:_tcsncpy=raven_crt__mbsnbcpy"
	" -export:_tcsncset=raven_crt__mbsnset -export:_tcsnextc=raven_crt__mbsnextc -export:_tcsnicmp=_mbsnbicmp -export:_tcsninc=raven_crt__mbsninc"
	" -export:_tcsnset=raven_crt__mbsnbset -export:_tcspbrk=_mbspbrk -export:_tcsrchr=_mbsrchr -export:_tcsrev=_mbsrev"
	" -export:_tcsset=raven_crt__mbsset -export:_tcsspn=_mbsspn -export:_tcsspnp=raven_crt__mbsspnp -export:_tcsstr=_mbsstr"
	" -export:_tcstok=raven_crt__mbstok -export:_tcsupr=raven_crt__mbsupr"
	"\"\n\t.text");

/* The same for text of one byte a character. */
OWN(char *, _strdec)(const char *start, const char *at) { return start < at ? (char *)at - 1 : NULL; }
OWN(char *, _strinc)(const char *at) { return (char *)at + 1; }
OWN(unsigned, _strnextc)(const char *at) { return (unsigned char)*at; }
OWN(char *, _strspnp)(const char *text, const char *set)
{
	text += strspn(text, set);
	return *text ? (char *)text : NULL;
}
OWN(size_t, _strncnt)(const char *text, size_t count)
{
	size_t length = 0;
	while (length < count && text[length])
		++length;
	return length;
}
OWN(char *, _strninc)(const char *text, size_t count) { return (char *)text + raven_crt__strncnt(text, count); }
#endif

/* What ends the program when a function registered for its end asks for that. */
void (__cdecl *raven_exit_routine)(int) = _exit;
__asm__(".section .drectve\n\t.ascii \" -export:_aexit_rtn=raven_exit_routine,DATA\"\n\t.text");

/* The variables a program may read before it calls anything. */
static void older_attach(void)
{
	const DWORD version = GetVersion();
	raven_crt__winmajor = version & 0xff;
	raven_crt__winminor = version >> 8 & 0xff;
	raven_crt__winver = raven_crt__winmajor << 8 | raven_crt__winminor;
	raven_crt__osver = version >> 16 & 0x7fff;
	raven_crt__osplatform = VER_PLATFORM_WIN32_NT;
#ifdef __i386__
	raven_crt__osmajor_dll = raven_crt__winmajor;
	raven_crt__osminor_dll = raven_crt__winminor;
	raven_crt__osversion_dll = raven_crt__winver;
	raven_crt__basemajor_dll = 3;
	raven_crt__baseminor_dll = 10;
	raven_crt__baseversion_dll = 3 << 8 | 10;
#endif
	if (!environment)
		_initialize_narrow_environment();
	_get_pgmptr(&raven_crt__pgmptr);
	raven_crt__get_wpgmptr(&raven_crt__wpgmptr);
	raven_crt___p__mbctype();
}

/* The wide argument vector, which __wgetmainargs fills. */
OWN(wchar_t **, __wargv);

/* ---- times as msvcrt writes them ---- */

/* The day of the month keeps the zero in front that the Universal CRT writes as a blank. */
#define OLDER_DAY(character, text) \
	do { \
		character *const written = (text); \
		if (written && written[0] && written[8] == ' ') \
			written[8] = '0'; \
	} while (0)
#define OLDER_TIME_TEXT(name, character, time_type) \
	CRT character *raven_msvcrt_##name(const time_type *time) \
	{ \
		character *const text = name(time); \
		OLDER_DAY(character, text); \
		return text; \
	} \
	CRT int raven_msvcrt_##name##_s(character *buffer, size_t size, const time_type *time) \
	{ \
		const int result = name##_s(buffer, size, time); \
		if (!result) \
			OLDER_DAY(character, buffer); \
		return result; \
	}
OLDER_TIME_TEXT(asctime, char, RavenTime)
OLDER_TIME_TEXT(_wasctime, wchar_t, RavenTime)
OLDER_TIME_TEXT(_ctime64, char, long long)
OLDER_TIME_TEXT(_wctime64, wchar_t, long long)
OLDER_TIME_TEXT(_ctime32, char, long)
OLDER_TIME_TEXT(_wctime32, wchar_t, long)
#ifdef _WIN64
__asm__(".section .drectve\n\t.ascii \" -export:raven_msvcrt_ctime=raven_msvcrt__ctime64 -export:raven_msvcrt__wctime=raven_msvcrt__wctime64\"\n\t.text");
#else
__asm__(".section .drectve\n\t.ascii \" -export:raven_msvcrt_ctime=raven_msvcrt__ctime32 -export:raven_msvcrt__wctime=raven_msvcrt__wctime32\"\n\t.text");
#endif
