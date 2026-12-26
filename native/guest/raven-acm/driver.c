/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The driver around a codec: what it says of itself and of its formats, and streams that go block by block. */
#include "codec.h"

/* A program opens a driver as often as it likes; nothing is kept for one. */
#define INSTANCE 1

typedef struct {
	conversion with;
	BOOL packs;
	SHORT *samples;
} stream;

static const WORD plain_bits[] = {8, 16};

static void describe_plain(WAVEFORMATEX *out, WORD channels, DWORD rate, WORD bits)
{
	out->wFormatTag = WAVE_FORMAT_PCM, out->nChannels = channels, out->nSamplesPerSec = rate, out->wBitsPerSample = bits;
	out->nBlockAlign = (WORD)(channels * bits / 8), out->nAvgBytesPerSec = rate * out->nBlockAlign;
}

static BOOL right_plain(const WAVEFORMATEX *format)
{
	return format->wFormatTag == WAVE_FORMAT_PCM && format->nChannels >= 1 && format->nChannels <= this_codec.most_channels && format->nSamplesPerSec &&
		(format->wBitsPerSample == 16 || (format->wBitsPerSample == 8 && this_codec.eight_bits)) && format->nBlockAlign == format->nChannels * format->wBitsPerSample / 8;
}

static const codec_tag *tag_of(DWORD tag)
{
	for (int index = 0; index < this_codec.tag_count; ++index)
		if (this_codec.tags[index].tag == tag)
			return &this_codec.tags[index];
	return NULL;
}

static BOOL right(const WAVEFORMATEX *format)
{
	return format->wFormatTag == WAVE_FORMAT_PCM ? right_plain(format) : tag_of(format->wFormatTag) && format->nChannels >= 1 && format->nChannels <= this_codec.most_channels &&
		format->nSamplesPerSec && this_codec.right(format);
}

static void copy(WCHAR *out, int count, const WCHAR *text) { lstrcpynW(out, text ? text : L"", count); }

/* ---- what it says of itself ---- */

static LRESULT driver_details(ACMDRIVERDETAILSW *out)
{
	ACMDRIVERDETAILSW about;
	memset(&about, 0, sizeof about);
	about.cbStruct = min(out->cbStruct, sizeof about);
	about.fccType = ACMDRIVERDETAILS_FCCTYPE_AUDIOCODEC, about.wMid = this_codec.maker ? this_codec.maker : 1, about.wPid = this_codec.product;
	about.vdwACM = 0x03320000, about.vdwDriver = this_codec.version ? this_codec.version : 0x04000000, about.fdwSupport = ACMDRIVERDETAILS_SUPPORTF_CODEC, about.cFormatTags = this_codec.tag_count + 1;
	copy(about.szShortName, ARRAYSIZE(about.szShortName), this_codec.name);
	copy(about.szLongName, ARRAYSIZE(about.szLongName), this_codec.description);
	copy(about.szCopyright, ARRAYSIZE(about.szCopyright), this_codec.copyright);
	copy(about.szFeatures, ARRAYSIZE(about.szFeatures), this_codec.features);
	memcpy(out, &about, about.cbStruct);
	return MMSYSERR_NOERROR;
}

static DWORD packed_count(void) { return this_codec.describe ? (DWORD)this_codec.rate_count * this_codec.most_channels : 0; }
static DWORD plain_count(void) { return this_codec.rate_count * this_codec.most_channels * (this_codec.eight_bits ? 2 : 1); }

static LRESULT tag_details(ACMFORMATTAGDETAILSW *out, DWORD how)
{
	DWORD index = 0;
	switch (how & ACM_FORMATTAGDETAILSF_QUERYMASK) {
	case ACM_FORMATTAGDETAILSF_INDEX:
		index = out->dwFormatTagIndex;
		break;
	case ACM_FORMATTAGDETAILSF_LARGESTSIZE:
		if (!out->dwFormatTag) {
			index = 1;
			break;
		}
		/* fall through */
	case ACM_FORMATTAGDETAILSF_FORMATTAG:
		if (out->dwFormatTag != WAVE_FORMAT_PCM) {
			const codec_tag *const tag = tag_of(out->dwFormatTag);
			if (!tag)
				return ACMERR_NOTPOSSIBLE;
			index = (DWORD)(tag - this_codec.tags) + 1;
		}
		break;
	default:
		return MMSYSERR_NOTSUPPORTED;
	}
	if (index > (DWORD)this_codec.tag_count)
		return ACMERR_NOTPOSSIBLE;
	const codec_tag *const tag = index ? &this_codec.tags[index - 1] : NULL;
	out->dwFormatTagIndex = index;
	out->dwFormatTag = tag ? tag->tag : WAVE_FORMAT_PCM;
	out->cbFormatSize = tag ? tag->size : sizeof(PCMWAVEFORMAT);
	out->fdwSupport = ACMDRIVERDETAILS_SUPPORTF_CODEC;
	out->cStandardFormats = tag ? packed_count() : plain_count();
	/* The manager has the name of PCM. */
	copy(out->szFormatTag, ARRAYSIZE(out->szFormatTag), tag ? tag->name : NULL);
	return MMSYSERR_NOERROR;
}

