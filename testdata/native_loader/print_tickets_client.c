/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * prntvpt: the settings of a printer as a ticket in XML, back from there, and what the printer can do. */
#define UNICODE
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <winspool.h>
#include <ole2.h>
#include <prntvpt.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "print_tickets_answers.inc"
#endif

static WCHAR printer[256];
static HPTPROVIDER provider;
static BYTE plain[8192], first[8192];

static IStream *stream_of(const char *text)
{
	IStream *stream;
	const LARGE_INTEGER begin = {0};
	CreateStreamOnHGlobal(NULL, TRUE, &stream);
	if (text)
		IStream_Write(stream, text, lstrlenA(text), NULL);
	IStream_Seek(stream, begin, STREAM_SEEK_SET, NULL);
	return stream;
}

/* Whether a document that ends where the stream stands tells of some of the keywords. The rest of it is the driver's to say. */
static void show_stream(const char *what, IStream *stream)
{
	static const char *const words[] = {"<psf:PrintTicket ", "<psf:PrintCapabilities ", "PageDevmodeSnapshot", "psk:JobCopiesAllDocuments", "psk:PageMediaSize", "psk:ISOA5", "psk:PageOrientation",
		"psk:Portrait", "psk:Landscape", "psk:PageResolution", "psk:PageOutputColor", "psk:PageImageableSize", "psf:SelectionType"};
	static char text[400000];
	const LARGE_INTEGER begin = {0};
	ULARGE_INTEGER place = {0};
	ULONG size = 0;
	IStream_Seek(stream, begin, STREAM_SEEK_CUR, &place);
	IStream_Seek(stream, begin, STREAM_SEEK_SET, NULL);
	IStream_Read(stream, text, sizeof text - 1, &size);
	text[size] = 0;
	note(" %s ends there %d has", what, place.LowPart == size);
	for (int word = 0; word < ARRAYSIZE(words); ++word) {
		const int length = lstrlenA(words[word]);
		BOOL found = FALSE;
		for (ULONG at = 0; at + length <= size && !found; ++at)
			found = RtlEqualMemory(text + at, words[word], length);
		note(" %d", found);
	}
	note("\n");
}

static void show_error(HRESULT error, BSTR message)
{
	note(" %lx message %d\n", error, message != NULL);
	SysFreeString(message);
}

static DEVMODEW *usual;

static void show_mode(const DEVMODEW *mode)
{
	const BOOL same = mode->dmPaperSize == usual->dmPaperSize;
	note(" size %u orientation %d", mode->dmSize, mode->dmOrientation);
	note(" usual paper %d other %d", same, same ? 0 : mode->dmPaperSize);
	note(" %d %d", same ? 0 : mode->dmPaperWidth, same ? 0 : mode->dmPaperLength);
	note(" copies %d duplex %d\n", mode->dmCopies, mode->dmDuplex);
}

static void to_ticket(const char *what, DEVMODEW *mode, EPrintTicketScope scope, BOOL show)
{
	IStream *const stream = stream_of(NULL);
	const HRESULT error = PTConvertDevModeToPrintTicket(provider, mode->dmSize + mode->dmDriverExtra, mode, scope, stream);
	note("%s to ticket: %lx\n", what, error);
	if (!error && show)
		show_stream(what, stream);
	IStream_Release(stream);
}
