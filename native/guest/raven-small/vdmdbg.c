/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* vdmdbg.dll: the programs of 16 bits running on the machine, of which there are none. */
#include "absent.h"

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved) { return TRUE; }

ANSWER(int, VDMEnumProcessWOW, 2, 0)
ANSWER(int, VDMEnumTaskWOW, 3, 0)
ANSWER(int, VDMEnumTaskWOWEx, 3, 0)
ANSWER(BOOL, VDMTerminateTaskWOW, 2, FALSE)
ANSWER(BOOL, VDMStartTaskInWOW, 3, FALSE)
ANSWER(BOOL, VDMDetectWOW, 0, FALSE)
ANSWER(BOOL, VDMKillWOW, 0, FALSE)
ANSWER(BOOL, VDMProcessException, 1, FALSE)
ANSWER(BOOL, VDMGetThreadContext, 2, FALSE)
ANSWER(BOOL, VDMSetThreadContext, 2, FALSE)
ANSWER(BOOL, VDMGetThreadSelectorEntry, 4, FALSE)
ANSWER(ULONG, VDMGetPointer, 5, 0)
ANSWER(BOOL, VDMBreakThread, 1, FALSE)
ANSWER(BOOL, VDMModuleFirst, 5, FALSE)
ANSWER(BOOL, VDMModuleNext, 5, FALSE)
ANSWER(BOOL, VDMGlobalFirst, 6, FALSE)
ANSWER(BOOL, VDMGlobalNext, 6, FALSE)