static LRESULT format_details(ACMFORMATDETAILSW *out, DWORD how)
{
	switch (how & ACM_FORMATDETAILSF_QUERYMASK) {
	case ACM_FORMATDETAILSF_INDEX: {
		DWORD index = out->dwFormatIndex;
		if (out->dwFormatTag == WAVE_FORMAT_PCM) {
			if (index >= plain_count())
				return ACMERR_NOTPOSSIBLE;
			const DWORD depths = this_codec.eight_bits ? 2 : 1, kinds = this_codec.most_channels * depths;
			describe_plain(out->pwfx, (WORD)(index % this_codec.most_channels + 1), this_codec.rates[index / kinds], this_codec.eight_bits ? plain_bits[index % kinds / this_codec.most_channels] : 16);
		} else {
			if (!tag_of(out->dwFormatTag) || index >= packed_count())
				return ACMERR_NOTPOSSIBLE;
			this_codec.describe(out->pwfx, (WORD)out->dwFormatTag, (WORD)(index % this_codec.most_channels + 1), this_codec.rates[index / this_codec.most_channels]);
		}
		break;
	}
	case ACM_FORMATDETAILSF_FORMAT:
		if (!right(out->pwfx))
			return ACMERR_NOTPOSSIBLE;
		break;
	default:
		return MMSYSERR_NOTSUPPORTED;
	}
	out->fdwSupport = ACMDRIVERDETAILS_SUPPORTF_CODEC;
	out->szFormat[0] = 0;
	if (this_codec.name_format && out->pwfx->wFormatTag != WAVE_FORMAT_PCM)
		this_codec.name_format(out->pwfx, out->szFormat);
	return MMSYSERR_NOERROR;
}

static LRESULT suggest(const acm_suggestion *about)
{
	const WAVEFORMATEX *const in = about->pwfxSrc;
	WAVEFORMATEX *const out = about->pwfxDst;
	const DWORD how = about->fdwSuggest & ACM_FORMATSUGGESTF_TYPEMASK;
	/* A codec that makes other rates and channels too is not asked for them this way. */
	if (this_codec.unpacks_to && how & (ACM_FORMATSUGGESTF_NCHANNELS | ACM_FORMATSUGGESTF_NSAMPLESPERSEC))
		return MMSYSERR_INVALPARAM;
	if (!right(in))
		return ACMERR_NOTPOSSIBLE;
	if ((how & ACM_FORMATSUGGESTF_NCHANNELS && out->nChannels != in->nChannels) || (how & ACM_FORMATSUGGESTF_NSAMPLESPERSEC && out->nSamplesPerSec != in->nSamplesPerSec))
		return ACMERR_NOTPOSSIBLE;
	if (in->wFormatTag == WAVE_FORMAT_PCM) {
		const WORD tag = how & ACM_FORMATSUGGESTF_WFORMATTAG ? out->wFormatTag : this_codec.tags[0].tag;
		const codec_tag *const known = tag_of(tag);
		BYTE made[64];
		if (!known || !this_codec.describe || about->cbwfxDst < known->size)
			return ACMERR_NOTPOSSIBLE;
		memset(made, 0, sizeof made);
		this_codec.describe((WAVEFORMATEX *)made, tag, in->nChannels, in->nSamplesPerSec);
		if (how & ACM_FORMATSUGGESTF_WBITSPERSAMPLE && out->wBitsPerSample != ((WAVEFORMATEX *)made)->wBitsPerSample)
			return ACMERR_NOTPOSSIBLE;
		memcpy(out, made, known->size);
		return MMSYSERR_NOERROR;
	}
	const WORD bits = how & ACM_FORMATSUGGESTF_WBITSPERSAMPLE ? out->wBitsPerSample : 16;
	if ((how & ACM_FORMATSUGGESTF_WFORMATTAG && out->wFormatTag != WAVE_FORMAT_PCM) || (bits != 16 && (bits != 8 || !this_codec.eight_bits)))
		return ACMERR_NOTPOSSIBLE;
	describe_plain(out, in->nChannels, in->nSamplesPerSec, bits);
	return MMSYSERR_NOERROR;
}

