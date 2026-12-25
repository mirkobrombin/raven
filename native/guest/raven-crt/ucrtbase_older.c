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
TOLD_VARIABLE(const unsigned short *, _pwctype, = raven_character_classes + 1)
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

/* The C locale in every category, which nothing has to be locked for. */
VARIABLE(LCID, __lc_handle, [6])
VARIABLE(unsigned, __lc_collate_cp)
VARIABLE(int, __setlc_active)
VARIABLE(int, __unguarded_readlc_active)
__asm__(".section .drectve\n\t.ascii \" -export:__lc_collate=raven_crt___lc_handle,DATA\"\n\t.text");
OWN(LCID *, ___lc_handle_func)(void) { return raven_crt___lc_handle; }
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
static unsigned output_format;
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
	const void *const raven_##own##_vtable[] = {(const void *)raven_exception_delete, (const void *)raven_exception_what}; \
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
DERIVED(bad_cast, "bad_cast", "bad cast")
DERIVED(bad_typeid, "bad_typeid", "bad typeid")
DERIVED(non_rtti_object, "__non_rtti_object", "no RTTI data")
DECORATED("??0bad_cast@@QAE@ABQBD@Z", "??0bad_cast@@QEAA@AEBQEBD@Z", "raven_bad_cast_construct_from")
DECORATED("??0bad_cast@@AAE@PBQBD@Z", "??0bad_cast@@AEAA@PEBQEBD@Z", "raven_bad_cast_construct_from")
DECORATED("??_Fbad_cast@@QAEXXZ", "??_Fbad_cast@@QEAAXXZ", "raven_bad_cast_default")
DECORATED("??_Fbad_typeid@@QAEXXZ", "??_Fbad_typeid@@QEAAXXZ", "raven_bad_typeid_default")
DECORATED("??_Gexception@@UAEPAXI@Z", "??_Gexception@@UEAAPEAXI@Z", "raven_exception_delete")
