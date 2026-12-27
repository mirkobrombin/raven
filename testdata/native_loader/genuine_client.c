#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <slpublic.h>

/* slwga.dll, which a program that imports it needs to start at all: Windows is known to it, but has no valid license here. A code that is
   not zero names the check that failed. */

int raven_entry(void)
{
	/* The application ID of Windows, WINDOWS_SLID in the documentation of SLIsGenuineLocal. */
	static const SLID windows = {0x55c92734, 0xd682, 0x4d71, {0x98, 0x3e, 0xd6, 0xec, 0x3f, 0x16, 0x05, 0x9f}};
	SL_GENUINE_STATE state = SL_GEN_STATE_LAST;
	if (SLIsGenuineLocal(&windows, &state, NULL) != S_OK || state != SL_GEN_STATE_INVALID_LICENSE)
		return 1;
	if (SLIsGenuineLocal(&windows, NULL, NULL) != E_INVALIDARG)
		return 2;
	state = SL_GEN_STATE_LAST;
	if (SLIsGenuineLocal(NULL, &state, NULL) != E_INVALIDARG || state != SL_GEN_STATE_LAST)
		return 3;
	if (GetModuleHandleW(L"slwga.dll") != LoadLibraryW(L"SLWGA.dll"))
		return 4;
	return 0;
}
