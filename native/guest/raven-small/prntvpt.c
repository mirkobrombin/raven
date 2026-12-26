/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* prntvpt.dll: what a printer can do and how it is asked to print, as documents of the print schema. A ticket is made of the settings
 * programs know from GDI, and turned into them again; the settings themselves are in it too, for the drivers' own part of them. */
#define UNICODE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <initguid.h>
#include <windows.h>
#include <winspool.h>
#include <ole2.h>
#include <xmllite.h>
#include <prntvpt.h>
#include <stddef.h>
#include <string.h>
#include "absent.h"

#define FRAMEWORK "http://schemas.microsoft.com/windows/2003/08/printing/printschemaframework"
#define KEYWORDS "http://schemas.microsoft.com/windows/2003/08/printing/printschemakeywords"
#define OWN_NAMES "http://useraven.org/printing/settings"
#define WIDE_(text) L##text
#define WIDE(text) WIDE_(text)

#define NO_SUCH_VERSION ((HRESULT)0x80040001)

enum { SCHEMA_VERSION = 1, PROVIDER_MARK = 0x54505652, MICRONS_PER_TENTH = 100, MOST_CHOICES = 512, PAPER_NAME = 64, BIN_NAME = 24 };

typedef struct {
	DWORD mark;
	HANDLE printer;
	WCHAR name[1];
} provider;

/* The names of the schema for paper sizes. The others are called by their number, and known again by it or by their sides. */
static const struct {
	short number;
	const char *name;
} papers[] = {{DMPAPER_LETTER, "NorthAmericaLetter"}, {DMPAPER_TABLOID, "NorthAmericaTabloid"}, {DMPAPER_LEDGER, "NorthAmericaLedger"}, {DMPAPER_LEGAL, "NorthAmericaLegal"},
	{DMPAPER_STATEMENT, "NorthAmericaStatement"}, {DMPAPER_EXECUTIVE, "NorthAmericaExecutive"}, {DMPAPER_A3, "ISOA3"}, {DMPAPER_A4, "ISOA4"}, {DMPAPER_A5, "ISOA5"},
	{DMPAPER_B4, "JISB4"}, {DMPAPER_B5, "JISB5"}, {DMPAPER_FOLIO, "OtherMetricFolio"}, {DMPAPER_QUARTO, "NorthAmericaQuarto"}, {DMPAPER_10X14, "NorthAmerica10x14"},
	{DMPAPER_11X17, "NorthAmerica11x17"}, {DMPAPER_NOTE, "NorthAmericaNote"}, {DMPAPER_ENV_9, "NorthAmericaNumber9Envelope"}, {DMPAPER_ENV_10, "NorthAmericaNumber10Envelope"},
	{DMPAPER_ENV_11, "NorthAmericaNumber11Envelope"}, {DMPAPER_ENV_12, "NorthAmericaNumber12Envelope"}, {DMPAPER_ENV_14, "NorthAmericaNumber14Envelope"},
	{DMPAPER_CSHEET, "NorthAmericaCSheet"}, {DMPAPER_DSHEET, "NorthAmericaDSheet"}, {DMPAPER_ESHEET, "NorthAmericaESheet"}, {DMPAPER_ENV_DL, "ISODLEnvelope"},
	{DMPAPER_ENV_C5, "ISOC5Envelope"}, {DMPAPER_ENV_C3, "ISOC3Envelope"}, {DMPAPER_ENV_C4, "ISOC4Envelope"}, {DMPAPER_ENV_C6, "ISOC6Envelope"}, {DMPAPER_ENV_C65, "ISOC6C5Envelope"},
	{DMPAPER_ENV_B4, "ISOB4Envelope"}, {DMPAPER_ENV_B5, "ISOB5Envelope"}, {DMPAPER_ENV_ITALY, "OtherMetricItalianEnvelope"}, {DMPAPER_ENV_MONARCH, "NorthAmericaMonarchEnvelope"},
	{DMPAPER_ENV_PERSONAL, "NorthAmericaPersonalEnvelope"}, {DMPAPER_FANFOLD_STD_GERMAN, "NorthAmericaGermanStandardFanfold"}, {DMPAPER_FANFOLD_LGL_GERMAN, "NorthAmericaGermanLegalFanfold"},
	{DMPAPER_ISO_B4, "ISOB4"}, {DMPAPER_JAPANESE_POSTCARD, "JapanHagakiPostcard"}, {DMPAPER_A2, "ISOA2"}, {DMPAPER_A6, "ISOA6"}, {DMPAPER_JENV_KAKU2, "JapanKaku2Envelope"},
	{DMPAPER_JENV_KAKU3, "JapanKaku3Envelope"}, {DMPAPER_JENV_CHOU3, "JapanChou3Envelope"}, {DMPAPER_JENV_CHOU4, "JapanChou4Envelope"}, {DMPAPER_B6_JIS, "JISB6"},
	{DMPAPER_JENV_YOU4, "JapanYou4Envelope"}};

/* The other settings that are one of a few. */
typedef struct {
	short value;
	const char *name;
} choice;

static const choice orientations[] = {{DMORIENT_LANDSCAPE, "Landscape"}, {DMORIENT_PORTRAIT, "Portrait"}},
	sides[] = {{DMDUP_SIMPLEX, "OneSided"}, {DMDUP_VERTICAL, "TwoSidedLongEdge"}, {DMDUP_HORIZONTAL, "TwoSidedShortEdge"}},
	collations[] = {{DMCOLLATE_TRUE, "Collated"}, {DMCOLLATE_FALSE, "Uncollated"}}, colors[] = {{DMCOLOR_COLOR, "Color"}, {DMCOLOR_MONOCHROME, "Monochrome"}};

