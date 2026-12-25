/* SPDX-License-Identifier: MIT
 *
 * The Media Control Interface: devices a program opens by a type or a file and drives with commands, as numbers and structures or as
 * strings. mci.c keeps the devices and what they have in common, mci_string.c reads the strings, and each driver plays one type of
 * media, counting in units of its own (the frames of a wave, the ticks of a song).
 */
#pragma once

#include "winmm_private.h"

typedef struct mci_device mci_device;

typedef struct mci_driver {
	const WCHAR *name, *product;
	UINT type;
	DWORD format;
	/* Reads the element, or makes an empty one when there is none, and sets the device's length. */
	MCIERROR (*open)(mci_device *device);
	void (*close)(mci_device *device);
	/* Plays the units from one to before another, setting the device's progress event as it goes. */
	MCIERROR (*start)(mci_device *device, DWORD from, DWORD to);
	/* Ends what start began. */
	void (*stop)(mci_device *device);
	void (*pause)(mci_device *device, BOOL paused);
	/* While it plays: the unit being heard, and whether the last one was. */
	DWORD (*position)(mci_device *device);
	BOOL (*finished)(mci_device *device);
	/* Between units and the time formats of the type; FALSE for a format the type does not count in. */
	BOOL (*to_units)(mci_device *device, DWORD format, DWORD value, DWORD *units);
	BOOL (*from_units)(mci_device *device, DWORD format, DWORD units, DWORD *value);
	/* The items and settings the type has of its own, MCIERR_UNSUPPORTED_FUNCTION for one it does not know. */
	MCIERROR (*status)(mci_device *device, DWORD item, DWORD_PTR *value);
	MCIERROR (*set)(mci_device *device, DWORD_PTR flags, const void *params);
	/* Recording and saving, NULL for a type that only plays. */
	MCIERROR (*record)(mci_device *device, DWORD_PTR flags, DWORD from, DWORD to);
	MCIERROR (*save)(mci_device *device, const WCHAR *path);
	/* The library that is the driver, for a type that has one: nothing above but the name and the type is there then. */
	const WCHAR *library;
} mci_driver;

struct mci_device {
	mci_device *next;
	MCIDEVICEID id;
	const mci_driver *driver;
	/* What the driver keeps of the element. */
	void *media;
	WCHAR *path, *alias;
	DWORD mode, format, length, position;
	/* The end of what is playing. */
	DWORD until;
	/* Set by the driver's device as it plays, and by a command that wants the watching thread to look again. */
	HANDLE progress;
	/* Set while nothing plays, for the commands that wait. */
	HANDLE idle;
	HANDLE watcher;
	HWND notified;
	DWORD creator;
	/* Opened by a command that named a file: it closes once the command is done. */
	BOOL automatic, closing;
	YIELDPROC yield;
	DWORD yield_data;
	DWORD_PTR driver_data;
	/* The driver of a type with a library, and how many commands it is carrying out. */
	HDRVR installed;
	int users;
};

extern const mci_driver mci_wave, mci_sequencer;

/* Every device and the list of them are guarded by this lock, which a driver's functions are called with. */
extern CRITICAL_SECTION mci_lock;
void mci_init(void);

mci_device *mci_find(MCIDEVICEID id);
mci_device *mci_named(const WCHAR *name);
/* A command with its wide structure, as mciSendCommandW has it. */
MCIERROR mci_command(MCIDEVICEID id, UINT message, DWORD_PTR flags, void *params);
/* Opens the file a string command names, to close by itself. */
MCIERROR mci_open_automatic(const WCHAR *path, MCIDEVICEID *id);
/* The driver of a type's name, or of a file by its extension; NULL when there is none. */
const mci_driver *mci_driver_named(const WCHAR *name);
const mci_driver *mci_driver_for(const WCHAR *path);
WCHAR *mci_copy(const WCHAR *text);
/* A whole file in memory of ALLOC, or NULL. */
BYTE *mci_read(const WCHAR *path, DWORD *size);

/* ----- Types that are drivers of their own; the lock is held at each call but the first three and the last. ----- */

/* The name of a type the system has, counted from 0. */
BOOL mci_type_name(DWORD index, WCHAR *name, DWORD count);
const mci_driver *mci_installed_named(const WCHAR *name);
const mci_driver *mci_installed_for(const WCHAR *extension);
MCIERROR mci_installed_open(mci_device *device, DWORD_PTR flags, MCI_OPEN_PARMSW *params);
MCIERROR mci_installed_command(mci_device *device, UINT message, DWORD_PTR flags, void *params);
void mci_installed_close(mci_device *device, DWORD_PTR flags, void *params);
/* Closes a device a command opened for itself, once it has stopped. */
void mci_close_when_done(MCIDEVICEID id);
