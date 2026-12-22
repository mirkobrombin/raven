/* SPDX-License-Identifier: MIT
 *
 * The waveaudio type of the MCI: a WAVE file held in memory, played through a wave output, recorded into through a wave input and saved.
 * Its units are frames.
 */
#include "mci.h"

#define BLOCKS 4

typedef struct wave_media {
	WAVEFORMATEXTENSIBLE format;
	BYTE *samples;
	DWORD bytes;
	/* The frame that playing or recording began at. */
	DWORD from;
	HWAVEOUT out;
	WAVEHDR header;
	/* Recording: the blocks the input fills in turn, and what they have brought so far. */
	HWAVEIN in;
	WAVEHDR blocks[BLOCKS];
	BYTE *block_data, *taken;
	DWORD taken_bytes, taken_room;
	BOOL overwrite;
} wave_media;

static void settle_format(WAVEFORMATEX *format)
{
	format->nBlockAlign = (WORD)(format->nChannels * format->wBitsPerSample / 8);
	format->nAvgBytesPerSec = format->nSamplesPerSec * format->nBlockAlign;
}

static MCIERROR wave_open(mci_device *device)
{
	wave_media *media = device->media = ALLOC(sizeof *media);
	if (!media)
		return MCIERR_OUT_OF_MEMORY;
	WAVEFORMATEX *format = &media->format.Format;
	if (!device->path) {
		*format = (WAVEFORMATEX){WAVE_FORMAT_PCM, 1, 11025, 0, 0, 8, 0};
		settle_format(format);
		return 0;
	}
	DWORD size, length;
	const BYTE *samples;
	BYTE *data = mci_read(device->path, &size);
	if (!data)
		return GetFileAttributesW(device->path) == INVALID_FILE_ATTRIBUTES ? MCIERR_FILE_NOT_FOUND : MCIERR_FILE_READ;
	MCIERROR result = MCIERR_INVALID_FILE;
	if (parse_wave(data, size, &media->format, &samples, &length)) {
		media->samples = ALLOC(length);
		result = media->samples ? 0 : MCIERR_OUT_OF_MEMORY;
	}
	if (!result) {
		memcpy(media->samples, samples, length);
		media->bytes = length;
		device->length = length / format->nBlockAlign;
	}
	FREE(data);
	return result;
}

static void wave_close(mci_device *device)
{
	wave_media *media = device->media;
	if (media->samples)
		FREE(media->samples);
	FREE(media);
}

static MCIERROR wave_start(mci_device *device, DWORD from, DWORD to)
{
	wave_media *media = device->media;
	const WAVEFORMATEX *format = &media->format.Format;
	const MMRESULT opened = waveOutOpen(&media->out, WAVE_MAPPER, format, (DWORD_PTR)device->progress, 0, CALLBACK_EVENT);
	if (opened) {
		media->out = NULL;
		return opened == WAVERR_BADFORMAT ? MCIERR_WAVE_OUTPUTSUNSUITABLE : MCIERR_WAVE_OUTPUTSINUSE;
	}
	media->from = from;
	memset(&media->header, 0, sizeof media->header);
	media->header.lpData = (char *)media->samples + from * format->nBlockAlign;
	media->header.dwBufferLength = (to - from) * format->nBlockAlign;
	waveOutPrepareHeader(media->out, &media->header, sizeof media->header);
	waveOutWrite(media->out, &media->header, sizeof media->header);
	return 0;
}

static void wave_pause(mci_device *device, BOOL paused)
{
	const wave_media *media = device->media;
	if (paused)
		waveOutPause(media->out);
	else
		waveOutRestart(media->out);
}

static DWORD wave_position(mci_device *device)
{
	const wave_media *media = device->media;
	MMTIME time = {TIME_SAMPLES};
	if (media->in)
		return media->from + media->taken_bytes / media->format.Format.nBlockAlign;
	return media->out && !waveOutGetPosition(media->out, &time, sizeof time) ? media->from + time.u.sample : media->from;
}

/* ----- Recording ----- */

/* Keeps what the full blocks hold and gives them back to the input. */
static void take_blocks(wave_media *media, BOOL again)
{
	for (int index = 0; index < BLOCKS; ++index) {
		WAVEHDR *block = &media->blocks[index];
		if (!(block->dwFlags & WHDR_DONE))
			continue;
		if (media->taken_bytes + block->dwBytesRecorded > media->taken_room) {
			const DWORD room = media->taken_room * 2 + block->dwBufferLength * BLOCKS;
			BYTE *more = ALLOC(room);
			if (!more)
				return;
			if (media->taken) {
				memcpy(more, media->taken, media->taken_bytes);
				FREE(media->taken);
			}
			media->taken = more;
			media->taken_room = room;
		}
		memcpy(media->taken + media->taken_bytes, block->lpData, block->dwBytesRecorded);
		media->taken_bytes += block->dwBytesRecorded;
		block->dwFlags &= ~WHDR_DONE;
		if (again)
			waveInAddBuffer(media->in, block, sizeof *block);
	}
}

