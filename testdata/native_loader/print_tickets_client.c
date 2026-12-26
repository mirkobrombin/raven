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

static void from_ticket(const char *what, const char *ticket, EPrintTicketScope scope)
{
	IStream *const stream = stream_of(ticket);
	DEVMODEW *mode = NULL;
	ULONG size = 0;
	BSTR message = NULL;
	const HRESULT error = PTConvertPrintTicketToDevMode(provider, stream, kPrinterDefaultDevmode, scope, &size, &mode, &message);
	note("%s from ticket:", what);
	show_error(error, message);
	if (mode) {
		note(" whole %d", size == mode->dmSize + mode->dmDriverExtra);
		show_mode(mode);
		note(" released %lx\n", PTReleaseMemory(mode));
	}
	IStream_Release(stream);
}

#define HEAD "<?xml version=\"1.0\" encoding=\"UTF-8\"?><psf:PrintTicket xmlns:psf=\"http://schemas.microsoft.com/windows/2003/08/printing/printschemaframework\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\" xmlns:psk=\"http://schemas.microsoft.com/windows/2003/08/printing/printschemakeywords\" version=\"1\">"
#define OPTION(feature, option) "<psf:Feature name=\"psk:" feature "\"><psf:Option name=\"psk:" option "\"/></psf:Feature>"
#define END "</psf:PrintTicket>"

static const char landscape[] = HEAD OPTION("PageOrientation", "Landscape") END, small[] = HEAD OPTION("PageMediaSize", "ISOA5") OPTION("PageOutputColor", "Monochrome") END,
	copies[] = HEAD "<psf:ParameterInit name=\"psk:JobCopiesAllDocuments\"><psf:Value xsi:type=\"xsd:integer\">3</psf:Value></psf:ParameterInit>" OPTION("DocumentCollate", "Uncollated") END,
	unknown[] = HEAD OPTION("PageOrientation", "Upwards") END, nothing[] = HEAD END, broken[] = "<psf:PrintTicket>", other[] = "<a/>";

static void merge(const char *what, const char *base, const char *delta, EPrintTicketScope scope, BOOL show)
{
	IStream *const first = stream_of(base), *const second = delta ? stream_of(delta) : NULL, *const out = stream_of(NULL);
	BSTR message = NULL;
	const HRESULT error = PTMergeAndValidatePrintTicket(provider, first, second, scope, out, &message);
	note("merged %s:", what);
	show_error(error, message);
	if (SUCCEEDED(error) && show)
		show_stream(what, out);
	IStream_Release(first);
	if (second)
		IStream_Release(second);
	IStream_Release(out);
}

static void capabilities(const char *what, const char *ticket, BOOL show)
{
	IStream *const from = ticket ? stream_of(ticket) : NULL, *const out = stream_of(NULL);
	BSTR message = NULL;
	const HRESULT error = PTGetPrintCapabilities(provider, from, out, &message);
	note("capabilities %s:", what);
	show_error(error, message);
	if (SUCCEEDED(error) && show)
		show_stream(what, out);
	if (from)
		IStream_Release(from);
	IStream_Release(out);
}

static void find_printer(void)
{
	static BYTE room[32768];
	DWORD needed, count = 0;
	EnumPrintersW(PRINTER_ENUM_LOCAL, NULL, 4, room, sizeof room, &needed, &count);
	const PRINTER_INFO_4W *const list = (const PRINTER_INFO_4W *)room;
	if (count)
		lstrcpyW(printer, list[0].pPrinterName);
	for (DWORD at = 0; at < count; ++at)
		if (!lstrcmpW(list[at].pPrinterName, L"Microsoft Print to PDF"))
			lstrcpyW(printer, list[at].pPrinterName);
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	DWORD most = 77, used = 77;
	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	find_printer();
	note("printer %d\n", *printer != 0);
	note("versions %lx", PTQuerySchemaVersionSupport(printer, &most));
	note(" %lu", most);
	note(" nobody %lx", PTQuerySchemaVersionSupport(L"Nobody Has It", &most));
	note(" nothing %lx\n", PTQuerySchemaVersionSupport(printer, NULL));
	provider = (HPTPROVIDER)77;
	note("open nobody %lx", PTOpenProvider(L"Nobody Has It", 1, &provider));
	note(" left %d", provider == (HPTPROVIDER)77);
	note(" version 0 %lx", PTOpenProvider(printer, 0, &provider));
	note(" version 2 %lx", PTOpenProvider(printer, 2, &provider));
	note(" from 1 to 2 %lx", PTOpenProviderEx(printer, 2, 1, &provider, &used));
	note(" %lu\n", used);
	note("open %lx\n", PTOpenProvider(printer, 1, &provider));

	HANDLE handle;
	DEVMODEW *const mode = (DEVMODEW *)plain;
	OpenPrinterW(printer, &handle, NULL);
	const LONG size = DocumentPropertiesW(NULL, handle, printer, NULL, NULL, 0);
	note("mode %d", size > 0 && size <= (LONG)sizeof plain);
	note(" %ld\n", DocumentPropertiesW(NULL, handle, printer, mode, NULL, DM_OUT_BUFFER));
	mode->dmCollate = DMCOLLATE_TRUE;
	usual = (DEVMODEW *)first;
	CopyMemory(first, plain, sizeof first);
	show_mode(mode);
	to_ticket("job", mode, kPTJobScope, TRUE);
	to_ticket("document", mode, kPTDocumentScope, TRUE);
	to_ticket("page", mode, kPTPageScope, TRUE);
	mode->dmOrientation = DMORIENT_LANDSCAPE;
	mode->dmPaperSize = DMPAPER_A5;
	mode->dmCopies = 4;
	mode->dmCollate = DMCOLLATE_FALSE;
	mode->dmColor = DMCOLOR_MONOCHROME;
	mode->dmFields |= DM_ORIENTATION | DM_PAPERSIZE | DM_COPIES | DM_COLLATE | DM_COLOR;
	to_ticket("changed", mode, kPTJobScope, TRUE);
	from_ticket("landscape", landscape, kPTJobScope);
	from_ticket("small", small, kPTJobScope);
	from_ticket("copies", copies, kPTJobScope);
	from_ticket("copies of a page", copies, kPTPageScope);
	from_ticket("unknown", unknown, kPTJobScope);
	from_ticket("nothing", nothing, kPTJobScope);
	from_ticket("broken", broken, kPTJobScope);
	from_ticket("other", other, kPTJobScope);
	from_ticket("empty", NULL, kPTJobScope);
	merge("landscape", landscape, NULL, kPTJobScope, TRUE);
	merge("landscape and small", landscape, small, kPTJobScope, FALSE);
	merge("unknown", unknown, NULL, kPTJobScope, FALSE);
	merge("copies into nothing", nothing, copies, kPTPageScope, TRUE);
	merge("broken", broken, NULL, kPTJobScope, FALSE);
	merge("broken into nothing", nothing, broken, kPTJobScope, FALSE);
	capabilities("plain", NULL, TRUE);
	capabilities("landscape", landscape, FALSE);
	capabilities("broken", broken, FALSE);
	note("released %lx", PTReleaseMemory(NULL));
	note(" closed %lx", PTCloseProvider(provider));
	note(" none %lx\n", PTCloseProvider(NULL));
	ClosePrinter(handle);
	CoUninitialize();
	measured_end();
}
