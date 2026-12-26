/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* dciman32.dll: the display control interface of Windows 95, through which players reached the screen's memory. The screen's memory is the
 * host's: programs are told so and draw through DirectDraw or GDI, as they did on every later Windows. */
#include "absent.h"

/* What DCI answers when the display has no such provider. */
#define DCI_FAIL_UNSUPPORTED (-1)

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved) { return TRUE; }

EXPORT HDC WINAPI DCIOpenProvider(void) { return CreateDCW(L"DISPLAY", NULL, NULL, NULL); }
EXPORT void WINAPI DCICloseProvider(HDC device) { DeleteDC(device); }
ANSWER(int, DCICreatePrimary, 2, DCI_FAIL_UNSUPPORTED)
ANSWER(int, DCICreateOffscreen, 10, DCI_FAIL_UNSUPPORTED)
ANSWER(int, DCICreateOverlay, 3, DCI_FAIL_UNSUPPORTED)
ANSWER(int, DCIEnum, 5, DCI_FAIL_UNSUPPORTED)
ANSWER(int, DCISetSrcDestClip, 4, DCI_FAIL_UNSUPPORTED)
ANSWER(int, DCIBeginAccess, 5, DCI_FAIL_UNSUPPORTED)
ANSWER(int, DCIDraw, 1, DCI_FAIL_UNSUPPORTED)
ANSWER(int, DCISetClipList, 2, DCI_FAIL_UNSUPPORTED)
ANSWER(int, DCISetDestination, 3, DCI_FAIL_UNSUPPORTED)
EXPORT void WINAPI DCIDestroy(void *surface) {}
EXPORT void WINAPI DCIEndAccess(void *surface) {}
ANSWER(HANDLE, WinWatchOpen, 1, nothing(ERROR_NOT_SUPPORTED))
EXPORT void WINAPI WinWatchClose(void *watch) {}
ANSWER(UINT, WinWatchGetClipList, 4, 0)
ANSWER(BOOL, WinWatchDidStatusChange, 1, FALSE)
ANSWER(BOOL, WinWatchNotify, 3, FALSE)
