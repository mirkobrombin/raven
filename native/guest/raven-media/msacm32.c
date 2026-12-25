
__declspec(dllexport) MMRESULT WINAPI acmStreamClose(HACMSTREAM handle, DWORD flags)
{
	(void)flags;
	if (!handle)
		return MMSYSERR_INVALHANDLE;
	LocalFree(handle);
	return MMSYSERR_NOERROR;
}

__declspec(dllexport) MMRESULT WINAPI acmStreamPrepareHeader(HACMSTREAM handle, LPACMSTREAMHEADER header, DWORD flags)
{
	(void)flags;
	if (!handle || !header || header->cbStruct < sizeof(*header))
		return MMSYSERR_INVALPARAM;
	if (header->fdwStatus & ACMSTREAMHEADER_STATUSF_INQUEUE)
		return ACMERR_BUSY;
	header->fdwStatus |= ACMSTREAMHEADER_STATUSF_PREPARED;
	return MMSYSERR_NOERROR;
}

__declspec(dllexport) MMRESULT WINAPI acmStreamUnprepareHeader(HACMSTREAM handle, LPACMSTREAMHEADER header, DWORD flags)
{
	(void)flags;
	if (!handle || !header || header->cbStruct < sizeof(*header))
		return MMSYSERR_INVALPARAM;
	if (!(header->fdwStatus & ACMSTREAMHEADER_STATUSF_PREPARED))
		return ACMERR_UNPREPARED;
	if (header->fdwStatus & ACMSTREAMHEADER_STATUSF_INQUEUE)
		return ACMERR_BUSY;
	header->fdwStatus &= ~ACMSTREAMHEADER_STATUSF_PREPARED;
	return MMSYSERR_NOERROR;
}

__declspec(dllexport) MMRESULT WINAPI acmStreamConvert(HACMSTREAM handle, LPACMSTREAMHEADER header, DWORD flags)
{
	return handle ? stream_convert((acm_stream *)handle, header, flags) : MMSYSERR_INVALHANDLE;
}

/* A stream keeps no state between conversions, so there is nothing to reset. */
__declspec(dllexport) MMRESULT WINAPI acmStreamReset(HACMSTREAM handle, DWORD flags)
{
	(void)flags;
	return handle ? MMSYSERR_NOERROR : MMSYSERR_INVALHANDLE;
}

__declspec(dllexport) MMRESULT WINAPI acmStreamSize(HACMSTREAM handle, DWORD input, LPDWORD output, DWORD flags)
{
	if (!handle || !output)
		return MMSYSERR_INVALPARAM;
	if (!input)
		return MMSYSERR_INVALPARAM;
	acm_stream *stream = (acm_stream *)handle;
	const DWORD query = flags & ACM_STREAMSIZEF_QUERYMASK;
	if (query == ACM_STREAMSIZEF_SOURCE) {
		const DWORD source_blocks = input / stream->source_align;
		if (source_blocks > UINT32_MAX / stream->source_frames_per_block)
			return MMSYSERR_INVALPARAM;
		const DWORD frames = source_blocks * stream->source_frames_per_block;
		const DWORD destination_blocks = frames / stream->destination_frames_per_block;
		if (destination_blocks > UINT32_MAX / stream->destination_align)
			return MMSYSERR_INVALPARAM;
		const DWORD bytes = destination_blocks * stream->destination_align;
		if (!bytes)
			return ACMERR_NOTPOSSIBLE;
		*output = bytes;
		return MMSYSERR_NOERROR;
	}
	if (query == ACM_STREAMSIZEF_DESTINATION) {
		const DWORD destination_blocks = input / stream->destination_align;
		if (destination_blocks > UINT32_MAX / stream->destination_frames_per_block)
			return MMSYSERR_INVALPARAM;
		const DWORD frames = destination_blocks * stream->destination_frames_per_block;
		const DWORD source_blocks = frames / stream->source_frames_per_block;
		if (source_blocks > UINT32_MAX / stream->source_align)
			return MMSYSERR_INVALPARAM;
		const DWORD bytes = source_blocks * stream->source_align;
		if (!bytes)
			return ACMERR_NOTPOSSIBLE;
		*output = bytes;
		return MMSYSERR_NOERROR;
	}
	return MMSYSERR_INVALPARAM;
}

__declspec(dllexport) BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