/* ---- streams ---- */

static LRESULT open_stream(acm_stream_instance *about)
{
	const WAVEFORMATEX *const in = about->pwfxSrc, *const out = about->pwfxDst;
	const BOOL packs = in->wFormatTag == WAVE_FORMAT_PCM;
	const WAVEFORMATEX *const packed = packs ? out : in, *const plain = packs ? in : out;
	if (about->pwfltr || plain->wFormatTag != WAVE_FORMAT_PCM || packed->wFormatTag == WAVE_FORMAT_PCM || !right(plain) || !right(packed) ||
		(this_codec.unpacks_to ? packs || !this_codec.unpacks_to(packed, plain) : plain->nChannels != packed->nChannels || plain->nSamplesPerSec != packed->nSamplesPerSec))
		return ACMERR_NOTPOSSIBLE;
	DWORD frames = this_codec.frames(packed);
	/* A block may come out at a part of its rate. */
	frames = frames * plain->nSamplesPerSec / packed->nSamplesPerSec;
	if (!frames || frames * plain->nChannels > MOST_SAMPLES)
		return ACMERR_NOTPOSSIBLE;
	if (about->fdwOpen & ACM_STREAMOPENF_QUERY)
		return MMSYSERR_NOERROR;
	stream *const made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made + this_codec.state_size + (frames * plain->nChannels + 8) * sizeof(SHORT));
	if (!made)
		return MMSYSERR_NOMEM;
	made->packs = packs;
	made->with.packed = *packed;
	made->with.rate = plain->nSamplesPerSec, made->with.channels = plain->nChannels, made->with.bits = plain->wBitsPerSample;
	made->with.frames = frames, made->with.packed_bytes = this_codec.packed_size ? this_codec.packed_size(packed) : packed->nBlockAlign;
	made->with.plain_bytes = (frames - (plain->wBitsPerSample == 8 && plain->nChannels == 1 && !packs ? this_codec.dropped : 0)) * plain->nBlockAlign;
	made->with.state = made + 1;
	made->samples = (SHORT *)((BYTE *)(made + 1) + this_codec.state_size);
	if (this_codec.reset)
		this_codec.reset(&made->with);
	about->dwDriver = (DWORD_PTR)made;
	return MMSYSERR_NOERROR;
}

static LRESULT size_stream(const stream *self, acm_stream_size *about)
{
	const DWORD plain = self->with.frames * self->with.channels * self->with.bits / 8, packed = self->with.packed_bytes;
	const DWORD in = self->packs ? plain : packed, out = self->packs ? packed : plain;
	if (about->fdwSize == ACM_STREAMSIZEF_SOURCE) {
		const DWORD blocks = about->cbSrcLength / in + (about->cbSrcLength % in != 0);
		if (!blocks || blocks > 0xffffffff / out)
			return ACMERR_NOTPOSSIBLE;
		about->cbDstLength = blocks * out;
	} else if (about->fdwSize == ACM_STREAMSIZEF_DESTINATION) {
		const DWORD blocks = about->cbDstLength / out;
		if (!blocks || blocks > 0xffffffff / in)
			return ACMERR_NOTPOSSIBLE;
		about->cbSrcLength = blocks * in;
	} else
		return MMSYSERR_NOTSUPPORTED;
	return MMSYSERR_NOERROR;
}