/* Puts what was recorded into the wave, before what follows the place or over it. */
static void keep_recording(mci_device *device, wave_media *media)
{
	const DWORD align = media->format.Format.nBlockAlign, at = media->from * align;
	DWORD taken = media->taken_bytes / align * align;
	if (device->until != 0xffffffff && taken > (device->until - media->from) * align)
		taken = (device->until - media->from) * align;
	const DWORD over = !media->overwrite ? 0 : taken < media->bytes - at ? taken : media->bytes - at;
	const DWORD bytes = media->bytes - over + taken;
	BYTE *samples = bytes ? ALLOC(bytes) : NULL;
	if (!samples)
		return;
	if (media->samples) {
		memcpy(samples, media->samples, at);
		memcpy(samples + at + taken, media->samples + at + over, media->bytes - at - over);
		FREE(media->samples);
	}
	if (taken)
		memcpy(samples + at, media->taken, taken);
	media->samples = samples;
	media->bytes = bytes;
	device->length = bytes / align;
	device->position = media->from + taken / align;
}

static void end_recording(mci_device *device, wave_media *media)
{
	waveInReset(media->in);
	take_blocks(media, FALSE);
	for (int index = 0; index < BLOCKS; ++index)
		waveInUnprepareHeader(media->in, &media->blocks[index], sizeof media->blocks[index]);
	waveInClose(media->in);
	media->in = NULL;
	keep_recording(device, media);
	if (media->taken)
		FREE(media->taken);
	FREE(media->block_data);
	media->taken = media->block_data = NULL;
	media->taken_bytes = media->taken_room = 0;
}

static MCIERROR wave_record(mci_device *device, DWORD_PTR flags, DWORD from, DWORD to)
{
	wave_media *media = device->media;
	const WAVEFORMATEX *format = &media->format.Format;
	const DWORD size = (format->nSamplesPerSec / 10 + 1) * format->nBlockAlign;
	if (!(media->block_data = ALLOC(size * BLOCKS)))
		return MCIERR_OUT_OF_MEMORY;
	const MMRESULT opened = waveInOpen(&media->in, WAVE_MAPPER, format, (DWORD_PTR)device->progress, 0, CALLBACK_EVENT);
	if (opened) {
		FREE(media->block_data);
		media->block_data = NULL;
		media->in = NULL;
		return opened == WAVERR_BADFORMAT ? MCIERR_WAVE_INPUTSUNSUITABLE : MCIERR_WAVE_INPUTSINUSE;
	}
	media->from = from;
	media->overwrite = (flags & MCI_RECORD_OVERWRITE) != 0;
	memset(media->blocks, 0, sizeof media->blocks);
	for (int index = 0; index < BLOCKS; ++index) {
		WAVEHDR *block = &media->blocks[index];
		block->lpData = (char *)media->block_data + index * size;
		block->dwBufferLength = size;
		waveInPrepareHeader(media->in, block, sizeof *block);
		waveInAddBuffer(media->in, block, sizeof *block);
	}
	waveInStart(media->in);
	return 0;
}

static void wave_stop(mci_device *device)
{
	wave_media *media = device->media;
	if (media->in)
		end_recording(device, media);
	if (!media->out)
		return;
	waveOutReset(media->out);
	waveOutUnprepareHeader(media->out, &media->header, sizeof media->header);
	waveOutClose(media->out);
	media->out = NULL;
}

static BOOL wave_finished(mci_device *device)
{
	wave_media *media = device->media;
	if (!media->in)
		return (media->header.dwFlags & WHDR_DONE) != 0;
	take_blocks(media, TRUE);
	return wave_position(device) >= device->until;
}

/* ----- Times and settings ----- */

static BOOL wave_to_units(mci_device *device, DWORD format, DWORD value, DWORD *units)
{
	const WAVEFORMATEX *wave = &((wave_media *)device->media)->format.Format;
	if (format == MCI_FORMAT_MILLISECONDS) {
		/* The length in whole milliseconds stands for the very end. */
		DWORD whole = (DWORD)((UINT64)device->length * 1000 / wave->nSamplesPerSec);
		*units = value == whole ? device->length : (DWORD)((UINT64)value * wave->nSamplesPerSec / 1000);
	} else if (format == MCI_FORMAT_SAMPLES) {
		*units = value;
	} else if (format == MCI_FORMAT_BYTES) {
		*units = value / wave->nBlockAlign;
	} else {
		return FALSE;
	}
	return TRUE;
}

static BOOL wave_from_units(mci_device *device, DWORD format, DWORD units, DWORD *value)
{
	const WAVEFORMATEX *wave = &((wave_media *)device->media)->format.Format;
	*value = format == MCI_FORMAT_SAMPLES ? units : format == MCI_FORMAT_BYTES ? units * wave->nBlockAlign :
		(DWORD)((UINT64)units * 1000 / wave->nSamplesPerSec);
	return TRUE;
}

