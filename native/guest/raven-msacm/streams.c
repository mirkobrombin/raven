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

EXPORT MMRESULT WINAPI acmStreamOpen(LPHACMSTREAM out, HACMDRIVER handle, LPWAVEFORMATEX from, LPWAVEFORMATEX to, LPWAVEFILTER filter, DWORD_PTR callback, DWORD_PTR instance, DWORD flags)
{
	const BOOL asks = (flags & ACM_STREAMOPENF_QUERY) != 0;
	if (out)
		*out = NULL;
	if (!from || !to || (!out && !asks))
		return MMSYSERR_INVALPARAM;
	if (flags & ~(CALLBACK_TYPEMASK | ACM_STREAMOPENF_QUERY | ACM_STREAMOPENF_ASYNC | ACM_STREAMOPENF_NONREALTIME))
		return MMSYSERR_INVALFLAG;
	/* A filter works on one format. */
	if (filter && from->wFormatTag != to->wFormatTag)
		return ACMERR_NOTPOSSIBLE;
	stream *const self = ALLOC(sizeof *self);
	if (!self)
		return MMSYSERR_NOMEM;
	self->about.cbStruct = sizeof self->about;
	self->about.pwfxSrc = copied(from, format_size(from));
	self->about.pwfxDst = copied(to, format_size(to));
	self->about.pwfltr = filter ? copied(filter, filter->cbStruct) : NULL;
	self->about.dwCallback = callback, self->about.dwInstance = instance;
	self->about.has = (HACMSTREAM)self;
	if (!self->about.pwfxSrc || !self->about.pwfxDst || (filter && !self->about.pwfltr)) {
		forget(self);
		return MMSYSERR_NOMEM;
	}
	EnterCriticalSection(&manager_lock);
	open_driver *const driver = driver_of(handle);
	MMRESULT result = handle ? driver ? open_with(driver, self, flags) : MMSYSERR_INVALHANDLE : open_any(self, to->wFormatTag != WAVE_FORMAT_PCM ? to->wFormatTag : from->wFormatTag, flags);
	if (!result && !asks) {
		self->kind = KIND_STREAM;
		self->next = self->driver->streams;
		self->driver->streams = self;
		*out = (HACMSTREAM)self;
	}
	LeaveCriticalSection(&manager_lock);
	if (result || asks)
		forget(self);
	return result;
}

EXPORT MMRESULT WINAPI acmStreamClose(HACMSTREAM handle, DWORD flags)
{
	stream *const self = stream_of(handle);
	if (!self)
		return MMSYSERR_INVALHANDLE;
	if (flags)
		return MMSYSERR_INVALFLAG;
	if (self->prepared)
		return MMSYSERR_INVALPARAM;
	const MMRESULT result = (MMRESULT)tell(self, ACMDM_STREAM_CLOSE, 0);
	if (result)
		return result;
	EnterCriticalSection(&manager_lock);
	stream **at = &self->driver->streams;
	while (*at != self)
		at = &(*at)->next;
	*at = self->next;
	if (self->owns_driver)
		close_instance(self->driver);
	LeaveCriticalSection(&manager_lock);
	forget(self);
	return MMSYSERR_NOERROR;
}

EXPORT MMRESULT WINAPI acmStreamSize(HACMSTREAM handle, DWORD size, LPDWORD out, DWORD flags)
{
	const stream *const self = stream_of(handle);
	acm_stream_size about = {sizeof about, flags, 0, 0};
	if (out)
		*out = 0;
	if (!self)
		return MMSYSERR_INVALHANDLE;
	if (!out || !size)
		return MMSYSERR_INVALPARAM;
	if (flags != ACM_STREAMSIZEF_SOURCE && flags != ACM_STREAMSIZEF_DESTINATION)
		return MMSYSERR_INVALFLAG;
	about.cbSrcLength = flags == ACM_STREAMSIZEF_SOURCE ? size : 0;
	about.cbDstLength = flags == ACM_STREAMSIZEF_SOURCE ? 0 : size;
	const MMRESULT result = (MMRESULT)tell(self, ACMDM_STREAM_SIZE, (LPARAM)&about);
	if (!result)
		*out = flags == ACM_STREAMSIZEF_SOURCE ? about.cbDstLength : about.cbSrcLength;
	return result;
}

EXPORT MMRESULT WINAPI acmStreamPrepareHeader(HACMSTREAM handle, LPACMSTREAMHEADER header, DWORD flags)
{
	stream *const self = stream_of(handle);
	acm_stream_header *const about = (acm_stream_header *)header;
	if (!self)
		return MMSYSERR_INVALHANDLE;
	if (!header || header->cbStruct < sizeof *header || !header->pbSrc || !header->pbDst || !header->cbSrcLength || !header->cbDstLength)
		return MMSYSERR_INVALPARAM;
	if (flags)
		return MMSYSERR_INVALFLAG;
	if (about->fdwStatus & ACMSTREAMHEADER_STATUSF_PREPARED)
		return MMSYSERR_NOERROR;
	/* A driver that cannot tell the sizes cannot convert that much either. */
	acm_stream_size size = {sizeof size, ACM_STREAMSIZEF_SOURCE, about->cbSrcLength, 0};
	MMRESULT result = (MMRESULT)tell(self, ACMDM_STREAM_SIZE, (LPARAM)&size);
	if (result)
		return result;
	about->fdwConvert = 0, about->padshNext = NULL, about->fdwDriver = 0, about->dwDriver = 0;
	result = (MMRESULT)tell(self, ACMDM_STREAM_PREPARE, (LPARAM)about);
	if (result && result != MMSYSERR_NOTSUPPORTED)
		return result;
	about->fdwPrepared = 0, about->dwPrepared = (DWORD_PTR)self;
	about->pbPreparedSrc = about->pbSrc, about->cbPreparedSrcLength = about->cbSrcLength;
	about->pbPreparedDst = about->pbDst, about->cbPreparedDstLength = about->cbDstLength;
	about->cbSrcLengthUsed = about->cbDstLengthUsed = 0;
	about->fdwStatus = ACMSTREAMHEADER_STATUSF_PREPARED;
	++self->prepared;
	return MMSYSERR_NOERROR;
}

