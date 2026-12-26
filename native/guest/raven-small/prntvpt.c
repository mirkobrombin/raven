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
