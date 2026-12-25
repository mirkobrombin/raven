/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Conversions: which driver does one, and the buffers that go through it. */
#include "manager.h"

_Static_assert(sizeof(acm_stream_header) == sizeof(ACMSTREAMHEADER), "a program's header holds the driver's");

static stream *stream_of(HACMSTREAM handle)
{
	stream *const self = (stream *)handle;
	return self && self->kind == KIND_STREAM ? self : NULL;
}

static LRESULT tell(const stream *self, UINT message, LPARAM second)
{
	return self->driver->id->function(self->driver->instance, (HDRVR)self->driver->id, message, (LPARAM)&self->about, second);
}

/* Asks a driver whether it does a conversion, and opens it unless that was the question. */
static MMRESULT open_with(open_driver *driver, stream *self, DWORD flags)
{
	self->driver = driver;
	self->about.fdwDriver = 0, self->about.dwDriver = 0;
	self->about.fdwOpen = flags | ACM_STREAMOPENF_QUERY;
	MMRESULT result = (MMRESULT)tell(self, ACMDM_STREAM_OPEN, 0);
	if (result || flags & ACM_STREAMOPENF_QUERY)
		return result;
	self->about.fdwOpen = flags;
	return (MMRESULT)tell(self, ACMDM_STREAM_OPEN, 0);
}

static MMRESULT open_any(stream *self, DWORD tag, DWORD flags)
{
	MMRESULT result = ACMERR_NOTPOSSIBLE;
	for (driver_id *id = first_driver(); id; id = next_driver(id)) {
		open_driver *driver;
		if (id->disabled || !knows_tag(id, tag) || open_instance(id, &driver))
			continue;
		result = open_with(driver, self, flags);
		if (!result && !(flags & ACM_STREAMOPENF_QUERY)) {
			self->owns_driver = TRUE;
			return result;
		}
		close_instance(driver);
		if (!result)
			return result;
	}
	return result == MMSYSERR_NOTSUPPORTED ? ACMERR_NOTPOSSIBLE : result;
}

static void *copied(const void *from, DWORD size)
{
	void *const made = ALLOC(max(size, sizeof(WAVEFORMATEX)));
	if (made)
		memcpy(made, from, size);
	return made;
}

static void forget(stream *self)
{
	self->kind = 0;
	FREE(self->about.pwfxSrc);
	FREE(self->about.pwfxDst);
	if (self->about.pwfltr)
		FREE(self->about.pwfltr);
	FREE(self);
}
