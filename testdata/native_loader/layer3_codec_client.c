/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The audio compression manager's driver for MPEG layer 3: what it says of itself, and four short sounds that it reads. */
#include <windows.h>
#include <mmreg.h>
#include <msacm.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "layer3_codec_answers.inc"
#endif

/* Each sound after its size: 44100 and 48000 in two channels, 22050 and 11025 in one. */
__asm__(".section .rdata\n.globl layer3_sounds\nlayer3_sounds:\n.incbin \"" LAYER3_SOUNDS "\"\n.text");
extern const BYTE sounds[] __asm__("layer3_sounds");

static BYTE plain[1 << 19];
static HACMDRIVERID driver;

static BOOL CALLBACK seen_driver(HACMDRIVERID id, DWORD_PTR context, DWORD support)
{
	ACMDRIVERDETAILSA about = {.cbStruct = sizeof about};
	if (!acmDriverDetailsA(id, &about, 0) && about.wPid == 9 && about.wMid == 172) {
		driver = id;
		note("driver %s| long %s| support %x versions %x %x tags %d filters %d\n", about.szShortName, about.szLongName, (int)support, (int)about.vdwACM, (int)about.vdwDriver, (int)about.cFormatTags, (int)about.cFilterTags);
		return FALSE;
	}
	return TRUE;
}

static void describe(MPEGLAYER3WAVEFORMAT *out, DWORD rate, WORD channels, DWORD bitrate)
{
	memset(out, 0, sizeof *out);
	out->wfx.wFormatTag = WAVE_FORMAT_MPEGLAYER3, out->wfx.nChannels = channels, out->wfx.nSamplesPerSec = rate, out->wfx.nAvgBytesPerSec = bitrate / 8, out->wfx.nBlockAlign = 1;
	out->wfx.cbSize = MPEGLAYER3_WFX_EXTRA_BYTES;
	out->wID = MPEGLAYER3_ID_MPEG, out->fdwFlags = MPEGLAYER3_FLAG_PADDING_OFF, out->nFramesPerBlock = 1;
	out->nBlockSize = (WORD)((rate < 32000 ? 72 : 144) * bitrate / rate);
}
static WAVEFORMATEX pcm(DWORD rate, WORD channels, WORD bits)
{
	return (WAVEFORMATEX){WAVE_FORMAT_PCM, channels, rate, rate * channels * bits / 8, (WORD)(channels * bits / 8), bits, 0};
}

