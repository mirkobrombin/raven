/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* davclnt.dll: folders on web servers as network drives, which the service for them would connect. */
#include "absent.h"

#define FAILS(name, words) ANSWER(DWORD, name, words, ERROR_SERVICE_NOT_ACTIVE)

/* A network provider that can do nothing is asked for nothing. */
EXPORT DWORD WINAPI NPGetCaps(DWORD index) { return 0; }

FAILS(DavCancelConnectionsToServer, 2)
FAILS(DavFreeUsedDiskSpace, 1)
FAILS(DavGetDiskSpaceUsage, 4)
FAILS(DavGetTheLockOwnerOfTheFile, 3)
FAILS(DavInvalidateCache, 1)
FAILS(DavRegisterAuthCallback, 2)
FAILS(DavUnregisterAuthCallback, 1)
FAILS(NPAddConnection, 3)
FAILS(NPAddConnection3, 5)
FAILS(NPCancelConnection, 2)
FAILS(NPCloseEnum, 1)
FAILS(NPEnumResource, 4)
FAILS(NPFormatNetworkName, 5)
FAILS(NPGetConnection, 3)
FAILS(NPGetResourceInformation, 4)
FAILS(NPGetResourceParent, 3)
FAILS(NPGetUniversalName, 4)
FAILS(NPGetUser, 3)
FAILS(NPOpenEnum, 5)

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) { return TRUE; }
