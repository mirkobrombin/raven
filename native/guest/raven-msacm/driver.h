/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the audio compression manager and its drivers say to each other: the messages and the structures of the SDK's header for drivers. */
#pragma once
#include <windows.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <msacm.h>

/* ACMDM_DRIVER_ABOUT is in the header for programs, which may send that one. */
enum {
	ACMDM_FIRST = 0x6000,
	ACMDM_DRIVER_NOTIFY = ACMDM_FIRST + 1,
	ACMDM_DRIVER_DETAILS = ACMDM_FIRST + 10,
	ACMDM_FORMATTAG_DETAILS = ACMDM_FIRST + 25,
	ACMDM_FORMAT_DETAILS,
	ACMDM_FORMAT_SUGGEST,
	ACMDM_FILTERTAG_DETAILS = ACMDM_FIRST + 50,
	ACMDM_FILTER_DETAILS,
	ACMDM_STREAM_OPEN = ACMDM_FIRST + 76,
	ACMDM_STREAM_CLOSE,
	ACMDM_STREAM_SIZE,
	ACMDM_STREAM_CONVERT,
	ACMDM_STREAM_RESET,
	ACMDM_STREAM_PREPARE,
	ACMDM_STREAM_UNPREPARE,
};

#include <pshpack1.h>

/* What DRV_OPEN brings. */
typedef struct {
	DWORD cbStruct;
	FOURCC fccType, fccComp;
	DWORD dwVersion, dwFlags, dwError;
	const WCHAR *pszSectionName, *pszAliasName;
	DWORD dnDevNode;
} acm_open_descriptor;

typedef struct {
	DWORD cbStruct;
	WAVEFORMATEX *pwfxSrc, *pwfxDst;
	WAVEFILTER *pwfltr;
	DWORD_PTR dwCallback, dwInstance;
	DWORD fdwOpen, fdwDriver;
	DWORD_PTR dwDriver;
	HACMSTREAM has;
} acm_stream_instance;

typedef struct acm_stream_header {
	DWORD cbStruct, fdwStatus;
	DWORD_PTR dwUser;
	BYTE *pbSrc;
	DWORD cbSrcLength, cbSrcLengthUsed;
	DWORD_PTR dwSrcUser;
	BYTE *pbDst;
	DWORD cbDstLength, cbDstLengthUsed;
	DWORD_PTR dwDstUser;
	DWORD fdwConvert;
	struct acm_stream_header *padshNext;
	DWORD fdwDriver;
	DWORD_PTR dwDriver;
	DWORD fdwPrepared;
	DWORD_PTR dwPrepared;
	BYTE *pbPreparedSrc;
	DWORD cbPreparedSrcLength;
	BYTE *pbPreparedDst;
	DWORD cbPreparedDstLength;
} acm_stream_header;

typedef struct {
	DWORD cbStruct, fdwSize, cbSrcLength, cbDstLength;
} acm_stream_size;

typedef struct {
	DWORD cbStruct, fdwSuggest;
	WAVEFORMATEX *pwfxSrc;
	DWORD cbwfxSrc;
	WAVEFORMATEX *pwfxDst;
	DWORD cbwfxDst;
} acm_suggestion;

#include <poppack.h>

/* The size of a format; PCM's may lack the last field. */
static inline DWORD format_size(const WAVEFORMATEX *format)
{
	return format->wFormatTag == WAVE_FORMAT_PCM ? sizeof(PCMWAVEFORMAT) : sizeof(WAVEFORMATEX) + format->cbSize;
}
