/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The start of the library. */
#include <initguid.h>
#include "helper.h"
#if DIRECT3D == 10
#include "drawing.h"
#endif

void *grow(void *block, size_t size)
{
	return block ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, block, size) : ALLOC(size);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}

#if DIRECT3D < 11
/* The mathematics work the same whether or not special instructions are allowed. */
DWORD WINAPI D3DXCpuOptimizations(BOOL wanted)
{
	(void)wanted;
	return 0;
}
#endif