static void formats(HACMDRIVER open)
{
	ACMFORMATTAGDETAILSA tag = {.cbStruct = sizeof tag, .dwFormatTag = WAVE_FORMAT_MPEGLAYER3};
	note("tag %x", (int)acmFormatTagDetailsA(open, &tag, ACM_FORMATTAGDETAILSF_FORMATTAG));
	note(" index %d size %d formats %d support %x %s\n", (int)tag.dwFormatTagIndex, (int)tag.cbFormatSize, (int)tag.cStandardFormats, (int)tag.fdwSupport, tag.szFormatTag);
	tag = (ACMFORMATTAGDETAILSA){.cbStruct = sizeof tag, .dwFormatTag = WAVE_FORMAT_PCM};
	note("plain %x", (int)acmFormatTagDetailsA(open, &tag, ACM_FORMATTAGDETAILSF_FORMATTAG));
	note(" index %d formats %d support %x\n", (int)tag.dwFormatTagIndex, (int)tag.cStandardFormats, (int)tag.fdwSupport);
	for (DWORD index = 0; index < tag.cStandardFormats; ++index) {
		WAVEFORMATEX out = {.wFormatTag = WAVE_FORMAT_PCM};
		ACMFORMATDETAILSA about = {.cbStruct = sizeof about, .dwFormatIndex = index, .dwFormatTag = WAVE_FORMAT_PCM, .pwfx = &out, .cbwfx = sizeof out};
		const MMRESULT status = acmFormatDetailsA(open, &about, ACM_FORMATDETAILSF_INDEX);
		note("%d %x %d %d %d\n", (int)index, (int)status, (int)out.nSamplesPerSec, out.nChannels, out.wBitsPerSample);
	}
	static const struct { DWORD rate, bitrate; WORD channels; } tried[] = {{44100, 128000, 2}, {44100, 320000, 2}, {44100, 8000, 1}, {22050, 56000, 2}, {8000, 8000, 1}, {11025, 16000, 1}, {12345, 64000, 1}, {48000, 128000, 3}, {32000, 64000, 2}};
	for (int at = 0; at < (int)ARRAYSIZE(tried); ++at) {
		MPEGLAYER3WAVEFORMAT in;
		BYTE room[64] = {0};
		WAVEFORMATEX *const out = (WAVEFORMATEX *)room;
		describe(&in, tried[at].rate, tried[at].channels, tried[at].bitrate);
		ACMFORMATDETAILSA about = {.cbStruct = sizeof about, .dwFormatTag = WAVE_FORMAT_MPEGLAYER3, .pwfx = &in.wfx, .cbwfx = sizeof in};
		note("format %d", at);
		note(" %x %s", (int)acmFormatDetailsA(open, &about, ACM_FORMATDETAILSF_FORMAT), about.szFormat);
		note(" suggest %x", (int)acmFormatSuggest(open, &in.wfx, out, sizeof room, 0));
		note(" %x %d %d %d", out->wFormatTag, (int)out->nSamplesPerSec, out->nChannels, out->wBitsPerSample);
		*out = (WAVEFORMATEX){.wFormatTag = WAVE_FORMAT_PCM, .wBitsPerSample = 8};
		note(" eight %x", (int)acmFormatSuggest(open, &in.wfx, out, sizeof room, ACM_FORMATSUGGESTF_WFORMATTAG | ACM_FORMATSUGGESTF_WBITSPERSAMPLE));
		note(" %d %d %d\n", (int)out->nSamplesPerSec, out->nChannels, out->wBitsPerSample);
	}
	MPEGLAYER3WAVEFORMAT in;
	WAVEFORMATEX from = pcm(44100, 2, 16);
	HACMSTREAM stream;
	describe(&in, 44100, 2, 128000);
	note("query back %x", (int)acmStreamOpen(&stream, open, &from, &in.wfx, NULL, 0, 0, ACM_STREAMOPENF_QUERY));
	static const struct { DWORD rate; WORD channels, bits; } wanted[] = {{44100, 2, 16}, {44100, 1, 16}, {22050, 2, 16}, {11025, 1, 8}, {48000, 2, 16}, {44100, 2, 8}, {44100, 1, 8}, {22050, 1, 8}, {8000, 2, 16}, {88200, 2, 16}, {44100, 2, 24}};
	for (int at = 0; at < (int)ARRAYSIZE(wanted); ++at) {
		from = pcm(wanted[at].rate, wanted[at].channels, wanted[at].bits);
		note(" %x", (int)acmStreamOpen(&stream, open, &in.wfx, &from, NULL, 0, 0, ACM_STREAMOPENF_QUERY));
	}
	from = pcm(44100, 2, 16);
	/* The parts of the format it minds. */
	for (int change = 0; change < 9; ++change) {
		describe(&in, 44100, 2, 128000);
		switch (change) {
		case 0: in.wID = MPEGLAYER3_ID_UNKNOWN; break;
		case 1: in.wID = MPEGLAYER3_ID_CONSTANTFRAMESIZE; break;
		case 2: in.fdwFlags = MPEGLAYER3_FLAG_PADDING_ISO; break;
		case 3: in.nBlockSize = 100; break;
		case 4: in.nFramesPerBlock = 4; break;
		case 5: in.wfx.nBlockAlign = 417; break;
		case 6: in.wfx.nAvgBytesPerSec = 1; break;
		case 7: in.wfx.wBitsPerSample = 16; break;
		default: in.wfx.cbSize = 0; break;
		}
		note(" change %d %x", change, (int)acmStreamOpen(&stream, open, &in.wfx, &from, NULL, 0, 0, ACM_STREAMOPENF_QUERY));
	}
	note("\n");
	/* One channel into two, and the other half rates. */
	describe(&in, 22050, 1, 40000);
	static const struct { DWORD rate; WORD channels; } others[] = {{22050, 2}, {11025, 1}, {5512, 1}, {5513, 1}, {44100, 1}};
	for (int at = 0; at < (int)ARRAYSIZE(others); ++at) {
		from = pcm(others[at].rate, others[at].channels, 16);
		note(" %x", (int)acmStreamOpen(&stream, open, &in.wfx, &from, NULL, 0, 0, ACM_STREAMOPENF_QUERY));
	}
	/* Suggestions that ask for something. */
	static const struct { DWORD rate; WORD channels, how; } asked[] = {{22050, 2, 1}, {44100, 1, 2}, {11025, 1, 3}, {48000, 2, 1}, {44100, 3, 2}};
	describe(&in, 44100, 2, 128000);
	for (int at = 0; at < (int)ARRAYSIZE(asked); ++at) {
		from = (WAVEFORMATEX){.nSamplesPerSec = asked[at].rate, .nChannels = asked[at].channels};
		note(" ask %x", (int)acmFormatSuggest(open, &in.wfx, &from, sizeof from, (asked[at].how & 1 ? ACM_FORMATSUGGESTF_NSAMPLESPERSEC : 0) | (asked[at].how & 2 ? ACM_FORMATSUGGESTF_NCHANNELS : 0)));
		note(" %d %d %d", (int)from.nSamplesPerSec, from.nChannels, from.wBitsPerSample);
	}
	note("\n");
}

