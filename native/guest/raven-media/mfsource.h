/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What mfplat.dll's media source offers beyond its interfaces to mfreadwrite.dll: its streams decoded, as the host does both at once. */
#ifndef RAVEN_MFSOURCE_H
#define RAVEN_MFSOURCE_H

#include <mfidl.h>

typedef struct IRavenSource IRavenSource;

typedef struct {
	HRESULT (WINAPI *QueryInterface)(IRavenSource *self, REFIID iid, void **out);
	ULONG (WINAPI *AddRef)(IRavenSource *self);
	ULONG (WINAPI *Release)(IRavenSource *self);
	/* Whether a stream can be delivered in a type. The one it will have, with all that `wanted` leaves open, goes to `whole`; `choose` makes
	 * it the type of the stream from the next Start on. */
	HRESULT (WINAPI *Type)(IRavenSource *self, DWORD stream, IMFMediaType *wanted, BOOL choose, IMFMediaType **whole);
} IRavenSourceVtbl;

struct IRavenSource {
	IRavenSourceVtbl *lpVtbl;
};

DEFINE_GUID(IID_IRavenSource, 0x5c0e2a31, 0x7d44, 0x4d0b, 0x9b, 0x1e, 0x3f, 0x27, 0x60, 0xa8, 0x15, 0xc2);

#endif
