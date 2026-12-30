/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: the calls that tell a program when the system suspends and resumes its app package. */
#include "ntdll_private.h"

typedef void (CALLBACK *app_state_routine)(BOOLEAN quiesced, void *context);

/* No package is ever suspended, so a registration is taken and nothing comes of it. All of them are this one. */
static BYTE registered;

NATIVE(ULONG) RegisterAppStateChangeNotification(app_state_routine routine, void *context, void **registration)
{
	if (!routine || !registration)
		return ERROR_INVALID_PARAMETER;
	*registration = &registered;
	return ERROR_SUCCESS;
}

NATIVE(void) UnregisterAppStateChangeNotification(void *registration) {}
