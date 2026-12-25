/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: what the dialogs about printing share, which is the printer they are about and the settings it prints with. */
#pragma once

#include "commdlg.h"
#include <winspool.h>

typedef struct Device {
	WCHAR printer[MAX_PATH], driver[128], port[MAX_PATH], comment[MAX_PATH];
	/* The size of the structure and what the driver keeps after it are in it. */
	DEVMODEW *mode;
} Device;

/* The functions of the spooler, which is loaded when a dialog needs it. */
typedef struct Spooler {
	__typeof__(&GetDefaultPrinterW) default_printer;
	__typeof__(&EnumPrintersW) list;
	__typeof__(&OpenPrinterW) open;
	__typeof__(&ClosePrinter) close;
	__typeof__(&GetPrinterW) about;
	__typeof__(&DocumentPropertiesW) properties;
	__typeof__(&DeviceCapabilitiesW) capabilities;
} Spooler;

const Spooler *spooler(void);

/* The printer a program names with its two handles, or the default one; with the dialog error set when there is none. */
BOOL device_open(Device *device, HGLOBAL mode, HGLOBAL names, BOOL wide);
/* Another printer, with the settings of the one before as far as it has them. */
BOOL device_choose(Device *device, const WCHAR *printer);
void device_close(Device *device);
/* Puts the printer in the handles of a program, which are made when they are NULL. The output is a file for a job that goes to one. */
BOOL device_give(const Device *device, HGLOBAL *mode, HGLOBAL *names, BOOL wide, BOOL to_file);
HDC device_context(const Device *device, BOOL information);
int device_asks(const Device *device, WORD capability, void *out);
/* The size of its paper in tenths of a millimeter, across and down as the page is held. */
SIZE device_paper(const Device *device);

/* The lists of printers, papers and trays, with the device's own chosen; and what is chosen in them put into the device. */
void fill_printers(HWND list, const Device *device);
BOOL take_printer(HWND list, Device *device);
void fill_papers(HWND list, const Device *device);
void take_paper(HWND list, Device *device);
void fill_trays(HWND list, const Device *device);
void take_tray(HWND list, Device *device);
void set_landscape(Device *device, BOOL landscape);

/* The dialog of a printer's settings; it lets another printer be chosen when it is told to. IDOK, IDCANCEL or -1. */
typedef struct Setup {
	Device *device;
	BOOL choose, help;
	Hook hook;
	void *request;
	HWND owner;
	const DLGTEMPLATE *shown;
} Setup;
INT_PTR show_setup(Setup *setup, HWND parent);