/* ---- the printer ---- */

static provider *check(HPTPROVIDER handle)
{
	provider *const self = (provider *)handle;
	return self && self->mark == PROVIDER_MARK ? self : NULL;
}

/* What the driver answers for one of its lists, and how many there are; NULL for none. */
static void *ask_list(const provider *self, WORD what, DWORD size, DWORD *count)
{
	const int found = (int)DeviceCapabilitiesW(self->name, NULL, what, NULL, NULL);
	*count = 0;
	void *const list = found > 0 ? CoTaskMemAlloc(found * size) : NULL;
	if (list && (int)DeviceCapabilitiesW(self->name, NULL, what, list, NULL) == found)
		*count = min((DWORD)found, MOST_CHOICES);
	return list;
}

static int ask_number(const provider *self, WORD what)
{
	const int answer = (int)DeviceCapabilitiesW(self->name, NULL, what, NULL, NULL);
	return answer < 0 ? 0 : answer;
}

/* The settings of the printer after these are put into them; its own ones for NULL. For CoTaskMemFree. */
static DEVMODEW *settings_of(const provider *self, const DEVMODEW *asked)
{
	WCHAR *const name = (WCHAR *)self->name;
	const LONG size = DocumentPropertiesW(NULL, self->printer, name, NULL, NULL, 0);
	DEVMODEW *const made = size >= (LONG)offsetof(DEVMODEW, dmFields) ? CoTaskMemAlloc(size) : NULL;
	if (made && DocumentPropertiesW(NULL, self->printer, name, made, (DEVMODEW *)asked, asked ? DM_IN_BUFFER | DM_OUT_BUFFER : DM_OUT_BUFFER) >= 0)
		return made;
	CoTaskMemFree(made);
	return NULL;
}

/* ---- writing ---- */

typedef struct {
	char *text;
	DWORD size, room;
	BOOL failed;
} text_buffer;

static void add_bytes(text_buffer *self, const char *text, DWORD size)
{
	if (self->failed)
		return;
	if (self->size + size > self->room) {
		const DWORD room = (self->size + size) * 2 + 1024;
		char *const grown = CoTaskMemRealloc(self->text, room);
		if (!grown) {
			self->failed = TRUE;
			return;
		}
		self->text = grown;
		self->room = room;
	}
	memcpy(self->text + self->size, text, size);
	self->size += size;
}

static void add(text_buffer *self, const char *text) { add_bytes(self, text, lstrlenA(text)); }

static void add_number(text_buffer *self, int value)
{
	char text[16];
	add_bytes(self, text, wsprintfA(text, "%d", value));
}

/* Text of the driver, with what has a meaning in XML written out. */
static void add_text(text_buffer *self, const WCHAR *text)
{
	for (; *text; ++text) {
		char bytes[4];
		if (*text == '<')
			add(self, "&lt;");
		else if (*text == '&')
			add(self, "&amp;");
		else if (*text < 0xd800 || *text > 0xdfff)
			add_bytes(self, bytes, WideCharToMultiByte(CP_UTF8, 0, text, 1, bytes, sizeof bytes, NULL, NULL));
	}
}

static void begin(text_buffer *self, const char *element, const char *name)
{
	add(self, "<psf:");
	add(self, element);
	add(self, " name=\"");
	add(self, name);
	add(self, "\">");
}

static void end(text_buffer *self, const char *element)
{
	add(self, "</psf:");
	add(self, element);
	add(self, ">");
}

static void add_value(text_buffer *self, const char *element, const char *name, const char *type, const char *text, int number)
{
	begin(self, element, name);
	add(self, "<psf:Value xsi:type=\"xsd:");
	add(self, type);
	add(self, "\">");
	if (text)
		add(self, text);
	else
		add_number(self, number);
	add(self, "</psf:Value>");
	end(self, element);
}

static void scored(text_buffer *self, const char *name, int value) { add_value(self, "ScoredProperty", name, "integer", NULL, value); }

static void shown_name(text_buffer *self, const WCHAR *name)
{
	begin(self, "Property", "psk:DisplayName");
	add(self, "<psf:Value xsi:type=\"xsd:string\">");
	add_text(self, name);
	add(self, "</psf:Value>");
	end(self, "Property");
}

