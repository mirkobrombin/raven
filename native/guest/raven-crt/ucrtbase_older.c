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