/* What the sizes follow from. */
static void sizes(HACMDRIVER open)
{
	for (int kind = 0; kind < 4; ++kind) {
		MPEGLAYER3WAVEFORMAT in;
		WAVEFORMATEX out = pcm(kind == 3 ? 22050 : 44100, 2, 16);
		HACMSTREAM stream = NULL;
		describe(&in, 44100, 2, 128000);
		if (kind == 1)
			in.nBlockSize = 100;
		if (kind == 2)
			in.wfx.nAvgBytesPerSec = 1000;
		acmStreamOpen(&stream, open, &in.wfx, &out, NULL, 0, 0, 0);
		static const DWORD asked[] = {0, 1, 100, 416, 417, 418, 834, 835, 4607, 4608, 4609, 9216, 10000};
		note("sizes %d", kind);
		for (int at = 0; at < (int)ARRAYSIZE(asked); ++at) {
			DWORD there = 7, back = 7;
			const MMRESULT first = acmStreamSize(stream, asked[at], &there, ACM_STREAMSIZEF_SOURCE), second = acmStreamSize(stream, asked[at], &back, ACM_STREAMSIZEF_DESTINATION);
			note(" [%d: %x %d %x %d]", (int)asked[at], (int)first, (int)there, (int)second, (int)back);
		}
		note("\n");
		acmStreamClose(stream, 0);
	}
}