EXPORT MMRESULT WINAPI acmStreamUnprepareHeader(HACMSTREAM handle, LPACMSTREAMHEADER header, DWORD flags)
{
	stream *const self = stream_of(handle);
	acm_stream_header *const about = (acm_stream_header *)header;
	if (!self)
		return MMSYSERR_INVALHANDLE;
	if (!header || header->cbStruct < sizeof *header)
		return MMSYSERR_INVALPARAM;
	if (flags)
		return MMSYSERR_INVALFLAG;
	if (!(about->fdwStatus & ACMSTREAMHEADER_STATUSF_PREPARED))
		return ACMERR_UNPREPARED;
	if (about->fdwStatus & ACMSTREAMHEADER_STATUSF_INQUEUE)
		return ACMERR_BUSY;
	if (about->pbSrc != about->pbPreparedSrc || about->cbSrcLength != about->cbPreparedSrcLength || about->pbDst != about->pbPreparedDst || about->cbDstLength != about->cbPreparedDstLength)
		return MMSYSERR_INVALPARAM;
	const MMRESULT result = (MMRESULT)tell(self, ACMDM_STREAM_UNPREPARE, (LPARAM)about);
	if (result && result != MMSYSERR_NOTSUPPORTED)
		return result;
	about->fdwStatus &= ~ACMSTREAMHEADER_STATUSF_PREPARED;
	--self->prepared;
	return MMSYSERR_NOERROR;
}

EXPORT MMRESULT WINAPI acmStreamConvert(HACMSTREAM handle, LPACMSTREAMHEADER header, DWORD flags)
{
	const stream *const self = stream_of(handle);
	acm_stream_header *const about = (acm_stream_header *)header;
	if (!self)
		return MMSYSERR_INVALHANDLE;
	if (!header || header->cbStruct < sizeof *header)
		return MMSYSERR_INVALPARAM;
	if (flags & ~(ACM_STREAMCONVERTF_BLOCKALIGN | ACM_STREAMCONVERTF_START | ACM_STREAMCONVERTF_END))
		return MMSYSERR_INVALFLAG;
	if (!(about->fdwStatus & ACMSTREAMHEADER_STATUSF_PREPARED))
		return ACMERR_UNPREPARED;
	if (about->fdwStatus & ACMSTREAMHEADER_STATUSF_INQUEUE)
		return ACMERR_BUSY;
	if (about->pbSrc != about->pbPreparedSrc || about->cbSrcLength > about->cbPreparedSrcLength || about->pbDst != about->pbPreparedDst || about->cbDstLength > about->cbPreparedDstLength)
		return MMSYSERR_INVALPARAM;
	const BOOL later = (self->about.fdwOpen & ACM_STREAMOPENF_ASYNC) != 0;
	about->cbSrcLengthUsed = about->cbDstLengthUsed = 0;
	about->fdwConvert = flags;
	about->padshNext = NULL;
	about->fdwStatus = (about->fdwStatus & ~ACMSTREAMHEADER_STATUSF_DONE) | (later ? ACMSTREAMHEADER_STATUSF_INQUEUE : 0);
	const MMRESULT result = (MMRESULT)tell(self, ACMDM_STREAM_CONVERT, (LPARAM)about);
	if (result)
		about->fdwStatus &= ~ACMSTREAMHEADER_STATUSF_INQUEUE;
	else if (!later)
		about->fdwStatus |= ACMSTREAMHEADER_STATUSF_DONE;
	return result;
}

EXPORT MMRESULT WINAPI acmStreamReset(HACMSTREAM handle, DWORD flags)
{
	const stream *const self = stream_of(handle);
	if (!self)
		return MMSYSERR_INVALHANDLE;
	if (flags)
		return MMSYSERR_INVALFLAG;
	/* Only a driver that works by itself has something to stop. */
	return self->about.fdwOpen & ACM_STREAMOPENF_ASYNC ? (MMRESULT)tell(self, ACMDM_STREAM_RESET, 0) : MMSYSERR_NOERROR;
}

EXPORT MMRESULT WINAPI acmStreamMessage(HACMSTREAM handle, UINT message, LPARAM first, LPARAM second)
{
	const stream *const self = stream_of(handle);
	if (!self)
		return MMSYSERR_INVALHANDLE;
	if (message < DRV_USER || message >= ACMDM_FIRST)
		return MMSYSERR_INVALPARAM;
	return (MMRESULT)self->driver->id->function(self->driver->instance, (HDRVR)self->driver->id, message, first, second);
}
