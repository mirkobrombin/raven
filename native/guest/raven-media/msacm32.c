
#define DEFINE_DRIVER_DETAILS(suffix, copy_fn) \
__declspec(dllexport) MMRESULT WINAPI acmDriverDetails##suffix(HACMDRIVERID id, LPACMDRIVERDETAILS##suffix details, DWORD flags) \
{ \
	if (id != (HACMDRIVERID)1 || !details || details->cbStruct < sizeof(*details) || flags) return MMSYSERR_INVALPARAM; \
	details->fccType = ACMDRIVERDETAILS_FCCTYPE_AUDIOCODEC; details->fccComp = ACMDRIVERDETAILS_FCCCOMP_UNDEFINED; \
	details->wMid = 0; details->wPid = 0; details->vdwACM = 0x04000000; details->vdwDriver = 0x00010000; \
	details->fdwSupport = ACMDRIVERDETAILS_SUPPORTF_CODEC | ACMDRIVERDETAILS_SUPPORTF_CONVERTER | ACMDRIVERDETAILS_SUPPORTF_LOCAL; \
	details->cFormatTags = 2; details->cFilterTags = 0; details->hicon = NULL; \
	copy_fn(details->szShortName, ACMDRIVERDETAILS_SHORTNAME_CHARS, "Raven ACM"); \
	copy_fn(details->szLongName, ACMDRIVERDETAILS_LONGNAME_CHARS, "Raven PCM and Microsoft ADPCM Converter"); \
	copy_fn(details->szCopyright, ACMDRIVERDETAILS_COPYRIGHT_CHARS, "Raven"); \
	copy_fn(details->szLicensing, ACMDRIVERDETAILS_LICENSING_CHARS, ""); \
	copy_fn(details->szFeatures, ACMDRIVERDETAILS_FEATURES_CHARS, "PCM and Microsoft ADPCM conversion"); \
	return MMSYSERR_NOERROR; \
}

DEFINE_DRIVER_DETAILS(A, copy_ascii_a)
DEFINE_DRIVER_DETAILS(W, copy_ascii_w)

__declspec(dllexport) MMRESULT WINAPI acmFormatSuggest(HACMDRIVER driver, LPWAVEFORMATEX source, LPWAVEFORMATEX destination,
	DWORD destination_size, DWORD flags)
{
	(void)driver;
	if (!source || !destination || flags & ~ACM_FORMATSUGGESTF_TYPEMASK ||
		(flags & ACM_FORMATSUGGESTF_TYPEMASK & ~(ACM_FORMATSUGGESTF_WFORMATTAG | ACM_FORMATSUGGESTF_NCHANNELS |
			ACM_FORMATSUGGESTF_NSAMPLESPERSEC | ACM_FORMATSUGGESTF_WBITSPERSAMPLE)))
		return MMSYSERR_INVALPARAM;
	if (!supported_format(source))
		return ACMERR_NOTPOSSIBLE;
	const DWORD requested_tag = flags & ACM_FORMATSUGGESTF_WFORMATTAG ? destination->wFormatTag : WAVE_FORMAT_PCM;
	const WORD requested_channels = flags & ACM_FORMATSUGGESTF_NCHANNELS ? destination->nChannels : source->nChannels;
	const DWORD requested_rate = flags & ACM_FORMATSUGGESTF_NSAMPLESPERSEC ? destination->nSamplesPerSec : source->nSamplesPerSec;
	const WORD requested_bits = flags & ACM_FORMATSUGGESTF_WBITSPERSAMPLE ? destination->wBitsPerSample : 0;
	if (requested_channels != source->nChannels || requested_rate != source->nSamplesPerSec)
		return ACMERR_NOTPOSSIBLE;
	if (requested_tag == WAVE_FORMAT_ADPCM) {
		if (!pcm_format(source) || (requested_bits && requested_bits != 4))
			return ACMERR_NOTPOSSIBLE;
		if (!build_adpcm_format(destination, destination_size, source->nChannels, source->nSamplesPerSec))
			return ACMERR_NOTPOSSIBLE;
		return MMSYSERR_NOERROR;
	}
	if (requested_tag != WAVE_FORMAT_PCM)
		return ACMERR_NOTPOSSIBLE;
	if (destination_size < sizeof(WAVEFORMATEX))
		return MMSYSERR_INVALPARAM;
	WAVEFORMATEX suggested = *source;
	suggested.wFormatTag = WAVE_FORMAT_PCM;
	suggested.wBitsPerSample = requested_bits ? requested_bits :
		source->wFormatTag == WAVE_FORMAT_ADPCM ? 16 : source->wBitsPerSample;
	if (suggested.wBitsPerSample != 8 && suggested.wBitsPerSample != 16)
		return ACMERR_NOTPOSSIBLE;
	suggested.nBlockAlign = suggested.nChannels * (suggested.wBitsPerSample / 8);
	if (suggested.nSamplesPerSec > UINT32_MAX / suggested.nBlockAlign)
		return ACMERR_NOTPOSSIBLE;
	suggested.nAvgBytesPerSec = suggested.nSamplesPerSec * suggested.nBlockAlign;
	suggested.cbSize = 0;
	*destination = suggested;
	return MMSYSERR_NOERROR;
}

__declspec(dllexport) MMRESULT WINAPI acmStreamOpen(LPHACMSTREAM out, HACMDRIVER driver, LPWAVEFORMATEX source,
	LPWAVEFORMATEX destination, LPWAVEFILTER filter, DWORD_PTR callback, DWORD_PTR instance, DWORD flags)
{
	(void)driver;
	(void)filter;
	(void)callback;
	(void)instance;
	if (!source || !destination || flags & ~(ACM_STREAMOPENF_QUERY | ACM_STREAMOPENF_NONREALTIME))
		return MMSYSERR_INVALPARAM;
	if (!supported_pair(source, destination))
		return ACMERR_NOTPOSSIBLE;
	if (flags & ACM_STREAMOPENF_QUERY)
		return MMSYSERR_NOERROR;
	if (!out)
		return MMSYSERR_INVALPARAM;
	*out = NULL;
	acm_stream *stream = LocalAlloc(LPTR, sizeof(*stream));
	if (!stream)
		return MMSYSERR_NOMEM;
	if (!init_stream(stream, source, destination)) {
		LocalFree(stream);
		return ACMERR_NOTPOSSIBLE;
	}
	*out = (HACMSTREAM)stream;
	return MMSYSERR_NOERROR;
}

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