static void pack_blocks(stream *self, acm_stream_header *about, BOOL whole)
{
	const int channels = self->with.channels, wide = self->with.bits == 16;
	const DWORD frame = channels * self->with.bits / 8;
	while (about->cbDstLength - about->cbDstLengthUsed >= self->with.packed_bytes) {
		const BYTE *const in = about->pbSrc + about->cbSrcLengthUsed;
		const DWORD there = min((about->cbSrcLength - about->cbSrcLengthUsed) / frame, self->with.frames), count = there * channels;
		if (!there || (whole && there < self->with.frames))
			break;
		for (DWORD index = 0; index < self->with.frames * channels; ++index)
			self->samples[index] = index >= count ? 0 : wide ? word_at(in + index * 2) : (SHORT)((in[index] - 128) * 256);
		about->cbDstLengthUsed += this_codec.pack(&self->with, self->samples, about->pbDst + about->cbDstLengthUsed);
		about->cbSrcLengthUsed += there * frame;
	}
}

static void unpack_blocks(stream *self, acm_stream_header *about, BOOL whole)
{
	const int channels = self->with.channels, wide = self->with.bits == 16;
	const DWORD skipped = wide || channels > 1 ? 0 : this_codec.dropped;
	while (about->cbDstLength - about->cbDstLengthUsed >= self->with.plain_bytes) {
		const DWORD there = min(about->cbSrcLength - about->cbSrcLengthUsed, self->with.packed_bytes);
		BYTE *out = about->pbDst + about->cbDstLengthUsed;
		if (!there || (whole && there < self->with.packed_bytes))
			break;
		const DWORD frames = this_codec.unpack(&self->with, about->pbSrc + about->cbSrcLengthUsed, there, self->samples);
		for (DWORD index = skipped; index < frames * channels; ++index, out += wide ? 2 : 1) {
			if (wide)
				put_word(out, self->samples[index]);
			else
				*out = (BYTE)((self->samples[index] >> 8) + 128);
		}
		about->cbDstLengthUsed = (DWORD)(out - about->pbDst);
		about->cbSrcLengthUsed += there;
	}
}

static LRESULT convert(stream *self, acm_stream_header *about)
{
	const BOOL whole = (about->fdwConvert & ACM_STREAMCONVERTF_BLOCKALIGN) != 0;
	about->cbSrcLengthUsed = about->cbDstLengthUsed = 0;
	if (about->fdwConvert & ACM_STREAMCONVERTF_START && this_codec.reset)
		this_codec.reset(&self->with);
	if (this_codec.feed)
		return this_codec.feed(&self->with, about);
	if (self->packs)
		pack_blocks(self, about, whole);
	else
		unpack_blocks(self, about, whole);
	return MMSYSERR_NOERROR;
}

__declspec(dllexport) LRESULT CALLBACK DriverProc(DWORD_PTR id, HDRVR driver, UINT message, LPARAM first, LPARAM second)
{
	const acm_stream_instance *const open = (const acm_stream_instance *)first;
	switch (message) {
	case DRV_LOAD: case DRV_FREE: case DRV_ENABLE: case DRV_DISABLE: case DRV_CLOSE: case DRV_INSTALL: case DRV_REMOVE: return 1;
	case DRV_OPEN: return INSTANCE;
	case DRV_QUERYCONFIGURE: return 0;
	case ACMDM_DRIVER_DETAILS: return driver_details((ACMDRIVERDETAILSW *)first);
	case ACMDM_FORMATTAG_DETAILS: return tag_details((ACMFORMATTAGDETAILSW *)first, (DWORD)second);
	case ACMDM_FORMAT_DETAILS: return format_details((ACMFORMATDETAILSW *)first, (DWORD)second);
	case ACMDM_FORMAT_SUGGEST: return suggest((const acm_suggestion *)first);
	case ACMDM_STREAM_OPEN: return open_stream((acm_stream_instance *)first);
	case ACMDM_STREAM_CLOSE:
		if (this_codec.close)
			this_codec.close(&((stream *)open->dwDriver)->with);
		HeapFree(GetProcessHeap(), 0, (void *)open->dwDriver);
		return MMSYSERR_NOERROR;
	case ACMDM_STREAM_SIZE: return size_stream((const stream *)open->dwDriver, (acm_stream_size *)second);
	case ACMDM_STREAM_CONVERT: return convert((stream *)open->dwDriver, (acm_stream_header *)second);
	case ACMDM_STREAM_RESET:
		if (this_codec.reset)
			this_codec.reset(&((stream *)open->dwDriver)->with);
		return MMSYSERR_NOERROR;
	}
	return message >= ACMDM_FIRST ? MMSYSERR_NOTSUPPORTED : DefDriverProc(id, driver, message, first, second);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
