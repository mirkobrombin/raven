/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the parts of authz.dll share: the resource manager a program registers and the client contexts it checks access for. */
#ifndef RAVEN_AUTHZ_H
#define RAVEN_AUTHZ_H

#define _AUTHZ_
#include <windows.h>
#include <authz.h>

#define EXPORT __declspec(dllexport)

struct manager {
	PFN_AUTHZ_DYNAMIC_ACCESS_CHECK check;
	PFN_AUTHZ_COMPUTE_DYNAMIC_GROUPS compute;
	PFN_AUTHZ_FREE_DYNAMIC_GROUPS release;
};

/* A list of security identifiers, each a copy of its own. */
struct sids {
	SID_AND_ATTRIBUTES *items;
	DWORD count;
};

struct client {
	struct manager *manager;
	PSID user;
	struct sids groups, restricted;
	TOKEN_PRIVILEGES *privileges;
	DWORD privileges_size;
	LARGE_INTEGER expiration;
	LUID identifier;
	TOKEN_STATISTICS statistics;
};

BOOL fail(DWORD error);
void *allocate(SIZE_T size);
void release(void *memory);
PSID copy_sid(PSID sid);

#endif