static void begin_document(text_buffer *self, const char *root)
{
	add(self, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<psf:");
	add(self, root);
	add(self, " xmlns:psf=\"" FRAMEWORK "\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\" version=\"1\" xmlns:ns0000=\"" OWN_NAMES
		"\" xmlns:psk=\"" KEYWORDS "\">");
}

/* In a list of what there is, an option also tells whether something else rules it out. */
static void begin_option(text_buffer *self, const char *space, const char *name, BOOL listed)
{
	add(self, "<psf:Option name=\"");
	add(self, space);
	add(self, name);
	add(self, listed ? "\" constrained=\"psk:None\">" : "\">");
}

static void begin_feature(text_buffer *self, const char *name, BOOL listed)
{
	begin(self, "Feature", name);
	if (listed)
		add_value(self, "Property", "psf:SelectionType", "QName", "psk:PickOne", 0);
}

static const char *paper_name(short number)
{
	for (int at = 0; at < ARRAYSIZE(papers); ++at)
		if (papers[at].number == number)
			return papers[at].name;
	return NULL;
}

static void add_paper(text_buffer *self, short number, POINT size, const WCHAR *shown)
{
	const char *const known = paper_name(number);
	char own[16];
	wsprintfA(own, "Paper%d", number);
	begin_option(self, known ? "psk:" : "ns0000:", known ? known : own, shown != NULL);
	scored(self, "psk:MediaSizeWidth", size.x * MICRONS_PER_TENTH);
	scored(self, "psk:MediaSizeHeight", size.y * MICRONS_PER_TENTH);
	if (shown)
		shown_name(self, shown);
	end(self, "Option");
}

static void add_resolution(text_buffer *self, int across, int down, BOOL listed)
{
	char name[40];
	wsprintfA(name, "Resolution%dx%d", across, down);
	begin_option(self, "ns0000:", name, listed);
	scored(self, "psk:ResolutionX", across);
	scored(self, "psk:ResolutionY", down);
	end(self, "Option");
}

static void add_color(text_buffer *self, const choice *color, BOOL listed)
{
	begin_option(self, "psk:", color->name, listed);
	scored(self, "psk:DeviceBitsPerPixel", color->value == DMCOLOR_COLOR ? 24 : 1);
	scored(self, "psk:DriverBitsPerPixel", 24);
	end(self, "Option");
}

static void add_bin(text_buffer *self, WORD number, const WCHAR *shown)
{
	char own[16];
	const char *const known = number == DMBIN_AUTO || number == DMBIN_FORMSOURCE ? "AutoSelect" : number == DMBIN_MANUAL ? "Manual" : NULL;
	wsprintfA(own, "Bin%d", number);
	begin_option(self, known ? "psk:" : "ns0000:", known ? known : own, shown != NULL);
	if (shown)
		shown_name(self, shown);
	end(self, "Option");
}

/* The option of a setting, or all of them for a value nobody has. */
static void add_choices(text_buffer *self, const char *feature, const choice *list, int count, int value)
{
	begin_feature(self, feature, value < 0);
	for (int at = 0; at < count; ++at) {
		if (value >= 0 && list[at].value != value)
			continue;
		if (list == colors) {
			add_color(self, &list[at], value < 0);
			continue;
		}
		begin_option(self, "psk:", list[at].name, value < 0);
		end(self, "Option");
	}
	end(self, "Feature");
}

static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void add_base64(text_buffer *self, const BYTE *bytes, DWORD size)
{
	for (DWORD at = 0; at < size; at += 3) {
		const DWORD left = size - at, three = bytes[at] << 16 | (left > 1 ? bytes[at + 1] << 8 : 0) | (left > 2 ? bytes[at + 2] : 0);
		const char four[] = {digits[three >> 18], digits[three >> 12 & 63], left > 1 ? digits[three >> 6 & 63] : '=', left > 2 ? digits[three & 63] : '='};
		add_bytes(self, four, sizeof four);
	}
}

static void add_settings(text_buffer *self, const DEVMODEW *mode)
{
	begin(self, "ParameterInit", "ns0000:PageDevmodeSnapshot");
	add(self, "<psf:Value xsi:type=\"xsd:string\">");
	add_base64(self, (const BYTE *)mode, mode->dmSize + mode->dmDriverExtra);
	add(self, "</psf:Value>");
	end(self, "ParameterInit");
}

static POINT paper_size(const provider *self, const DEVMODEW *mode)
{
	POINT size = {mode->dmPaperWidth, mode->dmPaperLength};
	DWORD count, places;
	WORD *const numbers = ask_list(self, DC_PAPERS, sizeof *numbers, &count);
	POINT *const sizes = ask_list(self, DC_PAPERSIZE, sizeof *sizes, &places);
	for (DWORD at = 0; at < count && at < places; ++at)
		if (numbers[at] == mode->dmPaperSize)
			size = sizes[at];
	CoTaskMemFree(numbers);
	CoTaskMemFree(sizes);
	return size;
}

/* A page's ticket tells of the page alone, a document's of its pages too, and a job's of everything. */
static void write_ticket(const provider *self, const DEVMODEW *mode, EPrintTicketScope scope, text_buffer *out)
{
	begin_document(out, "PrintTicket");
	add_settings(out, mode);
	if (scope == kPTJobScope) {
		add_value(out, "ParameterInit", "psk:JobCopiesAllDocuments", "integer", NULL, max(mode->dmCopies, 1));
		if (ask_number(self, DC_DUPLEX))
			add_choices(out, "psk:JobDuplexAllDocumentsContiguously", sides, ARRAYSIZE(sides), mode->dmFields & DM_DUPLEX ? mode->dmDuplex : DMDUP_SIMPLEX);
		if (ask_number(self, DC_BINS) > 1) {
			begin_feature(out, "psk:JobInputBin", FALSE);
			add_bin(out, mode->dmDefaultSource, NULL);
			end(out, "Feature");
		}
	}
	if (scope != kPTPageScope && ask_number(self, DC_COLLATE))
		add_choices(out, "psk:DocumentCollate", collations, ARRAYSIZE(collations), mode->dmCollate == DMCOLLATE_TRUE ? DMCOLLATE_TRUE : DMCOLLATE_FALSE);
	begin_feature(out, "psk:PageMediaSize", FALSE);
	add_paper(out, mode->dmPaperSize, paper_size(self, mode), NULL);
	end(out, "Feature");
	add_choices(out, "psk:PageOrientation", orientations, ARRAYSIZE(orientations), mode->dmOrientation == DMORIENT_LANDSCAPE ? DMORIENT_LANDSCAPE : DMORIENT_PORTRAIT);
	if (mode->dmPrintQuality > 0) {
		begin_feature(out, "psk:PageResolution", FALSE);
		add_resolution(out, mode->dmPrintQuality, mode->dmFields & DM_YRESOLUTION && mode->dmYResolution > 0 ? mode->dmYResolution : mode->dmPrintQuality, FALSE);
		end(out, "Feature");
	}
	add_choices(out, "psk:PageOutputColor", colors, ARRAYSIZE(colors), mode->dmColor == DMCOLOR_COLOR && ask_number(self, DC_COLORDEVICE) ? DMCOLOR_COLOR : DMCOLOR_MONOCHROME);
	end(out, "PrintTicket");
}

/* The bounds of a parameter: how long a text is, or how large a number. */
static void add_bounds(text_buffer *out, const char *unit, const char *least, int smallest, const char *most, int largest, const char *when)
{
	add_value(out, "Property", "psf:UnitType", "string", unit, 0);
	add_value(out, "Property", least, "integer", NULL, smallest);
	add_value(out, "Property", most, "integer", NULL, largest);
	add_value(out, "Property", "psf:Mandatory", "QName", when, 0);
}

/* What of the sheet can be printed on, in the settings asked for. */
static void add_printable(const provider *self, const DEVMODEW *mode, text_buffer *out)
{
	const HDC device = CreateICW(L"WINSPOOL", self->name, NULL, mode);
	if (!device)
		return;
	const int across = max(GetDeviceCaps(device, LOGPIXELSX), 1), down = max(GetDeviceCaps(device, LOGPIXELSY), 1);
	begin(out, "Property", "psk:PageImageableSize");
	add_value(out, "Property", "psk:ImageableSizeWidth", "integer", NULL, MulDiv(GetDeviceCaps(device, PHYSICALWIDTH), 25400, across));
	add_value(out, "Property", "psk:ImageableSizeHeight", "integer", NULL, MulDiv(GetDeviceCaps(device, PHYSICALHEIGHT), 25400, down));
	begin(out, "Property", "psk:ImageableArea");
	add_value(out, "Property", "psk:OriginWidth", "integer", NULL, MulDiv(GetDeviceCaps(device, PHYSICALOFFSETX), 25400, across));
	add_value(out, "Property", "psk:OriginHeight", "integer", NULL, MulDiv(GetDeviceCaps(device, PHYSICALOFFSETY), 25400, down));
	add_value(out, "Property", "psk:ExtentWidth", "integer", NULL, MulDiv(GetDeviceCaps(device, HORZRES), 25400, across));
	add_value(out, "Property", "psk:ExtentHeight", "integer", NULL, MulDiv(GetDeviceCaps(device, VERTRES), 25400, down));
	end(out, "Property");
	end(out, "Property");
	DeleteDC(device);
}

static void list_papers(const provider *self, text_buffer *out)
{
	DWORD count, places, names;
	WORD *const numbers = ask_list(self, DC_PAPERS, sizeof *numbers, &count);
	POINT *const sizes = ask_list(self, DC_PAPERSIZE, sizeof *sizes, &places);
	WCHAR *const shown = ask_list(self, DC_PAPERNAMES, PAPER_NAME * sizeof *shown, &names);
	begin_feature(out, "psk:PageMediaSize", TRUE);
	for (DWORD at = 0; at < count && at < places && at < names; ++at) {
		WCHAR name[PAPER_NAME + 1];
		lstrcpynW(name, shown + at * PAPER_NAME, ARRAYSIZE(name));
		add_paper(out, numbers[at], sizes[at], name);
	}
	end(out, "Feature");
	CoTaskMemFree(numbers);
	CoTaskMemFree(sizes);
	CoTaskMemFree(shown);
}

static void list_bins(const provider *self, text_buffer *out)
{
	DWORD count, names;
	WORD *const numbers = ask_list(self, DC_BINS, sizeof *numbers, &count);
	WCHAR *const shown = ask_list(self, DC_BINNAMES, BIN_NAME * sizeof *shown, &names);
	if (count > 1) {
		begin_feature(out, "psk:JobInputBin", TRUE);
		for (DWORD at = 0; at < count && at < names; ++at) {
			WCHAR name[BIN_NAME + 1];
			lstrcpynW(name, shown + at * BIN_NAME, ARRAYSIZE(name));
			add_bin(out, numbers[at], name);
		}
		end(out, "Feature");
	}
	CoTaskMemFree(numbers);
	CoTaskMemFree(shown);
}

static void list_resolutions(const provider *self, text_buffer *out)
{
	DWORD count;
	LONG *const pairs = ask_list(self, DC_ENUMRESOLUTIONS, 2 * sizeof *pairs, &count);
	if (count) {
		begin_feature(out, "psk:PageResolution", TRUE);
		for (DWORD at = 0; at < count; ++at)
			add_resolution(out, pairs[at * 2], pairs[at * 2 + 1], TRUE);
		end(out, "Feature");
	}
	CoTaskMemFree(pairs);
}

static void write_capabilities(const provider *self, const DEVMODEW *mode, text_buffer *out)
{
	const int copies = ask_number(self, DC_COPIES);
	begin_document(out, "PrintCapabilities");
	begin(out, "ParameterDef", "ns0000:PageDevmodeSnapshot");
	add_value(out, "Property", "psf:DataType", "QName", "xsd:string", 0);
	add_bounds(out, "base64", "psf:MinLength", 0, "psf:MaxLength", 174760, "psk:Optional");
	end(out, "ParameterDef");
	begin(out, "ParameterDef", "psk:JobCopiesAllDocuments");
	add_value(out, "Property", "psf:DataType", "QName", "xsd:integer", 0);
	add_value(out, "Property", "psf:Multiple", "integer", NULL, 1);
	add_value(out, "Property", "psf:DefaultValue", "integer", NULL, 1);
	add_bounds(out, "copies", "psf:MinValue", 1, "psf:MaxValue", max(copies, 1), "psk:Unconditional");
	end(out, "ParameterDef");
	if (ask_number(self, DC_DUPLEX))
		add_choices(out, "psk:JobDuplexAllDocumentsContiguously", sides, ARRAYSIZE(sides), -1);
	list_bins(self, out);
	if (ask_number(self, DC_COLLATE))
		add_choices(out, "psk:DocumentCollate", collations, ARRAYSIZE(collations), -1);
	list_papers(self, out);
	add_choices(out, "psk:PageOrientation", orientations, ARRAYSIZE(orientations), -1);
	list_resolutions(self, out);
	if (ask_number(self, DC_COLORDEVICE))
		add_choices(out, "psk:PageOutputColor", colors, ARRAYSIZE(colors), -1);
	else
		add_choices(out, "psk:PageOutputColor", colors + 1, 1, -1);
	add_printable(self, mode, out);
	end(out, "PrintCapabilities");
}

static HRESULT put_text(text_buffer *text, IStream *stream)
{
	ULONG written = 0;
	HRESULT error = text->failed ? E_OUTOFMEMORY : IStream_Write(stream, text->text, text->size, &written);
	if (SUCCEEDED(error) && written != text->size)
		error = STG_E_MEDIUMFULL;
	CoTaskMemFree(text->text);
	return error;
}

/* ---- reading ---- */

/* What a ticket asks for; 0 where it says nothing. */
typedef struct {
	int orientation, side, collation, color, copies, bin, paper, width, height, across, down;
	DEVMODEW *settings;
} asked_settings;

enum { LONGEST_NAME = 128 };

typedef struct {
	IXmlReader *xml;
	/* The prefixes the document gives the keywords and the names of this library. */
	WCHAR keywords[16], own[16];
	WCHAR outer[LONGEST_NAME], option[LONGEST_NAME], inner[LONGEST_NAME];
} ticket_reader;

/* The name without its prefix; empty when it is of neither kind. */
static const WCHAR *plain_name(const ticket_reader *self, const WCHAR *name, BOOL own)
{
	const WCHAR *const prefix = own ? self->own : self->keywords;
	const int length = lstrlenW(prefix);
	return length && !memcmp(name, prefix, min(length, lstrlenW(name)) * sizeof *name) && lstrlenW(name) > length && name[length] == ':' ? name + length + 1 : L"";
}

static BOOL is_named(const WCHAR *name, const char *wanted)
{
	while (*name && *name == (BYTE)*wanted) {
		++name;
		++wanted;
	}
	return !*name && !*wanted;
}

static int number_of(const WCHAR *text)
{
	int value = 0;
	BOOL negative = FALSE;
	while (*text == ' ' || *text == '\t' || *text == '\n' || *text == '\r')
		++text;
	if (*text == '-') {
		negative = TRUE;
		++text;
	}
	while (*text >= '0' && *text <= '9' && value < 100000000)
		value = value * 10 + *text++ - '0';
	return negative ? -value : value;
}

static int value_of(const choice *list, int count, const WCHAR *name)
{
	for (int at = 0; at < count; ++at)
		if (is_named(name, list[at].name))
			return list[at].value;
	return 0;
}

static void read_option(const ticket_reader *self, asked_settings *asked)
{
	const WCHAR *const feature = plain_name(self, self->outer, FALSE), *const known = plain_name(self, self->option, FALSE), *const own = plain_name(self, self->option, TRUE);
	if (is_named(feature, "PageOrientation")) {
		asked->orientation = value_of(orientations, ARRAYSIZE(orientations), known);
	} else if (is_named(feature, "JobDuplexAllDocumentsContiguously") || is_named(feature, "DocumentDuplex")) {
		asked->side = value_of(sides, ARRAYSIZE(sides), known);
	} else if (is_named(feature, "DocumentCollate")) {
		asked->collation = is_named(known, "Collated") ? 1 : is_named(known, "Uncollated") ? -1 : 0;
	} else if (is_named(feature, "PageOutputColor")) {
		asked->color = is_named(known, "Color") ? DMCOLOR_COLOR : is_named(known, "Monochrome") || is_named(known, "Grayscale") ? DMCOLOR_MONOCHROME : 0;
	} else if (is_named(feature, "JobInputBin") || is_named(feature, "DocumentInputBin") || is_named(feature, "PageInputBin")) {
		asked->bin = is_named(known, "AutoSelect") ? DMBIN_AUTO : is_named(known, "Manual") ? DMBIN_MANUAL : own[0] == 'B' && own[1] == 'i' && own[2] == 'n' ? number_of(own + 3) : 0;
	} else if (is_named(feature, "PageMediaSize")) {
		asked->paper = asked->width = asked->height = 0;
		for (int at = 0; at < ARRAYSIZE(papers); ++at)
			if (is_named(known, papers[at].name))
				asked->paper = papers[at].number;
		if (own[0] == 'P' && own[1] == 'a')
			asked->paper = number_of(own + 5);
	}
}

/* The settings somebody put into a ticket as they are. */
static DEVMODEW *read_settings(const WCHAR *text)
{
	const DWORD length = lstrlenW(text);
	BYTE *const bytes = CoTaskMemAlloc(length / 4 * 3 + 4);
	DWORD size = 0, held = 0, bits = 0;
	if (!bytes)
		return NULL;
	for (DWORD at = 0; at < length && text[at] != '='; ++at) {
		DWORD digit = 0;
		while (digit < 64 && digits[digit] != text[at])
			++digit;
		if (digit == 64)
			continue;
		held = held << 6 | digit;
		bits += 6;
		if (bits >= 8)
			bytes[size++] = (BYTE)(held >> (bits -= 8));
	}
	const DEVMODEW *const mode = (const DEVMODEW *)bytes;
	if (size >= offsetof(DEVMODEW, dmFields) + sizeof(DWORD) && mode->dmSize >= offsetof(DEVMODEW, dmFields) + sizeof(DWORD) && mode->dmSize + mode->dmDriverExtra <= size)
		return (DEVMODEW *)bytes;
	CoTaskMemFree(bytes);
	return NULL;
}

static void read_value(const ticket_reader *self, const WCHAR *text, asked_settings *asked)
{
	const WCHAR *const outer = plain_name(self, self->outer, FALSE), *const inner = plain_name(self, self->inner, FALSE);
	if (is_named(outer, "JobCopiesAllDocuments")) {
		asked->copies = number_of(text);
	} else if (is_named(plain_name(self, self->outer, TRUE), "PageDevmodeSnapshot")) {
		CoTaskMemFree(asked->settings);
		asked->settings = read_settings(text);
	} else if (is_named(outer, "PageMediaSize")) {
		if (is_named(inner, "MediaSizeWidth"))
			asked->width = number_of(text);
		else if (is_named(inner, "MediaSizeHeight"))
			asked->height = number_of(text);
	} else if (is_named(outer, "PageResolution")) {
		if (is_named(inner, "ResolutionX"))
			asked->across = number_of(text);
		else if (is_named(inner, "ResolutionY"))
			asked->down = number_of(text);
	}
}

static void read_prefixes(ticket_reader *self)
{
	const WCHAR *prefix, *local, *value;
	for (HRESULT more = IXmlReader_MoveToFirstAttribute(self->xml); more == S_OK; more = IXmlReader_MoveToNextAttribute(self->xml)) {
		if (FAILED(IXmlReader_GetPrefix(self->xml, &prefix, NULL)) || lstrcmpW(prefix, L"xmlns") || FAILED(IXmlReader_GetLocalName(self->xml, &local, NULL)) ||
			FAILED(IXmlReader_GetValue(self->xml, &value, NULL)))
			continue;
		if (!lstrcmpW(value, WIDE(KEYWORDS)))
			lstrcpynW(self->keywords, local, ARRAYSIZE(self->keywords));
		else if (!lstrcmpW(value, WIDE(OWN_NAMES)))
			lstrcpynW(self->own, local, ARRAYSIZE(self->own));
	}
	IXmlReader_MoveToElement(self->xml);
}

static void read_element(ticket_reader *self, asked_settings *asked)
{
	const WCHAR *kind, *found;
	WCHAR name[LONGEST_NAME] = L"";
	read_prefixes(self);
	if (FAILED(IXmlReader_GetLocalName(self->xml, &kind, NULL)))
		return;
	const BOOL outer = !lstrcmpW(kind, L"Feature") || !lstrcmpW(kind, L"ParameterInit"), option = !lstrcmpW(kind, L"Option"), inner = !lstrcmpW(kind, L"ScoredProperty") || !lstrcmpW(kind, L"Property");
	if (IXmlReader_MoveToAttributeByName(self->xml, L"name", NULL) == S_OK && SUCCEEDED(IXmlReader_GetValue(self->xml, &found, NULL)))
		lstrcpynW(name, found, ARRAYSIZE(name));
	IXmlReader_MoveToElement(self->xml);
	if (outer) {
		lstrcpynW(self->outer, name, ARRAYSIZE(self->outer));
		*self->inner = 0;
	} else if (option) {
		lstrcpynW(self->option, name, ARRAYSIZE(self->option));
		read_option(self, asked);
	} else if (inner) {
		lstrcpynW(self->inner, name, ARRAYSIZE(self->inner));
	}
}

static BSTR message_of(HRESULT error)
{
	WCHAR text[96];
	wsprintfW(text, L"0x%08lx: the document is not well-formed XML.", error);
	return SysAllocString(text);
}

/* Reads a ticket from where the stream is. A document that is no XML has a message, and one of something else none, as on Windows. */
static HRESULT read_ticket(IStream *stream, HRESULT refused, asked_settings *asked, BSTR *message)
{
	ticket_reader self = {0};
	XmlNodeType kind;
	const WCHAR *text;
	BOOL begun = FALSE, ticket = FALSE;
	if (!stream)
		return E_INVALIDARG;
	HRESULT error = CreateXmlReader(&IID_IXmlReader, (void **)&self.xml, NULL);
	if (FAILED(error))
		return error;
	IXmlReader_SetInput(self.xml, (IUnknown *)stream);
	while ((error = IXmlReader_Read(self.xml, &kind)) == S_OK) {
		if (kind == XmlNodeType_Element) {
			if (!begun && SUCCEEDED(IXmlReader_GetLocalName(self.xml, &text, NULL)))
				ticket = !lstrcmpW(text, L"PrintTicket");
			begun = TRUE;
			if (ticket)
				read_element(&self, asked);
		} else if (kind == XmlNodeType_Text && ticket && SUCCEEDED(IXmlReader_GetValue(self.xml, &text, NULL))) {
			read_value(&self, text, asked);
		}
	}
	IXmlReader_Release(self.xml);
	if (SUCCEEDED(error) && begun)
		return ticket ? S_OK : E_OUTOFMEMORY;
	if (message)
		*message = message_of(FAILED(error) ? error : refused);
	return refused;
}

/* ---- settings ---- */

/* A paper that is only told by its sides, in the hundredths of a millimetre a ticket and a driver may differ by. */
static int paper_by_sides(const provider *self, int width, int height)
{
	DWORD count, places;
	int found = 0;
	WORD *const numbers = ask_list(self, DC_PAPERS, sizeof *numbers, &count);
	POINT *const sizes = ask_list(self, DC_PAPERSIZE, sizeof *sizes, &places);
	for (DWORD at = 0; at < count && at < places && !found; ++at) {
		const int across = sizes[at].x * MICRONS_PER_TENTH - width, down = sizes[at].y * MICRONS_PER_TENTH - height;
		if (across > -1000 && across < 1000 && down > -1000 && down < 1000)
			found = numbers[at];
	}
	CoTaskMemFree(numbers);
	CoTaskMemFree(sizes);
	return found;
}

static void put_paper(const provider *self, const asked_settings *asked, DEVMODEW *mode)
{
	const int paper = asked->paper ? asked->paper : asked->width > 0 && asked->height > 0 ? paper_by_sides(self, asked->width, asked->height) : 0;
	if (paper) {
		mode->dmPaperSize = (short)paper;
		mode->dmFields = (mode->dmFields | DM_PAPERSIZE) & ~(DWORD)(DM_PAPERWIDTH | DM_PAPERLENGTH | DM_FORMNAME);
		const POINT size = paper_size(self, mode);
		mode->dmPaperWidth = (short)size.x;
		mode->dmPaperLength = (short)size.y;
	} else if (asked->width > 0 && asked->height > 0) {
		mode->dmPaperSize = DMPAPER_USER;
		mode->dmPaperWidth = (short)(asked->width / MICRONS_PER_TENTH);
		mode->dmPaperLength = (short)(asked->height / MICRONS_PER_TENTH);
		mode->dmFields = (mode->dmFields | DM_PAPERSIZE | DM_PAPERWIDTH | DM_PAPERLENGTH) & ~(DWORD)DM_FORMNAME;
	}
}

/* What a ticket of a scope has no say in is left as it is. */
static void put_settings(const provider *self, const asked_settings *asked, EPrintTicketScope scope, DEVMODEW *mode)
{
	put_paper(self, asked, mode);
	if (asked->orientation) {
		mode->dmOrientation = (short)asked->orientation;
		mode->dmFields |= DM_ORIENTATION;
	}
	if (asked->color && (asked->color == DMCOLOR_MONOCHROME || ask_number(self, DC_COLORDEVICE))) {
		mode->dmColor = (short)asked->color;
		mode->dmFields |= DM_COLOR;
	}
	if (asked->across > 0) {
		mode->dmPrintQuality = (short)asked->across;
		mode->dmYResolution = (short)(asked->down > 0 ? asked->down : asked->across);
		mode->dmFields |= DM_PRINTQUALITY | DM_YRESOLUTION;
	}
	if (scope != kPTPageScope && asked->collation) {
		mode->dmCollate = asked->collation > 0 ? DMCOLLATE_TRUE : DMCOLLATE_FALSE;
		mode->dmFields |= DM_COLLATE;
	}
	if (scope != kPTJobScope)
		return;
	if (asked->copies > 0) {
		mode->dmCopies = (short)min(asked->copies, 32767);
		mode->dmFields |= DM_COPIES;
	}
	if (asked->side) {
		mode->dmDuplex = (short)asked->side;
		mode->dmFields |= DM_DUPLEX;
	}
	if (asked->bin) {
		mode->dmDefaultSource = (short)asked->bin;
		mode->dmFields |= DM_DEFAULTSOURCE;
	}
}

/* The settings of the printer with those of a ticket, which may bring whole ones along, put into them. */
static HRESULT merge_ticket(const provider *self, const asked_settings *asked, EPrintTicketScope scope, DEVMODEW **mode)
{
	if (asked->settings) {
		DEVMODEW *const whole = settings_of(self, asked->settings);
		if (whole) {
			CoTaskMemFree(*mode);
			*mode = whole;
		}
	}
	put_settings(self, asked, scope, *mode);
	DEVMODEW *const checked = settings_of(self, *mode);
	if (!checked)
		return E_FAIL;
	/* The size of a paper the driver knows is told beside its number. */
	const POINT size = paper_size(self, checked);
	checked->dmPaperWidth = (short)size.x;
	checked->dmPaperLength = (short)size.y;
	CoTaskMemFree(*mode);
	*mode = checked;
	return S_OK;
}

/* A ticket as settings; the printer's own for no ticket. */
static HRESULT settings_of_ticket(const provider *self, IStream *ticket, HRESULT refused, EPrintTicketScope scope, DEVMODEW **mode, BSTR *message)
{
	asked_settings asked = {0};
	HRESULT error = ticket ? read_ticket(ticket, refused, &asked, message) : S_OK;
	if (SUCCEEDED(error) && !*mode && !(*mode = settings_of(self, NULL)))
		error = HRESULT_FROM_WIN32(ERROR_INVALID_PRINTER_NAME);
	if (SUCCEEDED(error) && ticket)
		error = merge_ticket(self, &asked, scope, mode);
	CoTaskMemFree(asked.settings);
	return error;
}

/* ---- the calls ---- */

EXPORT HRESULT WINAPI PTQuerySchemaVersionSupport(PCWSTR name, DWORD *most)
{
	HANDLE printer;
	if (!name || !most)
		return E_INVALIDARG;
	if (!OpenPrinterW((WCHAR *)name, &printer, NULL))
		return HRESULT_FROM_WIN32(ERROR_INVALID_PRINTER_NAME);
	ClosePrinter(printer);
	*most = SCHEMA_VERSION;
	return S_OK;
}

EXPORT HRESULT WINAPI PTOpenProvider(PCWSTR name, DWORD version, HPTPROVIDER *out)
{
	HANDLE printer;
	if (!name || !out || !version)
		return E_INVALIDARG;
	*out = NULL;
	if (version > SCHEMA_VERSION)
		return NO_SUCH_VERSION;
	if (!OpenPrinterW((WCHAR *)name, &printer, NULL))
		return HRESULT_FROM_WIN32(ERROR_INVALID_PRINTER_NAME);
	provider *const made = CoTaskMemAlloc(sizeof *made + lstrlenW(name) * sizeof *name);
	if (!made) {
		ClosePrinter(printer);
		return E_OUTOFMEMORY;
	}
	made->mark = PROVIDER_MARK;
	made->printer = printer;
	lstrcpyW(made->name, name);
	*out = (HPTPROVIDER)made;
	return S_OK;
}

EXPORT HRESULT WINAPI PTOpenProviderEx(PCWSTR name, DWORD most, DWORD preferred, HPTPROVIDER *out, DWORD *used)
{
	if (!most || !preferred || preferred > most || !used)
		return E_INVALIDARG;
	*used = SCHEMA_VERSION;
	return PTOpenProvider(name, SCHEMA_VERSION, out);
}

EXPORT HRESULT WINAPI PTCloseProvider(HPTPROVIDER handle)
{
	provider *const self = check(handle);
	if (!self)
		return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
	ClosePrinter(self->printer);
	self->mark = 0;
	CoTaskMemFree(self);
	return S_OK;
}

EXPORT HRESULT WINAPI PTReleaseMemory(PVOID block)
{
	if (!block)
		return E_INVALIDARG;
	CoTaskMemFree(block);
	return S_OK;
}

EXPORT HRESULT WINAPI PTGetPrintCapabilities(HPTPROVIDER handle, IStream *ticket, IStream *out, BSTR *message)
{
	const provider *const self = check(handle);
	DEVMODEW *mode = NULL;
	text_buffer text = {0};
	if (message)
		*message = NULL;
	if (!self)
		return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
	if (!out)
		return E_INVALIDARG;
	HRESULT error = settings_of_ticket(self, ticket, E_PRINTTICKET_FORMAT, kPTJobScope, &mode, message);
	if (SUCCEEDED(error)) {
		write_capabilities(self, mode, &text);
		error = put_text(&text, out);
	}
	CoTaskMemFree(mode);
	return error;
}

/* A ticket the printer can follow, of a ticket and of another whose settings come before its. */
EXPORT HRESULT WINAPI PTMergeAndValidatePrintTicket(HPTPROVIDER handle, IStream *base, IStream *delta, EPrintTicketScope scope, IStream *out, BSTR *message)
{
	const provider *const self = check(handle);
	DEVMODEW *mode = NULL;
	text_buffer text = {0};
	if (message)
		*message = NULL;
	if (!self)
		return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
	if (!base || !out)
		return E_INVALIDARG;
	HRESULT error = settings_of_ticket(self, base, E_PRINTTICKET_FORMAT, scope, &mode, message);
	if (SUCCEEDED(error) && delta)
		error = settings_of_ticket(self, delta, E_DELTA_PRINTTICKET_FORMAT, scope, &mode, message);
	if (SUCCEEDED(error)) {
		write_ticket(self, mode, scope, &text);
		error = put_text(&text, out);
	}
	CoTaskMemFree(mode);
	return SUCCEEDED(error) ? S_PT_NO_CONFLICT : error;
}

EXPORT HRESULT WINAPI PTConvertPrintTicketToDevMode(HPTPROVIDER handle, IStream *ticket, EDefaultDevmodeType begin_with, EPrintTicketScope scope, ULONG *size, PDEVMODEW *out, BSTR *message)
{
	const provider *const self = check(handle);
	DEVMODEW *mode = NULL;
	if (message)
		*message = NULL;
	if (!self)
		return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
	if (!ticket || !size || !out)
		return E_INVALIDARG;
	const HRESULT error = settings_of_ticket(self, ticket, E_PRINTTICKET_FORMAT, scope, &mode, message);
	if (FAILED(error)) {
		CoTaskMemFree(mode);
		return error;
	}
	*size = mode->dmSize + mode->dmDriverExtra;
	*out = mode;
	return S_OK;
}

EXPORT HRESULT WINAPI PTConvertDevModeToPrintTicket(HPTPROVIDER handle, ULONG size, PDEVMODEW mode, EPrintTicketScope scope, IStream *out)
{
	const provider *const self = check(handle);
	text_buffer text = {0};
	if (!self)
		return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
	if (!mode || !out || size < offsetof(DEVMODEW, dmFields) + sizeof(DWORD) || mode->dmSize + mode->dmDriverExtra > size)
		return E_INVALIDARG;
	DEVMODEW *const whole = settings_of(self, mode);
	if (!whole)
		return HRESULT_FROM_WIN32(ERROR_INVALID_PRINTER_NAME);
	write_ticket(self, whole, scope, &text);
	CoTaskMemFree(whole);
	return put_text(&text, out);
}

/* The second version of the schema, which drivers of version 4 have, and what applications for .NET 3 went through. */
EXPORT HRESULT WINAPI PTGetPrintDeviceCapabilities(HPTPROVIDER provider, IStream *ticket, IStream *capabilities, BSTR *message)
{
	return E_NOTIMPL;
}

EXPORT HRESULT WINAPI PTGetPrintDeviceResources(HPTPROVIDER provider, const WCHAR *locale, IStream *ticket, IStream *resources, BSTR *message)
{
	return E_NOTIMPL;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
