/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* comcat.dll, that old installers register: the manager of component categories comes from the system's own library. */
#define COBJMACROS
#include <windows.h>
#include <comcat.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "category_library_answers.inc"
#endif

static const CLSID manager = {0x0002e005, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}}, other = {0x0002e006, 1, 2, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	const HMODULE library = LoadLibraryW(L"comcat.dll");
	note("library %d\n", library != NULL);
	HRESULT (WINAPI *get)(REFCLSID, REFIID, void **) = (void *)GetProcAddress(library, "DllGetClassObject"), (WINAPI *plain)(void);
	void *out;
	for (int inside = 0; inside < 2; ++inside) {
		if (inside) CoInitialize(NULL);
		out = (void *)1; HRESULT r = get(&manager, &IID_IClassFactory, &out); note("class %08lx %d\n", r, r ? (int)(INT_PTR)out : 2);
		if (!r) {
			ICatInformation *info = NULL; const HRESULT made = IClassFactory_CreateInstance((IClassFactory *)out, NULL, &IID_ICatInformation, (void **)&info); note("made %08lx\n", made);
			if (info) { IEnumCATEGORYINFO *all = NULL; const HRESULT listed = ICatInformation_EnumCategories(info, 0x409, &all); note("listed %08lx %d\n", listed, all != NULL); if (all) IEnumCATEGORYINFO_Release(all); ICatInformation_Release(info); }
			IClassFactory_Release((IClassFactory *)out);
		}
		out = (void *)1; r = get(&manager, &IID_ICatInformation, &out); note("wrong face %08lx %d\n", r, out == NULL);
		out = (void *)1; r = get(&other, &IID_IClassFactory, &out); note("other class %08lx %d\n", r, out == NULL);
	}
	static const char *const names[] = {"DllCanUnloadNow", "DllRegisterServer", "DllUnregisterServer"};
	for (int i = 0; i < 3; ++i) { plain = (void *)GetProcAddress(library, names[i]); {
		note("%s", names[i]);
		note(" %08lx", plain());
		note("\n");
	} }
	measured_end();
}