static MCIERROR wave_status(mci_device *device, DWORD item, DWORD_PTR *value)
{
	const WAVEFORMATEX *wave = &((wave_media *)device->media)->format.Format;
	switch (item) {
	case MCI_WAVE_STATUS_FORMATTAG:
		*value = wave->wFormatTag;
		return 0;
	case MCI_WAVE_STATUS_CHANNELS:
		*value = wave->nChannels;
		return 0;
	case MCI_WAVE_STATUS_SAMPLESPERSEC:
		*value = wave->nSamplesPerSec;
		return 0;
	case MCI_WAVE_STATUS_AVGBYTESPERSEC:
		*value = wave->nAvgBytesPerSec;
		return 0;
	case MCI_WAVE_STATUS_BLOCKALIGN:
		*value = wave->nBlockAlign;
		return 0;
	case MCI_WAVE_STATUS_BITSPERSAMPLE:
		*value = wave->wBitsPerSample;
		return 0;
	case MCI_WAVE_STATUS_LEVEL:
		*value = 0;
		return 0;
	/* Any output and any input will do. */
	case MCI_WAVE_INPUT:
		return MCIERR_WAVE_INPUTUNSPECIFIED;
	case MCI_WAVE_OUTPUT:
		return MCIERR_WAVE_OUTPUTUNSPECIFIED;
	default:
		return MCIERR_UNSUPPORTED_FUNCTION;
	}
}

static MCIERROR wave_set(mci_device *device, DWORD_PTR flags, const void *params)
{
	const MCI_WAVE_SET_PARMS *set = params;
	wave_media *media = device->media;
	WAVEFORMATEX made = media->format.Format;
	const DWORD_PTR shape = MCI_WAVE_SET_FORMATTAG | MCI_WAVE_SET_CHANNELS | MCI_WAVE_SET_SAMPLESPERSEC | MCI_WAVE_SET_AVGBYTESPERSEC |
		MCI_WAVE_SET_BLOCKALIGN | MCI_WAVE_SET_BITSPERSAMPLE;
	if ((flags & MCI_WAVE_INPUT && set->wInput) || (flags & MCI_WAVE_OUTPUT && set->wOutput))
		return MCIERR_OUTOFRANGE;
	if (!(flags & shape))
		return 0;
	/* What a wave already holds cannot become another format. */
	if (media->bytes || media->in)
		return MCIERR_NONAPPLICABLE_FUNCTION;
	if (flags & MCI_WAVE_SET_FORMATTAG && set->wFormatTag != WAVE_FORMAT_PCM)
		return MCIERR_WAVE_INPUTSUNSUITABLE;
	if (flags & MCI_WAVE_SET_CHANNELS)
		made.nChannels = set->nChannels;
	if (flags & MCI_WAVE_SET_SAMPLESPERSEC)
		made.nSamplesPerSec = set->nSamplesPerSec;
	if (flags & MCI_WAVE_SET_BITSPERSAMPLE)
		made.wBitsPerSample = set->wBitsPerSample;
	/* The bytes of a frame and of a second follow from the rest, whatever order a program sets them in. */
	settle_format(&made);
	if (waveInOpen(NULL, WAVE_MAPPER, &made, 0, 0, WAVE_FORMAT_QUERY))
		return MCIERR_OUTOFRANGE;
	media->format.Format = made;
	return 0;
}

static MCIERROR wave_save(mci_device *device, const WCHAR *path)
{
	const wave_media *media = device->media;
	const WAVEFORMATEX *format = &media->format.Format;
	struct { char riff[4]; DWORD size; char wave[4], fmt[4]; DWORD format_size; } start;
	struct { char data[4]; DWORD size; } samples;
	const DWORD format_size = format->wFormatTag == WAVE_FORMAT_PCM ? 16 : sizeof *format + format->cbSize, pad = media->bytes & 1;
	memcpy(start.riff, "RIFF", 4);
	memcpy(start.wave, "WAVE", 4);
	memcpy(start.fmt, "fmt ", 4);
	memcpy(samples.data, "data", 4);
	start.size = 4 + 8 + format_size + 8 + media->bytes + pad;
	start.format_size = format_size;
	samples.size = media->bytes;
	const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return MCIERR_FILE_NOT_SAVED;
	DWORD done;
	const BOOL written = WriteFile(file, &start, sizeof start, &done, NULL) && WriteFile(file, format, format_size, &done, NULL) &&
		WriteFile(file, &samples, sizeof samples, &done, NULL) && (!media->bytes || WriteFile(file, media->samples, media->bytes, &done, NULL)) &&
		(!pad || WriteFile(file, "", 1, &done, NULL));
	CloseHandle(file);
	if (!written)
		return MCIERR_FILE_WRITE;
	WCHAR *name = mci_copy(path);
	if (name) {
		if (device->path)
			FREE(device->path);
		device->path = name;
	}
	return 0;
}

const mci_driver mci_wave = {L"waveaudio", L"Wave Audio", MCI_DEVTYPE_WAVEFORM_AUDIO, MCI_FORMAT_MILLISECONDS, wave_open, wave_close,
	wave_start, wave_stop, wave_pause, wave_position, wave_finished, wave_to_units, wave_from_units, wave_status, wave_set, wave_record,
	wave_save};