/* Turns of a stream with little room, without an end, begun again, and with something else before the sound. */
static void turns(HACMDRIVER open, const BYTE *sound)
{
	static const struct { DWORD at, size, room, how; } steps[] = {{0, 1254, 13824, 0}, {1254, 418, 13824, 0}, {1672, 418, 4000, 0}, {2090, 418, 4608, 0}, {2508, 2000, 4608, 0}, {4508, 400, 20000, 0},
		{0, 1000, 20000, ACM_STREAMCONVERTF_START}, {1000, 400, 20000, ACM_STREAMCONVERTF_END}, {0, 1000, 20000, 0}, {0, 1000, 20000, ACM_STREAMCONVERTF_START | ACM_STREAMCONVERTF_BLOCKALIGN},
		{1000, 3, 20000, ACM_STREAMCONVERTF_BLOCKALIGN}, {1003, 0, 20000, ACM_STREAMCONVERTF_END}};
	static BYTE given[8192], got[1 << 16];
	for (int kind = 0; kind < 2; ++kind) {
		MPEGLAYER3WAVEFORMAT in;
		WAVEFORMATEX out = pcm(44100, 2, 16);
		HACMSTREAM stream = NULL;
		describe(&in, 44100, 2, 128000);
		acmStreamOpen(&stream, open, &in.wfx, &out, NULL, 0, 0, 0);
		note("turns %d", kind);
		for (int at = 0; at < (int)ARRAYSIZE(steps); ++at) {
			const DWORD before = kind && !steps[at].at ? 50 : 0;
			for (DWORD byte = 0; byte < before; ++byte)
				given[byte] = (BYTE)(byte * 5);
			memcpy(given + before, sound + steps[at].at, steps[at].size);
			ACMSTREAMHEADER header = {.cbStruct = sizeof header, .pbSrc = given, .cbSrcLength = max(steps[at].size + before, 1), .pbDst = got, .cbDstLength = steps[at].room};
			acmStreamPrepareHeader(stream, &header, 0);
			header.cbSrcLength = steps[at].size + before;
			note(" [%x", (int)acmStreamConvert(stream, &header, steps[at].how));
			note(" %d %d]", (int)header.cbSrcLengthUsed, (int)header.cbDstLengthUsed);
			header.cbSrcLength = max(steps[at].size + before, 1);
			acmStreamUnprepareHeader(stream, &header, 0);
		}
		note("\n");
		acmStreamClose(stream, 0);
	}
}

/* The sum of the squares of what a piece differs from silence, coarse enough for two decoders that round differently. */
static int loudness(const SHORT *at, int count)
{
	ULONGLONG all = 0;
	for (int index = 0; index < count; ++index)
		all += (LONGLONG)at[index] * at[index];
	int half = 0;
	for (all /= max(count, 1); all > 1; all >>= 1)
		++half;
	return half;
}

