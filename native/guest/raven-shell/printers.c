/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the printers the dialogs offer, and the two blocks of memory by which programs and dialogs tell each other of one:
 * a DEVMODE with its settings and a DEVNAMES with its names. */
#include "printing.h"
#include <stddef.h>

enum { PAPER_NAME = 64, TRAY_NAME = 24 };

const Spooler *spooler(void)
{
	static Spooler functions;
	static LONG loaded;
	if (!loaded) {
		const HMODULE library = LoadLibraryW(L"winspool.drv");
		if (!library)
			return NULL;
		functions.default_printer = (void *)GetProcAddress(library, "GetDefaultPrinterW");
		functions.list = (void *)GetProcAddress(library, "EnumPrintersW");
		functions.open = (void *)GetProcAddress(library, "OpenPrinterW");
		functions.close = (void *)GetProcAddress(library, "ClosePrinter");
		functions.about = (void *)GetProcAddress(library, "GetPrinterW");
		functions.properties = (void *)GetProcAddress(library, "DocumentPropertiesW");
		functions.capabilities = (void *)GetProcAddress(library, "DeviceCapabilitiesW");
		if (!functions.default_printer || !functions.list || !functions.open || !functions.close || !functions.about || !functions.properties ||
			!functions.capabilities)
			return NULL;
		InterlockedExchange(&loaded, 1);
	}
	return &functions;
}

/* ---- settings in both character sets ---- */

/* What lies between the two names is the same in both forms, and so is what comes after the second. */
enum {
	MIDDLE = offsetof(DEVMODEW, dmFormName) - offsetof(DEVMODEW, dmSpecVersion),
	LAST = sizeof(DEVMODEW) - offsetof(DEVMODEW, dmLogPixels),
};

static DEVMODEW *copy_mode(const DEVMODEW *from)
{
	DEVMODEW *made = ALLOC((SIZE_T)sizeof *made + from->dmDriverExtra);
	if (!made)
		return NULL;
	CopyMemory(made, from, min(from->dmSize, sizeof *made));
	CopyMemory(made + 1, (const BYTE *)from + from->dmSize, from->dmDriverExtra);
	made->dmSize = sizeof *made;
	return made;
}

static DEVMODEW *widen_mode(const DEVMODEA *from)
{
	DEVMODEW *made = ALLOC((SIZE_T)sizeof *made + from->dmDriverExtra);
	if (!made)
		return NULL;
	MultiByteToWideChar(CP_ACP, 0, (const char *)from->dmDeviceName, CCHDEVICENAME, made->dmDeviceName, CCHDEVICENAME);
	made->dmDeviceName[CCHDEVICENAME - 1] = 0;
	CopyMemory(&made->dmSpecVersion, &from->dmSpecVersion, MIDDLE);
	if (from->dmSize >= offsetof(DEVMODEA, dmLogPixels)) {
		MultiByteToWideChar(CP_ACP, 0, (const char *)from->dmFormName, CCHFORMNAME, made->dmFormName, CCHFORMNAME);
		made->dmFormName[CCHFORMNAME - 1] = 0;
		CopyMemory(&made->dmLogPixels, &from->dmLogPixels, min(from->dmSize - offsetof(DEVMODEA, dmLogPixels), LAST));
	}
	CopyMemory(made + 1, (const BYTE *)from + from->dmSize, from->dmDriverExtra);
	made->dmSize = sizeof *made;
	return made;
}

static void narrow_mode(DEVMODEA *made, const DEVMODEW *from)
{
	narrow_into((char *)made->dmDeviceName, CCHDEVICENAME, from->dmDeviceName);
	CopyMemory(&made->dmSpecVersion, &from->dmSpecVersion, MIDDLE);
	narrow_into((char *)made->dmFormName, CCHFORMNAME, from->dmFormName);
	CopyMemory(&made->dmLogPixels, &from->dmLogPixels, LAST);
	CopyMemory(made + 1, from + 1, from->dmDriverExtra);
	made->dmSize = sizeof *made;
}

static DEVMODEW *read_mode(HGLOBAL given, BOOL wide)
{
	const void *held = given ? GlobalLock(given) : NULL;
	DEVMODEW *made = NULL;
	if (held)
		made = wide ? copy_mode(held) : widen_mode(held);
	if (held)
		GlobalUnlock(given);
	return made;
}

/* ---- the printer itself ---- */
