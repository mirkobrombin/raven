#include "measured_lines.h"

void raven_entry(void)
{
	static const char *const files[] = {"msvcrt.dll", "msvcr80.dll", "msvcr90.dll", "msvcr100.dll", "msvcr110.dll", "msvcr120.dll", "ucrtbase.dll"};
	static const char *const names[] = {"en-US", "it-IT", "en_US", "en", "English_United States", "it", "ITA", "italian", "english-us", "it-IT.1252", "de-DE", "sr-Latn-RS", "zh-Hans", ".1252", ".UTF-8", "xx-YY", "Italian_Italy.1252", "usa", "american", "ja-JP", "e", "qps-ploc", "Italian_Italy.65001", "it-IT.UTF-8", "ENU", "deu", "chs", "german_germany", "", "C"};
	for (int at = 0; at < 7; ++at) {
		const HMODULE library = LoadLibraryA(files[at]);
		note("%s %d\n", files[at], library != NULL);
		if (!library) continue;
		char *(__cdecl *set)(int, const char *) = (void *)GetProcAddress(library, "setlocale");
		void *(__cdecl *make)(int, const char *) = (void *)GetProcAddress(library, "_create_locale");
		wchar_t *(__cdecl *wide)(int, const wchar_t *) = (void *)GetProcAddress(library, "_wsetlocale");
		for (int one = 0; one < 30; ++one) {
			WCHAR room[64];
			MultiByteToWideChar(1252, 0, names[one], -1, room, 64);
			const char *const got = set(0, names[one]);
			note("  %s: %s", names[one], got ? got : "null");
			set(0, "C");
			note(" made %d wide %d\n", make ? make(0, names[one]) != NULL : -1, wide ? wide(0, room) != NULL : -1);
		}
	}
	measured_end();
}
