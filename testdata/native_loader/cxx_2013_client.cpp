// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// What programs of Visual C++ 2013 see of msvcp120.dll: streams, numbers read and written, facets, files, the texts of errors, the listing of
// directories, locks and threads. scripts/provision-cxx.py builds it with the headers msvcp120.dll itself is built with. Each line says what
// happened; cxx_2013_lines.inc holds what the same program says with Microsoft's library, and without arguments the lines are compared.

#include <Windows.h>

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>
#include <typeinfo>
#include <vector>

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef void *Handle;
struct Time {
	long long seconds;
	long nanoseconds;
};
struct ThreadId {
	void *handle;
	unsigned id;
};

// The newer headers declare some of these with other arguments, so the older ones are looked up.
template <class Function>
Function *found(const char *name)
{
	return reinterpret_cast<Function *>(GetProcAddress(GetModuleHandleW(L"msvcp120.dll"), name));
}

const auto Stod = found<double (const char *, char **, long)>("_Stod");
const auto Stodx = found<double (const char *, char **, long, int *)>("_Stodx");
const auto Stofx = found<float (const char *, char **, long, int *)>("_Stofx");
const auto Stolx = found<long (const char *, char **, int, int *)>("_Stolx");
const auto Stoulx = found<unsigned long (const char *, char **, int, int *)>("_Stoulx");
const auto Stollx = found<long long (const char *, char **, int, int *)>("_Stollx");
const auto Stoullx = found<unsigned long long (const char *, char **, int, int *)>("_Stoullx");
const auto Dtest = found<short (double *)>("_Dtest");
const auto Dscale = found<short (double *, long)>("_Dscale");
const auto Dunscale = found<short (short *, double *)>("_Dunscale");
const auto Exp = found<short (double *, double, short)>("_Exp");
const auto Cosh = found<double (double, double)>("_Cosh");
const auto Sinh = found<double (double, double)>("_Sinh");
const auto Poly = found<double (double, const double *, int)>("_Poly");
const auto Xp_setw = found<double *(double *, int, double)>("_Xp_setw");
const auto Xp_invx = found<double *(double *, int, double *)>("_Xp_invx");
const auto Xp_sqrtx = found<double *(double *, int, double *)>("_Xp_sqrtx");
const auto Xp_subx = found<double *(double *, int, const double *, int)>("_Xp_subx");
const auto Xp_mulx = found<double *(double *, int, const double *, int, double *)>("_Xp_mulx");
const auto Xp_getw = found<double (const double *, int)>("_Xp_getw");
const auto Mtx_init = found<int (Handle *, int)>("_Mtx_init");
const auto Mtx_destroy = found<void (Handle *)>("_Mtx_destroy");
const auto Mtx_lock = found<int (Handle *)>("_Mtx_lock");
const auto Mtx_trylock = found<int (Handle *)>("_Mtx_trylock");
const auto Mtx_timedlock = found<int (Handle *, const Time *)>("_Mtx_timedlock");
const auto Mtx_unlock = found<int (Handle *)>("_Mtx_unlock");
const auto Mtx_current_owns = found<int (Handle *)>("_Mtx_current_owns");
const auto Cnd_init = found<int (Handle *)>("_Cnd_init");
const auto Cnd_destroy = found<void (Handle *)>("_Cnd_destroy");
const auto Cnd_wait = found<int (Handle *, Handle *)>("_Cnd_wait");
const auto Cnd_timedwait = found<int (Handle *, Handle *, const Time *)>("_Cnd_timedwait");
const auto Cnd_signal = found<int (Handle *)>("_Cnd_signal");
const auto Cnd_broadcast = found<int (Handle *)>("_Cnd_broadcast");
const auto Tss_create = found<int (int *, void(__cdecl *)(void *))>("_Tss_create");
const auto Tss_delete = found<int (int)>("_Tss_delete");
const auto Tss_set = found<int (int, void *)>("_Tss_set");
const auto Tss_get = found<void *(int)>("_Tss_get");
const auto Thrd_create = found<int (ThreadId *, int(__cdecl *)(void *), void *)>("_Thrd_create");
const auto Thrd_join = found<int (ThreadId, int *)>("_Thrd_join");
const auto Thrd_detach = found<int (ThreadId)>("_Thrd_detach");
const auto Thrd_equal = found<int (ThreadId, ThreadId)>("_Thrd_equal");
const auto Thrd_current = found<ThreadId ()>("_Thrd_current");
const auto Call_once = found<void (int *, void(__cdecl *)())>("_Call_once");
const auto xtime_get = found<int (Time *, int)>("xtime_get");

extern "C" {

// The start of the runtime frees the names of types with it; none is asked for here.
void __cdecl __std_type_info_destroy_list(void *) {}

BOOL APIENTRY raven_library_entry(HMODULE module, DWORD reason, void *process_ends);
void raven_threads_detached(void) {}

}