static void convert(HACMDRIVER open, int number, const BYTE *from, DWORD size, DWORD rate, WORD channels, DWORD bitrate, DWORD out_rate, WORD out_channels, WORD bits, DWORD step)
{
	MPEGLAYER3WAVEFORMAT in;
	WAVEFORMATEX out = pcm(out_rate, out_channels, bits);
	HACMSTREAM stream = NULL;
	describe(&in, rate, channels, bitrate);
	note("sound %d to %d %d %d by %d", number, (int)out_rate, out_channels, bits, (int)step);
	note(" open %x", (int)acmStreamOpen(&stream, open, &in.wfx, &out, NULL, 0, 0, 0));
	if (!stream) {
		note("\n");
		return;
	}
	DWORD room = 0, back = 0;
	note(" size %x", (int)acmStreamSize(stream, step, &room, ACM_STREAMSIZEF_SOURCE));
	note(" %d", (int)room);
	note(" back %x", (int)acmStreamSize(stream, room, &back, ACM_STREAMSIZEF_DESTINATION));
	note(" %d\n", (int)back);
	DWORD at = 0, made = 0;
	for (int turn = 0; turn < 60 && at < size; ++turn) {
		static BYTE given[16384], got[1 << 17];
		const DWORD there = min(step, size - at);
		memcpy(given, from + at, there);
		ACMSTREAMHEADER header = {.cbStruct = sizeof header, .pbSrc = given, .cbSrcLength = there, .pbDst = got, .cbDstLength = min(room, sizeof got)};
		const MMRESULT prepared = acmStreamPrepareHeader(stream, &header, 0), status = acmStreamConvert(stream, &header, at + there == size ? ACM_STREAMCONVERTF_END : ACM_STREAMCONVERTF_BLOCKALIGN);
		note(" [%x %x used %d made %d]", (int)prepared, (int)status, (int)header.cbSrcLengthUsed, (int)header.cbDstLengthUsed);
		memcpy(plain + made, got, header.cbDstLengthUsed);
		made += header.cbDstLengthUsed;
		at += header.cbSrcLengthUsed;
		header.cbSrcLength = there;
		header.cbDstLength = min(room, sizeof got);
		acmStreamUnprepareHeader(stream, &header, 0);
		if (status || (!header.cbSrcLengthUsed && !header.cbDstLengthUsed))
			break;
	}
	note("\n made %d", (int)made);
	if (bits == 16)
		for (DWORD part = 0; part + 8192 <= made; part += 8192)
			note(" %d", loudness((const SHORT *)(plain + part), 4096));
	note(" close %x\n", (int)acmStreamClose(stream, 0));
#ifdef SHOW_LINES
	char name[64];
	DWORD written;
	wsprintfA(name, "sound%d-%d-%d-%d-%d.pcm", number, (int)out_rate, out_channels, bits, (int)step);
	const HANDLE file = CreateFileA(name, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	WriteFile(file, plain, made, &written, NULL);
	CloseHandle(file);
#endif
}

int raven_entry(void)
{
	HACMDRIVER open = NULL;
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	acmDriverEnum(seen_driver, 0, 0);
	if (!driver) {
		note("no driver\n");
		measured_end();
	}
	note("open %x\n", (int)acmDriverOpen(&open, driver, 0));
	formats(open);
	const BYTE *at = sounds, *parts[4];
	DWORD lengths[4];
	for (int number = 0; number < 4; ++number) {
		memcpy(&lengths[number], at, 4);
		parts[number] = at + 4;
		at += 4 + lengths[number];
	}
	sizes(open);
	turns(open, parts[0]);
	convert(open, 0, parts[0], lengths[0], 44100, 2, 128000, 44100, 2, 16, lengths[0]);
	convert(open, 0, parts[0], lengths[0], 44100, 2, 128000, 44100, 2, 16, 417);
	convert(open, 0, parts[0], lengths[0], 44100, 2, 128000, 44100, 2, 16, 1000);
	convert(open, 0, parts[0], lengths[0], 44100, 2, 128000, 44100, 2, 16, 100);
	convert(open, 0, parts[0], lengths[0], 44100, 2, 128000, 44100, 1, 16, lengths[0]);
	convert(open, 0, parts[0], lengths[0], 44100, 2, 128000, 22050, 2, 16, lengths[0]);
	convert(open, 0, parts[0], lengths[0], 44100, 2, 128000, 44100, 2, 8, lengths[0]);
	convert(open, 0, parts[0], lengths[0], 44100, 2, 128000, 11025, 2, 16, lengths[0]);
	convert(open, 0, parts[0], lengths[0], 44100, 2, 128000, 11025, 1, 8, lengths[0]);
	convert(open, 2, parts[2], lengths[2], 48000, 2, 192000, 24000, 2, 16, lengths[2]);
	/* From the middle of a frame. */
	convert(open, 4, parts[0] + 500, lengths[0] - 500, 44100, 2, 128000, 44100, 2, 16, 2000);
	convert(open, 1, parts[1], lengths[1], 22050, 1, 40000, 22050, 1, 16, lengths[1]);
	convert(open, 2, parts[2], lengths[2], 48000, 2, 192000, 48000, 2, 16, lengths[2]);
	convert(open, 3, parts[3], lengths[3], 11025, 1, 16000, 11025, 1, 16, lengths[3]);
	/* A format that does not say what the sound is. */
	convert(open, 1, parts[1], lengths[1], 44100, 2, 128000, 44100, 2, 16, lengths[1]);
	acmDriverClose(open, 0);
	measured_end();
	return 0;
}
